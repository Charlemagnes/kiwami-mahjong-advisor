#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr wchar_t kWindowClassName[] = L"KiwamiMahjongSmokeHostWindow";
constexpr UINT kInitialWidth = 960;
constexpr UINT kInitialHeight = 640;
constexpr UINT kResizeWidth = 1024;
constexpr UINT kResizeHeight = 600;
constexpr size_t kMinNonBlackPixels = 500;

LRESULT CALLBACK SmokeWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

void PumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

std::string ReadTextFile(const fs::path& path) {
    std::ifstream ifs(path, std::ios::in | std::ios::binary);
    if (!ifs) {
        return {};
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

bool LogContains(const fs::path& log_path, const char* needle) {
    const std::string content = ReadTextFile(log_path);
    return content.find(needle) != std::string::npos;
}

fs::path GetExecutableDir() {
    std::vector<wchar_t> buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return fs::current_path();
        }
        if (len < buf.size() - 1) {
            return fs::path(std::wstring(buf.data(), len)).parent_path();
        }
        buf.resize(buf.size() * 2, L'\0');
    }
}

bool WriteSmokeIni(const fs::path& ini_path) {
    std::ofstream ofs(ini_path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return false;
    }
    static constexpr const char kIniContent[] =
        "[General]\r\n"
        "Enabled=1\r\n"
        "DebugView=1\r\n"
        "LogSnapshots=1\r\n"
        "OverlayX=16\r\n"
        "OverlayY=16\r\n";
    ofs.write(kIniContent, static_cast<std::streamsize>(sizeof(kIniContent) - 1));
    return ofs.good();
}

void RenderBlackFrame(ID3D11DeviceContext* context,
                      ID3D11RenderTargetView* rtv,
                      IDXGISwapChain* swap_chain,
                      UINT width,
                      UINT height) {
    D3D11_VIEWPORT vp{};
    vp.TopLeftX = 0.0f;
    vp.TopLeftY = 0.0f;
    vp.Width = static_cast<float>(width);
    vp.Height = static_cast<float>(height);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    context->RSSetViewports(1, &vp);

    static constexpr float kBlack[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    context->OMSetRenderTargets(1, &rtv, nullptr);
    context->ClearRenderTargetView(rtv, kBlack);
    swap_chain->Present(0, 0);
}

bool CreateRtv(ID3D11Device* device,
               IDXGISwapChain* swap_chain,
               ID3D11RenderTargetView** out_rtv) {
    *out_rtv = nullptr;
    ID3D11Texture2D* back_buffer = nullptr;
    HRESULT hr = swap_chain->GetBuffer(
        0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back_buffer));
    if (FAILED(hr) || !back_buffer) {
        return false;
    }
    hr = device->CreateRenderTargetView(back_buffer, nullptr, out_rtv);
    back_buffer->Release();
    return SUCCEEDED(hr) && (*out_rtv != nullptr);
}

bool WriteBmp24(const fs::path& path,
                const uint8_t* rgba_data,
                UINT row_pitch,
                UINT width,
                UINT height) {
    const uint32_t bmp_row_stride = ((width * 3u) + 3u) & ~3u;
    const uint32_t image_size = bmp_row_stride * height;

    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4D42; // 'BM'
    fh.bfOffBits = static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER));
    fh.bfSize = fh.bfOffBits + image_size;

    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof(BITMAPINFOHEADER);
    ih.biWidth = static_cast<LONG>(width);
    ih.biHeight = static_cast<LONG>(height); // positive = bottom-up
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    ih.biCompression = BI_RGB;
    ih.biSizeImage = image_size;

    std::ofstream ofs(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
    ofs.write(reinterpret_cast<const char*>(&ih), sizeof(ih));

    std::vector<uint8_t> row_buf(bmp_row_stride, 0);
    for (UINT y = 0; y < height; ++y) {
        const UINT src_y = (height - 1u) - y;
        const uint8_t* src_row = rgba_data + static_cast<size_t>(src_y) * row_pitch;
        for (UINT x = 0; x < width; ++x) {
            const uint8_t r = src_row[x * 4u + 0u];
            const uint8_t g = src_row[x * 4u + 1u];
            const uint8_t b = src_row[x * 4u + 2u];
            // BMP 24-bit is BGR.
            row_buf[x * 3u + 0u] = b;
            row_buf[x * 3u + 1u] = g;
            row_buf[x * 3u + 2u] = r;
        }
        ofs.write(reinterpret_cast<const char*>(row_buf.data()),
                  static_cast<std::streamsize>(bmp_row_stride));
    }

    return ofs.good();
}

bool CaptureAndCountNonBlack(ID3D11Device* device,
                             ID3D11DeviceContext* context,
                             IDXGISwapChain* swap_chain,
                             size_t& out_non_black,
                             UINT& out_width,
                             UINT& out_height,
                             const fs::path* save_bmp_path) {
    out_non_black = 0;
    out_width = 0;
    out_height = 0;

    ID3D11Texture2D* back_buffer = nullptr;
    HRESULT hr = swap_chain->GetBuffer(
        0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back_buffer));
    if (FAILED(hr) || !back_buffer) {
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    back_buffer->GetDesc(&desc);
    out_width = desc.Width;
    out_height = desc.Height;

    D3D11_TEXTURE2D_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;
    staging_desc.MipLevels = 1;
    staging_desc.ArraySize = 1;
    staging_desc.SampleDesc.Count = 1;
    staging_desc.SampleDesc.Quality = 0;

    ID3D11Texture2D* staging = nullptr;
    hr = device->CreateTexture2D(&staging_desc, nullptr, &staging);
    if (FAILED(hr) || !staging) {
        back_buffer->Release();
        return false;
    }

    context->CopyResource(staging, back_buffer);
    back_buffer->Release();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr) || !mapped.pData) {
        staging->Release();
        return false;
    }

    const uint8_t* base = static_cast<const uint8_t*>(mapped.pData);
    size_t count = 0;
    for (UINT y = 0; y < desc.Height; ++y) {
        const uint8_t* row = base + static_cast<size_t>(y) * mapped.RowPitch;
        for (UINT x = 0; x < desc.Width; ++x) {
            const uint8_t r = row[x * 4u + 0u];
            const uint8_t g = row[x * 4u + 1u];
            const uint8_t b = row[x * 4u + 2u];
            if (r > 8u || g > 8u || b > 8u) {
                ++count;
            }
        }
    }
    out_non_black = count;

    bool bmp_ok = true;
    if (save_bmp_path) {
        bmp_ok = WriteBmp24(*save_bmp_path, base, mapped.RowPitch, desc.Width, desc.Height);
    }

    context->Unmap(staging, 0);
    staging->Release();
    return bmp_ok;
}

bool CreateDeviceAndSwapChain(HWND hwnd,
                              IDXGISwapChain** out_swap_chain,
                              ID3D11Device** out_device,
                              ID3D11DeviceContext** out_context,
                              const char*& out_driver_name,
                              const char*& out_swap_name) {
    const D3D_DRIVER_TYPE drivers[] = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP };
    const char* driver_names[] = { "HARDWARE", "WARP" };
    const DXGI_SWAP_EFFECT swap_effects[] = { DXGI_SWAP_EFFECT_SEQUENTIAL, DXGI_SWAP_EFFECT_DISCARD };
    const char* swap_names[] = { "SEQUENTIAL", "DISCARD" };
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    for (size_t di = 0; di < 2; ++di) {
        for (size_t si = 0; si < 2; ++si) {
            DXGI_SWAP_CHAIN_DESC sd{};
            sd.BufferCount = 1;
            sd.BufferDesc.Width = kInitialWidth;
            sd.BufferDesc.Height = kInitialHeight;
            sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.OutputWindow = hwnd;
            sd.SampleDesc.Count = 1;
            sd.Windowed = TRUE;
            sd.SwapEffect = swap_effects[si];

            D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
            const HRESULT hr = D3D11CreateDeviceAndSwapChain(
                nullptr, drivers[di], nullptr, 0,
                levels, 2, D3D11_SDK_VERSION,
                &sd, out_swap_chain, out_device, &fl, out_context);
            if (SUCCEEDED(hr) && *out_swap_chain && *out_device && *out_context) {
                out_driver_name = driver_names[di];
                out_swap_name = swap_names[si];
                return true;
            }
        }
    }
    return false;
}

void PrintPass(const std::string& msg) {
    std::cout << "[PASS] " << msg << "\n";
}

void PrintFail(const std::string& msg) {
    std::cerr << "[FAIL] " << msg << "\n";
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    const fs::path exe_dir = GetExecutableDir();
    const fs::path src_asi = (argc >= 2) ? fs::path(argv[1]) : (exe_dir / L"KiwamiMahjongAdvisor.asi");
    const fs::path out_bmp = (argc >= 3) ? fs::path(argv[2]) : fs::path(L"smoke_overlay.bmp");

    const fs::path smoke_dir = exe_dir / L"smoke_run";
    const fs::path staged_asi = smoke_dir / L"KiwamiMahjongAdvisor.asi";
    const fs::path log_path = smoke_dir / L"KiwamiMahjongAdvisor.log";
    const fs::path ini_path = smoke_dir / L"KiwamiMahjongAdvisor.ini";

    bool all_ok = true;
    HMODULE plugin = nullptr;
    HWND hwnd = nullptr;
    IDXGISwapChain* swap_chain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    bool class_registered = false;

    auto cleanup = [&]() {
        if (plugin) {
            FreeLibrary(plugin);
            plugin = nullptr;
        }
        if (rtv) {
            rtv->Release();
            rtv = nullptr;
        }
        if (swap_chain) {
            swap_chain->Release();
            swap_chain = nullptr;
        }
        if (context) {
            context->Release();
            context = nullptr;
        }
        if (device) {
            device->Release();
            device = nullptr;
        }
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        if (class_registered) {
            UnregisterClassW(kWindowClassName, GetModuleHandleW(nullptr));
            class_registered = false;
        }
    };

    // 1. Prepare isolated smoke_run directory.
    std::error_code ec;
    if (!fs::exists(src_asi, ec)) {
        PrintFail("Source ASI not found: " + src_asi.string());
        return 1;
    }
    fs::create_directories(smoke_dir, ec);
    if (ec) {
        PrintFail("Failed to create smoke_run directory: " + ec.message());
        return 1;
    }
    fs::remove(log_path, ec);
    fs::copy_file(src_asi, staged_asi, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        PrintFail("Failed to copy ASI to smoke_run: " + ec.message());
        return 1;
    }
    if (!WriteSmokeIni(ini_path)) {
        PrintFail("Failed to write smoke_run INI: " + ini_path.string());
        return 1;
    }
    PrintPass("Prepared isolated smoke_run directory");

    // 2. Create visible Win32 window (960x640 client area).
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SmokeWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWindowClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        PrintFail("RegisterClassExW failed");
        cleanup();
        return 1;
    }
    class_registered = true;

    RECT wr{ 0, 0, static_cast<LONG>(kInitialWidth), static_cast<LONG>(kInitialHeight) };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowExW(
        0, kWindowClassName, L"KiwamiMahjongAdvisor DX11 Smoke Host",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left, wr.bottom - wr.top,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd) {
        PrintFail("CreateWindowExW failed");
        cleanup();
        return 1;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    PrintPass("Created visible 960x640 Win32 window");

    // 3. Create DX11 device + swap chain.
    const char* driver_name = "UNKNOWN";
    const char* swap_name = "UNKNOWN";
    if (!CreateDeviceAndSwapChain(hwnd, &swap_chain, &device, &context, driver_name, swap_name)) {
        PrintFail("D3D11CreateDeviceAndSwapChain failed for all driver/swap combinations");
        cleanup();
        return 1;
    }
    if (!CreateRtv(device, swap_chain, &rtv)) {
        PrintFail("Failed to create initial render target view");
        cleanup();
        return 1;
    }
    PrintPass(std::string("Created DX11 device (") + driver_name + ", " + swap_name + ")");

    // 4. Load plugin ASI.
    plugin = LoadLibraryW(staged_asi.c_str());
    if (!plugin) {
        PrintFail("LoadLibraryW failed with error " + std::to_string(GetLastError()));
        cleanup();
        return 1;
    }
    PrintPass("Loaded KiwamiMahjongAdvisor.asi");

    // 5. Wait up to 10s for ImGui init and first rendered frame.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool init_seen = false;
    bool first_frame_seen = false;
    while (std::chrono::steady_clock::now() < deadline) {
        PumpMessages();
        RenderBlackFrame(context, rtv, swap_chain, kInitialWidth, kInitialHeight);
        init_seen = LogContains(log_path, "ImGui DX11 overlay initialized");
        first_frame_seen = LogContains(log_path, "First overlay frame rendered");
        if (init_seen && first_frame_seen) {
            break;
        }
        Sleep(10);
    }

    if (!init_seen) {
        PrintFail("Timed out waiting for 'ImGui DX11 overlay initialized' in log");
        all_ok = false;
    } else {
        PrintPass("Log contains 'ImGui DX11 overlay initialized'");
    }
    if (!first_frame_seen) {
        PrintFail("Timed out waiting for 'First overlay frame rendered' in log");
        all_ok = false;
    } else {
        PrintPass("Log contains 'First overlay frame rendered'");
    }

    if (all_ok) {
        // 6. Render 15 steady frames and verify non-black pixels + save BMP.
        for (int i = 0; i < 15; ++i) {
            PumpMessages();
            RenderBlackFrame(context, rtv, swap_chain, kInitialWidth, kInitialHeight);
        }

        size_t non_black_initial = 0;
        UINT cap_w = 0;
        UINT cap_h = 0;
        if (!out_bmp.parent_path().empty()) {
            fs::create_directories(out_bmp.parent_path(), ec);
        }
        const bool cap_ok = CaptureAndCountNonBlack(
            device, context, swap_chain, non_black_initial, cap_w, cap_h, &out_bmp);
        if (!cap_ok) {
            PrintFail("Initial backbuffer capture or BMP write failed");
            all_ok = false;
        } else if (non_black_initial <= kMinNonBlackPixels) {
            PrintFail("Initial non-black pixel count too low: " + std::to_string(non_black_initial) +
                      " (expected > " + std::to_string(kMinNonBlackPixels) + ")");
            all_ok = false;
        } else {
            PrintPass("Initial frame rendered overlay (" + std::to_string(non_black_initial) +
                      " non-black pixels, " + std::to_string(cap_w) + "x" + std::to_string(cap_h) +
                      ", saved to " + out_bmp.string() + ")");
        }
    }

    if (all_ok) {
        // 7. ResizeBuffers to 1024x600 and verify overlay survives resize.
        rtv->Release();
        rtv = nullptr;
        const HRESULT hr = swap_chain->ResizeBuffers(
            0, kResizeWidth, kResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            PrintFail("ResizeBuffers failed with HRESULT 0x" +
                      ([hr]() {
                          std::ostringstream oss;
                          oss << std::hex << static_cast<unsigned long>(hr);
                          return oss.str();
                      })());
            all_ok = false;
        } else if (!CreateRtv(device, swap_chain, &rtv)) {
            PrintFail("Failed to recreate RTV after ResizeBuffers");
            all_ok = false;
        } else {
            for (int i = 0; i < 15; ++i) {
                PumpMessages();
                RenderBlackFrame(context, rtv, swap_chain, kResizeWidth, kResizeHeight);
            }

            if (!LogContains(log_path, "ResizeBuffers handled")) {
                PrintFail("Log missing 'ResizeBuffers handled'");
                all_ok = false;
            } else {
                PrintPass("Log contains 'ResizeBuffers handled'");
            }

            size_t non_black_resized = 0;
            UINT res_w = 0;
            UINT res_h = 0;
            const bool cap_ok = CaptureAndCountNonBlack(
                device, context, swap_chain, non_black_resized, res_w, res_h, nullptr);
            if (!cap_ok) {
                PrintFail("Post-resize backbuffer capture failed");
                all_ok = false;
            } else if (non_black_resized <= kMinNonBlackPixels) {
                PrintFail("Post-resize non-black pixel count too low: " +
                          std::to_string(non_black_resized));
                all_ok = false;
            } else {
                PrintPass("Post-resize frame rendered overlay (" +
                          std::to_string(non_black_resized) + " non-black pixels, " +
                          std::to_string(res_w) + "x" + std::to_string(res_h) + ")");
            }
        }
    }

    // 8. Clean unload and verify original Present vtable works post-unload.
    if (plugin) {
        Sleep(50);
        FreeLibrary(plugin);
        plugin = nullptr;

        if (!LogContains(log_path, "DX11 hook shutdown complete")) {
            PrintFail("Log missing 'DX11 hook shutdown complete' after FreeLibrary");
            all_ok = false;
        } else {
            PrintPass("Log contains 'DX11 hook shutdown complete'");
        }

        if (rtv) {
            RenderBlackFrame(context, rtv, swap_chain, kResizeWidth, kResizeHeight);
            PrintPass("Post-unload swap_chain->Present(0, 0) succeeded without crash");
        }
    }

    cleanup();
    if (all_ok) {
        PrintPass("All DX11 smoke host checks passed");
        return 0;
    }
    PrintFail("One or more DX11 smoke host checks failed");
    return 1;
}
