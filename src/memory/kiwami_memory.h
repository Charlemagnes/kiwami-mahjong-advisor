#pragma once

#include <cstdint>
#include <string>

#include "core/tiles.h"

namespace mem {

constexpr uint32_t kExpectedTimeDateStamp = 0x5C8A75EC;
constexpr uint32_t kYakuza0ExpectedTimeDateStamp = 0x5C8925B4;

inline bool IsKnownTimeDateStamp(uint32_t ts) {
    return ts == 0x5C8A75EC || ts == 0x5C8A75E9 || ts == kYakuza0ExpectedTimeDateStamp;
}

// Verified RVAs relative to lexus_minigame_release_retail.dll
namespace rva {
    constexpr uintptr_t kRulesFlags       = 0x207D50; // uint32_t: bit 0x01 Kuitan, bit 0x4000 Red Dora
    constexpr uintptr_t kMatchPhase       = 0x2278BC; // int32_t
    constexpr uintptr_t kRoundIndex       = 0x2278E0; // int32_t: (v>>2)&3 wind, v&3 kyoku
    constexpr uintptr_t kHonba            = 0x2278E4; // int32_t
    constexpr uintptr_t kCurrentTurnSeat  = 0x2278E8; // int32_t
    constexpr uintptr_t kLastDiscardId    = 0x2278F4; // int32_t (0..135)
    constexpr uintptr_t kDoraArray        = 0x2278FC; // int32_t[14], even indices 0,2,4,6,8 revealed
    constexpr uintptr_t kDoraCount        = 0x227934; // uint32_t (1..5)
    constexpr uintptr_t kDealerSeat       = 0x22797C; // int32_t
    constexpr uintptr_t kScoresTable      = 0x227A7C; // int32_t stride 8
    constexpr uintptr_t kPlayerCtrls      = 0x227B20; // PlayerCtrl*[4]
    constexpr uintptr_t kRiichiSticks     = 0x227B88; // int32_t
    constexpr uintptr_t kWallRemaining    = 0x227B9C; // int32_t
    constexpr uintptr_t kPaiArray         = 0x227BE8; // Tile* (136 * 0x20 bytes)
    constexpr uintptr_t kTableState       = 0x227BF0; // TableState* (4 * 0x348 + 0x348 scratch)
    constexpr uintptr_t kMinHan           = 0x227BFC; // int32_t (1 or 2)
    constexpr uintptr_t kPlayerStatus     = 0x227C00; // PlayerStatus[4], stride 0x0C
    constexpr uintptr_t kMahjongAction    = 0x2280E8; // void*, non-null iff in Mahjong
    constexpr uintptr_t kWallDrawIndex    = 0x2282C8; // int32_t wall draw counter (hover moved to PlayerCtrl + 0xB4)
} // namespace rva

struct MinigameRvas {
    uintptr_t rules_flags;
    uintptr_t match_phase;
    uintptr_t round_index;
    uintptr_t honba;
    uintptr_t current_turn_seat;
    uintptr_t last_discard_id;
    uintptr_t dora_array;
    uintptr_t dora_count;
    uintptr_t dealer_seat;
    uintptr_t scores_table;
    uintptr_t player_ctrls;
    uintptr_t riichi_sticks;
    uintptr_t wall_remaining;
    uintptr_t pai_array;
    uintptr_t table_state;
    uintptr_t min_han;
    uintptr_t player_status;
    uintptr_t mahjong_action;
    uintptr_t wall_draw_index;
};

constexpr MinigameRvas kKiwamiRvas = {
    rva::kRulesFlags,
    rva::kMatchPhase,
    rva::kRoundIndex,
    rva::kHonba,
    rva::kCurrentTurnSeat,
    rva::kLastDiscardId,
    rva::kDoraArray,
    rva::kDoraCount,
    rva::kDealerSeat,
    rva::kScoresTable,
    rva::kPlayerCtrls,
    rva::kRiichiSticks,
    rva::kWallRemaining,
    rva::kPaiArray,
    rva::kTableState,
    rva::kMinHan,
    rva::kPlayerStatus,
    rva::kMahjongAction,
    rva::kWallDrawIndex,
};

// Disassembly-verified RVAs relative to cima_minigame_release_retail.dll (Yakuza 0)
constexpr MinigameRvas kYakuza0Rvas = {
    0x1F9070, // rules_flags
    0x21C57C, // match_phase
    0x21C5A0, // round_index
    0x21C5A4, // honba
    0x21C5A8, // current_turn_seat
    0x21C5B4, // last_discard_id
    0x21C5BC, // dora_array
    0x21C5F4, // dora_count
    0x21C63C, // dealer_seat
    0x21C73C, // scores_table
    0x21C7E0, // player_ctrls
    0x21C850, // riichi_sticks
    0x21C978, // wall_remaining
    0x21C920, // pai_array
    0x21C928, // table_state
    0x21C980, // min_han
    0x21C930, // player_status
    0x21CDB8, // mahjong_action
    0x21D038, // wall_draw_index
};

struct RawMemoryDebug {
    uintptr_t dll_base = 0;
    uint32_t pe_timestamp = 0;
    bool timestamp_matches = false;
    uintptr_t mahjong_action_ptr = 0;
    uintptr_t pai_array_ptr = 0;
    uintptr_t table_state_ptr = 0;
    uintptr_t player_ctrl_ptrs[4] = {};
    uint32_t rules_flags = 0;
    int32_t match_phase = 0;
    int32_t round_index = 0;
    int32_t honba = 0;
    int32_t current_turn_seat = -1;
    int32_t last_discard_id = -1;
    uint32_t dora_count = 0;
    int32_t dora_raw_ids[14] = {};
    int32_t dealer_seat = -1;
    int32_t riichi_sticks = 0;
    int32_t wall_remaining = 0;
    int32_t min_han = 1;
    int32_t hovered_tile_idx = -1;
    int32_t human_seat = -1;
    int32_t human_turn_mode = -1;
    uint32_t human_available_actions = 0;
    int32_t scores_table[4] = {};
    int32_t ctrl_scores[4] = {};
    int32_t riichi_state[4] = {};
    uint8_t furiten[4] = {};
    int32_t seat_wind[4] = {};
    int32_t hand_counts[4] = {};
    int32_t discard_counts[4] = {};
    int32_t meld_tile_counts[4] = {};
    int32_t human_hand_raw_ids[14] = {};
    std::string status_message;
};

bool IsMinigameDllLoaded();
bool GetMinigameDllInfo(uintptr_t& out_base, uint32_t& out_timestamp);
bool ReadGameState(mj::GameState& out_state, RawMemoryDebug& out_debug);

} // namespace mem
