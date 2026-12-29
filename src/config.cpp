#include "config.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

HMODULE g_config_module = nullptr;

int ParseIntAutoBase(const char* str, int fallback) {
    if (!str || str[0] == '\0') {
        return fallback;
    }
    char* end = nullptr;
    const long val = std::strtol(str, &end, 0);
    if (end == str) {
        return fallback;
    }
    return static_cast<int>(val);
}

float ParseFloatValue(const char* str, float fallback) {
    if (!str || str[0] == '\0') {
        return fallback;
    }
    char* end = nullptr;
    const float val = std::strtof(str, &end);
    if (end == str) {
        return fallback;
    }
    return val;
}

bool ReadBoolKey(const char* section, const char* key, bool fallback, const char* ini_path) {
    return GetPrivateProfileIntA(section, key, fallback ? 1 : 0, ini_path) != 0;
}

int ReadIntKey(const char* section, const char* key, int fallback, const char* ini_path) {
    char buf[64]{};
    GetPrivateProfileStringA(section, key, "", buf, static_cast<DWORD>(sizeof(buf)), ini_path);
    return ParseIntAutoBase(buf, fallback);
}

float ReadFloatKey(const char* section, const char* key, float fallback, const char* ini_path) {
    char buf[64]{};
    GetPrivateProfileStringA(section, key, "", buf, static_cast<DWORD>(sizeof(buf)), ini_path);
    return ParseFloatValue(buf, fallback);
}

bool WriteBoolKey(const char* section, const char* key, bool val, const char* ini_path) {
    return WritePrivateProfileStringA(section, key, val ? "1" : "0", ini_path) != 0;
}

bool WriteIntKey(const char* section, const char* key, int val, const char* ini_path) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%d", val);
    return WritePrivateProfileStringA(section, key, buf, ini_path) != 0;
}

bool WriteHexKey(const char* section, const char* key, int val, const char* ini_path) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "0x%02X", val);
    return WritePrivateProfileStringA(section, key, buf, ini_path) != 0;
}

bool WriteFloatKey(const char* section, const char* key, float val, const char* ini_path) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%.2f", val);
    return WritePrivateProfileStringA(section, key, buf, ini_path) != 0;
}

} // namespace

void SetConfigModuleHandle(void* hmodule) {
    g_config_module = static_cast<HMODULE>(hmodule);
}

std::string GetModuleDirectory() {
    char path_buf[4096]{};
    DWORD len = 0;
    if (g_config_module) {
        len = GetModuleFileNameA(g_config_module, path_buf, static_cast<DWORD>(sizeof(path_buf)));
    }
    if (len == 0 || len >= sizeof(path_buf)) {
        len = GetModuleFileNameA(nullptr, path_buf, static_cast<DWORD>(sizeof(path_buf)));
    }
    if (len == 0 || len >= sizeof(path_buf)) {
        return ".";
    }

    std::string full(path_buf, len);
    const size_t sep = full.find_last_of("\\/");
    if (sep == std::string::npos) {
        return ".";
    }
    return full.substr(0, sep);
}

std::string GetDefaultIniPath() {
    return GetModuleDirectory() + "\\KiwamiMahjongAdvisor.ini";
}

bool LoadConfig(Config& cfg, const std::string& path) {
    const std::string ini_path = path.empty() ? GetDefaultIniPath() : path;
    const DWORD attrs = GetFileAttributesA(ini_path.c_str());
    const bool exists = (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0);
    if (!exists) {
        return false;
    }

    const char* p = ini_path.c_str();

    cfg.enabled = ReadBoolKey("General", "Enabled", cfg.enabled, p);
    cfg.default_goal = std::clamp(ReadIntKey("General", "DefaultGoal", cfg.default_goal, p), 0, 5);
    cfg.debug_view = ReadBoolKey("General", "DebugView", cfg.debug_view, p);
    cfg.log_snapshots = ReadBoolKey("General", "LogSnapshots", cfg.log_snapshots, p);
    cfg.use_mortal_ai = ReadBoolKey("General", "UseMortalAI", cfg.use_mortal_ai, p);
    cfg.use_sp_goal_solver = ReadBoolKey("General", "UseSPGoalSolver", cfg.use_sp_goal_solver, p);
    cfg.mortal_threads = std::clamp(ReadIntKey("General", "MortalThreads", cfg.mortal_threads, p), 1, 16);
    cfg.toggle_key = ReadIntKey("General", "ToggleKey", cfg.toggle_key, p);
    cfg.goal_key = ReadIntKey("General", "GoalKey", cfg.goal_key, p);
    cfg.debug_key = ReadIntKey("General", "DebugKey", cfg.debug_key, p);
    cfg.reload_key = ReadIntKey("General", "ReloadKey", cfg.reload_key, p);
    cfg.overlay_x = ReadFloatKey("General", "OverlayX", cfg.overlay_x, p);
    cfg.overlay_y = ReadFloatKey("General", "OverlayY", cfg.overlay_y, p);
    cfg.opacity = std::clamp(ReadFloatKey("General", "Opacity", cfg.opacity, p), 0.25f, 1.0f);
    cfg.scale = std::clamp(ReadFloatKey("General", "Scale", cfg.scale, p), 0.65f, 2.0f);

    cfg.completion.need_10_wins = ReadBoolKey("Completion", "Need10Wins", cfg.completion.need_10_wins, p);
    cfg.completion.need_5_mangan = ReadBoolKey("Completion", "Need5Mangan", cfg.completion.need_5_mangan, p);
    cfg.completion.need_1_haneman = ReadBoolKey("Completion", "Need1Haneman", cfg.completion.need_1_haneman, p);
    cfg.completion.need_riichi_ippatsu = ReadBoolKey("Completion", "NeedRiichiIppatsu", cfg.completion.need_riichi_ippatsu, p);
    cfg.completion.need_full_straight = ReadBoolKey("Completion", "NeedFullStraight", cfg.completion.need_full_straight, p);
    cfg.completion.need_100k_points = ReadBoolKey("Completion", "Need100kPoints", cfg.completion.need_100k_points, p);

    return true;
}

bool SaveConfig(const Config& cfg, const std::string& path) {
    const std::string ini_path = path.empty() ? GetDefaultIniPath() : path;
    const char* p = ini_path.c_str();

    bool ok = true;
    ok &= WriteBoolKey("General", "Enabled", cfg.enabled, p);
    ok &= WriteIntKey("General", "DefaultGoal", std::clamp(cfg.default_goal, 0, 5), p);
    ok &= WriteBoolKey("General", "DebugView", cfg.debug_view, p);
    ok &= WriteBoolKey("General", "LogSnapshots", cfg.log_snapshots, p);
    ok &= WriteBoolKey("General", "UseMortalAI", cfg.use_mortal_ai, p);
    ok &= WriteBoolKey("General", "UseSPGoalSolver", cfg.use_sp_goal_solver, p);
    ok &= WriteIntKey("General", "MortalThreads", std::clamp(cfg.mortal_threads, 1, 16), p);
    ok &= WriteHexKey("General", "ToggleKey", cfg.toggle_key, p);
    ok &= WriteHexKey("General", "GoalKey", cfg.goal_key, p);
    ok &= WriteHexKey("General", "DebugKey", cfg.debug_key, p);
    ok &= WriteHexKey("General", "ReloadKey", cfg.reload_key, p);
    ok &= WriteFloatKey("General", "OverlayX", cfg.overlay_x, p);
    ok &= WriteFloatKey("General", "OverlayY", cfg.overlay_y, p);
    ok &= WriteFloatKey("General", "Opacity", std::clamp(cfg.opacity, 0.25f, 1.0f), p);
    ok &= WriteFloatKey("General", "Scale", std::clamp(cfg.scale, 0.65f, 2.0f), p);

    ok &= WriteBoolKey("Completion", "Need10Wins", cfg.completion.need_10_wins, p);
    ok &= WriteBoolKey("Completion", "Need5Mangan", cfg.completion.need_5_mangan, p);
    ok &= WriteBoolKey("Completion", "Need1Haneman", cfg.completion.need_1_haneman, p);
    ok &= WriteBoolKey("Completion", "NeedRiichiIppatsu", cfg.completion.need_riichi_ippatsu, p);
    ok &= WriteBoolKey("Completion", "NeedFullStraight", cfg.completion.need_full_straight, p);
    ok &= WriteBoolKey("Completion", "Need100kPoints", cfg.completion.need_100k_points, p);

    return ok;
}
