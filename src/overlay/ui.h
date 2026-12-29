#pragma once

#include <windows.h>

#include "config.h"
#include "core/advisor.h"
#include "core/live_verifier.h"
#include "core/tiles.h"
#include "memory/kiwami_memory.h"

namespace overlay {

// Handles foreground-gated edge-triggered hotkeys (F8/F9/F10/F11).
// Returns true if config or goal changed (caller should invalidate advice cache).
bool HandleHotkeys(HWND game_hwnd, Config& cfg, mj::ObjectiveMode& current_goal, bool& out_save_needed);

// Renders the main advisor overlay and (if cfg.debug_view) the raw memory inspector.
// Sets out_goal_or_completion_changed = true if the user clicked a goal pill or toggled a completion checkbox.
// Sets out_dump_snapshot_requested = true if the user clicked "Dump Snapshot" in the inspector.
void RenderOverlay(Config& cfg,
                   mj::ObjectiveMode& current_goal,
                   const mj::GameState& state,
                   const mj::AdviceResult& advice,
                   const mem::RawMemoryDebug& debug,
                   const mj::InvariantReport& verify_report,
                   bool& out_goal_or_completion_changed,
                   bool& out_save_needed,
                   bool& out_dump_snapshot_requested);

} // namespace overlay
