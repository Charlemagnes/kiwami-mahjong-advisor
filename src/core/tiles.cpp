#include "core/tiles.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>

namespace mj {

namespace {

constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;

void FnvMixByte(uint64_t& h, uint8_t b) {
    h ^= static_cast<uint64_t>(b);
    h *= kFnvPrime;
}

void FnvMixBytes(uint64_t& h, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        FnvMixByte(h, bytes[i]);
    }
}

void FnvMixInt(uint64_t& h, int v) {
    const int32_t v32 = static_cast<int32_t>(v);
    FnvMixBytes(h, &v32, sizeof(v32));
}

void FnvMixU32(uint64_t& h, uint32_t v) {
    FnvMixBytes(h, &v, sizeof(v));
}

void FnvMixBool(uint64_t& h, bool v) {
    FnvMixByte(h, v ? 1u : 0u);
}

void FnvMixTile(uint64_t& h, const TileInstance& t) {
    FnvMixInt(h, t.kiwami_id);
    FnvMixInt(h, t.tile34);
    FnvMixBool(h, t.is_red5);
    FnvMixBool(h, t.riichi_or_called_flag);
}

void FnvMixMeld(uint64_t& h, const Meld& m) {
    FnvMixInt(h, static_cast<int>(m.type));
    FnvMixBool(h, m.is_open);
    FnvMixInt(h, m.base_tile34);
    FnvMixU32(h, static_cast<uint32_t>(m.tiles.size()));
    for (const auto& t : m.tiles) {
        FnvMixTile(h, t);
    }
}

int AllocateSyntheticKiwamiId(int tile34,
                              bool is_red5,
                              std::array<int, kNumTileTypes>& copy_count,
                              int& red5p_used) {
    if (!IsValidTile34(tile34)) return -1;

    if (is_red5) {
        if (tile34 == 4) {
            return 16; // Red 5m
        }
        if (tile34 == 22) {
            return 52; // Red 5s
        }
        if (tile34 == 13) {
            const int id = (red5p_used == 0) ? 88 : 89; // Two Red 5p tiles in Kiwami
            ++red5p_used;
            return id;
        }
    }

    int& c = copy_count[tile34];
    int offset = c;
    if (tile34 == 4) {
        // Skip 16 (offset 0) for non-red 5m
        offset = 1 + (c % 3);
    } else if (tile34 == 22) {
        // Skip 52 (offset 0) for non-red 5s
        offset = 1 + (c % 3);
    } else if (tile34 == 13) {
        // Skip 88, 89 (offsets 0, 1) for non-red 5p
        offset = 2 + (c % 2);
    } else {
        offset = c % 4;
    }
    ++c;

    if (tile34 < 9) {
        // Manzu: 0..35
        return tile34 * 4 + offset;
    }
    if (tile34 < 18) {
        // Pinzu in Kiwami: 72..107
        return 72 + (tile34 - 9) * 4 + offset;
    }
    if (tile34 < 27) {
        // Souzu in Kiwami: 36..71
        return 36 + (tile34 - 18) * 4 + offset;
    }
    if (tile34 < 31) {
        // Winds: 108..123
        return 108 + (tile34 - 27) * 4 + offset;
    }
    // Dragons: 124..135
    return 124 + (tile34 - 31) * 4 + offset;
}

} // namespace

const char* ObjectiveModeName(ObjectiveMode mode) {
    switch (mode) {
        case ObjectiveMode::Auto:          return "Auto (Completion)";
        case ObjectiveMode::WinFast:       return "Win Fast";
        case ObjectiveMode::RiichiIppatsu: return "Riichi Ippatsu";
        case ObjectiveMode::FullStraight:  return "Full Straight";
        case ObjectiveMode::Mangan:        return "Mangan+";
        case ObjectiveMode::Haneman:       return "Haneman+";
    }
    return "Unknown";
}

const char* ObjectiveModeShortName(ObjectiveMode mode) {
    switch (mode) {
        case ObjectiveMode::Auto:          return "AUTO";
        case ObjectiveMode::WinFast:       return "FAST";
        case ObjectiveMode::RiichiIppatsu: return "R+IP";
        case ObjectiveMode::FullStraight:  return "ITTSU";
        case ObjectiveMode::Mangan:        return "MANG";
        case ObjectiveMode::Haneman:       return "HANE";
    }
    return "????";
}

bool PlayerState::IsClosed() const {
    for (const auto& m : melds) {
        if (m.is_open) return false;
    }
    return true;
}

int KiwamiTileIdToTile34(int kiwami_id) {
    if (kiwami_id < 0 || kiwami_id >= 136) return -1;
    if (kiwami_id < 36) {
        // Manzu: 0..35 -> 0..8
        return kiwami_id / 4;
    }
    if (kiwami_id < 72) {
        // Souzu (Kiwami suit 1): 36..71 -> 18..26
        return 18 + (kiwami_id - 36) / 4;
    }
    if (kiwami_id < 108) {
        // Pinzu (Kiwami suit 2): 72..107 -> 9..17
        return 9 + (kiwami_id - 72) / 4;
    }
    if (kiwami_id < 124) {
        // Winds: 108..123 -> 27..30 (E, S, W, N)
        return 27 + (kiwami_id - 108) / 4;
    }
    // Dragons: 124..135 -> 31..33 (Wh, Gr, Rd)
    return 31 + (kiwami_id - 124) / 4;
}

bool IsKiwamiRedFive(int kiwami_id, bool red_dora_enabled) {
    if (!red_dora_enabled) return false;
    return kiwami_id == 16 || kiwami_id == 52 || kiwami_id == 88 || kiwami_id == 89;
}

int DoraFromIndicator(int indicator34) {
    if (!IsValidTile34(indicator34)) return -1;
    if (indicator34 < 27) {
        const int base = (indicator34 / 9) * 9;
        return base + ((indicator34 - base + 1) % 9);
    }
    if (indicator34 <= 30) {
        // E -> S -> W -> N -> E
        return 27 + ((indicator34 - 27 + 1) % 4);
    }
    // Wh -> Gr -> Rd -> Wh
    return 31 + ((indicator34 - 31 + 1) % 3);
}

const char* Tile34ToShortName(int t34, bool red5) {
    static constexpr const char* kNames[kNumTileTypes] = {
        "1m", "2m", "3m", "4m", "5m", "6m", "7m", "8m", "9m",
        "1p", "2p", "3p", "4p", "5p", "6p", "7p", "8p", "9p",
        "1s", "2s", "3s", "4s", "5s", "6s", "7s", "8s", "9s",
        "E",  "S",  "W",  "N",  "Wh", "Gr", "Rd"
    };

    if (!IsValidTile34(t34)) return "??";
    if (red5) {
        if (t34 == 4)  return "0m";
        if (t34 == 13) return "0p";
        if (t34 == 22) return "0s";
    }
    return kNames[t34];
}

const char* WindName(int wind) {
    switch (wind) {
        case 0: return "East";
        case 1: return "South";
        case 2: return "West";
        case 3: return "North";
    }
    return "Unknown";
}

const char* WindShortName(int wind) {
    switch (wind) {
        case 0: return "E";
        case 1: return "S";
        case 2: return "W";
        case 3: return "N";
    }
    return "?";
}

const char* SuitName(int suit) {
    switch (suit) {
        case 0: return "Manzu";
        case 1: return "Pinzu";
        case 2: return "Souzu";
        case 3: return "Honors";
    }
    return "Unknown";
}

std::vector<TileInstance> ParseHandNotation(std::string_view notation) {
    std::vector<TileInstance> result;
    std::vector<int> pending_digits;
    std::array<int, kNumTileTypes> copy_count{};
    int red5p_used = 0;

    for (char ch : notation) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (std::isdigit(uch)) {
            pending_digits.push_back(ch - '0');
            continue;
        }

        const char lower = static_cast<char>(std::tolower(uch));
        if (lower == 'm' || lower == 'p' || lower == 's' || lower == 'z') {
            for (int d : pending_digits) {
                int tile34 = -1;
                bool is_red5 = false;

                if (lower == 'm') {
                    if (d == 0) {
                        tile34 = 4;
                        is_red5 = true;
                    } else if (d >= 1 && d <= 9) {
                        tile34 = d - 1;
                    }
                } else if (lower == 'p') {
                    if (d == 0) {
                        tile34 = 13;
                        is_red5 = true;
                    } else if (d >= 1 && d <= 9) {
                        tile34 = 9 + (d - 1);
                    }
                } else if (lower == 's') {
                    if (d == 0) {
                        tile34 = 22;
                        is_red5 = true;
                    } else if (d >= 1 && d <= 9) {
                        tile34 = 18 + (d - 1);
                    }
                } else if (lower == 'z') {
                    if (d >= 1 && d <= 7) {
                        tile34 = 27 + (d - 1);
                    }
                }

                if (IsValidTile34(tile34)) {
                    TileInstance inst;
                    inst.tile34 = tile34;
                    inst.is_red5 = is_red5;
                    inst.kiwami_id = AllocateSyntheticKiwamiId(tile34, is_red5, copy_count, red5p_used);
                    result.push_back(inst);
                }
            }
            pending_digits.clear();
        } else if (std::isspace(uch) || ch == '-' || ch == ',') {
            // Skip separators.
            continue;
        } else {
            // Unknown token resets pending digits.
            pending_digits.clear();
        }
    }

    return result;
}

std::array<int, kNumTileTypes> BuildCounts34(const std::vector<TileInstance>& tiles) {
    std::array<int, kNumTileTypes> counts{};
    for (const auto& t : tiles) {
        if (IsValidTile34(t.tile34)) {
            ++counts[t.tile34];
        }
    }
    return counts;
}

std::array<int, kNumTileTypes> ComputeVisibleCounts(const GameState& state) {
    std::array<int, kNumTileTypes> visible{};
    bool seen_id[136]{};

    auto add_tile = [&visible, &seen_id](const TileInstance& t) {
        if (!IsValidTile34(t.tile34)) {
            return;
        }
        if (t.kiwami_id >= 0 && t.kiwami_id < 136) {
            if (seen_id[t.kiwami_id]) {
                return;
            }
            seen_id[t.kiwami_id] = true;
            ++visible[t.tile34];
        } else if (t.kiwami_id < 0) {
            ++visible[t.tile34];
        }
    };

    // All 4 players' discards and melds (including Ankan, as all 4 tiles are consumed).
    for (const auto& player : state.players) {
        for (const auto& d : player.discards) {
            add_tile(d);
        }
        for (const auto& m : player.melds) {
            for (const auto& mt : m.tiles) {
                add_tile(mt);
            }
        }
    }

    // Human player's hand.
    if (state.human_seat >= 0 && state.human_seat < 4) {
        for (const auto& h : state.players[state.human_seat].hand) {
            add_tile(h);
        }
    }

    // Revealed dora indicators.
    for (const auto& ind : state.dora_indicators) {
        add_tile(ind);
    }

    return visible;
}

std::array<int, kNumTileTypes> ComputeRemainingLive(const GameState& state) {
    const std::array<int, kNumTileTypes> visible = ComputeVisibleCounts(state);
    std::array<int, kNumTileTypes> live{};
    for (int i = 0; i < kNumTileTypes; ++i) {
        const int clamped_vis = std::min(visible[i], 4);
        live[i] = std::max(0, 4 - clamped_vis);
    }
    return live;
}

std::array<int, kNumTileTypes> ComputeDoraTable(const std::vector<TileInstance>& dora_indicators) {
    std::array<int, kNumTileTypes> table{};
    for (const auto& ind : dora_indicators) {
        const int dora = DoraFromIndicator(ind.tile34);
        if (IsValidTile34(dora)) {
            ++table[dora];
        }
    }
    return table;
}

int CountDoraInTiles(const std::vector<TileInstance>& tiles,
                     const std::array<int, kNumTileTypes>& dora_table,
                     bool red_dora_enabled) {
    int total = 0;
    for (const auto& t : tiles) {
        if (IsValidTile34(t.tile34)) {
            total += dora_table[t.tile34];
            if (red_dora_enabled && t.is_red5) {
                ++total;
            }
        }
    }
    return total;
}

int CountDoraInHand(const std::vector<TileInstance>& hand,
                    const std::vector<Meld>& melds,
                    const std::array<int, kNumTileTypes>& dora_table,
                    bool red_dora_enabled) {
    int total = CountDoraInTiles(hand, dora_table, red_dora_enabled);
    for (const auto& m : melds) {
        total += CountDoraInTiles(m.tiles, dora_table, red_dora_enabled);
    }
    return total;
}

uint64_t ComputeStateFingerprint(const GameState& state,
                                 ObjectiveMode requested_goal,
                                 const CompletionFlags& completion) {
    uint64_t h = kFnvOffsetBasis;

    FnvMixBool(h, state.active);
    FnvMixInt(h, state.round_wind);
    FnvMixInt(h, state.kyoku);
    FnvMixInt(h, state.honba);
    FnvMixInt(h, state.wall_remaining);
    FnvMixInt(h, state.human_seat);
    FnvMixInt(h, state.hovered_hand_idx);
    FnvMixInt(h, state.last_discard.kiwami_id);
    FnvMixU32(h, state.rules_flags);
    FnvMixInt(h, state.min_han);

    FnvMixU32(h, static_cast<uint32_t>(state.dora_indicators.size()));
    for (const auto& ind : state.dora_indicators) {
        FnvMixTile(h, ind);
    }

    if (state.human_seat >= 0 && state.human_seat < 4) {
        const PlayerState& human = state.players[state.human_seat];
        FnvMixInt(h, human.turn_mode);
        FnvMixU32(h, human.available_actions);
        FnvMixInt(h, human.riichi_state);
        FnvMixBool(h, human.furiten);
    }

    for (const auto& p : state.players) {
        FnvMixInt(h, p.riichi_state);
        FnvMixInt(h, p.score);

        FnvMixU32(h, static_cast<uint32_t>(p.hand.size()));
        for (const auto& t : p.hand) {
            FnvMixTile(h, t);
        }

        FnvMixU32(h, static_cast<uint32_t>(p.melds.size()));
        for (const auto& m : p.melds) {
            FnvMixMeld(h, m);
        }

        FnvMixU32(h, static_cast<uint32_t>(p.discards.size()));
        for (const auto& d : p.discards) {
            FnvMixTile(h, d);
        }
    }

    FnvMixInt(h, static_cast<int>(requested_goal));
    FnvMixBool(h, completion.need_10_wins);
    FnvMixBool(h, completion.need_5_mangan);
    FnvMixBool(h, completion.need_1_haneman);
    FnvMixBool(h, completion.need_riichi_ippatsu);
    FnvMixBool(h, completion.need_full_straight);
    FnvMixBool(h, completion.need_100k_points);

    return h;
}

} // namespace mj
