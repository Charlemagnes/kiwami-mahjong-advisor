#include <windows.h>

#include <string>

#include "config.h"
#include "log.h"
#include "overlay/dx11_hook.h"

namespace {

DWORD WINAPI InitThreadProc(LPVOID param) {
    HMODULE self = static_cast<HMODULE>(param);

    const std::string dir = GetModuleDirectory();
    const std::string log_path = dir + "\\KiwamiMahjongAdvisor.log";
    const std::string ini_path = dir + "\\KiwamiMahjongAdvisor.ini";

    LogInit(log_path.c_str());
    LogInfo("KiwamiMahjongAdvisor starting (dir: %s)", dir.c_str());

    Config cfg;
    if (!LoadConfig(cfg, ini_path)) {
        LogInfo("INI not found at %s; InitHook will write defaults", ini_path.c_str());
    }

    overlay::InitHook(self);
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH: {
        DisableThreadLibraryCalls(hModule);
        SetConfigModuleHandle(hModule);
        HANDLE thread = CreateThread(nullptr, 0, InitThreadProc, hModule, 0, nullptr);
        if (thread) {
            CloseHandle(thread);
        }
        break;
    }
    case DLL_PROCESS_DETACH:
        if (lpReserved == nullptr) {
            overlay::ShutdownHook();
            LogShutdown();
        }
        break;
    default:
        break;
    }
    return TRUE;
}
