#include "memory/kiwami_memory.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <type_traits>

#include "log.h"

namespace mem {
namespace {

constexpr const char* kKiwamiDllName = "lexus_minigame_release_retail.dll";
constexpr const char* kYakuza0DllName = "cima_minigame_release_retail.dll";

struct DetectedModule {
    HMODULE handle = nullptr;
    const char* name = nullptr;
    const MinigameRvas* rvas = nullptr;
    uint32_t expected_ts = 0;
    bool is_yakuza0 = false;
};

bool IsExpectedTimestampForModule(const DetectedModule& mod, uint32_t ts) {
    if (mod.is_yakuza0) {
        return ts == kYakuza0ExpectedTimeDateStamp;
    }
    return ts == 0x5C8A75EC || ts == 0x5C8A75E9;
}

DetectedModule DetectMinigameModule() {
    if (HMODULE h = GetModuleHandleA(kKiwamiDllName)) {
        return { h, kKiwamiDllName, &kKiwamiRvas, kExpectedTimeDateStamp, false };
    }
    if (HMODULE h = GetModuleHandleA(kYakuza0DllName)) {
        return { h, kYakuza0DllName, &kYakuza0Rvas, kYakuza0ExpectedTimeDateStamp, true };
    }
    return {};
}

#pragma pack(push, 1)
struct RawTile {
    int32_t suit;       // +0x00
    int32_t flags;      // +0x04
    int32_t number;     // +0x08
    int32_t zone;       // +0x0C
    int32_t owner_seat; // +0x10
    int32_t dora_count; // +0x14
    int32_t meld_type;  // +0x18 (1=Pon/Kakan, 2=Chi, 3=Ankan, 4=Daiminkan)
    uint8_t meld_flag;  // +0x1C
    uint8_t pad[3];     // +0x1D
};

struct RawPlayerTiles {
    uint32_t hand[69];       // +0x000
    int32_t hand_count;      // +0x114
    uint32_t discards[69];   // +0x118
    int32_t discard_count;   // +0x22C
    uint32_t melds[69];      // +0x230
    int32_t meld_tile_count; // +0x344
};

struct RawPlayerStatus {
    int32_t riichi_state; // +0x00
    uint8_t pad[3];       // +0x04
    uint8_t furiten;      // +0x07
    int32_t seat_wind;    // +0x08
};

struct RawPlayerCtrl {
    int32_t player_type;        // +0x00 (0=Human)
    uint32_t pad04;             // +0x04
    int32_t seat;               // +0x08
    int32_t score;              // +0x0C
    uint8_t pad10[0x14];        // +0x10
    uint32_t available_actions; // +0x24
    uint8_t pad28[0x84];        // +0x28
    int32_t turn_mode;          // +0xAC
    int32_t padB0;              // +0xB0
    int32_t hovered_tile_idx;   // +0xB4 (0..13 when hovering a hand tile, -1 otherwise)
};
#pragma pack(pop)

static_assert(sizeof(RawTile) == 0x20, "RawTile must be 0x20 bytes");
static_assert(offsetof(RawTile, meld_type) == 0x18, "RawTile::meld_type offset mismatch");
static_assert(offsetof(RawTile, meld_flag) == 0x1C, "RawTile::meld_flag offset mismatch");

static_assert(sizeof(RawPlayerTiles) == 0x348, "RawPlayerTiles must be 0x348 bytes");
static_assert(offsetof(RawPlayerTiles, hand_count) == 0x114, "RawPlayerTiles::hand_count offset mismatch");
static_assert(offsetof(RawPlayerTiles, discards) == 0x118, "RawPlayerTiles::discards offset mismatch");
static_assert(offsetof(RawPlayerTiles, discard_count) == 0x22C, "RawPlayerTiles::discard_count offset mismatch");
static_assert(offsetof(RawPlayerTiles, melds) == 0x230, "RawPlayerTiles::melds offset mismatch");
static_assert(offsetof(RawPlayerTiles, meld_tile_count) == 0x344, "RawPlayerTiles::meld_tile_count offset mismatch");

static_assert(sizeof(RawPlayerStatus) == 0x0C, "RawPlayerStatus must be 0x0C bytes");
static_assert(offsetof(RawPlayerStatus, furiten) == 0x07, "RawPlayerStatus::furiten offset mismatch");
static_assert(offsetof(RawPlayerStatus, seat_wind) == 0x08, "RawPlayerStatus::seat_wind offset mismatch");

static_assert(sizeof(RawPlayerCtrl) == 0xB8, "RawPlayerCtrl must be 0xB8 bytes");
static_assert(offsetof(RawPlayerCtrl, player_type) == 0x00, "RawPlayerCtrl::player_type offset mismatch");
static_assert(offsetof(RawPlayerCtrl, seat) == 0x08, "RawPlayerCtrl::seat offset mismatch");
static_assert(offsetof(RawPlayerCtrl, score) == 0x0C, "RawPlayerCtrl::score offset mismatch");
static_assert(offsetof(RawPlayerCtrl, available_actions) == 0x24, "RawPlayerCtrl::available_actions offset mismatch");
static_assert(offsetof(RawPlayerCtrl, turn_mode) == 0xAC, "RawPlayerCtrl::turn_mode offset mismatch");
static_assert(offsetof(RawPlayerCtrl, hovered_tile_idx) == 0xB4, "RawPlayerCtrl::hovered_tile_idx offset mismatch");

// Isolated pure-POD SEH helpers (safe under /EHsc: zero C++ objects with destructors in scope).
static bool SafeReadBytes(uintptr_t addr, void* dst, size_t len) {
    if (addr < 0x10000 || dst == nullptr || len == 0) {
        return false;
    }
    __try {
        std::memcpy(dst, reinterpret_cast<const void*>(addr), len);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <typename T>
static bool SafeRead(uintptr_t addr, T& out) {
    static_assert(std::is_trivially_copyable_v<T>, "SafeRead requires a trivially copyable type");
    return SafeReadBytes(addr, &out, sizeof(T));
}

static bool ReadPeTimestamp(uintptr_t base, uint32_t& out_timestamp) {
    out_timestamp = 0;
    IMAGE_DOS_HEADER dos{};
    if (!SafeRead(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    if (dos.e_lfanew <= 0 || dos.e_lfanew > 0x1000) {
        return false;
    }
    IMAGE_NT_HEADERS64 nt{};
    if (!SafeRead(base + static_cast<uintptr_t>(dos.e_lfanew), nt) || nt.Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }
    out_timestamp = nt.FileHeader.TimeDateStamp;
    return true;
}

mj::TileInstance MakeTileInstance(int kiwami_id,
                                  bool red_dora_enabled,
                                  const std::array<int, mj::kNumTileTypes>& dora_table,
                                  bool riichi_or_called_flag) {
    mj::TileInstance inst;
    inst.kiwami_id = kiwami_id;
    inst.tile34 = mj::KiwamiTileIdToTile34(kiwami_id);
    inst.is_red5 = mj::IsKiwamiRedFive(kiwami_id, red_dora_enabled);
    inst.dora_value = mj::IsValidTile34(inst.tile34)
        ? (dora_table[inst.tile34] + (inst.is_red5 ? 1 : 0))
        : 0;
    inst.riichi_or_called_flag = riichi_or_called_flag;
    return inst;
}

int ComputeBaseTile34(const std::vector<mj::TileInstance>& tiles) {
    int best = 999;
    for (const auto& t : tiles) {
        if (mj::IsValidTile34(t.tile34) && t.tile34 < best) {
            best = t.tile34;
        }
    }
    return best == 999 ? -1 : best;
}

void ParseMelds(const RawPlayerTiles& pt,
                const RawTile (&raw_tiles)[136],
                bool red_dora_enabled,
                const std::array<int, mj::kNumTileTypes>& dora_table,
                std::vector<mj::Meld>& out_melds) {
    out_melds.clear();
    const int count = pt.meld_tile_count;
    if (count <= 0 || count > 20) {
        return;
    }

    int idx = 0;
    while (idx < count) {
        const int first_id = static_cast<int>(pt.melds[idx] & 0xFFu);
        if (first_id < 0 || first_id >= 136) {
            break;
        }
        const int mt = raw_tiles[first_id].meld_type;

        int take = 0;
        mj::MeldType meld_type = mj::MeldType::Pon;
        bool is_open = true;

        if (mt == 2) {
            if (idx + 3 > count) break;
            take = 3;
            meld_type = mj::MeldType::Chi;
            is_open = true;
        } else if (mt == 1) {
            // Check for Kakan (4 consecutive tiles sharing tile34 and meld_type == 1)
            bool is_kakan = false;
            if (idx + 4 <= count) {
                const int base34 = mj::KiwamiTileIdToTile34(first_id);
                if (mj::IsValidTile34(base34)) {
                    is_kakan = true;
                    for (int k = 1; k < 4; ++k) {
                        const int next_id = static_cast<int>(pt.melds[idx + k] & 0xFFu);
                        if (next_id < 0 || next_id >= 136 ||
                            raw_tiles[next_id].meld_type != 1 ||
                            mj::KiwamiTileIdToTile34(next_id) != base34) {
                            is_kakan = false;
                            break;
                        }
                    }
                }
            }
            if (is_kakan) {
                take = 4;
                meld_type = mj::MeldType::Kakan;
                is_open = true;
            } else {
                if (idx + 3 > count) break;
                take = 3;
                meld_type = mj::MeldType::Pon;
                is_open = true;
            }
        } else if (mt == 3) {
            if (idx + 4 > count) break;
            take = 4;
            meld_type = mj::MeldType::Ankan;
            is_open = false;
        } else if (mt == 4) {
            // Yakuza Kiwami sets raw meld_type == 4 for both fresh Daiminkan
            // and Pon-to-Kakan upgrades (distinguished across frames by MjaiTracker).
            if (idx + 4 > count) break;
            take = 4;
            meld_type = mj::MeldType::Daiminkan;
            is_open = true;
        } else {
            // Unknown meld type during transition; advance safely to avoid infinite loop.
            ++idx;
            continue;
        }

        mj::Meld meld;
        meld.type = meld_type;
        meld.is_open = is_open;
        meld.tiles.reserve(static_cast<size_t>(take));

        bool valid_group = true;
        for (int k = 0; k < take; ++k) {
            const int tid = static_cast<int>(pt.melds[idx + k] & 0xFFu);
            if (tid < 0 || tid >= 136) {
                valid_group = false;
                break;
            }
            meld.tiles.push_back(MakeTileInstance(tid, red_dora_enabled, dora_table, false));
        }

        if (valid_group && !meld.tiles.empty()) {
            meld.base_tile34 = ComputeBaseTile34(meld.tiles);
            out_melds.push_back(std::move(meld));
        }
        idx += take;
    }
}

uintptr_t g_last_logged_base = 0;

bool QueryMinigameModule(DetectedModule& out_mod,
                         uintptr_t& out_base,
                         uint32_t& out_timestamp,
                         bool& out_ts_matches) {
    out_mod = {};
    out_base = 0;
    out_timestamp = 0;
    out_ts_matches = false;

    const DetectedModule mod = DetectMinigameModule();
    if (!mod.handle || !mod.rvas) {
        return false;
    }

    const uintptr_t base = reinterpret_cast<uintptr_t>(mod.handle);
    uint32_t ts = 0;
    if (!ReadPeTimestamp(base, ts)) {
        return false;
    }

    const bool ts_matches = IsExpectedTimestampForModule(mod, ts);
    out_mod = mod;
    out_base = base;
    out_timestamp = ts;
    out_ts_matches = ts_matches;

    if (base != g_last_logged_base) {
        g_last_logged_base = base;
        LogInfo("Detected %s at base=0x%llX, TimeDateStamp=0x%08X",
                mod.name,
                static_cast<unsigned long long>(base),
                ts);
        if (!ts_matches) {
            LogWarn("%s unknown TimeDateStamp: got 0x%08X, expected 0x%08X%s. Offsets may not match!",
                    mod.name,
                    ts,
                    mod.expected_ts,
                    mod.is_yakuza0 ? "" : " (or known alternate)");
        }
    }

    return true;
}

} // namespace

bool IsMinigameDllLoaded() {
    return DetectMinigameModule().handle != nullptr;
}

bool GetMinigameDllInfo(uintptr_t& out_base, uint32_t& out_timestamp) {
    DetectedModule mod{};
    bool ts_matches = false;
    return QueryMinigameModule(mod, out_base, out_timestamp, ts_matches);
}

bool ReadGameState(mj::GameState& out_state, RawMemoryDebug& out_debug) {
    out_state = mj::GameState{};
    out_debug = RawMemoryDebug{};
    std::fill_n(out_debug.human_hand_raw_ids, 14, -1);

    DetectedModule mod{};
    uintptr_t base = 0;
    uint32_t ts = 0;
    bool ts_matches = false;
    if (!QueryMinigameModule(mod, base, ts, ts_matches)) {
        out_debug.status_message = "Minigame DLL (lexus/cima) not loaded";
        return false;
    }

    const MinigameRvas* rvas = mod.rvas;
    out_debug.dll_base = base;
    out_debug.pe_timestamp = ts;
    out_debug.timestamp_matches = ts_matches;

    // Populate header pointers and scalar globals even when outside a Mahjong match (for F10 inspector).
    SafeRead(base + rvas->mahjong_action, out_debug.mahjong_action_ptr);
    SafeRead(base + rvas->pai_array, out_debug.pai_array_ptr);
    SafeRead(base + rvas->table_state, out_debug.table_state_ptr);
    SafeRead(base + rvas->rules_flags, out_debug.rules_flags);
    SafeRead(base + rvas->match_phase, out_debug.match_phase);
    SafeRead(base + rvas->round_index, out_debug.round_index);
    SafeRead(base + rvas->honba, out_debug.honba);
    SafeRead(base + rvas->current_turn_seat, out_debug.current_turn_seat);
    SafeRead(base + rvas->last_discard_id, out_debug.last_discard_id);
    SafeRead(base + rvas->dora_count, out_debug.dora_count);
    SafeReadBytes(base + rvas->dora_array, out_debug.dora_raw_ids, sizeof(out_debug.dora_raw_ids));
    SafeRead(base + rvas->dealer_seat, out_debug.dealer_seat);
    SafeRead(base + rvas->riichi_sticks, out_debug.riichi_sticks);
    SafeRead(base + rvas->wall_remaining, out_debug.wall_remaining);
    SafeRead(base + rvas->min_han, out_debug.min_han);
    SafeReadBytes(base + rvas->player_ctrls, out_debug.player_ctrl_ptrs, sizeof(out_debug.player_ctrl_ptrs));

    for (int s = 0; s < 4; ++s) {
        SafeRead(base + rvas->scores_table + static_cast<uintptr_t>(s) * 8, out_debug.scores_table[s]);
    }

    RawPlayerStatus raw_status[4]{};
    const bool status_ok = SafeReadBytes(base + rvas->player_status, raw_status, sizeof(raw_status));
    if (status_ok) {
        for (int s = 0; s < 4; ++s) {
            out_debug.riichi_state[s] = raw_status[s].riichi_state;
            out_debug.furiten[s] = raw_status[s].furiten;
            out_debug.seat_wind[s] = raw_status[s].seat_wind;
        }
    }

    if (out_debug.mahjong_action_ptr == 0 ||
        out_debug.pai_array_ptr == 0 ||
        out_debug.table_state_ptr == 0) {
        out_debug.status_message = "Not currently in a Mahjong match (null action/table pointers)";
        return false;
    }

    // Bulk-read 136 RawTiles (0x1100 bytes) and 4 RawPlayerTiles (0xD20 bytes) in one read each.
    RawTile raw_tiles[136]{};
    if (!SafeReadBytes(out_debug.pai_array_ptr, raw_tiles, sizeof(raw_tiles))) {
        out_debug.status_message = "Failed to read PaiArray (136 tiles)";
        return false;
    }

    RawPlayerTiles raw_players[4]{};
    if (!SafeReadBytes(out_debug.table_state_ptr, raw_players, sizeof(raw_players))) {
        out_debug.status_message = "Failed to read TableState (4 players)";
        return false;
    }

    if (out_debug.dora_count > 5) {
        out_debug.status_message = "Invalid dora_count (> 5), likely mid-transition";
        return false;
    }

    for (int s = 0; s < 4; ++s) {
        const auto& rp = raw_players[s];
        out_debug.hand_counts[s] = rp.hand_count;
        out_debug.discard_counts[s] = rp.discard_count;
        out_debug.meld_tile_counts[s] = rp.meld_tile_count;

        if (rp.hand_count < 0 || rp.hand_count > 14) {
            out_debug.status_message = "Invalid hand_count outside [0, 14]";
            return false;
        }
        if (rp.discard_count < 0 || rp.discard_count > 69) {
            out_debug.status_message = "Invalid discard_count outside [0, 69]";
            return false;
        }
        if (rp.meld_tile_count < 0 || rp.meld_tile_count > 20) {
            out_debug.status_message = "Invalid meld_tile_count outside [0, 20]";
            return false;
        }
    }

    RawPlayerCtrl raw_ctrls[4]{};
    bool ctrl_valid[4]{};
    int human_seat = -1;
    for (int s = 0; s < 4; ++s) {
        if (out_debug.player_ctrl_ptrs[s] != 0 &&
            SafeRead(out_debug.player_ctrl_ptrs[s], raw_ctrls[s])) {
            ctrl_valid[s] = true;
            out_debug.ctrl_scores[s] = raw_ctrls[s].score;
            if (raw_ctrls[s].player_type == 0 && human_seat < 0) {
                human_seat = s;
            }
        }
    }
    if (human_seat < 0) {
        human_seat = 0;
    }

    out_debug.human_seat = human_seat;
    out_debug.hovered_tile_idx = ctrl_valid[human_seat] ? raw_ctrls[human_seat].hovered_tile_idx : -1;
    if (ctrl_valid[human_seat]) {
        out_debug.human_turn_mode = raw_ctrls[human_seat].turn_mode;
        out_debug.human_available_actions = raw_ctrls[human_seat].available_actions;
    }

    // Store raw human hand IDs for the debug inspector.
    for (int i = 0; i < 14; ++i) {
        if (i < raw_players[human_seat].hand_count) {
            out_debug.human_hand_raw_ids[i] = static_cast<int32_t>(raw_players[human_seat].hand[i]);
        } else {
            out_debug.human_hand_raw_ids[i] = -1;
        }
    }

    // Populate canonical GameState.
    out_state.active = true;
    out_state.match_phase = out_debug.match_phase;
    out_state.rules_flags = out_debug.rules_flags;
    out_state.kuitan_enabled = (out_debug.rules_flags & 0x01u) != 0;
    out_state.red_dora_enabled = (out_debug.rules_flags & 0x4000u) != 0;
    out_state.min_han = (out_debug.min_han == 2) ? 2 : 1;

    out_state.round_wind = (out_debug.round_index >> 2) & 3;
    out_state.kyoku = out_debug.round_index & 3;
    out_state.honba = std::max(0, out_debug.honba);
    out_state.riichi_sticks = std::max(0, out_debug.riichi_sticks);
    out_state.wall_remaining = std::max(0, out_debug.wall_remaining);
    out_state.dealer_seat = std::clamp(out_debug.dealer_seat, 0, 3);
    out_state.current_turn_seat = std::clamp(out_debug.current_turn_seat, 0, 3);
    out_state.human_seat = human_seat;

    const int human_hand_count = raw_players[human_seat].hand_count;
    if (out_debug.hovered_tile_idx >= 0 && out_debug.hovered_tile_idx < human_hand_count) {
        out_state.hovered_hand_idx = out_debug.hovered_tile_idx;
    } else {
        out_state.hovered_hand_idx = -1;
    }

    // Dora indicators first so we can annotate TileInstance::dora_value accurately.
    const std::array<int, mj::kNumTileTypes> zero_dora{};
    out_state.dora_indicators.clear();
    out_state.dora_indicators.reserve(out_debug.dora_count);
    for (uint32_t i = 0; i < out_debug.dora_count; ++i) {
        const int raw_id = out_debug.dora_raw_ids[i * 2];
        if (raw_id >= 0 && raw_id < 136) {
            out_state.dora_indicators.push_back(
                MakeTileInstance(raw_id, out_state.red_dora_enabled, zero_dora, false));
        }
    }
    const auto dora_table = mj::ComputeDoraTable(out_state.dora_indicators);
    for (auto& ind : out_state.dora_indicators) {
        if (mj::IsValidTile34(ind.tile34)) {
            ind.dora_value = dora_table[ind.tile34] + (ind.is_red5 ? 1 : 0);
        }
    }

    if (out_debug.last_discard_id >= 0 && out_debug.last_discard_id < 136) {
        out_state.last_discard = MakeTileInstance(
            out_debug.last_discard_id, out_state.red_dora_enabled, dora_table, false);
    }

    for (int s = 0; s < 4; ++s) {
        mj::PlayerState& ps = out_state.players[s];
        const RawPlayerTiles& rp = raw_players[s];

        ps.seat = s;
        ps.player_type = ctrl_valid[s] ? raw_ctrls[s].player_type : (s == human_seat ? 0 : 1);
        ps.score = ctrl_valid[s] ? raw_ctrls[s].score : out_debug.scores_table[s];
        ps.seat_wind = status_ok ? std::clamp(raw_status[s].seat_wind, 0, 3) : ((s - out_state.dealer_seat + 4) & 3);
        ps.riichi_state = status_ok ? raw_status[s].riichi_state : 0;
        ps.furiten = status_ok && (raw_status[s].furiten != 0);
        ps.available_actions = ctrl_valid[s] ? raw_ctrls[s].available_actions : 0;
        ps.turn_mode = ctrl_valid[s] ? raw_ctrls[s].turn_mode : 2;

        ps.hand.reserve(static_cast<size_t>(rp.hand_count));
        for (int i = 0; i < rp.hand_count; ++i) {
            const int id = static_cast<int>(rp.hand[i] & 0xFFu);
            if (id >= 0 && id < 136) {
                ps.hand.push_back(MakeTileInstance(id, out_state.red_dora_enabled, dora_table, false));
            }
        }

        ps.discards.reserve(static_cast<size_t>(rp.discard_count));
        for (int i = 0; i < rp.discard_count; ++i) {
            const uint32_t raw_d = rp.discards[i];
            const int id = static_cast<int>(raw_d & 0xFFu);
            const bool riichi_or_called = (raw_d & 0x100u) != 0;
            if (id >= 0 && id < 136) {
                mj::TileInstance inst = MakeTileInstance(id, out_state.red_dora_enabled, dora_table, riichi_or_called);
                inst.is_called_discard = (raw_tiles[id].zone != 3);
                ps.discards.push_back(inst);
            }
        }

        ParseMelds(rp, raw_tiles, out_state.red_dora_enabled, dora_table, ps.melds);
    }

    out_debug.status_message = "OK";
    return true;
}

} // namespace mem
