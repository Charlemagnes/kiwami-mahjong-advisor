#include "core/advisor.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mj {

namespace {

bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > haystack.size()) return false;
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            const unsigned char a = static_cast<unsigned char>(haystack[i + j]);
            const unsigned char b = static_cast<unsigned char>(needle[j]);
            if (std::tolower(a) != std::tolower(b)) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

bool HasFullStraightYaku(const YakuResult& yr) {
    for (const auto& entry : yr.yaku_list) {
        if (ContainsCaseInsensitive(entry.name, "Straight") ||
            ContainsCaseInsensitive(entry.name, "Ittsu") ||
            ContainsCaseInsensitive(entry.name, "Ikkitsuukan")) {
            return true;
        }
    }
    return false;
}

bool IsYakuhaiTile(int t34, int seat_wind, int round_wind) {
    if (IsDragonTile(t34)) return true;
    if (IsWindTile(t34)) {
        const int w = TileNumber(t34);
        return w == seat_wind || w == round_wind;
    }
    return false;
}

int CountTotalTiles(const std::array<int, kNumTileTypes>& counts) {
    int total = 0;
    for (int c : counts) total += c;
    return total;
}

std::pair<int, int> CountUpperAndRedDora(const std::vector<TileInstance>& hand,
                                         const std::vector<Meld>& melds,
                                         const std::array<int, kNumTileTypes>& dora_table,
                                         bool red_dora_enabled) {
    int upper = 0;
    int red5 = 0;
    for (const auto& t : hand) {
        if (IsValidTile34(t.tile34)) {
            upper += dora_table[t.tile34];
        }
        if (red_dora_enabled && t.is_red5) {
            ++red5;
        }
    }
    for (const auto& m : melds) {
        for (const auto& t : m.tiles) {
            if (IsValidTile34(t.tile34)) {
                upper += dora_table[t.tile34];
            }
            if (red_dora_enabled && t.is_red5) {
                ++red5;
            }
        }
    }
    return {upper, red5};
}

int PopCount9(uint16_t mask) {
    int count = 0;
    for (int i = 0; i < 9; ++i) {
        if ((mask & (1u << i)) != 0) ++count;
    }
    return count;
}

const char* SuitLetter(int suit) {
    switch (suit) {
        case 0: return "m";
        case 1: return "p";
        case 2: return "s";
        default: return "z";
    }
}

IttsuShantenResult FindBestIttsu(const std::array<int, kNumTileTypes>& counts,
                                 const std::vector<Meld>& melds,
                                 const std::array<int, kNumTileTypes>& visible_counts) {
    IttsuShantenResult best;
    bool found_alive = false;
    int best_owned = -1;

    for (int suit = 0; suit < 3; ++suit) {
        IttsuShantenResult cur = CalcIttsuShanten(counts, melds, suit, visible_counts);
        if (cur.dead_suit) {
            if (!found_alive && best.suit == -1) {
                best = cur;
            }
            continue;
        }
        const int owned = PopCount9(cur.owned_mask_9bit);
        if (!found_alive || cur.shanten < best.shanten ||
            (cur.shanten == best.shanten && owned > best_owned)) {
            best = cur;
            best_owned = owned;
            found_alive = true;
        }
    }

    if (!found_alive) {
        best.dead_suit = true;
        best.shanten = kImpossibleShanten;
    }
    return best;
}

std::pair<int, int> FindBestFlush(const std::array<int, kNumTileTypes>& counts,
                                  const std::vector<Meld>& melds,
                                  bool pure_chinitsu) {
    int best_suit = -1;
    int best_shanten = kImpossibleShanten;
    for (int suit = 0; suit < 3; ++suit) {
        const int sh = CalcFlushShanten(counts, melds, suit, pure_chinitsu);
        if (sh < best_shanten) {
            best_shanten = sh;
            best_suit = suit;
        }
    }
    return {best_suit, best_shanten};
}

std::string FormatIttsuGoalNote(const IttsuShantenResult& ittsu) {
    if (ittsu.dead_suit || ittsu.suit < 0 || ittsu.suit > 2) {
        return "Full Straight dead across all suits — playing Win Fast";
    }
    const char* sname = SuitName(ittsu.suit);
    const char* slet = SuitLetter(ittsu.suit);
    std::string have;
    std::string need;
    for (int i = 0; i < 9; ++i) {
        const bool owned = (ittsu.owned_mask_9bit & (1u << i)) != 0;
        const bool missing = (ittsu.missing_mask_9bit & (1u << i)) != 0;
        if (owned) {
            have += static_cast<char>('1' + i);
        }
        if (missing) {
            if (!need.empty()) need += ", ";
            need += static_cast<char>('1' + i);
            need += slet;
        }
    }
    if (need.empty()) {
        return std::string("Target ") + sname + " (" + slet + "): have all 1-9" + slet + "!";
    }
    return std::string("Target ") + sname + " (" + slet + "): have " +
           (have.empty() ? "none" : have) + ", need " + need;
}

bool IsSujiAgainst(int tile34, const std::array<bool, kNumTileTypes>& genbutsu) {
    if (!IsSuitTile(tile34)) return false;
    const int base = TileSuit(tile34) * 9;
    const int r = TileNumber(tile34);
    switch (r) {
        case 0: return genbutsu[base + 3];                       // 1 <- 4
        case 1: return genbutsu[base + 4];                       // 2 <- 5
        case 2: return genbutsu[base + 5];                       // 3 <- 6
        case 3: return genbutsu[base + 0] && genbutsu[base + 6]; // 4 <- 1 & 7
        case 4: return genbutsu[base + 1] && genbutsu[base + 7]; // 5 <- 2 & 8
        case 5: return genbutsu[base + 2] && genbutsu[base + 8]; // 6 <- 3 & 9
        case 6: return genbutsu[base + 3];                       // 7 <- 4
        case 7: return genbutsu[base + 4];                       // 8 <- 5
        case 8: return genbutsu[base + 5];                       // 9 <- 6
        default: return false;
    }
}

bool IsIttsuSegmentMeld(const Meld& m, int suit) {
    if (m.type != MeldType::Chi) return false;
    if (!IsSuitTile(m.base_tile34)) return false;
    if (TileSuit(m.base_tile34) != suit) return false;
    const int r = TileNumber(m.base_tile34);
    return r == 0 || r == 3 || r == 6;
}

int CountNonIttsuMelds(const std::vector<Meld>& melds, int suit) {
    int count = 0;
    for (const auto& m : melds) {
        if (!IsIttsuSegmentMeld(m, suit)) {
            ++count;
        }
    }
    return count;
}

bool HasYakuhaiMeld(const std::vector<Meld>& melds, int seat_wind, int round_wind) {
    for (const auto& m : melds) {
        if (m.type == MeldType::Chi) continue;
        if (IsValidTile34(m.base_tile34) && IsYakuhaiTile(m.base_tile34, seat_wind, round_wind)) {
            return true;
        }
    }
    return false;
}

bool HasYakuhaiPotential(const std::array<int, kNumTileTypes>& counts,
                         const std::vector<Meld>& melds,
                         int seat_wind,
                         int round_wind,
                         const std::array<int, kNumTileTypes>& remaining_live) {
    if (HasYakuhaiMeld(melds, seat_wind, round_wind)) return true;
    for (int t = 27; t < kNumTileTypes; ++t) {
        if (!IsYakuhaiTile(t, seat_wind, round_wind)) continue;
        if (counts[t] >= 3) return true;
        if (counts[t] == 2 && remaining_live[t] >= 1) return true;
    }
    return false;
}

bool HasExistingOpenYaku(const std::vector<Meld>& melds, int seat_wind, int round_wind) {
    if (HasYakuhaiMeld(melds, seat_wind, round_wind)) return true;
    for (int suit = 0; suit < 3; ++suit) {
        uint8_t seg_mask = 0;
        for (const auto& m : melds) {
            if (IsIttsuSegmentMeld(m, suit)) {
                seg_mask = static_cast<uint8_t>(seg_mask | (1u << (TileNumber(m.base_tile34) / 3)));
            }
        }
        if (seg_mask == 0x07) return true;
    }
    return false;
}

bool CanBeTanyao(const std::array<int, kNumTileTypes>& counts,
                 const std::vector<Meld>& melds) {
    for (const auto& m : melds) {
        for (const auto& t : m.tiles) {
            if (!IsSimple(t.tile34)) return false;
        }
    }
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (counts[t] > 0 && !IsSimple(t)) return false;
    }
    return true;
}

bool AllMeldsSimple(const std::vector<Meld>& melds) {
    for (const auto& m : melds) {
        for (const auto& t : m.tiles) {
            if (!IsSimple(t.tile34)) return false;
        }
    }
    return true;
}

int CountNonSimpleTiles(const std::array<int, kNumTileTypes>& counts) {
    int total = 0;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (!IsSimple(t)) total += counts[t];
    }
    return total;
}

int CountValidYakuLiveWaits(const TenpaiInfo& tenpai, int min_han) {
    int total = 0;
    for (const auto& w : tenpai.waits) {
        const bool ron_ok = w.ron_eval.valid && w.ron_eval.total_han >= min_han;
        const bool tsumo_ok = w.tsumo_eval.valid && w.tsumo_eval.total_han >= min_han;
        if (ron_ok || tsumo_ok) {
            total += w.live_count;
        }
    }
    return total;
}

bool HasOpenTenpaiYaku(const TenpaiInfo& tenpai, int min_han) {
    return CountValidYakuLiveWaits(tenpai, min_han) > 0;
}

int CountTriplets(const std::array<int, kNumTileTypes>& counts,
                  const std::vector<Meld>& melds) {
    int count = 0;
    for (const auto& m : melds) {
        if (m.type != MeldType::Chi) ++count;
    }
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (counts[t] >= 3) ++count;
    }
    return count;
}

bool HasChiMeld(const std::vector<Meld>& melds) {
    for (const auto& m : melds) {
        if (m.type == MeldType::Chi) return true;
    }
    return false;
}

int CalcToitoiShanten(const std::array<int, kNumTileTypes>& counts,
                      const std::vector<Meld>& melds) {
    if (HasChiMeld(melds)) return kImpossibleShanten;
    int triplets = static_cast<int>(melds.size());
    int pairs = 0;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (counts[t] >= 3) {
            ++triplets;
        } else if (counts[t] == 2) {
            ++pairs;
        }
    }
    const int capped_pairs = std::min(pairs, std::max(0, 5 - triplets));
    return 8 - 2 * triplets - capped_pairs;
}

int EffectivePlayShanten(const ShantenResult& sh) {
    int eff = sh.standard;
    if (sh.chiitoitsu <= 2 && sh.chiitoitsu < eff) {
        eff = sh.chiitoitsu;
    }
    if (sh.kokushi <= 3 && sh.kokushi < eff) {
        eff = sh.kokushi;
    }
    return eff;
}

int CalcStandardUkeireCount(const std::array<int, kNumTileTypes>& counts,
                            int open_melds,
                            const std::array<int, kNumTileTypes>& remaining_live,
                            int base_std_shanten) {
    int total = 0;
    auto tmp = counts;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (remaining_live[t] <= 0 || tmp[t] >= 4) continue;
        ++tmp[t];
        if (CalcStandardShanten(tmp, open_melds) < base_std_shanten) {
            total += remaining_live[t];
        }
        --tmp[t];
    }
    return total;
}

// Higher value = more valuable to KEEP (0..48, always < 1 live ukeire = 80).
double TileKeepValue(int t34,
                     const std::array<int, kNumTileTypes>& after_counts,
                     int seat_wind,
                     int round_wind) {
    if (!IsValidTile34(t34)) return 0.0;
    if (IsHonorTile(t34)) {
        double v = IsYakuhaiTile(t34, seat_wind, round_wind) ? 10.0 : 2.0;
        if (after_counts[t34] >= 1) v += 16.0;
        return v;
    }
    const int base = TileSuit(t34) * 9;
    const int r = TileNumber(t34);
    static constexpr double kRankVal[9] = {
        6.0, 12.0, 18.0, 22.0, 22.0, 22.0, 18.0, 12.0, 6.0
    };
    double v = kRankVal[r];
    if (after_counts[t34] >= 1) v += 12.0;
    if (r >= 1 && after_counts[base + r - 1] > 0) v += 10.0;
    if (r <= 7 && after_counts[base + r + 1] > 0) v += 10.0;
    if (r >= 2 && after_counts[base + r - 2] > 0) v += 4.0;
    if (r <= 6 && after_counts[base + r + 2] > 0) v += 4.0;
    return std::min(v, 48.0);
}

int CountMeldSuits(const std::vector<Meld>& melds) {
    uint8_t mask = 0;
    for (const auto& m : melds) {
        if (IsSuitTile(m.base_tile34)) {
            mask = static_cast<uint8_t>(mask | (1u << TileSuit(m.base_tile34)));
        }
    }
    return ((mask & 1u) ? 1 : 0) + ((mask & 2u) ? 1 : 0) + ((mask & 4u) ? 1 : 0);
}

WinContext BuildWinContext(const GameState& state,
                           bool is_tsumo,
                           bool is_riichi,
                           int upper_dora_count,
                           int red5_count) {
    const PlayerState& human = state.Human();
    WinContext ctx;
    ctx.is_tsumo = is_tsumo;
    ctx.is_riichi = is_riichi;
    ctx.is_double_riichi = is_riichi && human.IsDoubleRiichi();
    ctx.is_ippatsu = is_riichi && human.IsIppatsu();
    ctx.is_dealer = (state.human_seat == state.dealer_seat);
    ctx.seat_wind = human.seat_wind;
    ctx.round_wind = state.round_wind;
    ctx.dora_count = upper_dora_count;
    ctx.red5_count = red5_count;
    ctx.kuitan_enabled = state.kuitan_enabled;
    ctx.min_han = state.min_han;
    ctx.honba = state.honba;
    return ctx;
}

// Given a post-call hand (3k+2 tiles left to discard from), finds the best
// shanten, best ittsu shanten in `target_suit`, and best flush shanten after one discard.
struct PostCallMetrics {
    int shanten_after = kImpossibleShanten;
    int ittsu_after_best = kImpossibleShanten;
    int ittsu_after_suit = kImpossibleShanten;
    bool ittsu_suit_dead = true;
    int honitsu_after = kImpossibleShanten;
    int chinitsu_after = kImpossibleShanten;
    bool tanyao_after_possible = false;
    int tanyao_shanten_after = kImpossibleShanten;
};

PostCallMetrics EvaluatePostCallAfterDiscard(const std::array<int, kNumTileTypes>& post_call_counts,
                                             const std::vector<Meld>& post_call_melds,
                                             int target_suit,
                                             const std::array<int, kNumTileTypes>& visible_counts) {
    PostCallMetrics metrics;
    const int open_melds = static_cast<int>(post_call_melds.size());
    std::array<int, kNumTileTypes> tmp = post_call_counts;

    for (int d = 0; d < kNumTileTypes; ++d) {
        if (tmp[d] <= 0) continue;
        --tmp[d];

        const int sh = CalcShanten(tmp, open_melds).overall;
        if (sh < metrics.shanten_after) {
            metrics.shanten_after = sh;
        }
        const IttsuShantenResult bi = FindBestIttsu(tmp, post_call_melds, visible_counts);
        if (!bi.dead_suit && bi.shanten < metrics.ittsu_after_best) {
            metrics.ittsu_after_best = bi.shanten;
        }
        if (target_suit >= 0 && target_suit < 3) {
            const IttsuShantenResult si = CalcIttsuShanten(tmp, post_call_melds, target_suit, visible_counts);
            if (!si.dead_suit) {
                metrics.ittsu_suit_dead = false;
                if (si.shanten < metrics.ittsu_after_suit) {
                    metrics.ittsu_after_suit = si.shanten;
                }
            }
        }
        const int hon = FindBestFlush(tmp, post_call_melds, false).second;
        if (hon < metrics.honitsu_after) metrics.honitsu_after = hon;
        const int chi = FindBestFlush(tmp, post_call_melds, true).second;
        if (chi < metrics.chinitsu_after) metrics.chinitsu_after = chi;
        if (CanBeTanyao(tmp, post_call_melds)) {
            metrics.tanyao_after_possible = true;
            if (sh < metrics.tanyao_shanten_after) {
                metrics.tanyao_shanten_after = sh;
            }
        }

        ++tmp[d];
    }
    return metrics;
}

std::string FormatPoints(int pts) {
    return std::to_string(pts) + " pts";
}

std::string FormatFromReady(int shanten) {
    if (shanten <= 0) return "ready";
    return std::to_string(shanten) + " from ready";
}

std::string FormatGoodDraws(int count) {
    return std::to_string(count) + (count == 1 ? " good draw" : " good draws");
}

std::string BuildDiscardReason(ObjectiveMode effective_goal,
                               const DiscardCandidate& cand,
                               int ittsu_ukeire,
                               bool any_riichi_opponent,
                               bool ittsu_dead_fallback,
                               bool is_open_hand,
                               int min_han) {
    std::ostringstream oss;
    if (cand.shanten.overall == 0) {
        if (cand.recommend_riichi) {
            oss << "Riichi! " << cand.tenpai.total_live_waits << " live wait";
            if (cand.tenpai.total_live_waits != 1) oss << "s";
            if (cand.tenpai.hits_haneman) {
                oss << " (Haneman!)";
            } else if (cand.tenpai.hits_mangan) {
                oss << " (Mangan!)";
            }
        } else if (cand.tenpai.is_furiten) {
            oss << "Tenpai (FURITEN), " << cand.tenpai.total_live_waits << " waits";
        } else {
            oss << "Tenpai, " << cand.tenpai.total_live_waits << " live wait";
            if (cand.tenpai.total_live_waits != 1) oss << "s";
            if (cand.tenpai.has_yaku_without_riichi) {
                oss << " (yaku OK)";
            } else if (is_open_hand && !HasOpenTenpaiYaku(cand.tenpai, min_han)) {
                oss << " (NO YAKU!)";
            } else {
                oss << " (needs Riichi)";
            }
        }
    } else if (effective_goal == ObjectiveMode::FullStraight && !ittsu_dead_fallback) {
        if (cand.best_ittsu.dead_suit) {
            oss << "Kills Full Straight";
        } else {
            oss << "Ittsu " << FormatFromReady(cand.best_ittsu.shanten);
            if (ittsu_ukeire > 0) {
                oss << ", " << ittsu_ukeire << (ittsu_ukeire == 1 ? " ittsu draw" : " ittsu draws");
            }
        }
    } else if (effective_goal == ObjectiveMode::Haneman) {
        oss << FormatFromReady(cand.shanten.overall) << ", " << cand.dora_kept << " dora";
        if (cand.best_chinitsu_shanten <= 3) {
            oss << ", Chinitsu " << FormatFromReady(cand.best_chinitsu_shanten);
        } else if (cand.best_honitsu_shanten <= 3) {
            oss << ", Honitsu " << FormatFromReady(cand.best_honitsu_shanten);
        }
    } else if (effective_goal == ObjectiveMode::Mangan) {
        oss << FormatFromReady(cand.shanten.overall) << ", " << cand.dora_kept << " dora, "
            << FormatGoodDraws(cand.ukeire_count);
        if (cand.best_honitsu_shanten <= 2) {
            oss << " (Honitsu " << FormatFromReady(cand.best_honitsu_shanten) << ")";
        }
    } else {
        oss << FormatFromReady(cand.shanten.overall) << ", " << FormatGoodDraws(cand.ukeire_count);
        if (cand.dora_kept > 0) {
            oss << ", keeps " << cand.dora_kept << " dora";
        }
    }

    if (any_riichi_opponent && !cand.safety.reason.empty()) {
        oss << " | " << cand.safety.reason;
    }
    return oss.str();
}

} // namespace

const char* DangerLevelName(DangerLevel lvl) {
    switch (lvl) {
        case DangerLevel::Safe:   return "Safe";
        case DangerLevel::Low:    return "Low";
        case DangerLevel::Medium: return "Med";
        case DangerLevel::High:   return "High";
    }
    return "Safe";
}

SafetyInfo EvaluateSafety(int tile34, const GameState& state) {
    SafetyInfo out;
    if (!IsValidTile34(tile34)) {
        out.level = DangerLevel::High;
        out.genbutsu_all = false;
        out.any_riichi_opponent = false;
        out.score = 0;
        out.reason = "Invalid tile";
        return out;
    }

    std::vector<int> riichi_seats;
    riichi_seats.reserve(3);
    for (int seat = 0; seat < 4; ++seat) {
        if (seat == state.human_seat) continue;
        if (state.players[seat].IsRiichi()) {
            riichi_seats.push_back(seat);
        }
    }

    if (riichi_seats.empty()) {
        out.level = DangerLevel::Safe;
        out.genbutsu_all = true;
        out.any_riichi_opponent = false;
        out.score = 100;
        out.reason = "No Riichi";
        return out;
    }

    out.any_riichi_opponent = true;
    const auto dora_table = ComputeDoraTable(state.dora_indicators);
    const auto visible = ComputeVisibleCounts(state);
    int own_hand_count = 0;
    if (state.human_seat >= 0 && state.human_seat < 4) {
        for (const auto& t : state.Human().hand) {
            if (t.tile34 == tile34) ++own_hand_count;
        }
    }
    const int vis_out = std::max(0, visible[tile34] - own_hand_count);
    const bool is_dora = dora_table[tile34] > 0;
    const bool is_honor = IsHonorTile(tile34);
    const bool is_terminal = IsTerminal(tile34);
    const int rank = IsSuitTile(tile34) ? TileNumber(tile34) : -1;

    bool all_genbutsu = true;
    DangerLevel worst_level = DangerLevel::Safe;
    int worst_score = 100;
    std::string worst_reason;
    std::string first_genbutsu_wind;

    for (int seat : riichi_seats) {
        const PlayerState& opp = state.players[seat];
        const char* wind = WindShortName(opp.seat_wind);

        std::array<bool, kNumTileTypes> genbutsu{};
        for (const auto& d : opp.discards) {
            if (IsValidTile34(d.tile34)) {
                genbutsu[d.tile34] = true;
            }
        }

        DangerLevel opp_level = DangerLevel::Safe;
        int opp_score = 100;
        std::string opp_reason;

        if (genbutsu[tile34]) {
            opp_level = DangerLevel::Safe;
            opp_score = 100;
            opp_reason = std::string("Genbutsu vs ") + wind;
            if (first_genbutsu_wind.empty()) first_genbutsu_wind = wind;
        } else {
            all_genbutsu = false;
            const bool is_suji = IsSujiAgainst(tile34, genbutsu);

            if (is_dora) {
                opp_level = DangerLevel::High;
                opp_score = is_suji ? 22 : (is_terminal ? 20 : 10);
                opp_reason = "Dora vs Riichi!";
            } else if (is_honor && vis_out >= 3) {
                opp_level = DangerLevel::Low;
                opp_score = 88;
                opp_reason = "3 visible (honor)";
            } else if (is_suji) {
                opp_level = DangerLevel::Low;
                opp_score = is_terminal ? 80 : 72;
                opp_reason = std::string("Suji vs ") + wind;
            } else if (is_honor && vis_out >= 2) {
                opp_level = DangerLevel::Low;
                opp_score = 68;
                opp_reason = "2 visible honor";
            } else if (vis_out >= 3) {
                opp_level = DangerLevel::Low;
                opp_score = 70;
                opp_reason = "3 visible";
            } else if (is_terminal) {
                opp_level = DangerLevel::Medium;
                opp_score = 52;
                opp_reason = "Terminal vs Riichi";
            } else if (is_honor) {
                opp_level = DangerLevel::Medium;
                opp_score = (vis_out == 1) ? 55 : 42;
                opp_reason = "Live honor vs Riichi";
            } else if (rank >= 3 && rank <= 5) {
                opp_level = DangerLevel::High;
                opp_score = 28;
                opp_reason = "Live central vs Riichi";
            } else {
                opp_level = DangerLevel::Medium;
                opp_score = 40;
                opp_reason = "Live tile vs Riichi";
            }
        }

        if (static_cast<int>(opp_level) > static_cast<int>(worst_level) ||
            (opp_level == worst_level && opp_score < worst_score)) {
            worst_level = opp_level;
            worst_score = opp_score;
            worst_reason = opp_reason;
        }
    }

    out.genbutsu_all = all_genbutsu;
    out.level = worst_level;
    out.score = worst_score;
    if (all_genbutsu) {
        out.reason = (riichi_seats.size() == 1)
                         ? (std::string("Genbutsu vs ") + first_genbutsu_wind)
                         : "Genbutsu vs all";
    } else {
        out.reason = worst_reason;
    }
    return out;
}

ObjectiveMode ResolveEffectiveGoal(ObjectiveMode requested_mode,
                                   const GameState& state,
                                   const CompletionFlags& completion) {
    if (requested_mode != ObjectiveMode::Auto) {
        return requested_mode;
    }
    if (state.human_seat < 0 || state.human_seat >= 4) {
        return ObjectiveMode::WinFast;
    }

    const PlayerState& human = state.Human();
    const auto counts = BuildCounts34(human.hand);
    const auto visible = ComputeVisibleCounts(state);
    const auto dora_table = ComputeDoraTable(state.dora_indicators);

    const IttsuShantenResult best_ittsu = FindBestIttsu(counts, human.melds, visible);
    const int best_honitsu = FindBestFlush(counts, human.melds, false).second;
    const int best_chinitsu = FindBestFlush(counts, human.melds, true).second;
    const auto [upper_dora, red5] = CountUpperAndRedDora(
        human.hand, human.melds, dora_table, state.red_dora_enabled);
    const int dora_in_hand = upper_dora + red5;

    if (completion.need_full_straight && best_ittsu.shanten <= 3 && !best_ittsu.dead_suit) {
        return ObjectiveMode::FullStraight;
    }
    if (completion.need_1_haneman &&
        (dora_in_hand >= 3 || best_chinitsu <= 3 || (best_honitsu <= 2 && dora_in_hand >= 2))) {
        return ObjectiveMode::Haneman;
    }
    if (completion.need_5_mangan && (dora_in_hand >= 2 || best_honitsu <= 2)) {
        return ObjectiveMode::Mangan;
    }
    if (completion.need_riichi_ippatsu && human.IsClosed()) {
        return ObjectiveMode::RiichiIppatsu;
    }
    return ObjectiveMode::WinFast;
}

AdviceResult EvaluateGameState(const GameState& state,
                               ObjectiveMode requested_goal,
                               const CompletionFlags& completion) {
    AdviceResult result;
    result.requested_goal = requested_goal;

    if (!state.active || state.human_seat < 0 || state.human_seat >= 4) {
        result.valid = false;
        return result;
    }

    if (state.IsDealingOrPreDeal()) {
        result.valid = true;
        result.primary_action = ActionKind::Wait;
        result.primary_title = "DEALING...";
        result.primary_subtitle = "Waiting for deal to finish...";
        return result;
    }

    if (state.IsRoundOver()) {
        result.valid = true;
        result.primary_action = ActionKind::Wait;
        result.primary_title = "ROUND OVER";
        result.primary_subtitle = "Waiting for next hand...";
        return result;
    }

    if (state.IsMatchOver()) {
        result.valid = true;
        result.primary_action = ActionKind::Wait;
        result.primary_title = "MATCH OVER";
        result.primary_subtitle = "Waiting for next match...";
        return result;
    }

    if (state.Human().hand.empty()) {
        result.valid = false;
        return result;
    }

    const PlayerState& human = state.Human();
    const auto counts = BuildCounts34(human.hand);
    const int open_melds = human.OpenMeldCount();
    const auto visible = ComputeVisibleCounts(state);
    const auto remaining_live = ComputeRemainingLive(state);
    const auto dora_table = ComputeDoraTable(state.dora_indicators);
    const auto [upper_dora_in_hand, red5_in_hand] = CountUpperAndRedDora(
        human.hand, human.melds, dora_table, state.red_dora_enabled);
    const int dora_in_hand = upper_dora_in_hand + red5_in_hand;

    result.valid = true;
    result.effective_goal = ResolveEffectiveGoal(requested_goal, state, completion);
    result.current_shanten = CalcShanten(counts, open_melds);
    result.best_ittsu = FindBestIttsu(counts, human.melds, visible);
    const auto best_honitsu = FindBestFlush(counts, human.melds, false);
    const auto best_chinitsu = FindBestFlush(counts, human.melds, true);
    result.best_honitsu_suit = best_honitsu.first;
    result.best_honitsu_shanten = best_honitsu.second;
    result.best_chinitsu_suit = best_chinitsu.first;
    result.best_chinitsu_shanten = best_chinitsu.second;
    result.dora_in_hand = dora_in_hand;

    for (int seat = 0; seat < 4; ++seat) {
        if (seat != state.human_seat && state.players[seat].IsRiichi()) {
            result.any_riichi_opponent = true;
            break;
        }
    }

    int max_opp_score = -2147483647;
    bool found_opp = false;
    for (int seat = 0; seat < 4; ++seat) {
        if (seat != state.human_seat) {
            max_opp_score = std::max(max_opp_score, state.players[seat].score);
            found_opp = true;
        }
    }
    if (!found_opp) {
        max_opp_score = human.score;
    }
    const bool trailing_in_kyoku4 = (state.kyoku == 3 && human.score < max_opp_score);
    const bool big_lead = (human.score >= max_opp_score + 8000);
    const bool is_dealer = (state.human_seat == state.dealer_seat);

    switch (result.effective_goal) {
        case ObjectiveMode::FullStraight:
            result.goal_note = FormatIttsuGoalNote(result.best_ittsu);
            break;
        case ObjectiveMode::Mangan:
            result.goal_note = "Target 5+ han (Mangan) — " + std::to_string(dora_in_hand) + " dora";
            break;
        case ObjectiveMode::Haneman:
            result.goal_note = "Target 6+ han (Haneman) — " + std::to_string(dora_in_hand) + " dora";
            break;
        case ObjectiveMode::RiichiIppatsu:
            result.goal_note = human.IsRiichi()
                                   ? "Already in Riichi — waiting!"
                                   : "Stay closed, declare Riichi on tenpai";
            break;
        case ObjectiveMode::WinFast:
        case ObjectiveMode::Auto:
        default:
            result.goal_note = (state.min_han >= 2)
                                   ? "2-han min (5+ Honba) - C++ advisor"
                                   : "Fastest valid win";
            break;
    }

    const bool ittsu_dead_fallback =
        (result.effective_goal == ObjectiveMode::FullStraight && result.best_ittsu.dead_suit);
    const ObjectiveMode scoring_goal =
        ittsu_dead_fallback ? ObjectiveMode::WinFast : result.effective_goal;

    // -----------------------------------------------------------------------
    // CALL PROMPT (turn_mode == 1)
    // -----------------------------------------------------------------------
    if (human.turn_mode == 1) {
        const int disc_t34 = state.last_discard.tile34;
        const int disc_upper_dora = IsValidTile34(disc_t34) ? dora_table[disc_t34] : 0;
        const int disc_red5 = (state.red_dora_enabled && state.last_discard.is_red5) ? 1 : 0;
        const bool have_open_yaku = HasExistingOpenYaku(human.melds, human.seat_wind, state.round_wind);
        const bool have_yakuhai_pot = HasYakuhaiPotential(
            counts, human.melds, human.seat_wind, state.round_wind, remaining_live);

        // 1. RON
        if ((human.available_actions & ActionMask::kRon) != 0 && IsValidTile34(disc_t34)) {
            auto win_counts = counts;
            ++win_counts[disc_t34];
            YakuResult eval;
            if (CountTotalTiles(win_counts) == 14 - 3 * open_melds) {
                const WinContext ron_ctx = BuildWinContext(
                    state, false, human.IsRiichi(),
                    upper_dora_in_hand + disc_upper_dora,
                    red5_in_hand + disc_red5);
                eval = EvaluateWinHand(win_counts, human.melds, disc_t34, ron_ctx);
            }
            result.win_hand_eval = eval;

            CallAdvice ron;
            ron.action_mask = ActionMask::kRon;
            ron.label = "CALL RON!";
            ron.win_eval = eval;
            ron.shanten_after = -1;
            ron.goal_shanten_after = -1;

            if (!eval.valid) {
                ron.recommended = (scoring_goal == ObjectiveMode::WinFast);
                ron.reason = "Call Ron (verify situational yaku)";
            } else if (scoring_goal == ObjectiveMode::FullStraight) {
                if (HasFullStraightYaku(eval)) {
                    ron.recommended = true;
                    ron.reason = "Completes Full Straight (" + FormatPoints(eval.ron_points) + ")!";
                } else {
                    ron.recommended = false;
                    result.is_warning = true;
                    ron.reason = "WARNING: No Full Straight — " + std::to_string(eval.total_han) +
                                 " han (" + FormatPoints(eval.ron_points) + ")";
                }
            } else if (scoring_goal == ObjectiveMode::Mangan) {
                if (eval.tier >= LimitTier::Mangan) {
                    ron.recommended = true;
                    ron.reason = std::string("Hits ") + LimitTierName(eval.tier) +
                                 " (" + FormatPoints(eval.ron_points) + ")!";
                } else {
                    ron.recommended = false;
                    result.is_warning = true;
                    ron.reason = "WARNING: Below Mangan (" + std::to_string(eval.total_han) +
                                 " han, " + FormatPoints(eval.ron_points) + ")";
                }
            } else if (scoring_goal == ObjectiveMode::Haneman) {
                if (eval.tier >= LimitTier::Haneman) {
                    ron.recommended = true;
                    ron.reason = std::string("Hits ") + LimitTierName(eval.tier) +
                                 " (" + FormatPoints(eval.ron_points) + ")!";
                } else {
                    ron.recommended = false;
                    result.is_warning = true;
                    ron.reason = "WARNING: Below Haneman (" + std::to_string(eval.total_han) +
                                 " han, " + FormatPoints(eval.ron_points) + ")";
                }
            } else {
                ron.recommended = true;
                ron.reason = std::to_string(eval.total_han) + " han " +
                             std::to_string(eval.fu) + " fu (" + FormatPoints(eval.ron_points) + ")";
            }
            result.call_options.push_back(std::move(ron));
        }

        // 2. CHI
        if ((human.available_actions & ActionMask::kChi) != 0 && IsSuitTile(disc_t34)) {
            const int suit = TileSuit(disc_t34);
            const int base = suit * 9;
            const int r = TileNumber(disc_t34);
            const IttsuShantenResult cur_suit_ittsu =
                CalcIttsuShanten(counts, human.melds, suit, visible);

            for (int start = r - 2; start <= r; ++start) {
                if (start < 0 || start > 6) continue;
                std::vector<int> consume;
                consume.reserve(2);
                bool can_form = true;
                for (int k = 0; k < 3; ++k) {
                    const int t = base + start + k;
                    if (t == disc_t34) continue;
                    if (counts[t] <= 0) {
                        can_form = false;
                        break;
                    }
                    consume.push_back(t);
                }
                if (!can_form || consume.size() != 2) continue;

                auto after_counts = counts;
                --after_counts[consume[0]];
                --after_counts[consume[1]];

                Meld chi_meld;
                chi_meld.type = MeldType::Chi;
                chi_meld.is_open = true;
                chi_meld.base_tile34 = base + start;
                for (int k = 0; k < 3; ++k) {
                    TileInstance ti;
                    ti.tile34 = base + start + k;
                    chi_meld.tiles.push_back(ti);
                }
                auto after_melds = human.melds;
                after_melds.push_back(std::move(chi_meld));

                const PostCallMetrics m = EvaluatePostCallAfterDiscard(
                    after_counts, after_melds, suit, visible);
                const int chi_dora = dora_in_hand + disc_upper_dora + disc_red5;
                const bool is_aligned_ittsu = (start == 0 || start == 3 || start == 6);

                CallAdvice chi;
                chi.action_mask = ActionMask::kChi;
                chi.consume_hand_tiles34 = consume;
                chi.label = std::string("CALL CHI ") +
                            Tile34ToShortName(base + start) + "-" +
                            Tile34ToShortName(base + start + 1) + "-" +
                            Tile34ToShortName(base + start + 2);
                chi.shanten_after = m.shanten_after;
                chi.goal_shanten_after = (scoring_goal == ObjectiveMode::FullStraight)
                                             ? m.ittsu_after_suit
                                             : m.shanten_after;

                const bool min_han_blocks_single_yaku =
                    (state.min_han >= 2 && !have_open_yaku && !have_yakuhai_pot);

                if (scoring_goal == ObjectiveMode::RiichiIppatsu) {
                    chi.recommended = false;
                    chi.reason = "Breaks closed hand — Riichi impossible";
                } else if (scoring_goal == ObjectiveMode::FullStraight) {
                    const bool zero_non_ittsu_before =
                        (result.best_ittsu.suit >= 0 &&
                         CountNonIttsuMelds(human.melds, result.best_ittsu.suit) == 0);
                    const bool is_other_suit_4th_meld =
                        (suit != result.best_ittsu.suit &&
                         zero_non_ittsu_before &&
                         !result.best_ittsu.dead_suit &&
                         m.ittsu_after_best < result.best_ittsu.shanten &&
                         m.ittsu_after_best <= 2 &&
                         !(state.min_han >= 2 && !have_open_yaku));
                    if (is_other_suit_4th_meld) {
                        chi.recommended = true;
                        chi.reason = "Locks 4th meld for " +
                                     std::string(SuitName(result.best_ittsu.suit)) +
                                     " Full Straight";
                    } else if (!is_aligned_ittsu) {
                        chi.recommended = false;
                        chi.reason = "Misaligned Chi (not 123/456/789)";
                    } else if (cur_suit_ittsu.dead_suit || m.ittsu_suit_dead) {
                        chi.recommended = false;
                        chi.reason = "Suit dead for Full Straight";
                    } else if (m.ittsu_after_suit >= cur_suit_ittsu.shanten) {
                        chi.recommended = false;
                        chi.reason = "Does not improve Full Straight";
                    } else if (suit != result.best_ittsu.suit &&
                               m.ittsu_after_suit >= result.best_ittsu.shanten) {
                        chi.recommended = false;
                        chi.reason = "Worse than target " + std::string(SuitName(result.best_ittsu.suit));
                    } else if (state.min_han >= 2 && !have_open_yaku && !have_yakuhai_pot &&
                               m.honitsu_after > 2) {
                        chi.recommended = false;
                        chi.reason = "Open Ittsu is 1 han (2-han min!)";
                    } else {
                        chi.recommended = true;
                        chi.reason = "Locks " + std::string(Tile34ToShortName(base + start)) +
                                     "-" + Tile34ToShortName(base + start + 2) +
                                     " (Ittsu " + FormatFromReady(m.ittsu_after_suit) + ")";
                    }
                } else if (scoring_goal == ObjectiveMode::Mangan) {
                    const bool improves_value_shape =
                        (m.honitsu_after < best_honitsu.second) ||
                        (m.chinitsu_after < best_chinitsu.second) ||
                        (m.ittsu_after_best < result.best_ittsu.shanten);
                    const bool has_mangan_pot =
                        (chi_dora >= 2 || m.honitsu_after <= 2 || m.chinitsu_after <= 3);
                    if (improves_value_shape && has_mangan_pot && !min_han_blocks_single_yaku) {
                        chi.recommended = true;
                        chi.reason = "Speeds Mangan flush/straight path";
                    } else {
                        chi.recommended = false;
                        chi.reason = "Keep closed for Riichi + Ura-dora";
                    }
                } else if (scoring_goal == ObjectiveMode::Haneman) {
                    const bool improves_value_shape =
                        (m.chinitsu_after < best_chinitsu.second) ||
                        (m.honitsu_after < best_honitsu.second) ||
                        (m.ittsu_after_best < result.best_ittsu.shanten);
                    const bool has_haneman_pot =
                        (chi_dora >= 3 || m.chinitsu_after <= 2 ||
                         (m.honitsu_after <= 1 && chi_dora >= 2));
                    if (improves_value_shape && has_haneman_pot && !min_han_blocks_single_yaku) {
                        chi.recommended = true;
                        chi.reason = "Speeds Haneman flush/dora path";
                    } else {
                        chi.recommended = false;
                        chi.reason = "Keep closed for Riichi + Ura-dora";
                    }
                } else {
                    // WinFast
                    const bool tanyao_chi = state.kuitan_enabled &&
                                            m.tanyao_shanten_after <= 1 &&
                                            m.tanyao_shanten_after < result.current_shanten.overall;
                    const bool ittsu_chi = m.ittsu_after_best <= 1 &&
                                           m.ittsu_after_best < result.best_ittsu.shanten;
                    const bool honitsu_chi = m.honitsu_after <= 1 &&
                                             m.honitsu_after < best_honitsu.second;
                    const bool open_yaku_path =
                        have_open_yaku || tanyao_chi || ittsu_chi || honitsu_chi;
                    if (result.any_riichi_opponent) {
                        if (m.shanten_after >= 1) {
                            chi.recommended = false;
                            chi.reason = "Opponent Riichi — don't open non-tenpai";
                        } else if (open_yaku_path && !min_han_blocks_single_yaku &&
                                   (chi_dora >= 2 || trailing_in_kyoku4 ||
                                    (have_open_yaku && chi_dora >= 1))) {
                            chi.recommended = true;
                            chi.reason = "Tenpai Chi vs Riichi";
                        } else {
                            chi.recommended = false;
                            chi.reason = "Opponent Riichi — cheap open tenpai too risky";
                        }
                    } else if (open_yaku_path && m.shanten_after <= 1 &&
                        m.shanten_after < result.current_shanten.overall &&
                        !min_han_blocks_single_yaku) {
                        chi.recommended = true;
                        chi.reason = "Fast open yaku (" + FormatFromReady(m.shanten_after) + ")";
                    } else if (!open_yaku_path) {
                        chi.recommended = false;
                        chi.reason = "No open yaku path";
                    } else if (min_han_blocks_single_yaku) {
                        chi.recommended = false;
                        chi.reason = "2-han min — keep closed";
                    } else {
                        chi.recommended = false;
                        chi.reason = "Keep closed / low speed gain";
                    }
                }
                if ((scoring_goal == ObjectiveMode::Mangan ||
                     scoring_goal == ObjectiveMode::Haneman ||
                     (scoring_goal == ObjectiveMode::FullStraight &&
                      requested_goal != ObjectiveMode::FullStraight)) &&
                    result.any_riichi_opponent && m.shanten_after >= 2) {
                    chi.recommended = false;
                    chi.reason = "Opponent Riichi — too slow to open";
                }
                result.call_options.push_back(std::move(chi));
            }
        }

        // 3. PON
        if ((human.available_actions & ActionMask::kPon) != 0 &&
            IsValidTile34(disc_t34) && counts[disc_t34] >= 2) {
            auto after_counts = counts;
            after_counts[disc_t34] -= 2;

            Meld pon_meld;
            pon_meld.type = MeldType::Pon;
            pon_meld.is_open = true;
            pon_meld.base_tile34 = disc_t34;
            for (int k = 0; k < 3; ++k) {
                TileInstance ti;
                ti.tile34 = disc_t34;
                pon_meld.tiles.push_back(ti);
            }
            auto after_melds = human.melds;
            after_melds.push_back(std::move(pon_meld));

            const int target_suit = result.best_ittsu.suit;
            const PostCallMetrics m = EvaluatePostCallAfterDiscard(
                after_counts, after_melds, target_suit, visible);
            const bool is_yakuhai = IsYakuhaiTile(disc_t34, human.seat_wind, state.round_wind);
            const int pon_dora = dora_in_hand + disc_upper_dora + disc_red5;
            const int triplets_after = CountTriplets(after_counts, after_melds);
            const bool min_han_blocks =
                (state.min_han >= 2 && !is_yakuhai && !have_open_yaku);

            CallAdvice pon;
            pon.action_mask = ActionMask::kPon;
            pon.consume_hand_tiles34 = {disc_t34, disc_t34};
            pon.label = std::string("CALL PON ") + Tile34ToShortName(disc_t34);
            pon.shanten_after = m.shanten_after;
            pon.goal_shanten_after = (scoring_goal == ObjectiveMode::FullStraight)
                                         ? m.ittsu_after_suit
                                         : m.shanten_after;

            if (scoring_goal == ObjectiveMode::RiichiIppatsu) {
                pon.recommended = false;
                pon.reason = "Breaks closed hand — Riichi impossible";
            } else if (scoring_goal == ObjectiveMode::FullStraight) {
                const bool zero_non_ittsu_before =
                    (target_suit >= 0 && CountNonIttsuMelds(human.melds, target_suit) == 0);
                const bool preserves_target_suit =
                    !m.ittsu_suit_dead && m.ittsu_after_suit <= result.best_ittsu.shanten;
                bool breaks_needed_rank = false;
                if (IsSuitTile(disc_t34) && TileSuit(disc_t34) == target_suit) {
                    const int r = TileNumber(disc_t34);
                    const bool already_melded =
                        (result.best_ittsu.open_segments_mask & (1u << (r / 3))) != 0;
                    if (!already_melded && after_counts[disc_t34] == 0) {
                        breaks_needed_rank = true;
                    }
                }
                const bool improves_shape =
                    (m.ittsu_after_suit < result.best_ittsu.shanten) ||
                    (is_yakuhai && m.shanten_after < result.current_shanten.overall);
                const bool non_yakuhai_timing_ok =
                    is_yakuhai ||
                    m.ittsu_after_suit <= 2 ||
                    (m.ittsu_after_suit <= 3 && state.wall_remaining <= 45);
                const bool min_han_blocks_pon =
                    (!is_yakuhai && state.min_han >= 2 && !have_open_yaku);
                if (zero_non_ittsu_before && preserves_target_suit && !breaks_needed_rank &&
                    improves_shape && non_yakuhai_timing_ok && !min_han_blocks_pon) {
                    pon.recommended = true;
                    pon.reason = is_yakuhai
                                     ? "Yakuhai Pon - keeps Full Straight intact"
                                     : "Head/meld Pon - keeps Full Straight intact";
                } else if (!zero_non_ittsu_before) {
                    pon.recommended = false;
                    pon.reason = "Already has non-Ittsu meld";
                } else if (min_han_blocks_pon) {
                    pon.recommended = false;
                    pon.reason = "Open Ittsu is 1 han (2-han min!)";
                } else if (!non_yakuhai_timing_ok) {
                    pon.recommended = false;
                    pon.reason = "Too early for non-Yakuhai Pon on Full Straight";
                } else {
                    pon.recommended = false;
                    pon.reason = "Would jeopardize Full Straight";
                }
            } else if (scoring_goal == ObjectiveMode::Mangan) {
                if (!min_han_blocks &&
                    ((is_yakuhai && pon_dora >= 2) ||
                     (m.honitsu_after < best_honitsu.second && m.honitsu_after <= 2) ||
                     (m.chinitsu_after < best_chinitsu.second && m.chinitsu_after <= 3))) {
                    pon.recommended = true;
                    pon.reason = is_yakuhai ? "Yakuhai + Dora toward Mangan!" : "Speeds flush Mangan!";
                } else {
                    pon.recommended = false;
                    pon.reason = "Keep closed for Riichi + Ura-dora";
                }
            } else if (scoring_goal == ObjectiveMode::Haneman) {
                if (!min_han_blocks &&
                    ((m.chinitsu_after < best_chinitsu.second && m.chinitsu_after <= 2) ||
                     (m.honitsu_after < best_honitsu.second && m.honitsu_after <= 1 && pon_dora >= 2) ||
                     (is_yakuhai && pon_dora >= 3) ||
                     (triplets_after >= 3 && pon_dora >= 2))) {
                    pon.recommended = true;
                    pon.reason = (triplets_after >= 3)
                                     ? "Toitoi + Dora toward Haneman!"
                                     : "Strong Haneman Pon!";
                } else {
                    pon.recommended = false;
                    pon.reason = "Keep closed for Riichi + Ura-dora";
                }
            } else {
                // WinFast
                const bool tanyao_pon = state.kuitan_enabled && IsSimple(disc_t34) &&
                                        m.tanyao_shanten_after <= 1 &&
                                        m.tanyao_shanten_after < result.current_shanten.overall;
                const int toitoi_before = CalcToitoiShanten(counts, human.melds);
                int toitoi_after = kImpossibleShanten;
                if (!HasChiMeld(after_melds)) {
                    std::array<int, kNumTileTypes> tmp = after_counts;
                    for (int d = 0; d < kNumTileTypes; ++d) {
                        if (tmp[d] <= 0) continue;
                        --tmp[d];
                        const int ts = CalcToitoiShanten(tmp, after_melds);
                        if (ts < toitoi_after) toitoi_after = ts;
                        ++tmp[d];
                    }
                }
                const bool toitoi_pon =
                    !HasChiMeld(after_melds) &&
                    toitoi_after < toitoi_before &&
                    (toitoi_after <= 1 || (!human.IsClosed() && toitoi_after <= 2 && !have_open_yaku));
                const bool honitsu_pon =
                    m.honitsu_after <= 1 && m.honitsu_after < best_honitsu.second;
                if (result.any_riichi_opponent) {
                    const bool has_pon_yaku =
                        (is_yakuhai && !min_han_blocks) ||
                        (have_open_yaku && m.shanten_after < result.current_shanten.overall) ||
                        (tanyao_pon && !min_han_blocks) ||
                        toitoi_pon ||
                        honitsu_pon;
                    if (m.shanten_after == 0 && has_pon_yaku &&
                        (is_yakuhai || toitoi_pon || honitsu_pon || pon_dora >= 1 || trailing_in_kyoku4)) {
                        pon.recommended = true;
                        pon.reason = "Tenpai Pon vs Riichi";
                    } else if (m.shanten_after == 1 && is_yakuhai && !min_han_blocks &&
                               (pon_dora >= 2 || trailing_in_kyoku4)) {
                        pon.recommended = true;
                        pon.reason = "High-value Yakuhai Pon vs Riichi";
                    } else {
                        pon.recommended = false;
                        pon.reason = human.IsClosed()
                                         ? "Opponent Riichi — keep hand closed to defend"
                                         : "Opponent Riichi — defend";
                    }
                } else if (is_yakuhai && !min_han_blocks) {
                    pon.recommended = true;
                    pon.reason = "Locks Yakuhai (+1 han)";
                } else if (have_open_yaku && m.shanten_after < result.current_shanten.overall) {
                    pon.recommended = true;
                    pon.reason = "Speeds open hand (" + FormatFromReady(m.shanten_after) + ")";
                } else if (tanyao_pon && !min_han_blocks) {
                    pon.recommended = true;
                    pon.reason = "Open Tanyao speed (" + FormatFromReady(m.shanten_after) + ")";
                } else if (toitoi_pon) {
                    pon.recommended = true;
                    pon.reason = "Open Toitoi (" + FormatFromReady(toitoi_after) + ")";
                } else if (honitsu_pon) {
                    pon.recommended = true;
                    pon.reason = "Open Honitsu (" + FormatFromReady(m.honitsu_after) + ")";
                } else {
                    pon.recommended = false;
                    pon.reason = is_yakuhai ? "2-han min — watch yaku"
                                            : (human.IsClosed() ? "Keep closed for Riichi"
                                                                : "Pass — keep current shape");
                }
            }
            if ((scoring_goal == ObjectiveMode::Mangan ||
                 scoring_goal == ObjectiveMode::Haneman ||
                 (scoring_goal == ObjectiveMode::FullStraight &&
                  requested_goal != ObjectiveMode::FullStraight)) &&
                result.any_riichi_opponent && m.shanten_after >= 2) {
                pon.recommended = false;
                pon.reason = "Opponent Riichi — too slow to open";
            }
            result.call_options.push_back(std::move(pon));
        }

        // 4. DAIMINKAN
        if ((human.available_actions & ActionMask::kKan) != 0 &&
            IsValidTile34(disc_t34) && counts[disc_t34] >= 3) {
            CallAdvice kan;
            kan.action_mask = ActionMask::kKan;
            kan.consume_hand_tiles34 = {disc_t34, disc_t34, disc_t34};
            kan.label = std::string("CALL KAN ") + Tile34ToShortName(disc_t34);
            const bool need_extra_dora =
                (scoring_goal == ObjectiveMode::Mangan && dora_in_hand < 3) ||
                (scoring_goal == ObjectiveMode::Haneman && dora_in_hand < 4);
            if (result.any_riichi_opponent) {
                kan.recommended = false;
                kan.reason = "Pass Kan vs Riichi — avoid gifting dora";
            } else if (!human.IsClosed() && need_extra_dora && CountMeldSuits(human.melds) <= 1) {
                kan.recommended = true;
                kan.reason = "Open & chasing value — flip extra dora";
            } else {
                kan.recommended = false;
                kan.reason = "Default pass — avoid gifting dora/ura-dora";
            }
            result.call_options.push_back(std::move(kan));
        }

        // Choose best recommended call option (if any) using index so push_back cannot invalidate it
        int best_idx = -1;
        for (int i = 0; i < static_cast<int>(result.call_options.size()); ++i) {
            const auto& opt = result.call_options[static_cast<size_t>(i)];
            if (!opt.recommended) continue;
            if (best_idx < 0) {
                best_idx = i;
                continue;
            }
            const auto& best_opt = result.call_options[static_cast<size_t>(best_idx)];
            if (opt.action_mask == ActionMask::kRon) {
                best_idx = i;
            } else if (best_opt.action_mask != ActionMask::kRon) {
                if (opt.goal_shanten_after < best_opt.goal_shanten_after ||
                    (opt.goal_shanten_after == best_opt.goal_shanten_after &&
                     opt.shanten_after < best_opt.shanten_after)) {
                    best_idx = i;
                }
            }
        }

        CallAdvice pass_opt;
        pass_opt.action_mask = ActionMask::kPass;
        pass_opt.label = "PASS";
        pass_opt.recommended = (best_idx < 0);
        pass_opt.shanten_after = result.current_shanten.overall;
        pass_opt.goal_shanten_after = (scoring_goal == ObjectiveMode::FullStraight)
                                          ? result.best_ittsu.shanten
                                          : result.current_shanten.overall;
        if (result.is_warning) {
            pass_opt.reason = "Skip cheap Ron to keep chasing goal";
        } else {
            pass_opt.reason = pass_opt.recommended ? "Best move — pass" : "Alternative: pass";
        }
        result.call_options.push_back(std::move(pass_opt));

        if (best_idx >= 0) {
            const auto& best_opt = result.call_options[static_cast<size_t>(best_idx)];
            if (best_opt.action_mask == ActionMask::kRon) {
                result.primary_action = ActionKind::Ron;
            } else if (best_opt.action_mask == ActionMask::kChi) {
                result.primary_action = ActionKind::Chi;
            } else if (best_opt.action_mask == ActionMask::kPon) {
                result.primary_action = ActionKind::Pon;
            } else if (best_opt.action_mask == ActionMask::kKan) {
                result.primary_action = ActionKind::Kan;
            } else {
                result.primary_action = ActionKind::Pass;
            }
            result.primary_title = best_opt.label;
            result.primary_subtitle = best_opt.reason;
        } else {
            result.primary_action = ActionKind::Pass;
            if (result.is_warning) {
                result.primary_title = "PASS (RON MISSES GOAL)";
                result.primary_subtitle = result.call_options.front().reason;
            } else {
                result.primary_title = "PASS";
                result.primary_subtitle = result.call_options.front().reason;
            }
        }
        return result;
    }

    // -----------------------------------------------------------------------
    // SELF TURN (turn_mode == 0)
    // -----------------------------------------------------------------------
    if (human.turn_mode == 0 && CountTotalTiles(counts) == 14 - 3 * open_melds) {
        const bool has_tsumo = (human.available_actions & ActionMask::kTsumo) != 0;

        if (has_tsumo && CountTotalTiles(counts) == 14 - 3 * open_melds) {
            YakuResult eval;
            const int back_t34 = human.hand.back().tile34;
            if (IsValidTile34(back_t34)) {
                const WinContext tsumo_ctx = BuildWinContext(
                    state, true, human.IsRiichi(), upper_dora_in_hand, red5_in_hand);
                eval = EvaluateWinHand(counts, human.melds, back_t34, tsumo_ctx);
            }
            if (!eval.valid) {
                for (int t = 0; t < kNumTileTypes; ++t) {
                    if (counts[t] <= 0 || t == back_t34) continue;
                    const WinContext tsumo_ctx = BuildWinContext(
                        state, true, human.IsRiichi(), upper_dora_in_hand, red5_in_hand);
                    const YakuResult alt = EvaluateWinHand(counts, human.melds, t, tsumo_ctx);
                    if (alt.valid && alt.ron_points >= eval.ron_points) {
                        eval = alt;
                        if (eval.tier >= LimitTier::Mangan) break;
                    }
                }
            }
            result.win_hand_eval = eval;

            CallAdvice tsumo_opt;
            tsumo_opt.action_mask = ActionMask::kTsumo;
            tsumo_opt.label = "CALL TSUMO!";
            tsumo_opt.recommended = true;
            tsumo_opt.win_eval = eval;
            tsumo_opt.shanten_after = -1;
            tsumo_opt.goal_shanten_after = -1;

            if (eval.valid) {
                if (scoring_goal == ObjectiveMode::FullStraight && !HasFullStraightYaku(eval)) {
                    result.is_warning = true;
                    tsumo_opt.reason = "WARNING: Tsumo misses Full Straight (" +
                                       std::to_string(eval.total_han) + " han, " +
                                       FormatPoints(eval.tsumo_total) + ")";
                } else if (scoring_goal == ObjectiveMode::Mangan && eval.tier < LimitTier::Mangan) {
                    result.is_warning = true;
                    tsumo_opt.reason = "WARNING: Tsumo below Mangan (" +
                                       std::to_string(eval.total_han) + " han, " +
                                       FormatPoints(eval.tsumo_total) + ")";
                } else if (scoring_goal == ObjectiveMode::Haneman && eval.tier < LimitTier::Haneman) {
                    result.is_warning = true;
                    tsumo_opt.reason = "WARNING: Tsumo below Haneman (" +
                                       std::to_string(eval.total_han) + " han, " +
                                       FormatPoints(eval.tsumo_total) + ")";
                } else {
                    tsumo_opt.reason = std::to_string(eval.total_han) + " han " +
                                       std::to_string(eval.fu) + " fu (" +
                                       FormatPoints(eval.tsumo_total) + ")";
                }
            } else {
                tsumo_opt.reason = "Call Tsumo!";
            }

            result.primary_action = ActionKind::Tsumo;
            result.primary_title = result.is_warning ? "TSUMO (MISSES GOAL!)" : "CALL TSUMO!";
            result.primary_subtitle = tsumo_opt.reason;
            result.call_options.push_back(std::move(tsumo_opt));
        }

        // Enumerate unique discard candidates with Red-5 protection & Riichi guard
        std::vector<int> candidate_indices;
        if (human.IsRiichi()) {
            candidate_indices.push_back(static_cast<int>(human.hand.size()) - 1);
        } else {
            std::array<bool, kNumTileTypes> seen{};
            for (int i = 0; i < static_cast<int>(human.hand.size()); ++i) {
                const int t34 = human.hand[static_cast<size_t>(i)].tile34;
                if (!IsValidTile34(t34) || seen[t34]) continue;
                seen[t34] = true;

                // Prefer normal (non-red5) copy; tie-break rightmost index
                int best_idx = -1;
                bool best_is_red = true;
                for (int j = 0; j < static_cast<int>(human.hand.size()); ++j) {
                    const TileInstance& tj = human.hand[static_cast<size_t>(j)];
                    if (tj.tile34 != t34) continue;
                    const bool is_red = state.red_dora_enabled && tj.is_red5;
                    if (best_idx == -1 ||
                        (best_is_red && !is_red) ||
                        (best_is_red == is_red && j > best_idx)) {
                        best_idx = j;
                        best_is_red = is_red;
                    }
                }
                if (best_idx >= 0) {
                    candidate_indices.push_back(best_idx);
                }
            }
        }

        const bool riichi_flag_ok =
            (human.available_actions == 0) ||
            ((human.available_actions & ActionMask::kRiichi) != 0);
        const bool can_ever_riichi =
            human.IsClosed() && !human.IsRiichi() && !human.IsDeclaringRiichi() &&
            human.score >= 1000 && state.wall_remaining >= 4 &&
            riichi_flag_ok;

        const bool is_open_hand = !human.IsClosed();
        const bool open_has_locked_yaku =
            is_open_hand && HasExistingOpenYaku(human.melds, human.seat_wind, state.round_wind);
        const bool all_melds_simple = AllMeldsSimple(human.melds);

        const int target_ittsu_suit = result.best_ittsu.suit;
        const bool is_13_after_discard = (CountTotalTiles(counts) - 1 == 13 - 3 * open_melds);

        struct CandidateMeta {
            std::array<int, kNumTileTypes> after_counts{};
            int ittsu_ukeire = 0;
            int disc_red = 0;
            bool dropped_needed = false;
            int eff_shanten = kImpossibleShanten;
            int eff_ukeire = 0;
            double keep_val = 0.0;
        };

        result.candidates.reserve(candidate_indices.size());
        std::vector<CandidateMeta> cand_meta;
        cand_meta.reserve(candidate_indices.size());

        // Stage A: compute per-candidate shape, tenpai, and safety metrics
        for (int idx : candidate_indices) {
            const TileInstance& disc_tile = human.hand[static_cast<size_t>(idx)];
            const int t34 = disc_tile.tile34;
            if (!IsValidTile34(t34)) continue;

            DiscardCandidate cand;
            cand.hand_index = idx;
            cand.tile = disc_tile;

            CandidateMeta meta;
            meta.after_counts = counts;
            --meta.after_counts[t34];

            const int disc_upper = dora_table[t34];
            meta.disc_red = (state.red_dora_enabled && disc_tile.is_red5) ? 1 : 0;
            const int upper_kept = upper_dora_in_hand - disc_upper;
            const int red_kept = red5_in_hand - meta.disc_red;
            cand.dora_kept = upper_kept + red_kept;

            cand.shanten = CalcShanten(meta.after_counts, open_melds);
            const UkeireResult uk = CalcUkeire(meta.after_counts, open_melds, remaining_live);
            cand.ukeire_count = uk.total_count;
            meta.eff_shanten = EffectivePlayShanten(cand.shanten);
            if (meta.eff_shanten == cand.shanten.standard &&
                cand.shanten.overall < cand.shanten.standard) {
                meta.eff_ukeire = CalcStandardUkeireCount(
                    meta.after_counts, open_melds, remaining_live, cand.shanten.standard);
            } else {
                meta.eff_ukeire = cand.ukeire_count;
            }
            meta.keep_val = TileKeepValue(t34, meta.after_counts, human.seat_wind, state.round_wind);

            std::vector<UkeireTile> sorted_uk = uk.tiles;
            std::sort(sorted_uk.begin(), sorted_uk.end(),
                      [](const UkeireTile& a, const UkeireTile& b) {
                          if (a.remaining != b.remaining) return a.remaining > b.remaining;
                          return a.tile34 < b.tile34;
                      });
            const size_t keep_n = std::min<size_t>(6, sorted_uk.size());
            cand.top_ukeire.reserve(keep_n);
            for (size_t k = 0; k < keep_n; ++k) {
                cand.top_ukeire.push_back(sorted_uk[k]);
            }

            // 2-step lookahead at 1-shanten
            if (cand.shanten.overall == 1 && uk.total_count > 0) {
                double weighted_waits = 0.0;
                for (const auto& u : uk.tiles) {
                    if (u.remaining <= 0 || !IsValidTile34(u.tile34)) continue;
                    auto draw_counts = meta.after_counts;
                    ++draw_counts[u.tile34];
                    auto draw_live = remaining_live;
                    if (draw_live[u.tile34] > 0) --draw_live[u.tile34];

                    int best_waits = 0;
                    for (int fd = 0; fd < kNumTileTypes; ++fd) {
                        if (draw_counts[fd] <= 0 || fd == u.tile34) continue;
                        --draw_counts[fd];
                        if (CalcShanten(draw_counts, open_melds).overall == 0) {
                            const int w = CalcUkeire(draw_counts, open_melds, draw_live).total_count;
                            if (w > best_waits) best_waits = w;
                        }
                        ++draw_counts[fd];
                    }
                    weighted_waits += static_cast<double>(u.remaining) * static_cast<double>(best_waits);
                }
                cand.expected_next_waits = weighted_waits / static_cast<double>(uk.total_count);
            }

            cand.best_ittsu = FindBestIttsu(meta.after_counts, human.melds, visible);
            if (!cand.best_ittsu.dead_suit && cand.best_ittsu.suit >= 0) {
                meta.ittsu_ukeire = CalcIttsuUkeire(
                    meta.after_counts, human.melds, cand.best_ittsu.suit, visible, remaining_live).total_count;
            }
            if (!result.best_ittsu.dead_suit && target_ittsu_suit >= 0 &&
                IsSuitTile(t34) && TileSuit(t34) == target_ittsu_suit) {
                const int r = TileNumber(t34);
                const bool seg_melded =
                    (result.best_ittsu.open_segments_mask & (1u << (r / 3))) != 0;
                if (!seg_melded && meta.after_counts[t34] == 0) {
                    meta.dropped_needed = true;
                }
            }

            cand.best_honitsu_shanten = FindBestFlush(meta.after_counts, human.melds, false).second;
            cand.best_chinitsu_shanten = FindBestFlush(meta.after_counts, human.melds, true).second;
            cand.safety = EvaluateSafety(t34, state);

            // Tenpai evaluation
            if (cand.shanten.overall == 0 && is_13_after_discard) {
                const WinContext base_ctx = BuildWinContext(
                    state, false, human.IsRiichi(), upper_kept, red_kept);
                auto tenpai_discards = human.discards;
                tenpai_discards.push_back(disc_tile);
                cand.tenpai = AnalyzeTenpai(
                    meta.after_counts, human.melds, base_ctx, dora_table,
                    red_kept, remaining_live, tenpai_discards);

                if (can_ever_riichi && !cand.tenpai.is_furiten && cand.tenpai.total_live_waits > 0) {
                    switch (scoring_goal) {
                        case ObjectiveMode::RiichiIppatsu:
                            cand.recommend_riichi = true;
                            break;
                        case ObjectiveMode::WinFast:
                            cand.recommend_riichi =
                                (!cand.tenpai.has_yaku_without_riichi ||
                                 cand.tenpai.best_ron_han < state.min_han ||
                                 (cand.tenpai.total_live_waits >= 4 &&
                                  (cand.tenpai.best_ron_han <= 3 ||
                                   (is_dealer && cand.tenpai.best_ron_han <= 4 && !big_lead))));
                            break;
                        case ObjectiveMode::FullStraight:
                            cand.recommend_riichi = cand.tenpai.has_ittsu_wait;
                            break;
                        case ObjectiveMode::Mangan:
                            cand.recommend_riichi =
                                (cand.tenpai.hits_mangan || cand.tenpai.avg_riichi_han >= 3.5);
                            break;
                        case ObjectiveMode::Haneman:
                            cand.recommend_riichi =
                                (cand.tenpai.hits_haneman || cand.tenpai.avg_riichi_han >= 4.5);
                            break;
                        case ObjectiveMode::Auto:
                            break;
                    }
                }
            }

            result.candidates.push_back(std::move(cand));
            cand_meta.push_back(std::move(meta));
        }

        // Stage B: summary metrics across candidates & Betaori push-fold decision
        int min_post_shanten = kImpossibleShanten;
        int min_post_ittsu_shanten = kImpossibleShanten;
        bool has_pushable_tenpai = false;
        int best_tenpai_waits = 0;
        int max_tenpai_discard_safety = 0;
        int max_safety_score = 0;

        for (const auto& c : result.candidates) {
            if (c.shanten.overall < min_post_shanten) {
                min_post_shanten = c.shanten.overall;
            }
            if (!c.best_ittsu.dead_suit && c.best_ittsu.shanten < min_post_ittsu_shanten) {
                min_post_ittsu_shanten = c.best_ittsu.shanten;
            }
            if (c.safety.score > max_safety_score) {
                max_safety_score = c.safety.score;
            }
            const bool pushable =
                (c.shanten.overall == 0 && c.tenpai.total_live_waits > 0 &&
                 (!is_open_hand || CountValidYakuLiveWaits(c.tenpai, state.min_han) > 0));
            if (pushable) {
                has_pushable_tenpai = true;
                if (c.tenpai.total_live_waits > best_tenpai_waits) {
                    best_tenpai_waits = c.tenpai.total_live_waits;
                }
                if (c.safety.score > max_tenpai_discard_safety) {
                    max_tenpai_discard_safety = c.safety.score;
                }
            }
        }

        bool should_betaori = false;
        if (result.any_riichi_opponent && !human.IsRiichi() && !human.IsDeclaringRiichi() &&
            !has_tsumo && !result.candidates.empty()) {
            if (scoring_goal == ObjectiveMode::WinFast ||
                scoring_goal == ObjectiveMode::RiichiIppatsu) {
                if (min_post_shanten >= 2) {
                    should_betaori = !(dora_in_hand >= 4 && state.wall_remaining > 30);
                } else if (min_post_shanten == 1) {
                    should_betaori =
                        (state.wall_remaining <= 22 && dora_in_hand <= 1 && !trailing_in_kyoku4) ||
                        (state.wall_remaining <= 12 && dora_in_hand <= 2 && !trailing_in_kyoku4) ||
                        (big_lead && dora_in_hand <= 1 && state.wall_remaining <= 35);
                } else if (min_post_shanten == 0) {
                    if (!has_pushable_tenpai) {
                        should_betaori = true;
                    } else if (best_tenpai_waits <= 3 && dora_in_hand == 0 &&
                               !is_dealer && !trailing_in_kyoku4 &&
                               max_tenpai_discard_safety <= 28 && max_safety_score >= 100) {
                        should_betaori = true;
                    }
                }
            } else if (scoring_goal == ObjectiveMode::FullStraight) {
                if (requested_goal == ObjectiveMode::FullStraight) {
                    // Explicitly farming Full Straight: push live straight paths instead of folding on general shanten!
                    should_betaori =
                        (min_post_ittsu_shanten >= 4 && state.wall_remaining <= 24) ||
                        (min_post_ittsu_shanten >= 3 && state.wall_remaining <= 12);
                } else {
                    should_betaori =
                        (min_post_shanten >= 3 ||
                         (min_post_ittsu_shanten >= 3 && state.wall_remaining <= 24));
                }
            } else {
                // Mangan or Haneman
                should_betaori =
                    ((min_post_shanten >= 3 && dora_in_hand < 3) ||
                     (min_post_shanten >= 2 && state.wall_remaining <= 16 && dora_in_hand < 2));
            }
        }

        // Stage C: assign utility_score and reason to each candidate
        for (size_t ci = 0; ci < result.candidates.size(); ++ci) {
            DiscardCandidate& cand = result.candidates[ci];
            const CandidateMeta& meta = cand_meta[ci];

            if (should_betaori) {
                cand.recommend_riichi = false;
                double score = static_cast<double>(cand.safety.score) * 1000.0
                             - static_cast<double>(cand.shanten.overall) * 50.0
                             + static_cast<double>(cand.ukeire_count) * 2.0
                             + static_cast<double>(cand.dora_kept) * 10.0;
                if (meta.disc_red > 0) score -= 2.0;
                cand.utility_score = score;
                cand.reason = "Fold vs Riichi | " + cand.safety.reason +
                              " (" + FormatFromReady(cand.shanten.overall) + ")";
                continue;
            }

            // Utility score per effective goal
            double score = 0.0;
            if (scoring_goal == ObjectiveMode::WinFast) {
                score = -meta.eff_shanten * 10000.0
                        + meta.eff_ukeire * 80.0
                        - meta.keep_val
                        + cand.expected_next_waits * 12.0
                        + cand.dora_kept * 20.0;
                if (meta.eff_shanten < cand.shanten.standard) {
                    score -= cand.shanten.standard * 15.0;
                }
                if (cand.shanten.overall == 0) {
                    if (cand.tenpai.is_furiten) score -= 250.0;
                    if (cand.tenpai.has_yaku_without_riichi) score += 150.0;
                }
                if (result.any_riichi_opponent) {
                    if (cand.shanten.overall >= 2) {
                        score += cand.safety.score * 6.0;
                    } else if (cand.shanten.overall == 1) {
                        score += cand.safety.score * 4.0;
                    } else if (cand.shanten.overall == 0) {
                        score += cand.safety.score * 2.5;
                    } else {
                        score += cand.safety.score * 0.5;
                    }
                } else {
                    score += cand.safety.score * 0.5;
                }
            } else if (scoring_goal == ObjectiveMode::RiichiIppatsu) {
                score = -meta.eff_shanten * 10000.0
                        + meta.eff_ukeire * 90.0
                        - meta.keep_val
                        + cand.expected_next_waits * 30.0
                        + cand.dora_kept * 25.0;
                if (meta.eff_shanten < cand.shanten.standard) {
                    score -= cand.shanten.standard * 15.0;
                }
                if (cand.shanten.overall == 0) {
                    score += cand.tenpai.total_live_waits * 60.0;
                    if (cand.tenpai.is_furiten) score -= 400.0;
                    if (cand.recommend_riichi) score += 300.0;
                }
                if (result.any_riichi_opponent) {
                    if (cand.shanten.overall >= 2) {
                        score += cand.safety.score * 5.0;
                    } else if (cand.shanten.overall == 1) {
                        score += cand.safety.score * 4.0;
                    } else if (cand.shanten.overall == 0) {
                        score += cand.safety.score * 2.5;
                    } else {
                        score += cand.safety.score * 0.5;
                    }
                } else {
                    score += cand.safety.score * 0.5;
                }
            } else if (scoring_goal == ObjectiveMode::FullStraight) {
                score = -cand.best_ittsu.shanten * 10000.0
                        + meta.ittsu_ukeire * 120.0
                        - cand.shanten.overall * 500.0
                        + cand.ukeire_count * 15.0
                        + cand.dora_kept * 15.0;
                if (meta.dropped_needed) score -= 3000.0;
                if (cand.best_ittsu.dead_suit) score -= 50000.0;
                if (cand.shanten.overall == 0 && cand.tenpai.has_ittsu_wait) score += 4000.0;
                score += (result.any_riichi_opponent && cand.best_ittsu.shanten >= 3)
                             ? cand.safety.score * 3.0
                             : cand.safety.score * 0.3;
            } else if (scoring_goal == ObjectiveMode::Mangan) {
                double flush_bonus = 0.0;
                if (cand.best_chinitsu_shanten <= 3) {
                    flush_bonus += (4 - cand.best_chinitsu_shanten) * 350.0;
                }
                if (cand.best_honitsu_shanten <= 3) {
                    flush_bonus += (4 - cand.best_honitsu_shanten) * 280.0;
                }
                double tenpai_bonus = 0.0;
                if (cand.shanten.overall == 0) {
                    if (cand.tenpai.hits_mangan) tenpai_bonus += 2500.0;
                    tenpai_bonus += cand.tenpai.avg_riichi_han * 220.0;
                    if (cand.tenpai.is_furiten) tenpai_bonus -= 300.0;
                }
                score = -meta.eff_shanten * 8000.0
                        + meta.eff_ukeire * 40.0
                        - meta.keep_val
                        + cand.expected_next_waits * 8.0
                        + cand.dora_kept * 450.0
                        + flush_bonus
                        + tenpai_bonus;
                score += (result.any_riichi_opponent && cand.shanten.overall >= 2)
                             ? cand.safety.score * 4.0
                             : cand.safety.score * 0.4;
            } else {
                // Haneman
                double flush_bonus = 0.0;
                if (cand.best_chinitsu_shanten <= 4) {
                    flush_bonus += (5 - cand.best_chinitsu_shanten) * 550.0;
                }
                if (cand.best_honitsu_shanten <= 3) {
                    flush_bonus += (4 - cand.best_honitsu_shanten) * 360.0;
                }
                double tenpai_bonus = 0.0;
                if (cand.shanten.overall == 0) {
                    if (cand.tenpai.hits_haneman) tenpai_bonus += 4000.0;
                    else if (cand.tenpai.hits_mangan) tenpai_bonus += 1500.0;
                    tenpai_bonus += cand.tenpai.avg_riichi_han * 320.0;
                    if (cand.tenpai.is_furiten) tenpai_bonus -= 300.0;
                }
                score = -meta.eff_shanten * 6500.0
                        + meta.eff_ukeire * 25.0
                        - meta.keep_val
                        + cand.expected_next_waits * 6.0
                        + cand.dora_kept * 650.0
                        + flush_bonus
                        + tenpai_bonus;
                score += (result.any_riichi_opponent && cand.shanten.overall >= 2)
                             ? cand.safety.score * 3.5
                             : cand.safety.score * 0.3;
            }

            if (human.IsDeclaringRiichi()) {
                if (cand.shanten.overall > 0) {
                    score -= 100000.0;
                }
                cand.recommend_riichi = false;
            }

            bool used_toitoi_pivot = false;
            int pivot_toitoi_shanten = kImpossibleShanten;
            bool used_flush_pivot = false;
            int pivot_flush_shanten = kImpossibleShanten;
            if (is_open_hand) {
                if (cand.shanten.overall == 0) {
                    const int valid_yaku_waits = CountValidYakuLiveWaits(cand.tenpai, state.min_han);
                    if (valid_yaku_waits == 0) {
                        score -= 60000.0;
                    } else {
                        score += static_cast<double>(valid_yaku_waits) * 120.0;
                    }
                } else if (!open_has_locked_yaku) {
                    const bool has_yakuhai_pot = HasYakuhaiPotential(
                        meta.after_counts, human.melds, human.seat_wind, state.round_wind, remaining_live);
                    const bool has_ittsu_pot = (!cand.best_ittsu.dead_suit && cand.best_ittsu.shanten <= 2);
                    const int flush_shanten = std::min(cand.best_honitsu_shanten, cand.best_chinitsu_shanten);
                    const bool has_flush_pot = (flush_shanten <= 2);
                    const int toitoi_shanten = CalcToitoiShanten(meta.after_counts, human.melds);
                    const bool can_tanyao_path = (state.kuitan_enabled && all_melds_simple);
                    const bool has_strong_non_tanyao =
                        has_yakuhai_pot || has_ittsu_pot || (toitoi_shanten <= 1) || (flush_shanten <= 1);

                    if (has_yakuhai_pot || has_ittsu_pot) {
                        // Active Yakuhai or Ittsu path: keep standard score.
                    } else if (can_tanyao_path && !has_strong_non_tanyao) {
                        const int non_simples = CountNonSimpleTiles(meta.after_counts);
                        if (non_simples == 0) {
                            score += 1500.0;
                        } else {
                            score -= 2500.0 * static_cast<double>(non_simples);
                        }
                    } else if (toitoi_shanten <= 4 || has_flush_pot) {
                        double best_pivot_score = -1e9;
                        bool pick_toitoi = false;

                        if (toitoi_shanten <= 4) {
                            const int live_triplets = CountTriplets(meta.after_counts, human.melds);
                            int live_pairs = 0;
                            for (int t = 0; t < kNumTileTypes; ++t) {
                                if (meta.after_counts[t] == 2) ++live_pairs;
                            }
                            int toitoi_ukeire = 0;
                            for (int t = 0; t < kNumTileTypes; ++t) {
                                if (meta.after_counts[t] == 2) {
                                    toitoi_ukeire += remaining_live[t];
                                } else if (meta.after_counts[t] == 1 && (live_triplets + live_pairs) < 5) {
                                    toitoi_ukeire += remaining_live[t];
                                }
                            }
                            int live_yakuhai_single = 0;
                            for (int t = 27; t < kNumTileTypes; ++t) {
                                if (IsYakuhaiTile(t, human.seat_wind, state.round_wind) &&
                                    meta.after_counts[t] == 1 && remaining_live[t] >= 2) {
                                    ++live_yakuhai_single;
                                }
                            }
                            best_pivot_score =
                                -static_cast<double>(toitoi_shanten) * 10000.0
                                + static_cast<double>(toitoi_ukeire) * 80.0
                                + static_cast<double>(live_yakuhai_single) * 400.0
                                + static_cast<double>(cand.dora_kept) * 120.0
                                + static_cast<double>(cand.safety.score) * (result.any_riichi_opponent ? 4.0 : 0.5);
                            pick_toitoi = true;
                        }

                        if (has_flush_pot) {
                            const bool pure_flush = (cand.best_chinitsu_shanten < cand.best_honitsu_shanten);
                            const int flush_suit = FindBestFlush(meta.after_counts, human.melds, pure_flush).first;
                            int off_suit = 0;
                            if (flush_suit >= 0 && flush_suit < 3) {
                                for (int t = 0; t < kNumTileTypes; ++t) {
                                    if (meta.after_counts[t] <= 0) continue;
                                    const bool ok = IsSuitTile(t)
                                                        ? (TileSuit(t) == flush_suit)
                                                        : !pure_flush;
                                    if (!ok) off_suit += meta.after_counts[t];
                                }
                            }
                            const double flush_score =
                                -static_cast<double>(flush_shanten) * 10000.0
                                - static_cast<double>(off_suit) * 120.0
                                + static_cast<double>(cand.dora_kept) * 120.0
                                + static_cast<double>(cand.safety.score) * (result.any_riichi_opponent ? 4.0 : 0.5);
                            if (flush_score > best_pivot_score) {
                                best_pivot_score = flush_score;
                                pick_toitoi = false;
                            }
                        }

                        score = best_pivot_score;
                        if (pick_toitoi) {
                            used_toitoi_pivot = true;
                            pivot_toitoi_shanten = toitoi_shanten;
                        } else {
                            used_flush_pivot = true;
                            pivot_flush_shanten = flush_shanten;
                        }
                    } else if (!(state.kuitan_enabled && CanBeTanyao(meta.after_counts, human.melds))) {
                        int live_yakuhai_single = 0;
                        for (int t = 27; t < kNumTileTypes; ++t) {
                            if (IsYakuhaiTile(t, human.seat_wind, state.round_wind) &&
                                meta.after_counts[t] == 1 && remaining_live[t] >= 2) {
                                ++live_yakuhai_single;
                            }
                        }
                        score -= 15000.0;
                        score += static_cast<double>(live_yakuhai_single) * 1000.0;
                    }
                }
            }

            if (meta.disc_red > 0) score -= 2.0; // extra guard against throwing red 5
            cand.utility_score = score;
            if (used_toitoi_pivot) {
                cand.reason = "Pivot to Toitoi (" + FormatFromReady(pivot_toitoi_shanten) + ")";
                if (result.any_riichi_opponent && !cand.safety.reason.empty()) {
                    cand.reason += " | " + cand.safety.reason;
                }
            } else if (used_flush_pivot) {
                cand.reason = "Pivot to Flush (" + FormatFromReady(pivot_flush_shanten) + ")";
                if (result.any_riichi_opponent && !cand.safety.reason.empty()) {
                    cand.reason += " | " + cand.safety.reason;
                }
            } else {
                cand.reason = BuildDiscardReason(
                    scoring_goal, cand, meta.ittsu_ukeire,
                    result.any_riichi_opponent, ittsu_dead_fallback,
                    is_open_hand, state.min_han);
            }
        }

        std::sort(result.candidates.begin(), result.candidates.end(),
                  [](const DiscardCandidate& a, const DiscardCandidate& b) {
                      if (std::abs(a.utility_score - b.utility_score) > 1e-6) {
                          return a.utility_score > b.utility_score;
                      }
                      if (a.safety.score != b.safety.score) {
                          return a.safety.score > b.safety.score;
                      }
                      return a.hand_index > b.hand_index;
                  });

        // Optional self-turn actions: Self Kan (Ankan/Kakan)
        if ((human.available_actions & ActionMask::kKan) != 0) {
            int kan_tile = -1;
            bool is_kakan = false;
            for (int t = 0; t < kNumTileTypes; ++t) {
                if (counts[t] == 4) {
                    kan_tile = t;
                    break;
                }
            }
            if (kan_tile < 0) {
                for (const auto& m : human.melds) {
                    if (m.type == MeldType::Pon && IsValidTile34(m.base_tile34) &&
                        counts[m.base_tile34] >= 1) {
                        kan_tile = m.base_tile34;
                        is_kakan = true;
                        break;
                    }
                }
            }
            CallAdvice kan_opt;
            kan_opt.action_mask = ActionMask::kKan;
            kan_opt.label = is_kakan ? "SELF KAKAN" : "SELF ANKAN";
            if (kan_tile >= 0) {
                kan_opt.label += std::string(" ") + Tile34ToShortName(kan_tile);
                kan_opt.consume_hand_tiles34.assign(is_kakan ? 1 : 4, kan_tile);
            }
            const bool chase_dora =
                (scoring_goal == ObjectiveMode::Mangan && dora_in_hand < 3) ||
                (scoring_goal == ObjectiveMode::Haneman && dora_in_hand < 4);
            if (!is_kakan && chase_dora && result.current_shanten.overall <= 1 &&
                !result.any_riichi_opponent) {
                kan_opt.recommended = true;
                kan_opt.reason = "Closed Ankan — extra dora/ura-dora!";
            } else {
                kan_opt.recommended = false;
                if (result.any_riichi_opponent) {
                    kan_opt.reason = "Pass Kan vs Riichi — avoid gifting dora";
                } else {
                    kan_opt.reason = is_kakan
                                         ? "Pass Kakan (avoid Chankan / extra dora)"
                                         : "Pass Ankan (preserve wait flexibility)";
                }
            }
            result.call_options.push_back(std::move(kan_opt));
        }

        // Optional self-turn action: Nine Terminal Draw (Kyushu Kyuhai)
        if ((human.available_actions & ActionMask::kNineTerm) != 0) {
            CallAdvice nine_opt;
            nine_opt.action_mask = ActionMask::kNineTerm;
            nine_opt.label = "9-TERMINAL DRAW";
            if (result.current_shanten.kokushi >= 4 && result.current_shanten.overall >= 3) {
                nine_opt.recommended = true;
                nine_opt.reason = "Poor hand — abort & reshuffle";
            } else {
                nine_opt.recommended = false;
                nine_opt.reason = "Play on — hand has real potential";
            }
            result.call_options.push_back(std::move(nine_opt));
        }

        if ((!has_tsumo || result.is_warning) && !result.candidates.empty()) {
            const DiscardCandidate& best = result.candidates.front();
            result.recommended_hand_index = best.hand_index;
            result.cursor_delta = result.recommended_hand_index - state.hovered_hand_idx;
            result.cursor_on_best = (state.hovered_hand_idx == result.recommended_hand_index);

            const std::string tile_name = Tile34ToShortName(best.tile.tile34, best.tile.is_red5);
            if (has_tsumo && result.is_warning) {
                result.primary_action = best.recommend_riichi ? ActionKind::RiichiDiscard : ActionKind::Discard;
                result.primary_title = best.recommend_riichi
                                           ? ("SKIP TSUMO - DECLARE RIICHI + DISCARD " + tile_name)
                                           : ("SKIP TSUMO - DISCARD " + tile_name);
                result.primary_subtitle = result.primary_subtitle + " | Cut " + tile_name + ": " + best.reason;
            } else if (best.recommend_riichi) {
                result.primary_action = ActionKind::RiichiDiscard;
                result.primary_title = "DECLARE RIICHI + DISCARD " + tile_name;
                result.primary_subtitle = best.reason;
            } else {
                result.primary_action = ActionKind::Discard;
                result.primary_title = "DISCARD " + tile_name;
                result.primary_subtitle = best.reason;
            }
            if (best.shanten.overall == 0) {
                result.active_tenpai = best.tenpai;
            }
        }
        return result;
    }

    // -----------------------------------------------------------------------
    // IDLE / WAITING (turn_mode == 2 or other)
    // -----------------------------------------------------------------------
    result.primary_action = ActionKind::Wait;
    if (result.current_shanten.overall == 0 &&
        CountTotalTiles(counts) == 13 - 3 * open_melds) {
        const WinContext base_ctx = BuildWinContext(
            state, false, human.IsRiichi(), upper_dora_in_hand, red5_in_hand);
        result.active_tenpai = AnalyzeTenpai(
            counts, human.melds, base_ctx, dora_table,
            red5_in_hand, remaining_live, human.discards);
        if (!human.IsClosed() && !HasOpenTenpaiYaku(result.active_tenpai, state.min_han)) {
            result.is_warning = true;
            result.primary_title = "TENPAI - NO YAKU!";
            result.primary_subtitle = "Open hand has no valid yaku — pivot hand!";
        } else {
            result.primary_title = "TENPAI (" + std::to_string(result.active_tenpai.total_live_waits) +
                                   " live waits)";
            if (result.active_tenpai.is_furiten) {
                result.primary_subtitle = "FURITEN — Tsumo only";
            } else if (human.IsRiichi()) {
                result.primary_subtitle = "Waiting in Riichi...";
            } else {
                result.primary_subtitle = "Waiting for next turn...";
            }
        }
    } else if (result.current_shanten.overall >= 0 && result.current_shanten.overall < kImpossibleShanten) {
        result.primary_title = "WAIT (" + FormatFromReady(result.current_shanten.overall) + ")";
        result.primary_subtitle = result.goal_note;
    } else {
        result.primary_title = "WAIT";
        result.primary_subtitle = result.goal_note;
    }
    return result;
}

} // namespace mj
