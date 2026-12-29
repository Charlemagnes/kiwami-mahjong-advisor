#pragma once

#include <array>
#include <vector>

#include "core/tiles.h"

namespace mj {

constexpr int kImpossibleShanten = 99;

struct ShantenResult {
    int overall = kImpossibleShanten;    // -1 = winning (agari), 0 = tenpai, 1 = iishanten, etc.
    int standard = kImpossibleShanten;
    int chiitoitsu = kImpossibleShanten;
    int kokushi = kImpossibleShanten;
};

struct IttsuShantenResult {
    int shanten = kImpossibleShanten;
    int suit = -1;                      // 0=m, 1=p, 2=s
    uint16_t owned_mask_9bit = 0;       // bit i set if rank (i+1) is covered by hand or ittsu chi meld
    uint16_t missing_mask_9bit = 0;     // bit i set if rank (i+1) is still needed
    uint8_t completed_segments_mask = 0;// bit 0: 123, bit 1: 456, bit 2: 789 (in hand or open chi)
    uint8_t open_segments_mask = 0;     // bit 0: 123, bit 1: 456, bit 2: 789 (already melded)
    bool dead_suit = false;             // true if impossible due to melds or 0 remaining copies
};

struct UkeireTile {
    int tile34 = -1;
    int remaining = 0;
};

struct UkeireResult {
    int base_shanten = kImpossibleShanten;
    int total_count = 0;
    std::vector<UkeireTile> tiles;
};

int CalcStandardShanten(const std::array<int, kNumTileTypes>& counts, int open_melds = 0);
int CalcChiitoitsuShanten(const std::array<int, kNumTileTypes>& counts, int open_melds = 0);
int CalcKokushiShanten(const std::array<int, kNumTileTypes>& counts, int open_melds = 0);
ShantenResult CalcShanten(const std::array<int, kNumTileTypes>& counts, int open_melds = 0);

// Exact Full Straight (Ikkitsuukan) shanten for a single suit (0=m, 1=p, 2=s).
// visible_counts: tiles already visible in own hand, melds, discards, and dora indicators.
IttsuShantenResult CalcIttsuShanten(const std::array<int, kNumTileTypes>& counts,
                                    const std::vector<Meld>& melds,
                                    int suit,
                                    const std::array<int, kNumTileTypes>& visible_counts);

// Exact Flush shanten (Honitsu if pure_chinitsu==false, Chinitsu if true) for suit 0=m, 1=p, 2=s.
int CalcFlushShanten(const std::array<int, kNumTileTypes>& counts,
                     const std::vector<Meld>& melds,
                     int suit,
                     bool pure_chinitsu);

// Computes all tile draws (with remaining_live[t] > 0) that strictly reduce overall shanten.
UkeireResult CalcUkeire(const std::array<int, kNumTileTypes>& counts,
                        int open_melds,
                        const std::array<int, kNumTileTypes>& remaining_live);

// Computes all tile draws (with remaining_live[t] > 0) that strictly reduce Ittsu shanten for `suit`.
UkeireResult CalcIttsuUkeire(const std::array<int, kNumTileTypes>& counts,
                             const std::vector<Meld>& melds,
                             int suit,
                             const std::array<int, kNumTileTypes>& visible_counts,
                             const std::array<int, kNumTileTypes>& remaining_live);

} // namespace mj
