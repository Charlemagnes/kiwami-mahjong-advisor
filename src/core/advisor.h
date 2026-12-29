#pragma once

#include <string>
#include <vector>

#include "core/shanten.h"
#include "core/tiles.h"
#include "core/yaku_scorer.h"

namespace mj {

enum class DangerLevel : int {
    Safe = 0,     // Genbutsu against all Riichi opponents (or no opponent in Riichi)
    Low = 1,      // Suji or kabe/terminal safe-ish
    Medium = 2,   // Normal live tile vs Riichi
    High = 3,     // Dora / central live tile vs Riichi
};

const char* DangerLevelName(DangerLevel lvl);

struct SafetyInfo {
    DangerLevel level = DangerLevel::Safe;
    bool genbutsu_all = true;
    bool any_riichi_opponent = false;
    int score = 100;          // 0 (most dangerous) .. 100 (safest)
    std::string reason;
};

struct DiscardCandidate {
    int hand_index = -1;      // index into human.hand (0..13)
    TileInstance tile;        // exact TileInstance recommended to discard
    ShantenResult shanten;
    int ukeire_count = 0;     // immediate live improving tiles
    double expected_next_waits = 0.0; // 2-step lookahead wait breadth (used at 1-shanten)
    int dora_kept = 0;
    IttsuShantenResult best_ittsu;
    int best_honitsu_shanten = kImpossibleShanten;
    int best_chinitsu_shanten = kImpossibleShanten;
    bool recommend_riichi = false;
    TenpaiInfo tenpai;
    SafetyInfo safety;
    double utility_score = 0.0;
    std::string reason;
    std::vector<UkeireTile> top_ukeire;
};

struct CallAdvice {
    uint32_t action_mask = ActionMask::kPass; // kPass, kChi, kPonOrKan, kDaiminkan, kRon, kTsumo, kNineTerm
    std::string label;                        // e.g. "CALL CHI 4s-5s-6s", "CALL RON!", "PASS"
    std::vector<int> consume_hand_tiles34;    // tiles from own hand used for Chi/Pon/Kan
    bool recommended = false;
    int shanten_after = kImpossibleShanten;
    int goal_shanten_after = kImpossibleShanten;
    YakuResult win_eval;                      // populated for Ron/Tsumo
    std::string reason;
};

enum class ActionKind : int {
    None = 0,
    Discard,
    RiichiDiscard,
    Tsumo,
    Ron,
    Chi,
    Pon,
    Kan,
    NineTerminalDraw,
    Pass,
    Wait,
};

struct AdviceResult {
    bool valid = false;
    ObjectiveMode requested_goal = ObjectiveMode::Auto;
    ObjectiveMode effective_goal = ObjectiveMode::WinFast;
    ActionKind primary_action = ActionKind::Wait;
    std::string primary_title;       // e.g. "DISCARD 9s" / "DECLARE RIICHI + DISCARD 7m" / "CALL CHI 4s-5s-6s"
    std::string primary_subtitle;    // concise tactical explanation
    int recommended_hand_index = -1; // index into human.hand when primary_action is Discard/RiichiDiscard
    int cursor_delta = 0;            // recommended_hand_index - hovered_hand_idx
    bool cursor_on_best = false;

    ShantenResult current_shanten;
    IttsuShantenResult best_ittsu;   // tracked across current hand (always computed for display)
    int best_honitsu_suit = -1;
    int best_honitsu_shanten = kImpossibleShanten;
    int best_chinitsu_suit = -1;
    int best_chinitsu_shanten = kImpossibleShanten;
    int dora_in_hand = 0;
    bool any_riichi_opponent = false;
    bool is_warning = false;         // true when accepting a win would miss active goal

    std::vector<DiscardCandidate> candidates; // sorted best -> worst (top 4+ shown in UI)
    std::vector<CallAdvice> call_options;     // populated for call prompts or optional self-turn actions
    TenpaiInfo active_tenpai;                 // populated when already in tenpai or best discard reaches tenpai
    YakuResult win_hand_eval;                 // populated for Tsumo/Ron
    std::string goal_note;                    // extra note (e.g., "Need 4s, 7s for Full Straight")
};

SafetyInfo EvaluateSafety(int tile34, const GameState& state);

ObjectiveMode ResolveEffectiveGoal(ObjectiveMode requested_mode,
                                   const GameState& state,
                                   const CompletionFlags& completion);

AdviceResult EvaluateGameState(const GameState& state,
                               ObjectiveMode requested_goal,
                               const CompletionFlags& completion);

} // namespace mj
