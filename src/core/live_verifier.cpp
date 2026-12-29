#include "core/live_verifier.h"
#include "core/shanten.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace mj {

namespace {

const char* ActionKindName(ActionKind kind) {
    switch (kind) {
        case ActionKind::None:             return "None";
        case ActionKind::Discard:          return "Discard";
        case ActionKind::RiichiDiscard:    return "RiichiDiscard";
        case ActionKind::Tsumo:            return "Tsumo";
        case ActionKind::Ron:              return "Ron";
        case ActionKind::Chi:              return "Chi";
        case ActionKind::Pon:              return "Pon";
        case ActionKind::Kan:              return "Kan";
        case ActionKind::NineTerminalDraw: return "NineTerminalDraw";
        case ActionKind::Pass:             return "Pass";
        case ActionKind::Wait:             return "Wait";
    }
    return "Unknown";
}

const char* MeldTypeName(MeldType type) {
    switch (type) {
        case MeldType::Pon:       return "Pon";
        case MeldType::Chi:       return "Chi";
        case MeldType::Ankan:     return "Ankan";
        case MeldType::Daiminkan: return "Daiminkan";
        case MeldType::Kakan:     return "Kakan";
    }
    return "Unknown";
}

bool IsKanMeld(MeldType type) {
    return type == MeldType::Ankan || type == MeldType::Daiminkan || type == MeldType::Kakan;
}

std::string EscapeJsonString(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char ch : input) {
        switch (ch) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

void AppendJsonString(std::ostringstream& os, const std::string& s) {
    os << '\"' << EscapeJsonString(s) << '\"';
}

void AppendJsonStringArray(std::ostringstream& os, const std::vector<std::string>& items) {
    os << '[';
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) os << ',';
        AppendJsonString(os, items[i]);
    }
    os << ']';
}

void AppendJsonTile(std::ostringstream& os, const TileInstance& t) {
    os << "{\"id\":" << t.kiwami_id
       << ",\"t34\":" << t.tile34
       << ",\"name\":";
    AppendJsonString(os, Tile34ToShortName(t.tile34, t.is_red5));
    if (t.riichi_or_called_flag) {
        os << ",\"flagged\":true";
    }
    os << '}';
}

void AppendJsonTileArray(std::ostringstream& os, const std::vector<TileInstance>& tiles) {
    os << '[';
    for (size_t i = 0; i < tiles.size(); ++i) {
        if (i > 0) os << ',';
        AppendJsonTile(os, tiles[i]);
    }
    os << ']';
}

std::string FormatTileList(const std::vector<TileInstance>& tiles) {
    std::string out;
    for (size_t i = 0; i < tiles.size(); ++i) {
        if (i > 0) out.push_back(' ');
        out += Tile34ToShortName(tiles[i].tile34, tiles[i].is_red5);
    }
    return out;
}

bool ValidateSingleTile(const TileInstance& t,
                        const char* zone,
                        int seat,
                        std::vector<std::string>& errors) {
    if (!IsValidTile34(t.tile34)) {
        std::ostringstream msg;
        msg << "Invalid tile34=" << t.tile34 << " (id=" << t.kiwami_id << ") in " << zone;
        if (seat >= 0) msg << " seat " << seat;
        errors.push_back(msg.str());
        return false;
    }
    if (t.kiwami_id >= 0) {
        if (t.kiwami_id >= 136) {
            std::ostringstream msg;
            msg << "Out-of-range kiwami_id=" << t.kiwami_id << " in " << zone;
            if (seat >= 0) msg << " seat " << seat;
            errors.push_back(msg.str());
            return false;
        }
        const int mapped = KiwamiTileIdToTile34(t.kiwami_id);
        if (t.tile34 != mapped) {
            std::ostringstream msg;
            msg << "Tile mapping mismatch for kiwami_id=" << t.kiwami_id
                << " (tile34=" << t.tile34 << ", expected=" << mapped << ") in " << zone;
            if (seat >= 0) msg << " seat " << seat;
            errors.push_back(msg.str());
            return false;
        }
    }
    return true;
}

} // namespace

InvariantReport VerifyLiveState(const GameState& state,
                                const AdviceResult& advice,
                                const RawVerifyHint* hint) {
    InvariantReport report;

    // 1. PE timestamp check when hint is supplied.
    if (hint && hint->has_hint) {
        ++report.checks_run;
        if (hint->timestamp_matches) {
            ++report.checks_passed;
        } else {
            char buf[96]{};
            std::snprintf(buf, sizeof(buf),
                          "PE timestamp mismatch (observed=0x%08X)", hint->pe_timestamp);
            report.errors.emplace_back(buf);
        }
    }

    if (state.IsDealingOrPreDeal()) {
        report.notes.push_back("Pre-deal / dealing in progress (live checks paused)");
        report.ok = report.errors.empty();
        return report;
    }

    const bool is_round_over = state.IsRoundOrMatchOver();

    // 2. Seat indices, round wind, kyoku, and seat_wind permutation.
    {
        ++report.checks_run;
        bool ok = true;
        auto check_range = [&](int val, const char* name) {
            if (val < 0 || val > 3) {
                report.errors.push_back(std::string(name) + " out of [0,3]: " + std::to_string(val));
                ok = false;
            }
        };
        check_range(state.human_seat, "human_seat");
        check_range(state.dealer_seat, "dealer_seat");
        check_range(state.current_turn_seat, "current_turn_seat");
        check_range(state.round_wind, "round_wind");
        check_range(state.kyoku, "kyoku");

        bool seen_wind[4]{};
        for (int s = 0; s < 4; ++s) {
            const int w = state.players[s].seat_wind;
            if (w < 0 || w > 3) {
                report.errors.push_back("seat_wind out of [0,3] for seat " + std::to_string(s) +
                                        ": " + std::to_string(w));
                ok = false;
            } else if (seen_wind[w]) {
                report.errors.push_back("Duplicate seat_wind " + std::to_string(w) +
                                        " (" + WindShortName(w) + ") at seat " + std::to_string(s));
                ok = false;
            } else {
                seen_wind[w] = true;
            }
        }
        if (ok) ++report.checks_passed;
    }

    // 3. Table scalar ranges.
    {
        ++report.checks_run;
        bool ok = true;
        if (state.wall_remaining < 0 || state.wall_remaining > 122) {
            report.errors.push_back("wall_remaining out of [0,122]: " +
                                    std::to_string(state.wall_remaining));
            ok = false;
        }
        if (state.honba < 0 || state.honba > 30) {
            report.errors.push_back("honba out of [0,30]: " + std::to_string(state.honba));
            ok = false;
        }
        if (state.riichi_sticks < 0 || state.riichi_sticks > 30) {
            report.errors.push_back("riichi_sticks out of [0,30]: " +
                                    std::to_string(state.riichi_sticks));
            ok = false;
        }
        if (state.min_han != 1 && state.min_han != 2) {
            report.errors.push_back("min_han not in {1,2}: " + std::to_string(state.min_han));
            ok = false;
        }
        const size_t dora_count = state.dora_indicators.size();
        if (dora_count < 1 || dora_count > 5) {
            report.errors.push_back("dora_indicators.size() out of [1,5]: " +
                                    std::to_string(dora_count));
            ok = false;
        }
        if (ok) ++report.checks_passed;
    }

    // 4. Individual tile validity & mapping check.
    bool any_kiwami_id = false;
    {
        ++report.checks_run;
        bool ok = true;
        for (const auto& ind : state.dora_indicators) {
            if (ind.kiwami_id >= 0) any_kiwami_id = true;
            if (!ValidateSingleTile(ind, "dora_indicators", -1, report.errors)) ok = false;
        }
        for (int s = 0; s < 4; ++s) {
            const auto& p = state.players[s];
            for (const auto& t : p.hand) {
                if (t.kiwami_id >= 0) any_kiwami_id = true;
                if (!ValidateSingleTile(t, "hand", s, report.errors)) ok = false;
            }
            for (const auto& m : p.melds) {
                for (const auto& t : m.tiles) {
                    if (t.kiwami_id >= 0) any_kiwami_id = true;
                    if (!ValidateSingleTile(t, "meld", s, report.errors)) ok = false;
                }
            }
            for (const auto& t : p.discards) {
                if (t.kiwami_id >= 0) any_kiwami_id = true;
                if (!ValidateSingleTile(t, "discards", s, report.errors)) ok = false;
            }
        }
        if (ok) ++report.checks_passed;
    }

    bool saw_ron_overlap = false;

    // 5. Tile ID uniqueness across [0, 135].
    {
        ++report.checks_run;
        bool ok = true;
        bool seen_in_hand_meld_dora[136]{};
        bool seen_in_hand[136]{};
        bool seen_in_meld[136]{};
        bool seen_in_discards[136]{};
        bool seen_in_play_excl_dora[136]{};

        auto mark_hand_or_dora = [&](const TileInstance& t, const char* zone, int seat) {
            if (t.kiwami_id < 0 || t.kiwami_id >= 136) return;
            if (seen_in_hand_meld_dora[t.kiwami_id]) {
                std::ostringstream msg;
                msg << "Duplicate kiwami_id=" << t.kiwami_id
                    << " (" << Tile34ToShortName(t.tile34, t.is_red5) << ") in " << zone;
                if (seat >= 0) msg << " seat " << seat;
                report.errors.push_back(msg.str());
                ok = false;
            }
            seen_in_hand_meld_dora[t.kiwami_id] = true;
            if (seat >= 0) {
                seen_in_hand[t.kiwami_id] = true;
                seen_in_play_excl_dora[t.kiwami_id] = true;
            }
        };

        for (const auto& ind : state.dora_indicators) {
            mark_hand_or_dora(ind, "dora_indicators", -1);
        }
        for (int s = 0; s < 4; ++s) {
            const auto& p = state.players[s];
            for (const auto& t : p.hand) {
                mark_hand_or_dora(t, "hand", s);
            }
            for (const auto& m : p.melds) {
                for (const auto& t : m.tiles) {
                    if (t.kiwami_id < 0 || t.kiwami_id >= 136) continue;
                    if (seen_in_hand_meld_dora[t.kiwami_id]) {
                        report.errors.push_back(
                            "Duplicate kiwami_id=" + std::to_string(t.kiwami_id) +
                            " (" + Tile34ToShortName(t.tile34, t.is_red5) +
                            ") in meld seat " + std::to_string(s));
                        ok = false;
                    }
                    seen_in_hand_meld_dora[t.kiwami_id] = true;
                    seen_in_meld[t.kiwami_id] = true;
                    seen_in_play_excl_dora[t.kiwami_id] = true;
                }
            }
        }
        for (int s = 0; s < 4; ++s) {
            const auto& p = state.players[s];
            for (const auto& d : p.discards) {
                if (d.kiwami_id < 0 || d.kiwami_id >= 136) continue;
                if (seen_in_discards[d.kiwami_id]) {
                    report.errors.push_back(
                        "Duplicate kiwami_id=" + std::to_string(d.kiwami_id) +
                        " (" + Tile34ToShortName(d.tile34, d.is_red5) +
                        ") in discards seat " + std::to_string(s));
                    ok = false;
                }
                seen_in_discards[d.kiwami_id] = true;
                seen_in_play_excl_dora[d.kiwami_id] = true;

                if (seen_in_hand_meld_dora[d.kiwami_id]) {
                    if (seen_in_meld[d.kiwami_id]) {
                        report.notes.push_back(
                            "Called tile id=" + std::to_string(d.kiwami_id) +
                            " (" + Tile34ToShortName(d.tile34, d.is_red5) +
                            ") appears in both meld and discard seat " + std::to_string(s) +
                            (d.riichi_or_called_flag ? " (flagged)" : " (unflagged)"));
                    } else if (seen_in_hand[d.kiwami_id] &&
                               (is_round_over || d.kiwami_id == state.last_discard.kiwami_id)) {
                        saw_ron_overlap = true;
                        report.notes.push_back(
                            "Ron winning tile id=" + std::to_string(d.kiwami_id) +
                            " (" + Tile34ToShortName(d.tile34, d.is_red5) +
                            ") appears in both hand and discard seat " + std::to_string(s));
                    } else {
                        report.errors.push_back(
                            "Tile id=" + std::to_string(d.kiwami_id) +
                            " (" + Tile34ToShortName(d.tile34, d.is_red5) +
                            ") overlaps discard seat " + std::to_string(s) +
                            (d.riichi_or_called_flag ? " (flagged, not in meld)" : " (unflagged)"));
                        ok = false;
                    }
                }
            }
        }
        if (ok) ++report.checks_passed;

        // 6. Tile conservation (only when any tile carries a non-negative kiwami_id).
        if (any_kiwami_id) {
            ++report.checks_run;
            int unique_in_play_excl_dora = 0;
            for (bool seen : seen_in_play_excl_dora) {
                if (seen) ++unique_in_play_excl_dora;
            }
            int total_kans = 0;
            for (int s = 0; s < 4; ++s) {
                for (const auto& m : state.players[s].melds) {
                    if (IsKanMeld(m.type)) ++total_kans;
                }
            }
            const int total = unique_in_play_excl_dora + state.wall_remaining;
            if (total > 136) {
                report.errors.push_back(
                    "Tile conservation exceeded 136: in_play=" +
                    std::to_string(unique_in_play_excl_dora) +
                    " + wall=" + std::to_string(state.wall_remaining) +
                    " = " + std::to_string(total));
            } else if (total < 122 - total_kans || total > 122) {
                report.warnings.push_back(
                    "Tile conservation outside [" + std::to_string(122 - total_kans) +
                    ",122]: in_play=" + std::to_string(unique_in_play_excl_dora) +
                    " + wall=" + std::to_string(state.wall_remaining) +
                    " = " + std::to_string(total) +
                    " (kans=" + std::to_string(total_kans) + ")");
            } else {
                ++report.checks_passed;
            }
        }
    }

    // 7. Per-player hand + meld count.
    {
        ++report.checks_run;
        bool ok = true;
        bool warned = false;
        int seats_with_14 = 0;
        for (int s = 0; s < 4; ++s) {
            const auto& p = state.players[s];
            const int total = static_cast<int>(p.hand.size()) + 3 * static_cast<int>(p.melds.size());
            if (total == 14) {
                ++seats_with_14;
            } else if (total == 13) {
                // Valid waiting count.
            } else if (total == 0 && state.wall_remaining == 122) {
                report.warnings.push_back("Seat " + std::to_string(s) + " has 0 tiles at pre-deal");
                warned = true;
            } else {
                report.errors.push_back("Invalid tile count for seat " + std::to_string(s) +
                                        ": hand(" + std::to_string(p.hand.size()) +
                                        ") + 3*melds(" + std::to_string(p.melds.size()) +
                                        ") = " + std::to_string(total));
                ok = false;
            }
        }
        if (seats_with_14 >= 2) {
            report.errors.push_back("Multiple seats (" + std::to_string(seats_with_14) +
                                    ") hold 14 tiles simultaneously");
            ok = false;
        }
        if (ok && !warned) ++report.checks_passed;
    }

    // 8. Score bounds, divisibility by 100, and 100k table sum.
    {
        ++report.checks_run;
        bool ok = true;
        bool warned = false;
        int64_t score_sum = 0;
        for (int s = 0; s < 4; ++s) {
            const int sc = state.players[s].score;
            score_sum += static_cast<int64_t>(sc);
            if (sc < -200000 || sc > 500000) {
                report.errors.push_back("Score out of [-200000,500000] for seat " +
                                        std::to_string(s) + ": " + std::to_string(sc));
                ok = false;
            }
            if (sc % 100 != 0) {
                report.errors.push_back("Score not divisible by 100 for seat " +
                                        std::to_string(s) + ": " + std::to_string(sc));
                ok = false;
            }
        }
        const int64_t total_with_riichi = score_sum + 1000LL * static_cast<int64_t>(state.riichi_sticks);
        if (!is_round_over && !saw_ron_overlap) {
            if (total_with_riichi != 100000LL) {
                report.warnings.push_back("Score sum + riichi sticks != 100000: " +
                                          std::to_string(total_with_riichi));
                warned = true;
            }
        }
        if (ok && !warned) ++report.checks_passed;
    }

    // 9. Turn/cursor/advice sanity.
    if (state.human_seat >= 0 && state.human_seat < 4) {
        ++report.checks_run;
        bool ok = true;
        const auto& human = state.players[state.human_seat];
        const int hand_sz = static_cast<int>(human.hand.size());
        const int effective_count = hand_sz + 3 * static_cast<int>(human.melds.size());

        if (state.hovered_hand_idx != -1 &&
            (state.hovered_hand_idx < 0 || state.hovered_hand_idx >= hand_sz)) {
            report.errors.push_back("hovered_hand_idx out of bounds: " +
                                    std::to_string(state.hovered_hand_idx) +
                                    " (hand_size=" + std::to_string(hand_sz) + ")");
            ok = false;
        }
        if (human.turn_mode < 0 || human.turn_mode > 2) {
            report.errors.push_back("human.turn_mode not in {0,1,2}: " +
                                    std::to_string(human.turn_mode));
            ok = false;
        }
        if (human.turn_mode == 0 && effective_count == 14) {
            if (!advice.valid) {
                report.errors.push_back("Advice invalid on human self turn with 14 tiles");
                ok = false;
            } else if (advice.primary_action == ActionKind::Discard ||
                       advice.primary_action == ActionKind::RiichiDiscard) {
                if (advice.recommended_hand_index < 0 ||
                    advice.recommended_hand_index >= hand_sz) {
                    report.errors.push_back(
                        "recommended_hand_index out of bounds: " +
                        std::to_string(advice.recommended_hand_index) +
                        " (hand_size=" + std::to_string(hand_sz) + ")");
                    ok = false;
                }
                if (advice.candidates.empty()) {
                    report.errors.push_back("Advice candidates empty on discard recommendation");
                    ok = false;
                }
            }
        } else if (human.turn_mode == 1) {
            if (!advice.valid || advice.call_options.empty()) {
                report.errors.push_back("Advice invalid or call_options empty on call prompt");
                ok = false;
            }
        }
        if (ok) ++report.checks_passed;
    }

    report.ok = report.errors.empty();
    return report;
}

uint64_t ComputeNonCursorStateFingerprint(const GameState& state,
                                          ObjectiveMode requested_goal,
                                          const CompletionFlags& completion) {
    GameState copy = state;
    copy.hovered_hand_idx = -1;
    if (copy.human_seat >= 0 && copy.human_seat < 4) {
        const PlayerState& human = copy.players[copy.human_seat];
        constexpr uint32_t kRelevantActionMask =
            ActionMask::kPass | ActionMask::kChi | ActionMask::kPon | ActionMask::kKan |
            ActionMask::kRiichi | ActionMask::kRon | ActionMask::kTsumo |
            ActionMask::kMatchEnd | ActionMask::kNineTerm | ActionMask::kRoundEnd; // 0x077F
        uint32_t masked = human.available_actions & kRelevantActionMask;
        if ((masked & ActionMask::kRiichi) != 0) {
            const bool riichi_possible =
                (human.turn_mode == 0) &&
                human.IsClosed() &&
                !human.IsRiichi() &&
                !human.IsDeclaringRiichi() &&
                (human.score >= 1000) &&
                (copy.wall_remaining >= 4) &&
                !human.hand.empty();
            if (!riichi_possible) {
                masked &= ~ActionMask::kRiichi;
            } else {
                const int sh = CalcShanten(BuildCounts34(human.hand), human.OpenMeldCount()).overall;
                if (sh > 0) {
                    masked &= ~ActionMask::kRiichi;
                }
            }
        }
        copy.players[copy.human_seat].available_actions = masked;
    }
    return ComputeStateFingerprint(copy, requested_goal, completion);
}

std::string FormatVerifySummaryLine(const GameState& state,
                                    const AdviceResult& advice,
                                    const InvariantReport& report) {
    std::ostringstream os;
    os << "[LIVE-VERIFY " << (report.ok ? "PASS " : "FAIL ")
       << report.checks_passed << '/' << report.checks_run;
    if (!report.warnings.empty()) {
        os << " warn=" << report.warnings.size();
    }
    os << "] " << WindName(state.round_wind) << ' ' << (state.kyoku + 1)
       << " H" << state.honba
       << " Wall=" << state.wall_remaining;

    if (state.human_seat >= 0 && state.human_seat < 4) {
        const auto& human = state.players[state.human_seat];
        char act_buf[16]{};
        std::snprintf(act_buf, sizeof(act_buf), "0x%04X", human.available_actions);
        os << " Seat=" << state.human_seat << '(' << WindShortName(human.seat_wind) << ')'
           << " mode=" << human.turn_mode
           << " hover=" << state.hovered_hand_idx
           << " act=" << act_buf
           << " hand=[" << FormatTileList(human.hand) << ']';
    } else {
        os << " Seat=" << state.human_seat << "(?)";
    }

    os << " -> " << (advice.valid ? advice.primary_title : "INVALID");
    if (advice.recommended_hand_index >= 0) {
        os << " (idx=" << advice.recommended_hand_index << ')';
    }
    return os.str();
}

std::string FormatSnapshotJson(const GameState& state,
                               const AdviceResult& advice,
                               const InvariantReport& report,
                               const RawVerifyHint* hint) {
    std::ostringstream os;
    const uint32_t pe_ts = hint ? hint->pe_timestamp : 0u;
    const bool ts_ok = (hint && hint->has_hint) ? hint->timestamp_matches : true;

    os << "{\"pe_timestamp\":" << pe_ts
       << ",\"timestamp_matches\":" << (ts_ok ? "true" : "false")
       << ",\"round_wind\":" << state.round_wind
       << ",\"kyoku\":" << state.kyoku
       << ",\"honba\":" << state.honba
       << ",\"wall_remaining\":" << state.wall_remaining
       << ",\"riichi_sticks\":" << state.riichi_sticks
       << ",\"rules_flags\":" << state.rules_flags
       << ",\"min_han\":" << state.min_han
       << ",\"human_seat\":" << state.human_seat
       << ",\"hovered_hand_idx\":" << state.hovered_hand_idx;

    if (hint && hint->has_hint) {
        os << ",\"raw_hovered_idx\":" << hint->raw_hovered_idx;
        os << ",\"raw_scores_table\":["
           << hint->raw_scores_table[0] << ',' << hint->raw_scores_table[1] << ','
           << hint->raw_scores_table[2] << ',' << hint->raw_scores_table[3] << ']';
        os << ",\"raw_ctrl_scores\":["
           << hint->raw_ctrl_scores[0] << ',' << hint->raw_ctrl_scores[1] << ','
           << hint->raw_ctrl_scores[2] << ',' << hint->raw_ctrl_scores[3] << ']';
    }

    os << ",\"dora_indicators\":";
    AppendJsonTileArray(os, state.dora_indicators);

    os << ",\"players\":[";
    for (int s = 0; s < 4; ++s) {
        if (s > 0) os << ',';
        const auto& p = state.players[s];
        os << "{\"seat\":" << p.seat
           << ",\"wind\":" << p.seat_wind
           << ",\"score\":" << p.score
           << ",\"riichi_state\":" << p.riichi_state
           << ",\"furiten\":" << (p.furiten ? "true" : "false")
           << ",\"turn_mode\":" << p.turn_mode
           << ",\"available_actions\":" << p.available_actions
           << ",\"hand\":";
        AppendJsonTileArray(os, p.hand);
        os << ",\"discards\":";
        AppendJsonTileArray(os, p.discards);
        os << ",\"melds\":[";
        for (size_t mi = 0; mi < p.melds.size(); ++mi) {
            if (mi > 0) os << ',';
            const auto& m = p.melds[mi];
            os << "{\"type\":";
            AppendJsonString(os, MeldTypeName(m.type));
            os << ",\"open\":" << (m.is_open ? "true" : "false")
               << ",\"tiles\":";
            AppendJsonTileArray(os, m.tiles);
            os << '}';
        }
        os << "]}";
    }
    os << ']';

    os << ",\"advice\":{\"valid\":" << (advice.valid ? "true" : "false")
       << ",\"effective_goal\":";
    AppendJsonString(os, ObjectiveModeShortName(advice.effective_goal));
    os << ",\"primary_action\":";
    AppendJsonString(os, ActionKindName(advice.primary_action));
    os << ",\"primary_title\":";
    AppendJsonString(os, advice.primary_title);
    os << ",\"recommended_hand_index\":" << advice.recommended_hand_index
       << ",\"candidates\":[";
    const size_t top_n = std::min<size_t>(4, advice.candidates.size());
    for (size_t i = 0; i < top_n; ++i) {
        if (i > 0) os << ',';
        const auto& c = advice.candidates[i];
        char util_buf[32]{};
        const double util_val = std::isfinite(c.utility_score) ? c.utility_score : 0.0;
        std::snprintf(util_buf, sizeof(util_buf), "%.2f", util_val);
        os << "{\"hand_index\":" << c.hand_index
           << ",\"tile\":";
        AppendJsonString(os, Tile34ToShortName(c.tile.tile34, c.tile.is_red5));
        os << ",\"id\":" << c.tile.kiwami_id
           << ",\"shanten\":" << c.shanten.overall
           << ",\"ukeire\":" << c.ukeire_count
           << ",\"riichi\":" << (c.recommend_riichi ? "true" : "false")
           << ",\"utility\":" << util_buf
           << '}';
    }
    os << "]}";

    os << ",\"verify\":{\"ok\":" << (report.ok ? "true" : "false")
       << ",\"checks_passed\":" << report.checks_passed
       << ",\"checks_run\":" << report.checks_run
       << ",\"errors\":";
    AppendJsonStringArray(os, report.errors);
    os << ",\"warnings\":";
    AppendJsonStringArray(os, report.warnings);
    os << ",\"notes\":";
    AppendJsonStringArray(os, report.notes);
    os << "}}";

    return os.str();
}

bool AppendSnapshotJsonl(const std::string& file_path,
                         const std::string& json_line) {
    if (file_path.empty()) {
        return false;
    }
    std::ofstream out(file_path, std::ios::app);
    if (!out.is_open()) {
        return false;
    }
    out << json_line << '\n';
    out.flush();
    return out.good();
}

} // namespace mj
