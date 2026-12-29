#include "core/yaku_scorer.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include "core/shanten.h"

namespace mj {

namespace {

enum class MentsuKind : int {
    Seq = 0,
    Tri = 1,
    Kan = 2,
};

enum class WaitType : int {
    None = 0,
    Ryanmen = 1,
    Penchan = 2,
    Kanchan = 3,
    Shanpon = 4,
    Tanki = 5,
};

struct DecompMentsu {
    MentsuKind kind = MentsuKind::Seq;
    int tile = -1;       // lowest tile for Seq, repeated tile for Tri/Kan
    bool is_open = false;
    bool is_meld = false; // true if from player's melds (fixed), false if closed hand
};

struct Decomposition {
    int pair_tile = -1;
    std::array<DecompMentsu, 4> mentsu{};
};

int CeilTo10(int v) {
    return ((v + 9) / 10) * 10;
}

int CeilTo100(int v) {
    return ((v + 99) / 100) * 100;
}

int MeldBaseTile(const Meld& m) {
    if (IsValidTile34(m.base_tile34)) return m.base_tile34;
    int lowest = kNumTileTypes;
    for (const auto& t : m.tiles) {
        if (IsValidTile34(t.tile34) && t.tile34 < lowest) {
            lowest = t.tile34;
        }
    }
    return (lowest < kNumTileTypes) ? lowest : -1;
}

bool IsGreenTile(int t34) {
    // 2s, 3s, 4s, 6s, 8s, Green Dragon (Hatsu)
    return t34 == 19 || t34 == 20 || t34 == 21 || t34 == 23 || t34 == 25 || t34 == 32;
}

bool IsMeldListClosed(const std::vector<Meld>& melds) {
    for (const auto& m : melds) {
        if (m.is_open) return false;
    }
    return true;
}

// Marks presence of every tile used in the winning hand (closed + melds).
std::array<bool, kNumTileTypes> BuildTilePresence(
    const std::array<int, kNumTileTypes>& closed_counts,
    const std::vector<Meld>& melds) {
    std::array<bool, kNumTileTypes> present{};
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (closed_counts[t] > 0) present[t] = true;
    }
    for (const auto& m : melds) {
        const int base = MeldBaseTile(m);
        if (!IsValidTile34(base)) continue;
        if (m.type == MeldType::Chi) {
            if (IsValidTile34(base))     present[base] = true;
            if (IsValidTile34(base + 1)) present[base + 1] = true;
            if (IsValidTile34(base + 2)) present[base + 2] = true;
        } else {
            present[base] = true;
        }
    }
    return present;
}

void ApplyPayments(YakuResult& res, const WinContext& ctx) {
    if (ctx.is_dealer) {
        res.ron_points = CeilTo100(res.base_points * 6);
        res.tsumo_oya_pay = 0;
        res.tsumo_ko_pay = CeilTo100(res.base_points * 2);
        res.tsumo_total = res.tsumo_ko_pay * 3;
    } else {
        res.ron_points = CeilTo100(res.base_points * 4);
        res.tsumo_oya_pay = CeilTo100(res.base_points * 2);
        res.tsumo_ko_pay = CeilTo100(res.base_points);
        res.tsumo_total = res.tsumo_oya_pay + res.tsumo_ko_pay * 2;
    }
}

bool IsBetterResult(const YakuResult& candidate, const YakuResult& best, bool is_tsumo) {
    if (!candidate.valid) return false;
    if (!best.valid) return true;
    const int cp = candidate.DisplayPoints(is_tsumo);
    const int bp = best.DisplayPoints(is_tsumo);
    if (cp != bp) return cp > bp;
    if (candidate.yakuman_count != best.yakuman_count) return candidate.yakuman_count > best.yakuman_count;
    if (candidate.total_han != best.total_han) return candidate.total_han > best.total_han;
    return candidate.fu > best.fu;
}

void FinalizeNormalScore(YakuResult& res, const WinContext& ctx) {
    if (res.yaku_han <= 0 || res.yaku_han < ctx.min_han) {
        res.valid = false;
        return;
    }

    res.valid = true;
    res.dora_han = ctx.dora_count + ctx.red5_count;
    res.total_han = res.yaku_han + res.dora_han;

    if (res.total_han >= 13) {
        res.tier = LimitTier::Yakuman;
        res.base_points = 8000;
    } else if (res.total_han >= 11) {
        res.tier = LimitTier::Sanbaiman;
        res.base_points = 6000;
    } else if (res.total_han >= 8) {
        res.tier = LimitTier::Baiman;
        res.base_points = 4000;
    } else if (res.total_han >= 6) {
        res.tier = LimitTier::Haneman;
        res.base_points = 3000;
    } else if (res.total_han == 5 ||
               (res.total_han == 4 && res.fu >= 40) ||
               (res.total_han == 3 && res.fu >= 70)) {
        res.tier = LimitTier::Mangan;
        res.base_points = 2000;
    } else {
        const int raw_base = res.fu * (1 << (res.total_han + 2));
        if (raw_base >= 2000) {
            res.tier = LimitTier::Mangan;
            res.base_points = 2000;
        } else {
            res.tier = LimitTier::Normal;
            res.base_points = raw_base;
        }
    }

    ApplyPayments(res, ctx);
}

void FinalizeYakumanScore(YakuResult& res, const WinContext& ctx) {
    if (res.yakuman_count <= 0) {
        res.valid = false;
        return;
    }
    res.valid = true;
    res.dora_han = 0;
    res.yaku_han = 13 * res.yakuman_count;
    res.total_han = res.yaku_han;
    res.fu = 0;
    res.tier = LimitTier::Yakuman;
    res.base_points = 8000 * res.yakuman_count;
    ApplyPayments(res, ctx);
}

void AddYaku(YakuResult& res, const char* name, int han, bool is_yakuman = false) {
    res.yaku_list.push_back({ name, han, is_yakuman });
    if (is_yakuman) {
        res.yakuman_count += han;
    } else {
        res.yaku_han += han;
    }
}

void AddCommonSituationalYaku(YakuResult& res, bool is_closed, const WinContext& ctx) {
    if (is_closed) {
        if (ctx.is_double_riichi) {
            AddYaku(res, "Double Riichi", 2);
        } else if (ctx.is_riichi) {
            AddYaku(res, "Riichi", 1);
        }
        if (ctx.is_ippatsu && (ctx.is_riichi || ctx.is_double_riichi)) {
            AddYaku(res, "Ippatsu", 1);
        }
        if (ctx.is_tsumo) {
            AddYaku(res, "Menzen Tsumo", 1);
        }
    }
}

void ComputeSuitFlags(const std::array<bool, kNumTileTypes>& present,
                      bool& has_term,
                      bool& has_honor,
                      bool& has_non_green,
                      int& suit_mask) {
    has_term = false;
    has_honor = false;
    has_non_green = false;
    suit_mask = 0;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (!present[t]) continue;
        if (IsHonorTile(t)) {
            has_honor = true;
        } else {
            suit_mask |= (1 << TileSuit(t));
            if (IsTerminal(t)) has_term = true;
        }
        if (!IsGreenTile(t)) has_non_green = true;
    }
}

bool IsSingleSuitMask(int suit_mask) {
    return suit_mask == 1 || suit_mask == 2 || suit_mask == 4;
}

YakuResult EvaluateKokushi(const std::array<int, kNumTileTypes>& closed_counts,
                           int win_tile34,
                           const WinContext& ctx) {
    static constexpr int kYaochuu[13] = {
        0, 8, 9, 17, 18, 26, 27, 28, 29, 30, 31, 32, 33
    };
    int unique = 0;
    int pair_count = 0;
    for (int t : kYaochuu) {
        if (closed_counts[t] >= 1) ++unique;
        if (closed_counts[t] == 2) ++pair_count;
    }
    if (unique != 13 || pair_count != 1) return {};

    YakuResult res;
    if (closed_counts[win_tile34] == 2) {
        AddYaku(res, "Kokushi Musou 13-Wait", 2, true);
    } else {
        AddYaku(res, "Kokushi Musou", 1, true);
    }
    FinalizeYakumanScore(res, ctx);
    return res;
}

YakuResult EvaluateChuuren(const std::array<int, kNumTileTypes>& closed_counts,
                           int win_tile34,
                           const WinContext& ctx) {
    int suit = -1;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (closed_counts[t] == 0) continue;
        if (IsHonorTile(t)) return {};
        const int s = TileSuit(t);
        if (suit == -1) suit = s;
        else if (suit != s) return {};
    }
    if (suit < 0) return {};

    static constexpr int kRequired[9] = { 3, 1, 1, 1, 1, 1, 1, 1, 3 };
    const int base = suit * 9;
    for (int r = 0; r < 9; ++r) {
        if (closed_counts[base + r] < kRequired[r]) return {};
    }

    const int wr = win_tile34 - base;
    const bool pure_9_wait = (wr >= 0 && wr < 9 && closed_counts[win_tile34] == kRequired[wr] + 1);

    YakuResult res;
    if (pure_9_wait) {
        AddYaku(res, "Pure Chuuren Poutou", 2, true);
    } else {
        AddYaku(res, "Chuuren Poutou", 1, true);
    }
    FinalizeYakumanScore(res, ctx);
    return res;
}

YakuResult EvaluateChiitoitsu(const std::array<int, kNumTileTypes>& closed_counts,
                              const std::array<bool, kNumTileTypes>& present,
                              const WinContext& ctx) {
    int pairs = 0;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (closed_counts[t] == 2) ++pairs;
        else if (closed_counts[t] != 0) return {};
    }
    if (pairs != 7) return {};

    bool has_term = false;
    bool has_honor = false;
    bool has_non_green = false;
    int suit_mask = 0;
    ComputeSuitFlags(present, has_term, has_honor, has_non_green, suit_mask);

    // Check Yakuman possible with 7 pairs (Tsuuiisou).
    if (suit_mask == 0 && has_honor) {
        YakuResult yk;
        AddYaku(yk, "Tsuuiisou", 1, true);
        FinalizeYakumanScore(yk, ctx);
        return yk;
    }

    YakuResult res;
    AddCommonSituationalYaku(res, true, ctx);
    AddYaku(res, "Chiitoitsu", 2);

    if (!has_term && !has_honor) {
        AddYaku(res, "Tanyao", 1);
    }
    if (has_term && has_honor) {
        // Check if ALL tiles are terminals or honors.
        bool all_yaochuu = true;
        for (int t = 0; t < kNumTileTypes; ++t) {
            if (present[t] && !IsTerminalOrHonor(t)) {
                all_yaochuu = false;
                break;
            }
        }
        if (all_yaochuu) {
            AddYaku(res, "Honroutou", 2);
        }
    }
    if (IsSingleSuitMask(suit_mask)) {
        if (has_honor) {
            AddYaku(res, "Honitsu", 3);
        } else {
            AddYaku(res, "Chinitsu", 6);
        }
    }

    res.fu = 25;
    FinalizeNormalScore(res, ctx);
    return res;
}

YakuResult EvaluateStandardDecomp(const Decomposition& d,
                                  int win_tile34,
                                  WaitType wait_type,
                                  int ron_tri_idx,
                                  bool is_closed,
                                  const std::array<bool, kNumTileTypes>& present,
                                  const WinContext& ctx) {
    bool has_term = false;
    bool has_honor = false;
    bool has_non_green = false;
    int suit_mask = 0;
    ComputeSuitFlags(present, has_term, has_honor, has_non_green, suit_mask);

    int num_seq = 0;
    int num_tri_or_kan = 0;
    int num_kan = 0;
    int concealed_tri = 0;
    int dragon_tri = 0;
    int wind_tri = 0;

    std::array<int, 27> seq_count{};
    std::array<bool, 27> tri_present{};

    bool all_mentsu_yaochuu = IsTerminalOrHonor(d.pair_tile);
    bool all_mentsu_term = IsTerminal(d.pair_tile);

    for (int i = 0; i < 4; ++i) {
        const DecompMentsu& m = d.mentsu[i];
        if (m.kind == MentsuKind::Seq) {
            ++num_seq;
            if (m.tile >= 0 && m.tile < 27) {
                ++seq_count[m.tile];
            }
            const int r = m.tile % 9;
            const bool touches_term = (r == 0 || r == 6);
            if (!touches_term) {
                all_mentsu_yaochuu = false;
                all_mentsu_term = false;
            }
        } else {
            ++num_tri_or_kan;
            if (m.kind == MentsuKind::Kan) ++num_kan;

            const bool open_for_sanankou = m.is_open || (!ctx.is_tsumo && i == ron_tri_idx);
            if (!open_for_sanankou) ++concealed_tri;

            if (IsDragonTile(m.tile)) ++dragon_tri;
            if (IsWindTile(m.tile)) ++wind_tri;
            if (IsSuitTile(m.tile)) tri_present[m.tile] = true;

            if (!IsTerminalOrHonor(m.tile)) all_mentsu_yaochuu = false;
            if (!IsTerminal(m.tile)) all_mentsu_term = false;
        }
    }

    // 1. Check Yakuman first (multiple yakuman stack).
    YakuResult yk;
    if (concealed_tri == 4) {
        if (wait_type == WaitType::Tanki) {
            AddYaku(yk, "Suuankou Tanki", 2, true);
        } else if (ctx.is_tsumo) {
            AddYaku(yk, "Suuankou", 1, true);
        }
    }
    if (dragon_tri == 3) {
        AddYaku(yk, "Daisangen", 1, true);
    }
    if (wind_tri == 4) {
        AddYaku(yk, "Daisuushii", 2, true);
    } else if (wind_tri == 3 && IsWindTile(d.pair_tile)) {
        AddYaku(yk, "Shousuushii", 1, true);
    }
    if (suit_mask == 0 && has_honor) {
        AddYaku(yk, "Tsuuiisou", 1, true);
    }
    if (!has_honor && suit_mask != 0 && num_seq == 0 && all_mentsu_term) {
        AddYaku(yk, "Chinroutou", 1, true);
    }
    if (!has_non_green) {
        AddYaku(yk, "Ryuuiisou", 1, true);
    }
    if (num_kan == 4) {
        AddYaku(yk, "Suukantsu", 1, true);
    }
    if (yk.yakuman_count > 0) {
        FinalizeYakumanScore(yk, ctx);
        return yk;
    }

    // 2. Normal Yaku.
    YakuResult res;
    AddCommonSituationalYaku(res, is_closed, ctx);

    const bool pair_is_dragon = IsDragonTile(d.pair_tile);
    const bool pair_is_seat_wind = (d.pair_tile == 27 + ctx.seat_wind);
    const bool pair_is_round_wind = (d.pair_tile == 27 + ctx.round_wind);
    const bool pair_is_yakuhai = pair_is_dragon || pair_is_seat_wind || pair_is_round_wind;

    const bool is_pinfu = is_closed && num_seq == 4 && !pair_is_yakuhai && (wait_type == WaitType::Ryanmen);
    if (is_pinfu) {
        AddYaku(res, "Pinfu", 1);
    }

    // Tanyao (requires Kuitan if open).
    if (!has_term && !has_honor && (is_closed || ctx.kuitan_enabled)) {
        AddYaku(res, "Tanyao", 1);
    }

    // Iipeikou / Ryanpeikou (closed only).
    if (is_closed) {
        int seq_pairs = 0;
        for (int i = 0; i < 27; ++i) {
            seq_pairs += seq_count[i] / 2;
        }
        if (seq_pairs >= 2) {
            AddYaku(res, "Ryanpeikou", 3);
        } else if (seq_pairs == 1) {
            AddYaku(res, "Iipeikou", 1);
        }
    }

    // Yakuhai (Dragons, Seat Wind, Round Wind — double wind stacks).
    for (int i = 0; i < 4; ++i) {
        const DecompMentsu& m = d.mentsu[i];
        if (m.kind == MentsuKind::Seq) continue;
        if (m.tile == 31) AddYaku(res, "Yakuhai (White)", 1);
        if (m.tile == 32) AddYaku(res, "Yakuhai (Green)", 1);
        if (m.tile == 33) AddYaku(res, "Yakuhai (Red)", 1);
        if (m.tile == 27 + ctx.seat_wind) AddYaku(res, "Seat Wind", 1);
        if (m.tile == 27 + ctx.round_wind) AddYaku(res, "Round Wind", 1);
    }

    // Sanshoku Doujun.
    for (int r = 0; r <= 6; ++r) {
        if (seq_count[r] > 0 && seq_count[9 + r] > 0 && seq_count[18 + r] > 0) {
            AddYaku(res, "Sanshoku Doujun", is_closed ? 2 : 1);
            break;
        }
    }

    // Full Straight (Ittsu).
    for (int s = 0; s < 3; ++s) {
        const int base = s * 9;
        if (seq_count[base] > 0 && seq_count[base + 3] > 0 && seq_count[base + 6] > 0) {
            AddYaku(res, "Full Straight", is_closed ? 2 : 1);
            break;
        }
    }

    // Honroutou vs Junchan vs Chanta.
    if (num_seq == 0 && all_mentsu_yaochuu && has_term && has_honor) {
        AddYaku(res, "Honroutou", 2);
    } else if (num_seq > 0 && all_mentsu_term && !has_honor) {
        AddYaku(res, "Junchan", is_closed ? 3 : 2);
    } else if (num_seq > 0 && all_mentsu_yaochuu && has_honor) {
        AddYaku(res, "Chanta", is_closed ? 2 : 1);
    }

    // Toitoi.
    if (num_tri_or_kan == 4) {
        AddYaku(res, "Toitoi", 2);
    }

    // Sanankou.
    if (concealed_tri == 3) {
        AddYaku(res, "Sanankou", 2);
    }

    // Sankantsu.
    if (num_kan == 3) {
        AddYaku(res, "Sankantsu", 2);
    }

    // Sanshoku Doukou.
    for (int r = 0; r < 9; ++r) {
        if (tri_present[r] && tri_present[9 + r] && tri_present[18 + r]) {
            AddYaku(res, "Sanshoku Doukou", 2);
            break;
        }
    }

    // Shousangen.
    if (dragon_tri == 2 && pair_is_dragon) {
        AddYaku(res, "Shousangen", 2);
    }

    // Honitsu / Chinitsu.
    if (IsSingleSuitMask(suit_mask)) {
        if (has_honor) {
            AddYaku(res, "Honitsu", is_closed ? 3 : 2);
        } else {
            AddYaku(res, "Chinitsu", is_closed ? 6 : 5);
        }
    }

    // 3. Exact Fu calculation.
    if (is_pinfu && ctx.is_tsumo) {
        res.fu = 20;
    } else {
        int fu = 20;
        if (is_closed && !ctx.is_tsumo) fu += 10;
        if (ctx.is_tsumo) fu += 2;

        // Pair fu (double wind stacks to 4).
        if (pair_is_dragon) fu += 2;
        if (pair_is_seat_wind) fu += 2;
        if (pair_is_round_wind) fu += 2;

        // Wait fu.
        if (wait_type == WaitType::Tanki ||
            wait_type == WaitType::Kanchan ||
            wait_type == WaitType::Penchan) {
            fu += 2;
        }

        // Triplet / Kan fu.
        for (int i = 0; i < 4; ++i) {
            const DecompMentsu& m = d.mentsu[i];
            if (m.kind == MentsuKind::Seq) continue;
            const bool is_open_fu = m.is_open || (!ctx.is_tsumo && i == ron_tri_idx);
            int mfu = 0;
            if (m.kind == MentsuKind::Tri) {
                mfu = is_open_fu ? 2 : 4;
            } else {
                mfu = is_open_fu ? 8 : 16;
            }
            if (IsTerminalOrHonor(m.tile)) mfu *= 2;
            fu += mfu;
        }

        fu = CeilTo10(fu);
        if (!is_closed && !ctx.is_tsumo && fu < 30) {
            fu = 30;
        }
        res.fu = fu;
    }

    (void)win_tile34;
    FinalizeNormalScore(res, ctx);
    return res;
}

void EvaluateDecompAllWaits(const Decomposition& d,
                            int win_tile34,
                            bool is_closed,
                            const std::array<bool, kNumTileTypes>& present,
                            const WinContext& ctx,
                            YakuResult& best) {
    // 1. Pair wait (Tanki).
    if (d.pair_tile == win_tile34) {
        const YakuResult cand = EvaluateStandardDecomp(
            d, win_tile34, WaitType::Tanki, -1, is_closed, present, ctx);
        if (IsBetterResult(cand, best, ctx.is_tsumo)) best = cand;
    }

    // 2. Closed mentsu waits.
    for (int i = 0; i < 4; ++i) {
        const DecompMentsu& m = d.mentsu[i];
        if (m.is_meld) continue;

        if (m.kind == MentsuKind::Tri && m.tile == win_tile34) {
            const YakuResult cand = EvaluateStandardDecomp(
                d, win_tile34, WaitType::Shanpon, i, is_closed, present, ctx);
            if (IsBetterResult(cand, best, ctx.is_tsumo)) best = cand;
        } else if (m.kind == MentsuKind::Seq &&
                   win_tile34 >= m.tile && win_tile34 <= m.tile + 2) {
            const int r = m.tile % 9;
            WaitType wt = WaitType::Ryanmen;
            if (win_tile34 == m.tile + 1) {
                wt = WaitType::Kanchan;
            } else if ((win_tile34 == m.tile + 2 && r == 0) ||
                       (win_tile34 == m.tile && r == 6)) {
                wt = WaitType::Penchan;
            }
            const YakuResult cand = EvaluateStandardDecomp(
                d, win_tile34, wt, -1, is_closed, present, ctx);
            if (IsBetterResult(cand, best, ctx.is_tsumo)) best = cand;
        }
    }
}

void EnumerateMentsu(std::array<int, kNumTileTypes>& c,
                     int slot,
                     Decomposition& d,
                     int win_tile34,
                     bool is_closed,
                     const std::array<bool, kNumTileTypes>& present,
                     const WinContext& ctx,
                     YakuResult& best) {
    if (slot == 4) {
        EvaluateDecompAllWaits(d, win_tile34, is_closed, present, ctx, best);
        return;
    }

    int idx = 0;
    while (idx < kNumTileTypes && c[idx] == 0) ++idx;
    if (idx >= kNumTileTypes) return;

    // Canonical order: always consume the lowest remaining tile first.
    if (c[idx] >= 3) {
        c[idx] -= 3;
        d.mentsu[slot] = { MentsuKind::Tri, idx, false, false };
        EnumerateMentsu(c, slot + 1, d, win_tile34, is_closed, present, ctx, best);
        c[idx] += 3;
    }

    if (IsSuitTile(idx) && (idx % 9) <= 6 && c[idx + 1] >= 1 && c[idx + 2] >= 1) {
        --c[idx];
        --c[idx + 1];
        --c[idx + 2];
        d.mentsu[slot] = { MentsuKind::Seq, idx, false, false };
        EnumerateMentsu(c, slot + 1, d, win_tile34, is_closed, present, ctx, best);
        ++c[idx];
        ++c[idx + 1];
        ++c[idx + 2];
    }
}

} // namespace

const char* LimitTierName(LimitTier tier) {
    switch (tier) {
        case LimitTier::None:      return "None";
        case LimitTier::Normal:    return "Normal";
        case LimitTier::Mangan:    return "Mangan";
        case LimitTier::Haneman:   return "Haneman";
        case LimitTier::Baiman:    return "Baiman";
        case LimitTier::Sanbaiman: return "Sanbaiman";
        case LimitTier::Yakuman:   return "Yakuman";
    }
    return "Unknown";
}

bool YakuResult::HasYaku(const char* exact_name) const {
    if (!exact_name) return false;
    for (const auto& y : yaku_list) {
        if (std::strcmp(y.name.c_str(), exact_name) == 0) return true;
    }
    return false;
}

YakuResult EvaluateWinHand(const std::array<int, kNumTileTypes>& closed_counts,
                           const std::vector<Meld>& melds,
                           int win_tile34,
                           const WinContext& ctx) {
    if (!IsValidTile34(win_tile34) || closed_counts[win_tile34] < 1) {
        return {};
    }
    if (melds.size() > 4) {
        return {};
    }

    int closed_sum = 0;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (closed_counts[t] < 0) return {};
        closed_sum += closed_counts[t];
    }
    if (closed_sum + static_cast<int>(melds.size()) * 3 != 14) {
        return {};
    }

    const bool is_closed = IsMeldListClosed(melds);
    const std::array<bool, kNumTileTypes> present = BuildTilePresence(closed_counts, melds);

    YakuResult best;

    // Special closed-hand shapes (only when no melds at all, not even Ankan).
    if (melds.empty()) {
        const YakuResult kokushi = EvaluateKokushi(closed_counts, win_tile34, ctx);
        if (IsBetterResult(kokushi, best, ctx.is_tsumo)) best = kokushi;

        const YakuResult chuuren = EvaluateChuuren(closed_counts, win_tile34, ctx);
        if (IsBetterResult(chuuren, best, ctx.is_tsumo)) best = chuuren;

        const YakuResult chiitoi = EvaluateChiitoitsu(closed_counts, present, ctx);
        if (IsBetterResult(chiitoi, best, ctx.is_tsumo)) best = chiitoi;
    }

    // Standard 4-mentsu + 1-pair decompositions.
    Decomposition d;
    int fixed_slots = 0;
    for (const auto& m : melds) {
        const int base = MeldBaseTile(m);
        if (!IsValidTile34(base)) return {};
        MentsuKind kind = MentsuKind::Tri;
        if (m.type == MeldType::Chi) {
            kind = MentsuKind::Seq;
        } else if (m.type == MeldType::Ankan ||
                   m.type == MeldType::Daiminkan ||
                   m.type == MeldType::Kakan) {
            kind = MentsuKind::Kan;
        }
        d.mentsu[fixed_slots++] = { kind, base, m.is_open, true };
    }

    std::array<int, kNumTileTypes> work = closed_counts;
    for (int pair_t = 0; pair_t < kNumTileTypes; ++pair_t) {
        if (work[pair_t] < 2) continue;
        work[pair_t] -= 2;
        d.pair_tile = pair_t;
        EnumerateMentsu(work, fixed_slots, d, win_tile34, is_closed, present, ctx, best);
        work[pair_t] += 2;
    }

    return best;
}

TenpaiInfo AnalyzeTenpai(const std::array<int, kNumTileTypes>& hand13_counts,
                         const std::vector<Meld>& melds,
                         const WinContext& base_ctx,
                         const std::array<int, kNumTileTypes>& dora_table,
                         int red5_in_hand_and_melds,
                         const std::array<int, kNumTileTypes>& remaining_live,
                         const std::vector<TileInstance>& own_discards) {
    TenpaiInfo info;
    const int open_melds = static_cast<int>(melds.size());
    if (open_melds > 4) return info;

    int sum13 = 0;
    for (int t = 0; t < kNumTileTypes; ++t) sum13 += hand13_counts[t];
    if (sum13 + open_melds * 3 != 13) return info;

    const bool is_closed = IsMeldListClosed(melds);
    std::array<bool, kNumTileTypes> discarded{};
    for (const auto& d : own_discards) {
        if (IsValidTile34(d.tile34)) discarded[d.tile34] = true;
    }

    double weighted_riichi_han_sum = 0.0;
    std::array<int, kNumTileTypes> tmp = hand13_counts;

    for (int t = 0; t < kNumTileTypes; ++t) {
        if (tmp[t] >= 4) continue;
        ++tmp[t];
        const bool is_win_shape = (CalcShanten(tmp, open_melds).overall == -1);
        if (!is_win_shape) {
            --tmp[t];
            continue;
        }

        WaitDetail w;
        w.tile34 = t;
        w.live_count = std::max(0, remaining_live[t]);

        if (discarded[t]) {
            info.is_furiten = true;
        }

        const int dora_total = base_ctx.dora_count + dora_table[t];

        WinContext ron_ctx = base_ctx;
        ron_ctx.is_tsumo = false;
        ron_ctx.dora_count = dora_total;
        ron_ctx.red5_count = red5_in_hand_and_melds;

        WinContext tsumo_ctx = ron_ctx;
        tsumo_ctx.is_tsumo = true;

        w.ron_eval = EvaluateWinHand(tmp, melds, t, ron_ctx);
        w.tsumo_eval = EvaluateWinHand(tmp, melds, t, tsumo_ctx);

        if (is_closed) {
            WinContext r_ron_ctx = ron_ctx;
            r_ron_ctx.is_riichi = true;
            WinContext r_tsumo_ctx = tsumo_ctx;
            r_tsumo_ctx.is_riichi = true;

            w.riichi_ron_eval = EvaluateWinHand(tmp, melds, t, r_ron_ctx);
            w.riichi_tsumo_eval = EvaluateWinHand(tmp, melds, t, r_tsumo_ctx);
        }

        --tmp[t];

        if (w.live_count > 0) {
            info.total_live_waits += w.live_count;

            if (w.ron_eval.valid) {
                if (!base_ctx.is_riichi && !base_ctx.is_double_riichi) {
                    info.has_yaku_without_riichi = true;
                }
                info.best_ron_han = std::max(info.best_ron_han, w.ron_eval.total_han);
                info.best_ron_points = std::max(info.best_ron_points, w.ron_eval.ron_points);
            }
            if (w.tsumo_eval.valid) {
                info.best_tsumo_han = std::max(info.best_tsumo_han, w.tsumo_eval.total_han);
                info.best_tsumo_points = std::max(info.best_tsumo_points, w.tsumo_eval.tsumo_total);
            }

            const YakuResult& limit_ron = is_closed ? w.riichi_ron_eval : w.ron_eval;
            const YakuResult& limit_tsumo = is_closed ? w.riichi_tsumo_eval : w.tsumo_eval;

            if ((limit_ron.valid && limit_ron.tier >= LimitTier::Mangan) ||
                (limit_tsumo.valid && limit_tsumo.tier >= LimitTier::Mangan)) {
                info.hits_mangan = true;
            }
            if ((limit_ron.valid && limit_ron.tier >= LimitTier::Haneman) ||
                (limit_tsumo.valid && limit_tsumo.tier >= LimitTier::Haneman)) {
                info.hits_haneman = true;
            }

            if (w.ron_eval.HasYaku("Full Straight") ||
                w.tsumo_eval.HasYaku("Full Straight") ||
                w.riichi_ron_eval.HasYaku("Full Straight") ||
                w.riichi_tsumo_eval.HasYaku("Full Straight")) {
                info.has_ittsu_wait = true;
            }

            int eval_han = 0;
            if (limit_tsumo.valid) eval_han = std::max(eval_han, limit_tsumo.total_han);
            if (limit_ron.valid) eval_han = std::max(eval_han, limit_ron.total_han);
            weighted_riichi_han_sum += static_cast<double>(eval_han) * static_cast<double>(w.live_count);
        }

        info.waits.push_back(std::move(w));
    }

    info.is_tenpai = !info.waits.empty();
    if (info.total_live_waits > 0) {
        info.avg_riichi_han = weighted_riichi_han_sum / static_cast<double>(info.total_live_waits);
    }
    return info;
}

} // namespace mj
