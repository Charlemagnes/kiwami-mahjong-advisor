#include "core/shanten.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace mj {

namespace {

constexpr int kNegInf = -100;

// Per-suit decomposition summary:
//   max_t[m][has_pair][has_pairable_single] = max taatsu achievable (with m + t <= max_m).
// When has_pair == 1, has_pairable_single is always stored at index 0.
struct SuitDecomp {
    int max_t[5][2][2];

    SuitDecomp() {
        for (int m = 0; m < 5; ++m) {
            for (int p = 0; p < 2; ++p) {
                for (int hp = 0; hp < 2; ++hp) {
                    max_t[m][p][hp] = kNegInf;
                }
            }
        }
    }

    void Record(int m, int has_pair, int hp, int t) {
        if (m < 0 || m > 4) return;
        const int hp_idx = has_pair ? 0 : hp;
        if (t > max_t[m][has_pair][hp_idx]) {
            max_t[m][has_pair][hp_idx] = t;
        }
    }
};

bool HasPairableSingleSuit(const std::array<int, 9>& rem, const std::array<int, 9>& orig) {
    for (int i = 0; i < 9; ++i) {
        if (rem[i] > 0 && orig[i] < 4) return true;
    }
    return false;
}

void ExtractTaatsu(std::array<int, 9>& c,
                   int idx,
                   int m,
                   int t,
                   int max_m,
                   int has_pair,
                   const std::array<int, 9>& orig,
                   SuitDecomp& out) {
    while (idx < 9 && c[idx] == 0) ++idx;

    if (idx >= 9 || m + t >= max_m) {
        const int hp = has_pair ? 0 : (HasPairableSingleSuit(c, orig) ? 1 : 0);
        out.Record(m, has_pair, hp, t);
        return;
    }

    // Upper-bound pruning: count remaining tiles.
    int rem_tiles = 0;
    for (int k = idx; k < 9; ++k) rem_tiles += c[k];
    const int best_possible_t = std::min(max_m - m, t + rem_tiles / 2);
    if (has_pair) {
        if (best_possible_t <= out.max_t[m][1][0]) return;
    } else {
        // Cannot prune safely if hp==1 isn't already at least as good.
        if (best_possible_t < out.max_t[m][0][1]) return;
        if (best_possible_t == out.max_t[m][0][1] && out.max_t[m][0][1] >= out.max_t[m][0][0]) return;
    }

    // Pair taatsu (requires a 3rd copy to exist in the deck: orig[idx] < 4).
    if (c[idx] >= 2 && orig[idx] < 4) {
        c[idx] -= 2;
        ExtractTaatsu(c, idx, m, t + 1, max_m, has_pair, orig, out);
        c[idx] += 2;
    }

    // Ryanmen / penchan taatsu (idx, idx+1) — valid if at least one completing end has < 4 copies in hand.
    if (idx <= 7 && c[idx + 1] >= 1) {
        const bool can_left = (idx > 0 && orig[idx - 1] < 4);
        const bool can_right = (idx + 2 < 9 && orig[idx + 2] < 4);
        if (can_left || can_right) {
            --c[idx];
            --c[idx + 1];
            ExtractTaatsu(c, idx, m, t + 1, max_m, has_pair, orig, out);
            ++c[idx];
            ++c[idx + 1];
        }
    }

    // Kanchan taatsu (idx, idx+2) — valid if middle tile has < 4 copies in hand.
    if (idx <= 6 && c[idx + 2] >= 1 && orig[idx + 1] < 4) {
        --c[idx];
        --c[idx + 2];
        ExtractTaatsu(c, idx, m, t + 1, max_m, has_pair, orig, out);
        ++c[idx];
        ++c[idx + 2];
    }

    // Skip current tile (may remain as pairable single or combine differently).
    ExtractTaatsu(c, idx + 1, m, t, max_m, has_pair, orig, out);
}

void ExtractMentsu(std::array<int, 9>& c,
                   int idx,
                   int m,
                   int max_m,
                   int has_pair,
                   const std::array<int, 9>& orig,
                   SuitDecomp& out) {
    while (idx < 9 && c[idx] == 0) ++idx;

    if (idx >= 9 || m >= max_m) {
        ExtractTaatsu(c, 0, m, 0, max_m, has_pair, orig, out);
        return;
    }

    // Triplet.
    if (c[idx] >= 3) {
        c[idx] -= 3;
        ExtractMentsu(c, idx, m + 1, max_m, has_pair, orig, out);
        c[idx] += 3;
    }

    // Sequence.
    if (idx <= 6 && c[idx + 1] >= 1 && c[idx + 2] >= 1) {
        --c[idx];
        --c[idx + 1];
        --c[idx + 2];
        ExtractMentsu(c, idx, m + 1, max_m, has_pair, orig, out);
        ++c[idx];
        ++c[idx + 1];
        ++c[idx + 2];
    }

    // Leave for taatsu / floating tiles.
    ExtractMentsu(c, idx + 1, m, max_m, has_pair, orig, out);
}

SuitDecomp AnalyzeSuit(const std::array<int, kNumTileTypes>& counts,
                       const std::array<int, kNumTileTypes>& orig_counts,
                       int suit,
                       int max_m) {
    SuitDecomp out;
    std::array<int, 9> c{};
    std::array<int, 9> orig{};
    const int base = suit * 9;
    int sum = 0;
    for (int i = 0; i < 9; ++i) {
        c[i] = counts[base + i];
        orig[i] = orig_counts[base + i];
        sum += c[i];
    }

    if (sum == 0) {
        out.Record(0, 0, 0, 0);
        return out;
    }

    // Case 1: No pair taken from this suit.
    ExtractMentsu(c, 0, 0, max_m, 0, orig, out);

    // Case 2: One pair taken from this suit.
    for (int i = 0; i < 9; ++i) {
        if (c[i] >= 2) {
            c[i] -= 2;
            ExtractMentsu(c, 0, 0, max_m, 1, orig, out);
            c[i] += 2;
        }
    }

    return out;
}

SuitDecomp AnalyzeHonors(const std::array<int, kNumTileTypes>& counts,
                         const std::array<int, kNumTileTypes>& orig_counts,
                         int max_m) {
    // Accumulate honor states across all 7 honor tiles (27..33).
    SuitDecomp cur;
    cur.Record(0, 0, 0, 0);

    for (int t = 27; t < kNumTileTypes; ++t) {
        const int c = counts[t];
        if (c == 0) continue;
        const int orig = orig_counts[t];

        SuitDecomp next;
        for (int m = 0; m <= max_m; ++m) {
            for (int p = 0; p < 2; ++p) {
                for (int hp = 0; hp < 2; ++hp) {
                    const int prev_t = cur.max_t[m][p][hp];
                    if (prev_t == kNegInf) continue;

                    if (c >= 3) {
                        // Take triplet (+1 mentsu); if c == 4, leftover single is unpairable (orig == 4).
                        if (m + 1 <= max_m) {
                            const int new_hp = (c == 4 && orig < 4) ? 1 : hp;
                            next.Record(m + 1, p, new_hp, std::min(max_m - (m + 1), prev_t));
                        }
                        // Also allow breaking a triplet into a pair (only matters if already at max_m).
                        if (p == 0) {
                            next.Record(m, 1, 0, std::min(max_m - m, prev_t));
                        }
                        // Or leave as pair-taatsu (if orig < 4) / pairable single.
                        const int add_t = (orig < 4) ? 1 : 0;
                        const int new_hp = (orig < 4) ? 1 : hp;
                        next.Record(m, p, new_hp, std::min(max_m - m, prev_t + add_t));
                    } else if (c == 2) {
                        // Use as pair.
                        if (p == 0) {
                            next.Record(m, 1, 0, std::min(max_m - m, prev_t));
                        }
                        // Use as pair-taatsu (if orig < 4) or just leave as floating pairable.
                        const int add_t = (orig < 4) ? 1 : 0;
                        const int new_hp = (orig < 4) ? 1 : hp;
                        next.Record(m, p, new_hp, std::min(max_m - m, prev_t + add_t));
                    } else { // c == 1
                        const int new_hp = (orig < 4) ? 1 : hp;
                        next.Record(m, p, new_hp, std::min(max_m - m, prev_t));
                    }
                }
            }
        }
        cur = next;
    }

    return cur;
}

SuitDecomp MergeDecomp(const SuitDecomp& a, const SuitDecomp& b, int max_m) {
    SuitDecomp out;
    for (int ma = 0; ma <= max_m; ++ma) {
        for (int pa = 0; pa < 2; ++pa) {
            for (int hpa = 0; hpa < 2; ++hpa) {
                const int ta = a.max_t[ma][pa][hpa];
                if (ta == kNegInf) continue;
                for (int mb = 0; mb + ma <= max_m; ++mb) {
                    for (int pb = 0; pb + pa <= 1; ++pb) {
                        for (int hpb = 0; hpb < 2; ++hpb) {
                            const int tb = b.max_t[mb][pb][hpb];
                            if (tb == kNegInf) continue;
                            const int m = ma + mb;
                            const int p = pa + pb;
                            const int hp = p ? 0 : ((hpa || hpb) ? 1 : 0);
                            const int t = std::min(max_m - m, ta + tb);
                            out.Record(m, p, hp, t);
                        }
                    }
                }
            }
        }
    }
    return out;
}

// Computes exact standard shanten targeting `target_mentsu` melds + 1 pair,
// using `orig_counts` to detect exhausted 4-of-a-kind tiles.
int CalcStandardShantenTarget(const std::array<int, kNumTileTypes>& counts,
                              int target_mentsu,
                              const std::array<int, kNumTileTypes>& orig_counts) {
    if (target_mentsu < 0) return kImpossibleShanten;

    if (target_mentsu == 0) {
        bool has_pairable = false;
        for (int t = 0; t < kNumTileTypes; ++t) {
            if (counts[t] >= 2) return -1;
            if (counts[t] >= 1 && orig_counts[t] < 4) has_pairable = true;
        }
        return has_pairable ? 0 : 1;
    }

    const SuitDecomp s0 = AnalyzeSuit(counts, orig_counts, 0, target_mentsu);
    const SuitDecomp s1 = AnalyzeSuit(counts, orig_counts, 1, target_mentsu);
    const SuitDecomp s2 = AnalyzeSuit(counts, orig_counts, 2, target_mentsu);
    const SuitDecomp sh = AnalyzeHonors(counts, orig_counts, target_mentsu);

    const SuitDecomp m01 = MergeDecomp(s0, s1, target_mentsu);
    const SuitDecomp m2h = MergeDecomp(s2, sh, target_mentsu);
    const SuitDecomp all = MergeDecomp(m01, m2h, target_mentsu);

    int best = kImpossibleShanten;
    for (int m = 0; m <= target_mentsu; ++m) {
        for (int p = 0; p < 2; ++p) {
            for (int hp = 0; hp < 2; ++hp) {
                const int raw_t = all.max_t[m][p][hp];
                if (raw_t == kNegInf) continue;
                const int t = std::min(target_mentsu - m, raw_t);
                int shanten = (target_mentsu - m) * 2 - t - p;
                if (p == 0 && m + t == target_mentsu && hp == 0) {
                    // All leftover singles are exhausted 4th copies (or none exist);
                    // cannot form a pair in 1 draw.
                    ++shanten;
                }
                if (shanten < best) best = shanten;
            }
        }
    }

    return best;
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

bool IsLegalFlushTile(int t34, int suit, bool pure_chinitsu) {
    if (!IsValidTile34(t34)) return false;
    if (pure_chinitsu) {
        return IsSuitTile(t34) && TileSuit(t34) == suit;
    }
    return IsHonorTile(t34) || (IsSuitTile(t34) && TileSuit(t34) == suit);
}

} // namespace

int CalcStandardShanten(const std::array<int, kNumTileTypes>& counts, int open_melds) {
    if (open_melds < 0 || open_melds > 4) return kImpossibleShanten;
    const int target_mentsu = 4 - open_melds;
    return CalcStandardShantenTarget(counts, target_mentsu, counts);
}

int CalcChiitoitsuShanten(const std::array<int, kNumTileTypes>& counts, int open_melds) {
    if (open_melds > 0) return kImpossibleShanten;
    int pairs = 0;
    int kinds = 0;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (counts[t] >= 1) ++kinds;
        if (counts[t] >= 2) ++pairs;
    }
    return 6 - pairs + std::max(0, 7 - kinds);
}

int CalcKokushiShanten(const std::array<int, kNumTileTypes>& counts, int open_melds) {
    if (open_melds > 0) return kImpossibleShanten;
    static constexpr int kYaochuu[13] = {
        0, 8, 9, 17, 18, 26, 27, 28, 29, 30, 31, 32, 33
    };
    int unique = 0;
    bool has_pair = false;
    for (int t : kYaochuu) {
        if (counts[t] >= 1) ++unique;
        if (counts[t] >= 2) has_pair = true;
    }
    return 13 - unique - (has_pair ? 1 : 0);
}

ShantenResult CalcShanten(const std::array<int, kNumTileTypes>& counts, int open_melds) {
    ShantenResult res;
    res.standard = CalcStandardShanten(counts, open_melds);
    res.chiitoitsu = CalcChiitoitsuShanten(counts, open_melds);
    res.kokushi = CalcKokushiShanten(counts, open_melds);
    res.overall = std::min({ res.standard, res.chiitoitsu, res.kokushi });
    return res;
}

IttsuShantenResult CalcIttsuShanten(const std::array<int, kNumTileTypes>& counts,
                                    const std::vector<Meld>& melds,
                                    int suit,
                                    const std::array<int, kNumTileTypes>& visible_counts) {
    IttsuShantenResult res;
    if (suit < 0 || suit > 2) {
        res.dead_suit = true;
        return res;
    }
    res.suit = suit;

    int non_ittsu_melds = 0;
    for (const auto& m : melds) {
        const int base = MeldBaseTile(m);
        bool used_as_ittsu_seg = false;
        if (m.type == MeldType::Chi && IsSuitTile(base) && TileSuit(base) == suit) {
            const int rank = base % 9;
            if (rank == 0 || rank == 3 || rank == 6) {
                const int seg = rank / 3;
                const uint8_t seg_bit = static_cast<uint8_t>(1u << seg);
                if ((res.completed_segments_mask & seg_bit) == 0) {
                    res.completed_segments_mask |= seg_bit;
                    res.open_segments_mask |= seg_bit;
                    res.owned_mask_9bit |= static_cast<uint16_t>(0x7u << (seg * 3));
                    used_as_ittsu_seg = true;
                }
            }
        }
        if (!used_as_ittsu_seg) {
            ++non_ittsu_melds;
        }
    }

    if (non_ittsu_melds > 1) {
        res.dead_suit = true;
        res.shanten = kImpossibleShanten;
        return res;
    }

    std::array<int, kNumTileTypes> rem = counts;
    int missing_ittsu_tiles = 0;

    for (int seg = 0; seg < 3; ++seg) {
        const uint8_t seg_bit = static_cast<uint8_t>(1u << seg);
        if ((res.open_segments_mask & seg_bit) != 0) continue;

        bool seg_complete_in_hand = true;
        for (int k = 0; k < 3; ++k) {
            const int r = seg * 3 + k;
            const int t = suit * 9 + r;
            const uint16_t rank_bit = static_cast<uint16_t>(1u << r);
            if (counts[t] >= 1) {
                res.owned_mask_9bit |= rank_bit;
                --rem[t];
            } else {
                seg_complete_in_hand = false;
                res.missing_mask_9bit |= rank_bit;
                ++missing_ittsu_tiles;
                if (visible_counts[t] >= 4) {
                    res.dead_suit = true;
                    res.shanten = kImpossibleShanten;
                    return res;
                }
            }
        }

        if (seg_complete_in_hand) {
            res.completed_segments_mask |= seg_bit;
        }
    }

    const int target_mentsu = 1 - non_ittsu_melds;
    const int leftover_shanten = CalcStandardShantenTarget(rem, target_mentsu, counts);
    if (leftover_shanten == kImpossibleShanten) {
        res.dead_suit = true;
        res.shanten = kImpossibleShanten;
        return res;
    }

    res.shanten = missing_ittsu_tiles + leftover_shanten;
    return res;
}

int CalcFlushShanten(const std::array<int, kNumTileTypes>& counts,
                     const std::vector<Meld>& melds,
                     int suit,
                     bool pure_chinitsu) {
    if (suit < 0 || suit > 2) return kImpossibleShanten;

    for (const auto& m : melds) {
        if (!m.tiles.empty()) {
            for (const auto& mt : m.tiles) {
                if (!IsLegalFlushTile(mt.tile34, suit, pure_chinitsu)) {
                    return kImpossibleShanten;
                }
            }
        } else {
            const int base = MeldBaseTile(m);
            if (!IsLegalFlushTile(base, suit, pure_chinitsu)) {
                return kImpossibleShanten;
            }
            if (m.type == MeldType::Chi) {
                if (!IsLegalFlushTile(base + 1, suit, pure_chinitsu) ||
                    !IsLegalFlushTile(base + 2, suit, pure_chinitsu)) {
                    return kImpossibleShanten;
                }
            }
        }
    }

    std::array<int, kNumTileTypes> filtered{};
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (IsLegalFlushTile(t, suit, pure_chinitsu)) {
            filtered[t] = counts[t];
        }
    }

    const int open_melds = static_cast<int>(melds.size());
    int best = CalcStandardShanten(filtered, open_melds);
    if (open_melds == 0) {
        best = std::min(best, CalcChiitoitsuShanten(filtered, 0));
    }
    return best;
}

UkeireResult CalcUkeire(const std::array<int, kNumTileTypes>& counts,
                        int open_melds,
                        const std::array<int, kNumTileTypes>& remaining_live) {
    UkeireResult res;
    res.base_shanten = CalcShanten(counts, open_melds).overall;
    if (res.base_shanten <= -1 || res.base_shanten >= kImpossibleShanten) {
        return res;
    }

    std::array<int, kNumTileTypes> tmp = counts;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (remaining_live[t] <= 0 || tmp[t] >= 4) continue;
        ++tmp[t];
        const int next_shanten = CalcShanten(tmp, open_melds).overall;
        --tmp[t];
        if (next_shanten < res.base_shanten) {
            res.tiles.push_back({ t, remaining_live[t] });
            res.total_count += remaining_live[t];
        }
    }
    return res;
}

UkeireResult CalcIttsuUkeire(const std::array<int, kNumTileTypes>& counts,
                             const std::vector<Meld>& melds,
                             int suit,
                             const std::array<int, kNumTileTypes>& visible_counts,
                             const std::array<int, kNumTileTypes>& remaining_live) {
    UkeireResult res;
    const IttsuShantenResult base = CalcIttsuShanten(counts, melds, suit, visible_counts);
    res.base_shanten = base.shanten;
    if (base.dead_suit || base.shanten <= -1 || base.shanten >= kImpossibleShanten) {
        return res;
    }

    std::array<int, kNumTileTypes> tmp = counts;
    for (int t = 0; t < kNumTileTypes; ++t) {
        if (remaining_live[t] <= 0 || tmp[t] >= 4) continue;
        ++tmp[t];
        const IttsuShantenResult next = CalcIttsuShanten(tmp, melds, suit, visible_counts);
        --tmp[t];
        if (!next.dead_suit && next.shanten < base.shanten) {
            res.tiles.push_back({ t, remaining_live[t] });
            res.total_count += remaining_live[t];
        }
    }
    return res;
}

} // namespace mj
