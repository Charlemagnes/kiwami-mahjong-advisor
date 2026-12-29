#pragma once

#include <array>
#include <string>
#include <vector>

#include "core/tiles.h"

namespace mj {

enum class LimitTier : int {
    None = 0,
    Normal = 1,
    Mangan = 2,
    Haneman = 3,
    Baiman = 4,
    Sanbaiman = 5,
    Yakuman = 6,
};

const char* LimitTierName(LimitTier tier);

struct WinContext {
    bool is_tsumo = false;
    bool is_riichi = false;
    bool is_double_riichi = false;
    bool is_ippatsu = false;
    bool is_dealer = false;
    int seat_wind = 0;       // 0=E, 1=S, 2=W, 3=N
    int round_wind = 0;      // 0=E, 1=S, 2=W, 3=N
    int dora_count = 0;      // upper dora + ura dora already counted
    int red5_count = 0;
    bool kuitan_enabled = true;
    int min_han = 1;         // 1 normally, 2 for Two-Han Minimum rule
    int honba = 0;
};

struct YakuEntry {
    std::string name;
    int han = 0;
    bool is_yakuman = false;
};

struct YakuResult {
    bool valid = false;
    int yaku_han = 0;        // han excluding dora/red5 (must be >= min_han to win)
    int dora_han = 0;        // dora + red5 (only added if yaku_han > 0)
    int total_han = 0;
    int fu = 0;
    int yakuman_count = 0;
    int base_points = 0;     // Riichi base points (fu * 2^(han+2) or limit base)
    int ron_points = 0;      // total paid on Ron (excluding honba bonus)
    int tsumo_oya_pay = 0;   // dealer payment on non-dealer Tsumo
    int tsumo_ko_pay = 0;    // non-dealer payment on Tsumo
    int tsumo_total = 0;     // total received on Tsumo
    LimitTier tier = LimitTier::None;
    std::vector<YakuEntry> yaku_list;

    bool HasYaku(const char* exact_name) const;
    int DisplayPoints(bool is_tsumo) const { return is_tsumo ? tsumo_total : ron_points; }
};

struct WaitDetail {
    int tile34 = -1;
    int live_count = 0;
    YakuResult ron_eval;
    YakuResult tsumo_eval;
    YakuResult riichi_ron_eval;
    YakuResult riichi_tsumo_eval;
};

struct TenpaiInfo {
    bool is_tenpai = false;
    bool is_furiten = false;
    bool has_yaku_without_riichi = false;
    bool has_ittsu_wait = false;
    bool hits_mangan = false;          // any live wait hits Mangan+ (with Riichi if closed)
    bool hits_haneman = false;         // any live wait hits Haneman+ (with Riichi if closed)
    int total_live_waits = 0;
    int best_ron_han = 0;
    int best_tsumo_han = 0;
    int best_ron_points = 0;
    int best_tsumo_points = 0;
    double avg_riichi_han = 0.0;
    std::vector<WaitDetail> waits;
};

// Evaluates a completed 14-tile hand (closed_counts + melds) winning on win_tile34.
// closed_counts must INCLUDE win_tile34 (total closed tiles + 3*melds.size() == 14).
YakuResult EvaluateWinHand(const std::array<int, kNumTileTypes>& closed_counts,
                           const std::vector<Meld>& melds,
                           int win_tile34,
                           const WinContext& ctx);

// Evaluates all 34 potential winning tiles for a 13-tile tenpai hand.
// hand13_counts must EXCLUDE the winning tile (total closed tiles + 3*melds.size() == 13).
TenpaiInfo AnalyzeTenpai(const std::array<int, kNumTileTypes>& hand13_counts,
                         const std::vector<Meld>& melds,
                         const WinContext& base_ctx,
                         const std::array<int, kNumTileTypes>& dora_table,
                         int red5_in_hand_and_melds,
                         const std::array<int, kNumTileTypes>& remaining_live,
                         const std::vector<TileInstance>& own_discards);

} // namespace mj
