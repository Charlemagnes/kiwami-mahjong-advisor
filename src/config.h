#pragma once

#include <string>

#include "core/tiles.h"

struct Config {
    bool enabled = true;
    int default_goal = 0; // ObjectiveMode (0..5)
    bool debug_view = false;
    bool log_snapshots = true;
    bool use_mortal_ai = true;
    bool use_sp_goal_solver = true;
    int mortal_threads = 4;
    int toggle_key = 0x77; // F8
    int goal_key = 0x78;   // F9
    int debug_key = 0x79;  // F10
    int reload_key = 0x7A; // F11
    float overlay_x = 24.0f;
    float overlay_y = 24.0f;
    float opacity = 0.88f;
    float scale = 1.0f;
    mj::CompletionFlags completion;
};

void SetConfigModuleHandle(void* hmodule);
std::string GetModuleDirectory();
std::string GetDefaultIniPath();
bool LoadConfig(Config& cfg, const std::string& path = {});
bool SaveConfig(const Config& cfg, const std::string& path = {});
