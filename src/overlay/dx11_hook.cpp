#include "overlay/dx11_hook.h"

#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>

#include "MinHook.h"
#include "config.h"
#include "core/advisor.h"
#include "core/live_verifier.h"
#include "core/mjai_tracker.h"
#include "core/mortal_engine.h"
#include "core/tiles.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "log.h"
#include "memory/kiwami_memory.h"
#include "overlay/ui.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace overlay {
namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

constexpr wchar_t kDummyClassName[] = L"KiwamiMahjongAdvisorDummyDX11";

std::mutex g_render_mutex;
std::atomic<bool> g_stop_requested{ false };
std::atomic<bool> g_shutting_down{ false };
std::atomic<bool> g_hook_installed{ false };
std::atomic<bool> g_mh_initialized{ false };
std::atomic<bool> g_want_capture_mouse{ false };

PresentFn oPresent = nullptr;
ResizeBuffersFn oResizeBuffers = nullptr;
void* g_present_target = nullptr;
void* g_resize_target = nullptr;

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
HWND g_hwnd = nullptr;
WNDPROC g_orig_wndproc = nullptr;
bool g_imgui_ready = false;
bool g_logged_first_frame = false;

Config g_config;
mj::ObjectiveMode g_goal = mj::ObjectiveMode::Auto;
uint64_t g_last_fingerprint = 0;
bool g_cache_dirty = true;
mj::AdviceResult g_cached_advice;
mj::GameState g_last_state;
mem::RawMemoryDebug g_last_debug;
mj::InvariantReport g_last_verify;
uint64_t g_last_non_cursor_fp = 0;
int g_last_dumped_round_key = -1;
size_t g_last_error_count = 0;
bool g_prev_active = false;
int g_last_logged_round_key = -1;
int g_last_logged_wall = -1;
int g_last_logged_turn_mode = -1;
size_t g_last_logged_hand_size = 0;
std::string g_last_logged_title;
int g_last_logged_rec_idx = -1;
uint32_t g_last_logged_actions = 0;
size_t g_last_logged_error_count = 0;
size_t g_last_warn_count = 0;
int g_logged_notes_round_key = -1;
std::unordered_set<std::string> g_logged_notes_this_round;

mj::MjaiTracker g_mjai_tracker;
mj::MortalEngine g_mortal_engine;
uint64_t g_last_mortal_submitted_fp = 0;
uint64_t g_last_mortal_logged_nc_fp = 0;
uint64_t g_mortal_applied_nc_fp = 0;
std::string g_last_mortal_note;

void ResetSnapshotLogDebounce() {
    g_last_logged_round_key = -1;
    g_last_logged_wall = -1;
    g_last_logged_turn_mode = -1;
    g_last_logged_hand_size = 0;
    g_last_logged_title.clear();
    g_last_logged_rec_idx = -1;
    g_last_logged_actions = 0;
    g_last_logged_error_count = 0;
    g_logged_notes_this_round.clear();
    g_logged_notes_round_key = -1;
    g_last_warn_count = 0;
}

mj::RawVerifyHint BuildRawVerifyHint(const mem::RawMemoryDebug& dbg) {
    mj::RawVerifyHint hint{};
    hint.has_hint = true;
    hint.timestamp_matches = dbg.timestamp_matches;
    hint.pe_timestamp = dbg.pe_timestamp;
    hint.raw_hovered_idx = dbg.hovered_tile_idx;
    std::copy_n(dbg.scores_table, 4, hint.raw_scores_table);
    std::copy_n(dbg.ctrl_scores, 4, hint.raw_ctrl_scores);
    return hint;
}

void ReleaseRtv() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
}

void CreateRtvFromSwapChain(IDXGISwapChain* swap_chain) {
    ReleaseRtv();
    if (!swap_chain || !g_device) {
        return;
    }
    ID3D11Texture2D* back_buffer = nullptr;
    if (SUCCEEDED(swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back_buffer))) && back_buffer) {
        g_device->CreateRenderTargetView(back_buffer, nullptr, &g_rtv);
        back_buffer->Release();
    }
}

void ApplyImGuiStyle() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 8.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.ItemSpacing = ImVec2(6.0f, 4.0f);
    style.Colors[ImGuiCol_TableHeaderBg] = ImVec4(0.14f, 0.22f, 0.24f, 0.96f);
    style.Colors[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.03f);
    style.Colors[ImGuiCol_CheckMark] = ImVec4(0.38f, 0.94f, 0.58f, 1.0f);
}

bool IsMouseMessage(UINT msg) {
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case WM_MOUSEMOVE:
        return true;
    default:
        return false;
    }
}

LRESULT CALLBACK hkWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_shutting_down.load() && g_imgui_ready && (g_config.enabled || g_config.debug_view)) {
        ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam);
        if (IsMouseMessage(msg) && g_want_capture_mouse.load()) {
            return 0;
        }
    }
    return CallWindowProcW(g_orig_wndproc, hWnd, msg, wParam, lParam);
}

void LazyInitImGui(IDXGISwapChain* swap_chain) {
    if (g_imgui_ready) {
        return;
    }

    ID3D11Device* dev = nullptr;
    if (FAILED(swap_chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) || !dev) {
        return;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swap_chain->GetDesc(&desc)) || !desc.OutputWindow) {
        dev->Release();
        return;
    }

    g_device = dev;
    g_device->GetImmediateContext(&g_context);
    g_hwnd = desc.OutputWindow;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;

    ApplyImGuiStyle();

    if (!ImGui_ImplWin32_Init(g_hwnd) || !ImGui_ImplDX11_Init(g_device, g_context)) {
        LogError("Failed to initialize ImGui Win32/DX11 backends");
        ImGui::DestroyContext();
        if (g_context) {
            g_context->Release();
            g_context = nullptr;
        }
        g_device->Release();
        g_device = nullptr;
        return;
    }

    g_orig_wndproc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hkWndProc)));

    CreateRtvFromSwapChain(swap_chain);
    g_imgui_ready = true;
    LogInfo("ImGui DX11 overlay initialized on HWND=0x%llX",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g_hwnd)));
}

HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain* swap_chain, UINT sync_interval, UINT flags) {
    if (g_shutting_down.load()) {
        return oPresent(swap_chain, sync_interval, flags);
    }

    {
        std::lock_guard<std::mutex> lock(g_render_mutex);
        if (!g_imgui_ready) {
            LazyInitImGui(swap_chain);
        }
        if (g_imgui_ready) {
            if (!g_rtv) {
                CreateRtvFromSwapChain(swap_chain);
            }

            bool hk_save_needed = false;
            if (HandleHotkeys(g_hwnd, g_config, g_goal, hk_save_needed)) {
                g_cache_dirty = true;
                g_last_mortal_submitted_fp = 0;
            }

            bool ui_save_needed = false;
            bool goal_or_completion_changed = false;
            bool dump_snapshot_requested = false;

            if (g_rtv && (g_config.enabled || g_config.debug_view)) {
                mem::ReadGameState(g_last_state, g_last_debug);

                if (g_last_state.active) {
                    const auto mjai_update = g_mjai_tracker.ProcessState(g_last_state);
                    const uint64_t fp = mj::ComputeStateFingerprint(g_last_state, g_goal, g_config.completion);
                    const uint64_t cur_nc_fp =
                        mj::ComputeNonCursorStateFingerprint(g_last_state, g_goal, g_config.completion);

                    if (mjai_update.round_reset) {
                        g_last_mortal_submitted_fp = 0;
                        g_last_mortal_logged_nc_fp = 0;
                        g_mortal_applied_nc_fp = 0;
                        g_last_mortal_note.clear();
                    }

                    if (g_cache_dirty || fp != g_last_fingerprint) {
                        if (!g_cache_dirty && cur_nc_fp == g_mortal_applied_nc_fp) {
                            // Only the hovered tile cursor moved; keep the Mortal recommendation.
                            if (g_cached_advice.recommended_hand_index >= 0) {
                                g_cached_advice.cursor_delta =
                                    g_cached_advice.recommended_hand_index - g_last_state.hovered_hand_idx;
                                g_cached_advice.cursor_on_best =
                                    (g_last_state.hovered_hand_idx == g_cached_advice.recommended_hand_index);
                            }
                            g_last_fingerprint = fp;
                        } else {
                            g_cached_advice = mj::EvaluateGameState(g_last_state, g_goal, g_config.completion);
                            g_last_fingerprint = fp;
                            g_cache_dirty = false;
                            g_mortal_applied_nc_fp = 0;

                            const mj::RawVerifyHint hint = BuildRawVerifyHint(g_last_debug);
                            g_last_verify = mj::VerifyLiveState(g_last_state, g_cached_advice, &hint);

                            const uint64_t non_cursor_fp = cur_nc_fp;

                            if (g_config.log_snapshots &&
                                (!g_prev_active ||
                                 non_cursor_fp != g_last_non_cursor_fp ||
                                 g_last_verify.errors.size() != g_last_error_count ||
                                 g_last_verify.warnings.size() != g_last_warn_count)) {
                                if (g_last_state.IsDealingOrPreDeal() || g_last_state.IsRoundOrMatchOver()) {
                                    g_last_non_cursor_fp = non_cursor_fp;
                                    g_last_error_count = g_last_verify.errors.size();
                                    g_last_warn_count = g_last_verify.warnings.size();
                                } else {
                                    const int cur_round_key = (g_last_state.round_wind << 16) |
                                                              (g_last_state.kyoku << 8) |
                                                              g_last_state.honba;
                                    const auto& human = g_last_state.Human();
                                    const bool riichi_bit_only_cleared =
                                        ((g_last_logged_actions & mj::ActionMask::kRiichi) != 0) &&
                                        ((human.available_actions & mj::ActionMask::kRiichi) == 0) &&
                                        ((g_last_logged_actions & ~mj::ActionMask::kRiichi) == human.available_actions);
                                    const bool transient_riichi_clear =
                                        (human.turn_mode == 0) &&
                                        (cur_round_key == g_last_logged_round_key) &&
                                        (g_last_state.wall_remaining == g_last_logged_wall) &&
                                        (human.turn_mode == g_last_logged_turn_mode) &&
                                        (human.hand.size() == g_last_logged_hand_size) &&
                                        (g_cached_advice.primary_title == g_last_logged_title) &&
                                        (g_cached_advice.recommended_hand_index == g_last_logged_rec_idx) &&
                                        riichi_bit_only_cleared &&
                                        (g_last_verify.errors.size() == g_last_logged_error_count);

                                    if (!transient_riichi_clear) {
                                        const bool has_new_warning =
                                            !g_last_verify.warnings.empty() &&
                                            (g_last_verify.warnings.size() != g_last_warn_count);
                                        const std::string summary =
                                            mj::FormatVerifySummaryLine(g_last_state, g_cached_advice, g_last_verify);
                                        if (g_last_verify.ok) {
                                            LogInfo("%s", summary.c_str());
                                        } else {
                                            LogError("%s", summary.c_str());
                                        }
                                        for (const auto& err : g_last_verify.errors) {
                                            LogError("  [VERIFY ERR] %s", err.c_str());
                                        }
                                        for (const auto& warn : g_last_verify.warnings) {
                                            LogWarn("  [VERIFY WARN] %s", warn.c_str());
                                        }
                                        if (cur_round_key != g_logged_notes_round_key) {
                                            g_logged_notes_this_round.clear();
                                            g_logged_notes_round_key = cur_round_key;
                                        }
                                        for (const auto& note : g_last_verify.notes) {
                                            if (g_logged_notes_this_round.insert(note).second) {
                                                LogInfo("  [VERIFY NOTE] %s", note.c_str());
                                            }
                                        }

                                        if (cur_round_key != g_last_dumped_round_key ||
                                            !g_last_verify.ok ||
                                            has_new_warning) {
                                            const std::string snap_path =
                                                GetModuleDirectory() + "\\KiwamiMahjongAdvisor_snapshots.jsonl";
                                            const std::string json =
                                                mj::FormatSnapshotJson(g_last_state, g_cached_advice, g_last_verify, &hint);
                                            if (!mj::AppendSnapshotJsonl(snap_path, json)) {
                                                LogWarn("Failed to append snapshot to %s", snap_path.c_str());
                                            }
                                            g_last_dumped_round_key = cur_round_key;
                                        }

                                        g_last_logged_round_key = cur_round_key;
                                        g_last_logged_wall = g_last_state.wall_remaining;
                                        g_last_logged_turn_mode = human.turn_mode;
                                        g_last_logged_hand_size = human.hand.size();
                                        g_last_logged_title = g_cached_advice.primary_title;
                                        g_last_logged_rec_idx = g_cached_advice.recommended_hand_index;
                                        g_last_logged_actions = human.available_actions;
                                        g_last_logged_error_count = g_last_verify.errors.size();
                                    }

                                    g_last_non_cursor_fp = non_cursor_fp;
                                    g_last_error_count = g_last_verify.errors.size();
                                    g_last_warn_count = g_last_verify.warnings.size();
                                }
                            }

                            g_prev_active = true;
                        }
                    }

                    const bool engine_any_ready =
                        g_mortal_engine.IsReady() || g_mortal_engine.IsSpReady();
                    const bool can_eval_turn =
                        !g_last_state.IsDealingOrPreDeal() &&
                        !g_last_state.IsRoundOrMatchOver() &&
                        (g_last_state.Human().turn_mode == 0 || g_last_state.Human().turn_mode == 1);
                    const bool need_mortal =
                        g_config.use_mortal_ai && g_mortal_engine.IsReady() &&
                        (g_cached_advice.effective_goal == mj::ObjectiveMode::WinFast ||
                         g_goal == mj::ObjectiveMode::Auto);
                    const bool need_sp =
                        g_config.use_sp_goal_solver && g_mortal_engine.IsSpReady() &&
                        g_cached_advice.effective_goal != mj::ObjectiveMode::WinFast;
                    const bool should_submit_eval = can_eval_turn && (need_mortal || need_sp);

                    if (should_submit_eval &&
                        (mjai_update.round_reset ||
                         !mjai_update.events.empty() ||
                         cur_nc_fp != g_last_mortal_submitted_fp)) {
                        g_mortal_engine.SubmitEvaluation(
                            cur_nc_fp, mjai_update, g_last_state, g_cached_advice,
                            g_config.completion, g_config.use_mortal_ai, g_config.use_sp_goal_solver);
                        g_last_mortal_submitted_fp = cur_nc_fp;
                    } else if (g_config.use_mortal_ai &&
                               g_mortal_engine.IsReady() &&
                               (mjai_update.round_reset || !mjai_update.events.empty())) {
                        g_mortal_engine.SubmitSyncOnly(mjai_update);
                    }

                    if (engine_any_ready) {
                        mj::AdviceResult engine_advice;
                        double engine_ms = 0.0;
                        std::string engine_note;
                        bool used_sp = false;
                        if (g_mortal_engine.TryConsumeResult(cur_nc_fp, engine_advice, engine_ms, engine_note, &used_sp)) {
                            if (engine_advice.recommended_hand_index >= 0) {
                                engine_advice.cursor_delta =
                                    engine_advice.recommended_hand_index - g_last_state.hovered_hand_idx;
                                engine_advice.cursor_on_best =
                                    (g_last_state.hovered_hand_idx == engine_advice.recommended_hand_index);
                            }
                            g_cached_advice = std::move(engine_advice);
                            g_mortal_applied_nc_fp = cur_nc_fp;
                            if (cur_nc_fp != g_last_mortal_logged_nc_fp) {
                                LogInfo("[%s] %s (idx=%d, %.1f ms)",
                                        used_sp ? "SP" : "MORTAL",
                                        g_cached_advice.primary_title.c_str(),
                                        g_cached_advice.recommended_hand_index,
                                        engine_ms);
                                g_last_mortal_logged_nc_fp = cur_nc_fp;
                            }
                        } else if (!engine_note.empty() && engine_note != g_last_mortal_note) {
                            LogWarn("[ENGINE] %s", engine_note.c_str());
                            g_last_mortal_note = std::move(engine_note);
                        }
                    }
                } else {
                    g_cached_advice = mj::AdviceResult{};
                    g_last_verify = mj::InvariantReport{};
                    g_mjai_tracker.Reset();
                    g_last_mortal_submitted_fp = 0;
                    g_last_mortal_logged_nc_fp = 0;
                    g_mortal_applied_nc_fp = 0;
                    g_last_mortal_note.clear();
                    g_prev_active = false;
                    g_last_non_cursor_fp = 0;
                    g_last_error_count = 0;
                    g_last_warn_count = 0;
                    g_logged_notes_this_round.clear();
                    g_logged_notes_round_key = -1;
                    ResetSnapshotLogDebounce();
                    g_cache_dirty = true;
                }

                ImGui_ImplDX11_NewFrame();
                ImGui_ImplWin32_NewFrame();
                ImGui::NewFrame();

                RenderOverlay(g_config,
                              g_goal,
                              g_last_state,
                              g_cached_advice,
                              g_last_debug,
                              g_last_verify,
                              goal_or_completion_changed,
                              ui_save_needed,
                              dump_snapshot_requested);

                if (dump_snapshot_requested) {
                    const mj::RawVerifyHint hint = BuildRawVerifyHint(g_last_debug);
                    const std::string snap_path =
                        GetModuleDirectory() + "\\KiwamiMahjongAdvisor_snapshots.jsonl";
                    const std::string json =
                        mj::FormatSnapshotJson(g_last_state, g_cached_advice, g_last_verify, &hint);
                    if (mj::AppendSnapshotJsonl(snap_path, json)) {
                        LogInfo("Manual snapshot appended to %s", snap_path.c_str());
                    } else {
                        LogWarn("Failed to append manual snapshot to %s", snap_path.c_str());
                    }
                }

                const bool over_ui = ImGui::IsWindowHovered(
                    ImGuiHoveredFlags_AnyWindow | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) ||
                    ImGui::IsAnyItemActive();
                g_want_capture_mouse.store(ImGui::GetIO().WantCaptureMouse && over_ui);

                if (goal_or_completion_changed) {
                    g_cache_dirty = true;
                }

                ImGui::Render();

                ID3D11RenderTargetView* prev_rtv = nullptr;
                ID3D11DepthStencilView* prev_dsv = nullptr;
                g_context->OMGetRenderTargets(1, &prev_rtv, &prev_dsv);
                g_context->OMSetRenderTargets(1, &g_rtv, nullptr);

                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                if (!g_logged_first_frame) {
                    g_logged_first_frame = true;
                    LogInfo("First overlay frame rendered successfully");
                }

                g_context->OMSetRenderTargets(1, &prev_rtv, prev_dsv);
                if (prev_rtv) prev_rtv->Release();
                if (prev_dsv) prev_dsv->Release();
            } else {
                g_want_capture_mouse.store(false);
                if (g_config.use_mortal_ai && g_mortal_engine.IsReady() && mem::IsMinigameDllLoaded()) {
                    mem::ReadGameState(g_last_state, g_last_debug);
                    if (g_last_state.active) {
                        const auto mjai_update = g_mjai_tracker.ProcessState(g_last_state);
                        if (mjai_update.round_reset) {
                            g_last_mortal_submitted_fp = 0;
                            g_last_mortal_logged_nc_fp = 0;
                            g_mortal_applied_nc_fp = 0;
                            g_last_mortal_note.clear();
                        }
                        if (mjai_update.round_reset || !mjai_update.events.empty()) {
                            g_mortal_engine.SubmitSyncOnly(mjai_update);
                        }
                    } else if (g_mjai_tracker.IsSynced() || g_prev_active) {
                        g_mjai_tracker.Reset();
                        g_last_mortal_submitted_fp = 0;
                        g_last_mortal_logged_nc_fp = 0;
                        g_mortal_applied_nc_fp = 0;
                        g_last_mortal_note.clear();
                        g_prev_active = false;
                        g_cache_dirty = true;
                    }
                }
            }

            if (hk_save_needed || ui_save_needed) {
                SaveConfig(g_config);
            }
        }
    }

    return oPresent(swap_chain, sync_interval, flags);
}

HRESULT STDMETHODCALLTYPE hkResizeBuffers(IDXGISwapChain* swap_chain,
                                          UINT buffer_count,
                                          UINT width,
                                          UINT height,
                                          DXGI_FORMAT new_format,
                                          UINT swap_chain_flags) {
    if (!g_shutting_down.load()) {
        std::lock_guard<std::mutex> lock(g_render_mutex);
        ReleaseRtv();
        LogInfo("ResizeBuffers handled (w=%u, h=%u)", width, height);
    }
    return oResizeBuffers(swap_chain, buffer_count, width, height, new_format, swap_chain_flags);
}

bool SafeReadPrologue(const void* addr, uint8_t out[16]) {
    if (!addr || !out) {
        return false;
    }
    __try {
        std::memcpy(out, addr, 16);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool LooksHooked(uint8_t b0) {
    return b0 == 0xE9 || b0 == 0xFF || b0 == 0xEB;
}

bool DiscoverSwapChainVTable(HMODULE self_module, void*& out_present, void*& out_resize) {
    out_present = nullptr;
    out_resize = nullptr;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = self_module;
    wc.lpszClassName = kDummyClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    HWND dummy_hwnd = CreateWindowExW(
        0, kDummyClassName, L"", WS_OVERLAPPEDWINDOW,
        0, 0, 100, 100, nullptr, nullptr, self_module, nullptr);
    if (!dummy_hwnd) {
        UnregisterClassW(kDummyClassName, self_module);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.Width = 64;
    sd.BufferDesc.Height = 64;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = dummy_hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* swap_chain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        levels, 2, D3D11_SDK_VERSION,
        &sd, &swap_chain, &device, &feature_level, &context);

    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
            levels, 2, D3D11_SDK_VERSION,
            &sd, &swap_chain, &device, &feature_level, &context);
    }

    bool ok = false;
    if (SUCCEEDED(hr) && swap_chain) {
        void** vtable = *reinterpret_cast<void***>(swap_chain);
        if (vtable) {
            out_present = vtable[8];
            out_resize = vtable[13];
            ok = (out_present != nullptr && out_resize != nullptr);
        }
    }

    if (swap_chain) swap_chain->Release();
    if (context) context->Release();
    if (device) device->Release();
    DestroyWindow(dummy_hwnd);
    UnregisterClassW(kDummyClassName, self_module);
    return ok;
}

} // namespace

bool InitHook(HMODULE self_module) {
    if (g_hook_installed.load()) {
        return true;
    }

    g_stop_requested.store(false);
    g_shutting_down.store(false);

    if (!LoadConfig(g_config)) {
        LogInfo("No existing INI found; saving default config to %s", GetDefaultIniPath().c_str());
        SaveConfig(g_config);
    }
    if (g_config.use_mortal_ai || g_config.use_sp_goal_solver) {
        const std::string module_dir = GetModuleDirectory();
        g_mortal_engine.StartAsyncInit(module_dir, g_config.mortal_threads);
        LogInfo("Engine background init started (dir=%s, mortal=%d, sp=%d, threads=%d)",
                module_dir.c_str(),
                g_config.use_mortal_ai ? 1 : 0,
                g_config.use_sp_goal_solver ? 1 : 0,
                g_config.mortal_threads);
    }
    g_goal = static_cast<mj::ObjectiveMode>(std::clamp(g_config.default_goal, 0, 5));
    g_cache_dirty = true;

    LogInfo("Starting DX11 hook discovery (timeout: 60s)");

    const bool in_target_game =
        (GetModuleHandleA("YakuzaKiwami.exe") != nullptr) ||
        (GetModuleHandleA("Yakuza0.exe") != nullptr);
    if (in_target_game) {
        // Allow dinput8.dll to finish loading sibling .asi plugins (e.g., KiwamiPoolTrajectory.asi).
        for (int waited_ms = 0; waited_ms < 600 && !g_stop_requested.load(); waited_ms += 50) {
            Sleep(50);
        }
        if (g_stop_requested.load()) {
            return false;
        }
    }

    // Retry for up to 60 seconds in case DX11 isn't ready yet during process startup.
    constexpr int kMaxAttempts = 240; // 240 * 250ms = 60s
    bool discovered = false;
    for (int attempt = 0; attempt < kMaxAttempts && !g_stop_requested.load(); ++attempt) {
        if (DiscoverSwapChainVTable(self_module, g_present_target, g_resize_target)) {
            discovered = true;
            break;
        }
        Sleep(250);
    }

    if (!discovered) {
        if (!g_stop_requested.load()) {
            LogError("Failed to discover DX11 IDXGISwapChain vtable within timeout");
        }
        return false;
    }

    bool has_pool_asi = (GetModuleHandleA("KiwamiPoolTrajectory.asi") != nullptr);
    if (in_target_game || has_pool_asi) {
        uint8_t prev_p[16]{};
        uint8_t prev_r[16]{};
        SafeReadPrologue(g_present_target, prev_p);
        SafeReadPrologue(g_resize_target, prev_r);
        LogInfo("Waiting for sibling DX11 hooks to settle (pool_asi=%d, Present0=0x%02X, Resize0=0x%02X)",
                has_pool_asi ? 1 : 0, prev_p[0], prev_r[0]);

        int elapsed_ms = 0;
        int stable_ms = 0;
        while (elapsed_ms < 6000 && !g_stop_requested.load()) {
            Sleep(50);
            elapsed_ms += 50;

            if (!has_pool_asi && GetModuleHandleA("KiwamiPoolTrajectory.asi") != nullptr) {
                has_pool_asi = true;
            }

            uint8_t cur_p[16]{};
            uint8_t cur_r[16]{};
            const bool ok_p = SafeReadPrologue(g_present_target, cur_p);
            const bool ok_r = SafeReadPrologue(g_resize_target, cur_r);
            if (ok_p && ok_r &&
                (std::memcmp(cur_p, prev_p, 16) != 0 || std::memcmp(cur_r, prev_r, 16) != 0)) {
                std::memcpy(prev_p, cur_p, 16);
                std::memcpy(prev_r, cur_r, 16);
                stable_ms = 0;
                LogInfo("Observed sibling patch on Present/ResizeBuffers (Present0=0x%02X, Resize0=0x%02X)",
                        cur_p[0], cur_r[0]);
            } else {
                stable_ms += 50;
            }

            if (has_pool_asi) {
                if ((LooksHooked(prev_p[0]) && LooksHooked(prev_r[0]) && stable_ms >= 800) ||
                    (elapsed_ms >= 4500 && stable_ms >= 500)) {
                    break;
                }
            } else if (stable_ms >= 500) {
                break;
            }
        }

        if (g_stop_requested.load()) {
            return false;
        }
    }

    const MH_STATUS init_st = MH_Initialize();
    if (init_st != MH_OK && init_st != MH_ERROR_ALREADY_INITIALIZED) {
        LogError("MH_Initialize failed: %s", MH_StatusToString(init_st));
        return false;
    }
    g_mh_initialized.store(true);

    uint8_t pre_p[16]{};
    uint8_t pre_r[16]{};
    SafeReadPrologue(g_present_target, pre_p);
    SafeReadPrologue(g_resize_target, pre_r);
    LogInfo("Pre-hook bytes: Present=[%02X %02X %02X %02X %02X] Resize=[%02X %02X %02X %02X %02X]",
            pre_p[0], pre_p[1], pre_p[2], pre_p[3], pre_p[4],
            pre_r[0], pre_r[1], pre_r[2], pre_r[3], pre_r[4]);

    if (MH_CreateHook(g_present_target, reinterpret_cast<void*>(&hkPresent), reinterpret_cast<void**>(&oPresent)) != MH_OK) {
        LogError("MH_CreateHook(Present) failed");
        return false;
    }
    if (MH_CreateHook(g_resize_target, reinterpret_cast<void*>(&hkResizeBuffers), reinterpret_cast<void**>(&oResizeBuffers)) != MH_OK) {
        LogError("MH_CreateHook(ResizeBuffers) failed");
        MH_RemoveHook(g_present_target);
        return false;
    }
    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        LogError("MH_EnableHook failed");
        MH_RemoveHook(g_resize_target);
        MH_RemoveHook(g_present_target);
        return false;
    }

    uint8_t post_p[16]{};
    uint8_t post_r[16]{};
    SafeReadPrologue(g_present_target, post_p);
    SafeReadPrologue(g_resize_target, post_r);
    LogInfo("Post-hook bytes: Present=[%02X %02X %02X %02X %02X] Resize=[%02X %02X %02X %02X %02X]",
            post_p[0], post_p[1], post_p[2], post_p[3], post_p[4],
            post_r[0], post_r[1], post_r[2], post_r[3], post_r[4]);

    g_hook_installed.store(true);
    LogInfo("DX11 hooks enabled (Present=0x%llX, ResizeBuffers=0x%llX)",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g_present_target)),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g_resize_target)));
    return true;
}

void ShutdownHook() {
    g_stop_requested.store(true);
    if (g_shutting_down.exchange(true)) {
        return;
    }

    if (g_hook_installed.exchange(false) && g_mh_initialized.load()) {
        MH_DisableHook(MH_ALL_HOOKS);
        if (g_present_target) {
            MH_RemoveHook(g_present_target);
            g_present_target = nullptr;
        }
        if (g_resize_target) {
            MH_RemoveHook(g_resize_target);
            g_resize_target = nullptr;
        }
        MH_Uninitialize();
        g_mh_initialized.store(false);
    }

    std::lock_guard<std::mutex> lock(g_render_mutex);
    if (g_hwnd && g_orig_wndproc) {
        SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_orig_wndproc));
        g_orig_wndproc = nullptr;
    }
    if (g_imgui_ready) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g_imgui_ready = false;
    }
    ReleaseRtv();
    if (g_context) {
        g_context->Release();
        g_context = nullptr;
    }
    if (g_device) {
        g_device->Release();
        g_device = nullptr;
    }
    g_mortal_engine.Shutdown();
    g_mjai_tracker.Reset();
    g_last_mortal_submitted_fp = 0;
    g_last_mortal_logged_nc_fp = 0;
    g_mortal_applied_nc_fp = 0;
    g_last_mortal_note.clear();

    g_hwnd = nullptr;
    g_logged_first_frame = false;
    g_last_verify = mj::InvariantReport{};
    g_last_non_cursor_fp = 0;
    g_last_dumped_round_key = -1;
    g_last_error_count = 0;
    g_last_warn_count = 0;
    g_logged_notes_this_round.clear();
    g_logged_notes_round_key = -1;
    g_prev_active = false;
    ResetSnapshotLogDebounce();

    LogInfo("DX11 hook shutdown complete");
}

} // namespace overlay
