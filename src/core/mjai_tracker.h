#pragma once

#include "core/tiles.h"

#include <array>
#include <string>
#include <vector>

namespace mj {

// Convert a TileInstance to its MJAI string representation.
// Uses MJAI honor names: E, S, W, N, P, F, C (not Wh/Gr/Rd).
// Applies Kiwami dual red 5p normalization when red_dora_enabled is true:
//   kiwami_id 16 -> "5mr", 88 -> "5pr", 52 -> "5sr", 89 -> "5p".
// For synthetic tiles (kiwami_id < 0), uses is_red5 for 5m/5p/5s.
// Returns "" for invalid tile34.
std::string TileToMjaiString(const TileInstance& tile, bool red_dora_enabled);

// Convert a TileInstance to its MJAI numeric tile ID (0..36):
//   0..8  = 1m..9m, 9..17 = 1p..9p, 18..26 = 1s..9s,
//   27..30 = E,S,W,N, 31..33 = P,F,C,
//   34 = 5mr, 35 = 5pr, 36 = 5sr.
// Returns -1 for invalid tile34.
int MjaiTileIdFromTile(const TileInstance& tile, bool red_dora_enabled);

class MjaiTracker {
public:
    struct UpdateOutput {
        bool round_reset = false;
        bool synced = false;
        int player_id = 0;
        std::vector<std::string> events;
    };

    void Reset();
    bool IsSynced() const { return synced_; }
    UpdateOutput ProcessState(const GameState& state);

private:
    std::string FormatTile(const TileInstance& tile, bool red_dora_enabled);

    bool has_round_ = false;
    bool synced_ = false;
    bool round_ended_ = false;

    int prev_round_wind_ = -1;
    int prev_kyoku_ = -1;
    int prev_honba_ = -1;
    int prev_dealer_seat_ = -1;
    int prev_wall_ = 70;

    GameState prev_state_{};

    int pending_reach_actor_ = -1;
    bool human_reach_awaiting_dahai_ = false;
    std::array<bool, 4> reach_emitted_{};
    std::array<int, 4> last_drawn_id_{-1, -1, -1, -1};

    int last_discard_actor_ = -1;
    int last_discard_kiwami_id_ = -1;
    int last_discard_tile34_ = -1;
    int last_actor_ = 0;

    bool synthetic_red5p_emitted_ = false;
    int red5p_primary_kiwami_id_ = -1;
};

} // namespace mj
