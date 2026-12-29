#include "overlay/ui.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

#include "imgui.h"
#include "log.h"

namespace overlay {
namespace {

bool g_prev_key_state[4] = {};
bool g_checklist_open = false;

ImVec4 SuitColor(int tile34, bool is_red5) {
    if (is_red5) {
        return ImVec4(1.00f, 0.24f, 0.24f, 1.00f); // Bright scarlet
    }
    if (!mj::IsValidTile34(tile34)) {
        return ImVec4(0.75f, 0.78f, 0.82f, 1.00f);
    }
    switch (mj::TileSuit(tile34)) {
    case 0: return ImVec4(0.96f, 0.44f, 0.44f, 1.00f); // Manzu: warm crimson
    case 1: return ImVec4(0.42f, 0.79f, 1.00f, 1.00f); // Pinzu: sky blue
    case 2: return ImVec4(0.40f, 0.90f, 0.56f, 1.00f); // Souzu: emerald green
    case 3: return ImVec4(0.98f, 0.85f, 0.46f, 1.00f); // Honors: gold/ivory
    default: return ImVec4(0.88f, 0.88f, 0.88f, 1.00f);
    }
}

ImVec4 SafetyColor(mj::DangerLevel lvl) {
    switch (lvl) {
    case mj::DangerLevel::Safe:   return ImVec4(0.35f, 0.90f, 0.55f, 1.00f);
    case mj::DangerLevel::Low:    return ImVec4(0.48f, 0.84f, 0.98f, 1.00f);
    case mj::DangerLevel::Medium: return ImVec4(0.98f, 0.78f, 0.30f, 1.00f);
    case mj::DangerLevel::High:   return ImVec4(1.00f, 0.34f, 0.34f, 1.00f);
    default:                      return ImVec4(0.80f, 0.80f, 0.80f, 1.00f);
    }
}

ImVec4 BannerColor(const mj::AdviceResult& advice) {
    if (advice.is_warning) {
        return ImVec4(0.68f, 0.22f, 0.12f, 0.94f); // Orange-red warning
    }
    switch (advice.primary_action) {
    case mj::ActionKind::Discard:
    case mj::ActionKind::Tsumo:
    case mj::ActionKind::Ron:
    case mj::ActionKind::Chi:
    case mj::ActionKind::Pon:
    case mj::ActionKind::Kan:
        return ImVec4(0.11f, 0.46f, 0.28f, 0.94f); // Emerald green
    case mj::ActionKind::RiichiDiscard:
        return ImVec4(0.62f, 0.44f, 0.09f, 0.94f); // Amber-gold
    case mj::ActionKind::NineTerminalDraw:
        return ImVec4(0.28f, 0.40f, 0.56f, 0.94f);
    case mj::ActionKind::Pass:
    case mj::ActionKind::Wait:
    case mj::ActionKind::None:
    default:
        return ImVec4(0.18f, 0.27f, 0.38f, 0.92f); // Slate blue
    }
}

void DrawCompactRulePill(const char* text, ImVec4 bg_col, ImVec4 fg_col) {
    ImGui::PushStyleColor(ImGuiCol_Button, bg_col);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg_col);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg_col);
    ImGui::PushStyleColor(ImGuiCol_Text, fg_col);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.0f, 1.5f));
    ImGui::SmallButton(text);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
}

void DrawTileBadge(int tile34,
                   bool is_red5,
                   bool is_dora,
                   bool is_recommended,
                   bool is_hovered,
                   float scale,
                   bool draw_cut_footer = false) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* name = mj::IsValidTile34(tile34) ? mj::Tile34ToShortName(tile34, is_red5) : "??";
    const ImVec2 text_sz = ImGui::CalcTextSize(name);
    const float w = std::max(28.0f * scale, text_sz.x + 12.0f * scale);
    const float h = text_sz.y + 10.0f * scale;
    const float extra_h = draw_cut_footer ? (13.0f * scale) : 0.0f;

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 p_max(pos.x + w, pos.y + h);

    // Reserve layout space.
    ImGui::Dummy(ImVec2(w, h + extra_h));

    const ImU32 bg = is_recommended
        ? IM_COL32(22, 64, 38, 255)
        : IM_COL32(26, 30, 38, 245);
    const ImU32 border = is_recommended
        ? IM_COL32(72, 238, 128, 255)
        : (is_dora ? IM_COL32(240, 200, 78, 210) : IM_COL32(78, 86, 102, 210));
    const float border_th = is_recommended ? 2.2f : 1.1f;

    dl->AddRectFilled(pos, p_max, bg, 4.0f);
    dl->AddRect(pos, p_max, border, 4.0f, 0, border_th);

    if (is_hovered) {
        const ImVec2 bar_min(pos.x + 2.0f, pos.y - 3.5f * scale);
        const ImVec2 bar_max(p_max.x - 2.0f, pos.y - 0.5f * scale);
        dl->AddRectFilled(bar_min, bar_max, IM_COL32(255, 224, 60, 255), 1.5f);
    }

    const ImVec2 text_pos(pos.x + (w - text_sz.x) * 0.5f, pos.y + (h - text_sz.y) * 0.5f);
    dl->AddText(text_pos, ImGui::GetColorU32(SuitColor(tile34, is_red5)), name);

    if (is_dora) {
        dl->AddText(ImVec2(p_max.x - 8.0f * scale, pos.y - 1.0f),
                    IM_COL32(255, 216, 72, 255), "*");
    }

    if (draw_cut_footer && is_recommended) {
        const char* tag = "^";
        const ImVec2 tag_sz = ImGui::CalcTextSize(tag);
        dl->AddText(ImVec2(pos.x + (w - tag_sz.x) * 0.5f, p_max.y + 1.0f),
                    IM_COL32(82, 244, 134, 255), tag);
    }
}

void FormatMeldString(const mj::Meld& meld, char* buf, size_t buf_sz) {
    if (!buf || buf_sz == 0) return;
    std::string s;
    s.reserve(24);
    s.push_back(meld.is_open ? '[' : '{');
    for (size_t i = 0; i < meld.tiles.size(); ++i) {
        const auto& t = meld.tiles[i];
        s += mj::Tile34ToShortName(t.tile34, t.is_red5);
    }
    s.push_back(meld.is_open ? ']' : '}');
    std::snprintf(buf, buf_sz, "%s", s.c_str());
}

void RenderHeader(const mj::GameState& state,
                  const std::array<int, mj::kNumTileTypes>& dora_table,
                  float scale) {
    (void)dora_table;
    const mj::PlayerState& human = state.Human();

    ImGui::TextColored(ImVec4(0.95f, 0.96f, 0.98f, 1.0f), "%s %d",
                       mj::WindName(state.round_wind), state.kyoku + 1);
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::TextDisabled("H%d  Wall:%d  Seat:%s",
                        state.honba,
                        state.wall_remaining,
                        mj::WindShortName(human.seat_wind));

    ImGui::SameLine(0.0f, 10.0f);
    ImGui::TextDisabled("Dora:");
    if (state.dora_indicators.empty()) {
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::TextDisabled("-");
    } else {
        for (size_t i = 0; i < state.dora_indicators.size(); ++i) {
            ImGui::SameLine(0.0f, 3.0f);
            const auto& ind = state.dora_indicators[i];
            DrawTileBadge(ind.tile34, ind.is_red5, false, false, false, scale * 0.85f, false);
        }
    }

    ImGui::SameLine(0.0f, 10.0f);
    if (state.red_dora_enabled) {
        DrawCompactRulePill("Red5 ON", ImVec4(0.42f, 0.14f, 0.14f, 0.95f), ImVec4(1.0f, 0.62f, 0.62f, 1.0f));
    } else {
        DrawCompactRulePill("Red5 OFF", ImVec4(0.22f, 0.24f, 0.28f, 0.90f), ImVec4(0.65f, 0.68f, 0.72f, 1.0f));
    }

    ImGui::SameLine(0.0f, 4.0f);
    if (state.kuitan_enabled) {
        DrawCompactRulePill("Kuitan ON", ImVec4(0.14f, 0.34f, 0.26f, 0.95f), ImVec4(0.64f, 0.96f, 0.76f, 1.0f));
    } else {
        DrawCompactRulePill("Kuitan OFF", ImVec4(0.22f, 0.24f, 0.28f, 0.90f), ImVec4(0.65f, 0.68f, 0.72f, 1.0f));
    }

    if (state.min_han >= 2) {
        ImGui::SameLine(0.0f, 4.0f);
        DrawCompactRulePill("2-Han", ImVec4(0.48f, 0.34f, 0.10f, 0.95f), ImVec4(1.0f, 0.88f, 0.45f, 1.0f));
    }

    ImGui::SameLine(0.0f, 12.0f);
    ImGui::TextDisabled("F8 Hide | F9 Goal | F10 Debug");
}

void RenderGoalPills(Config& cfg,
                     mj::ObjectiveMode& current_goal,
                     const mj::AdviceResult& advice,
                     bool& out_goal_or_completion_changed,
                     bool& out_save_needed) {
    struct PillDef {
        mj::ObjectiveMode mode;
        const char* label;
    };
    static constexpr PillDef kPills[] = {
        { mj::ObjectiveMode::Auto,          "Auto" },
        { mj::ObjectiveMode::WinFast,       "Win/100k" },
        { mj::ObjectiveMode::RiichiIppatsu, "Ippatsu" },
        { mj::ObjectiveMode::FullStraight,  "Full Straight" },
        { mj::ObjectiveMode::Mangan,        "Mangan" },
        { mj::ObjectiveMode::Haneman,       "Haneman" },
    };

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 3.0f));

    for (size_t i = 0; i < 6; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 4.0f);
        const bool selected = (current_goal == kPills[i].mode);
        if (selected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.50f, 0.46f, 0.98f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.58f, 0.53f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.13f, 0.44f, 0.40f, 1.0f));
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.19f, 0.24f, 0.92f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.28f, 0.35f, 0.98f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.19f, 0.23f, 0.29f, 1.0f));
        }
        if (ImGui::Button(kPills[i].label)) {
            if (current_goal != kPills[i].mode) {
                current_goal = kPills[i].mode;
                cfg.default_goal = static_cast<int>(kPills[i].mode);
                out_goal_or_completion_changed = true;
                out_save_needed = true;
            }
        }
        ImGui::PopStyleColor(3);
    }

    ImGui::SameLine(0.0f, 8.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, g_checklist_open
        ? ImVec4(0.32f, 0.36f, 0.54f, 0.95f)
        : ImVec4(0.16f, 0.19f, 0.24f, 0.92f));
    if (ImGui::Button("Checklist")) {
        g_checklist_open = !g_checklist_open;
    }
    ImGui::PopStyleColor();

    ImGui::PopStyleVar(2);

    if (current_goal == mj::ObjectiveMode::Auto && advice.valid) {
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::TextColored(ImVec4(0.62f, 0.92f, 0.86f, 1.0f),
                           "Auto -> %s", mj::ObjectiveModeName(advice.effective_goal));
    }

    if (g_checklist_open) {
        ImGui::Indent(6.0f);
        bool changed = false;
        changed |= ImGui::Checkbox("10 Wins", &cfg.completion.need_10_wins);
        ImGui::SameLine(0.0f, 10.0f);
        changed |= ImGui::Checkbox("5 Mangan", &cfg.completion.need_5_mangan);
        ImGui::SameLine(0.0f, 10.0f);
        changed |= ImGui::Checkbox("1 Haneman", &cfg.completion.need_1_haneman);
        changed |= ImGui::Checkbox("Riichi Ippatsu", &cfg.completion.need_riichi_ippatsu);
        ImGui::SameLine(0.0f, 10.0f);
        changed |= ImGui::Checkbox("Full Straight", &cfg.completion.need_full_straight);
        ImGui::SameLine(0.0f, 10.0f);
        changed |= ImGui::Checkbox("100k Points", &cfg.completion.need_100k_points);
        ImGui::Unindent(6.0f);
        if (changed) {
            out_goal_or_completion_changed = true;
            out_save_needed = true;
        }
    }
}

void RenderActionBanner(const mj::GameState& state, const mj::AdviceResult& advice) {
    const ImVec4 bg = BannerColor(advice);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 7.0f));

    ImGui::BeginChild("##ActionBanner", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
                      ImGuiWindowFlags_NoScrollbar);

    const std::string title = advice.primary_title.empty() ? "WAIT" : advice.primary_title;
    ImGui::TextColored(ImVec4(1.0f, 1.0f, 1.0f, 1.0f), "%s", title.c_str());

    if (advice.recommended_hand_index >= 0) {
        const int slot_num = advice.recommended_hand_index + 1;
        ImGui::SameLine(0.0f, 14.0f);
        if (state.hovered_hand_idx < 0) {
            ImGui::TextColored(ImVec4(0.95f, 0.96f, 0.80f, 1.0f), "Slot #%d", slot_num);
        } else if (advice.cursor_on_best || advice.cursor_delta == 0) {
            ImGui::TextColored(ImVec4(0.85f, 1.0f, 0.72f, 1.0f),
                               "Slot #%d (OK - CURSOR HERE)", slot_num);
        } else if (advice.cursor_delta < 0) {
            ImGui::TextColored(ImVec4(1.0f, 0.94f, 0.62f, 1.0f),
                               "Slot #%d (<- %d left)", slot_num, -advice.cursor_delta);
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.94f, 0.62f, 1.0f),
                               "Slot #%d (-> %d right)", slot_num, advice.cursor_delta);
        }
    }

    if (!advice.primary_subtitle.empty()) {
        ImGui::TextColored(ImVec4(0.92f, 0.95f, 0.98f, 0.92f), "%s", advice.primary_subtitle.c_str());
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void RenderHandStrip(const mj::GameState& state,
                     const mj::AdviceResult& advice,
                     const std::array<int, mj::kNumTileTypes>& dora_table,
                     float scale) {
    const mj::PlayerState& human = state.Human();
    if (human.hand.empty() && human.melds.empty()) {
        return;
    }

    for (size_t i = 0; i < human.hand.size(); ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 3.0f);
        const auto& t = human.hand[i];
        const bool is_dora = mj::IsValidTile34(t.tile34) && dora_table[t.tile34] > 0;
        const bool is_rec = (static_cast<int>(i) == advice.recommended_hand_index);
        const bool is_hov = (static_cast<int>(i) == state.hovered_hand_idx);
        DrawTileBadge(t.tile34, t.is_red5, is_dora, is_rec, is_hov, scale, true);
    }

    if (!human.melds.empty()) {
        ImGui::SameLine(0.0f, 12.0f);
        std::string melds_line = "Melds:";
        for (const auto& m : human.melds) {
            char mbuf[32]{};
            FormatMeldString(m, mbuf, sizeof(mbuf));
            melds_line.push_back(' ');
            melds_line += mbuf;
        }
        ImGui::TextDisabled("%s", melds_line.c_str());
    }
}

void RenderCandidatesTable(const mj::AdviceResult& advice) {
    if (advice.candidates.empty()) {
        return;
    }

    constexpr ImGuiTableFlags flags =
        ImGuiTableFlags_BordersInnerH |
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_SizingFixedFit |
        ImGuiTableFlags_PadOuterX;

    if (!ImGui::BeginTable("##Candidates", 6, flags)) {
        return;
    }

    ImGui::TableSetupColumn("Tile", ImGuiTableColumnFlags_WidthFixed, 44.0f);
    ImGui::TableSetupColumn("Shanten", ImGuiTableColumnFlags_WidthFixed, 68.0f);
    ImGui::TableSetupColumn("Waits/Ukeire", ImGuiTableColumnFlags_WidthFixed, 86.0f);
    ImGui::TableSetupColumn("Dora", ImGuiTableColumnFlags_WidthFixed, 40.0f);
    ImGui::TableSetupColumn("Safety", ImGuiTableColumnFlags_WidthFixed, 62.0f);
    ImGui::TableSetupColumn("Reason", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();

    const size_t show_count = std::min<size_t>(4, advice.candidates.size());
    for (size_t i = 0; i < show_count; ++i) {
        const auto& c = advice.candidates[i];
        ImGui::TableNextRow();
        if (i == 0) {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(28, 72, 46, 130));
        }

        // Tile
        ImGui::TableSetColumnIndex(0);
        const char* tname = mj::Tile34ToShortName(c.tile.tile34, c.tile.is_red5);
        ImGui::TextColored(SuitColor(c.tile.tile34, c.tile.is_red5), "%s", tname);

        // Shanten (std / goal)
        ImGui::TableSetColumnIndex(1);
        int goal_sh = c.shanten.overall;
        if (advice.effective_goal == mj::ObjectiveMode::FullStraight) {
            goal_sh = c.best_ittsu.shanten;
        }
        if (goal_sh < mj::kImpossibleShanten) {
            ImGui::Text("%d / %d", c.shanten.overall, goal_sh);
        } else {
            ImGui::Text("%d / -", c.shanten.overall);
        }

        // Waits / Ukeire
        ImGui::TableSetColumnIndex(2);
        if (c.tenpai.is_tenpai) {
            ImGui::TextColored(ImVec4(0.62f, 0.96f, 0.72f, 1.0f),
                               "TENPAI (%d)", c.tenpai.total_live_waits);
        } else {
            ImGui::Text("%d live", c.ukeire_count);
        }

        // Dora kept
        ImGui::TableSetColumnIndex(3);
        ImGui::Text("%d", c.dora_kept);

        // Safety
        ImGui::TableSetColumnIndex(4);
        ImGui::TextColored(SafetyColor(c.safety.level), "%s", mj::DangerLevelName(c.safety.level));

        // Reason
        ImGui::TableSetColumnIndex(5);
        ImGui::TextUnformatted(c.reason.c_str());
    }

    ImGui::EndTable();
}

void RenderIttsuProgress(const mj::GameState& state,
                         const mj::IttsuShantenResult& ittsu,
                         const std::array<int, mj::kNumTileTypes>& remaining_live) {
    if (ittsu.suit < 0 || ittsu.suit > 2) {
        return;
    }

    ImGui::TextColored(ImVec4(0.75f, 0.92f, 0.88f, 1.0f),
                       "Full Straight (%s) - Shanten: %d%s",
                       mj::SuitName(ittsu.suit),
                       ittsu.shanten,
                       ittsu.dead_suit ? " [DEAD]" : "");

    const int base = ittsu.suit * 9;
    const char suit_char = (ittsu.suit == 0) ? 'm' : (ittsu.suit == 1 ? 'p' : 's');

    for (int seg = 0; seg < 3; ++seg) {
        const bool seg_open = (ittsu.open_segments_mask & (1u << seg)) != 0;
        if (seg > 0) {
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::TextDisabled("|");
        }
        for (int k = 0; k < 3; ++k) {
            const int rank_idx = seg * 3 + k; // 0..8
            const int bit = (1u << rank_idx);
            const bool owned = (ittsu.owned_mask_9bit & bit) != 0;
            const int t34 = base + rank_idx;
            const int live = remaining_live[t34];

            ImGui::SameLine(0.0f, 4.0f);
            if (seg_open) {
                ImGui::TextColored(ImVec4(0.38f, 0.86f, 0.98f, 1.0f), "%d%c", rank_idx + 1, suit_char);
            } else if (owned) {
                ImGui::TextColored(ImVec4(0.36f, 0.94f, 0.56f, 1.0f), "%d%c", rank_idx + 1, suit_char);
            } else {
                ImGui::TextColored(live > 0 ? ImVec4(0.92f, 0.44f, 0.40f, 0.95f) : ImVec4(0.55f, 0.25f, 0.25f, 0.85f),
                                   "%d%c(%d)", rank_idx + 1, suit_char, live);
            }
        }
    }
    (void)state;
}

void RenderTenpaiDetails(const mj::TenpaiInfo& tenpai) {
    if (!tenpai.is_tenpai) {
        return;
    }

    if (tenpai.is_furiten) {
        DrawCompactRulePill("FURITEN!", ImVec4(0.72f, 0.10f, 0.10f, 1.0f), ImVec4(1.0f, 0.94f, 0.94f, 1.0f));
        ImGui::SameLine(0.0f, 8.0f);
    }

    ImGui::TextColored(ImVec4(0.76f, 0.96f, 0.82f, 1.0f), "Waits (%d live):", tenpai.total_live_waits);
    for (size_t i = 0; i < tenpai.waits.size(); ++i) {
        const auto& w = tenpai.waits[i];
        if (i < 8) {
            ImGui::SameLine(0.0f, 6.0f);
        }
        ImGui::TextColored(SuitColor(w.tile34, false), "%s(%d)",
                           mj::Tile34ToShortName(w.tile34, false), w.live_count);
    }

    // Best Ron/Tsumo/Riichi summary line
    const mj::YakuResult* best_ron = nullptr;
    const mj::YakuResult* best_tsumo = nullptr;
    const mj::YakuResult* best_riichi = nullptr;
    for (const auto& w : tenpai.waits) {
        if (w.ron_eval.valid && (!best_ron || w.ron_eval.ron_points > best_ron->ron_points)) {
            best_ron = &w.ron_eval;
        }
        if (w.tsumo_eval.valid && (!best_tsumo || w.tsumo_eval.tsumo_total > best_tsumo->tsumo_total)) {
            best_tsumo = &w.tsumo_eval;
        }
        if (w.riichi_ron_eval.valid && (!best_riichi || w.riichi_ron_eval.ron_points > best_riichi->ron_points)) {
            best_riichi = &w.riichi_ron_eval;
        }
    }

    if (best_ron) {
        ImGui::Text("Ron: %d han / %d pts [%s]",
                    best_ron->total_han, best_ron->ron_points, mj::LimitTierName(best_ron->tier));
    } else if (best_riichi) {
        ImGui::TextColored(ImVec4(0.98f, 0.84f, 0.42f, 1.0f),
                           "Riichi Ron: %d han / %d pts [%s]",
                           best_riichi->total_han, best_riichi->ron_points, mj::LimitTierName(best_riichi->tier));
    } else {
        ImGui::TextDisabled("No yaku on Ron without Riichi");
    }

    if (best_tsumo) {
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::Text("Tsumo: %d han / %d pts [%s]",
                    best_tsumo->total_han, best_tsumo->tsumo_total, mj::LimitTierName(best_tsumo->tier));
    }
}

void RenderCallOptions(const mj::AdviceResult& advice) {
    if (advice.call_options.empty()) {
        return;
    }

    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.86f, 0.90f, 0.96f, 1.0f), "Call / Action Options:");
    for (const auto& opt : advice.call_options) {
        const bool is_pass = (opt.action_mask == mj::ActionMask::kPass);
        const ImVec4 tag_col = opt.recommended
            ? ImVec4(0.36f, 0.96f, 0.56f, 1.0f)
            : (is_pass ? ImVec4(0.65f, 0.72f, 0.82f, 1.0f) : ImVec4(0.85f, 0.70f, 0.42f, 1.0f));
        ImGui::TextColored(tag_col, opt.recommended ? "[REC]" : "[   ]");
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::TextUnformatted(opt.label.c_str());
        if (opt.win_eval.valid) {
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(0.98f, 0.88f, 0.48f, 1.0f),
                               "(%d han / %d pts %s)",
                               opt.win_eval.total_han,
                               opt.win_eval.DisplayPoints(opt.action_mask == mj::ActionMask::kTsumo),
                               mj::LimitTierName(opt.win_eval.tier));
        }
        if (!opt.reason.empty()) {
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextDisabled("- %s", opt.reason.c_str());
        }
    }
}

void RenderDebugInspector(Config& cfg,
                          const mj::GameState& state,
                          const mem::RawMemoryDebug& dbg,
                          const mj::InvariantReport& verify_report,
                          bool& out_save_needed,
                          bool& out_dump_snapshot_requested) {
    ImGui::SetNextWindowBgAlpha(std::clamp(cfg.opacity, 0.50f, 0.96f));
    ImGui::SetNextWindowPos(ImVec2(cfg.overlay_x, cfg.overlay_y + 340.0f), ImGuiCond_FirstUseEver);

    bool open = cfg.debug_view;
    if (!ImGui::Begin("Kiwami Mahjong Memory Inspector (F10)", &open,
                      ImGuiWindowFlags_AlwaysAutoResize |
                      ImGuiWindowFlags_NoSavedSettings |
                      ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        if (!open && cfg.debug_view) {
            cfg.debug_view = false;
            out_save_needed = true;
        }
        return;
    }

    ImGui::SetWindowFontScale(std::clamp(cfg.scale * 0.92f, 0.65f, 1.8f));

    ImGui::Text("DLL Base: 0x%llX", static_cast<unsigned long long>(dbg.dll_base));
    ImGui::SameLine(0.0f, 14.0f);
    ImGui::TextColored(dbg.timestamp_matches ? ImVec4(0.38f, 0.94f, 0.56f, 1.0f) : ImVec4(1.0f, 0.36f, 0.36f, 1.0f),
                       "PE TS: 0x%08X (%s)", dbg.pe_timestamp,
                       dbg.timestamp_matches ? "MATCH" : "MISMATCH");

    ImGui::Text("mahjong_action: 0x%llX   pai_array: 0x%llX   table_state: 0x%llX",
                static_cast<unsigned long long>(dbg.mahjong_action_ptr),
                static_cast<unsigned long long>(dbg.pai_array_ptr),
                static_cast<unsigned long long>(dbg.table_state_ptr));

    ImGui::Text("rules_flags: 0x%08X   match_phase: %d   turn_mode: %d   avail_actions: 0x%04X",
                dbg.rules_flags, dbg.match_phase, dbg.human_turn_mode, dbg.human_available_actions);

    ImGui::Text("round_idx: %d   honba: %d   turn_seat: %d   dealer: %d   human_seat: %d",
                dbg.round_index, dbg.honba, dbg.current_turn_seat, dbg.dealer_seat, dbg.human_seat);

    ImGui::Text("hovered_tile: %d   wall: %d   riichi_sticks: %d   min_han: %d   last_discard: %d",
                dbg.hovered_tile_idx, dbg.wall_remaining, dbg.riichi_sticks, dbg.min_han, dbg.last_discard_id);

    std::string dora_str;
    for (int i = 0; i < 14; ++i) {
        if (i > 0) dora_str.push_back(',');
        dora_str += std::to_string(dbg.dora_raw_ids[i]);
    }
    ImGui::Text("dora_count: %u   raw_ids: [%s]", dbg.dora_count, dora_str.c_str());

    if (ImGui::BeginTable("##DbgSeats", 8, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Seat");
        ImGui::TableSetupColumn("CtrlPtr");
        ImGui::TableSetupColumn("Wind");
        ImGui::TableSetupColumn("Riichi");
        ImGui::TableSetupColumn("Furi");
        ImGui::TableSetupColumn("ScoreTbl");
        ImGui::TableSetupColumn("CtrlScore");
        ImGui::TableSetupColumn("H/D/M");
        ImGui::TableHeadersRow();

        for (int s = 0; s < 4; ++s) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%d%s", s, s == dbg.human_seat ? " (H)" : "");
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("0x%llX", static_cast<unsigned long long>(dbg.player_ctrl_ptrs[s]));
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%d", dbg.seat_wind[s]);
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%d", dbg.riichi_state[s]);
            ImGui::TableSetColumnIndex(4);
            ImGui::Text("%u", static_cast<unsigned>(dbg.furiten[s]));
            ImGui::TableSetColumnIndex(5);
            ImGui::Text("%d", dbg.scores_table[s]);
            ImGui::TableSetColumnIndex(6);
            ImGui::Text("%d", dbg.ctrl_scores[s]);
            ImGui::TableSetColumnIndex(7);
            ImGui::Text("%d/%d/%d", dbg.hand_counts[s], dbg.discard_counts[s], dbg.meld_tile_counts[s]);
        }
        ImGui::EndTable();
    }

    std::string hand_raw;
    for (int i = 0; i < 14; ++i) {
        if (dbg.human_hand_raw_ids[i] < 0) continue;
        if (!hand_raw.empty()) hand_raw.push_back(' ');
        hand_raw += std::to_string(dbg.human_hand_raw_ids[i]);
    }
    ImGui::Text("human_hand_raw_ids: [%s]", hand_raw.c_str());

    ImGui::TextColored(dbg.status_message == "OK" ? ImVec4(0.38f, 0.94f, 0.56f, 1.0f) : ImVec4(1.0f, 0.72f, 0.36f, 1.0f),
                       "status: %s", dbg.status_message.c_str());

    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.86f, 0.90f, 0.96f, 1.0f), "Live Invariant Verifier");
    if (state.active) {
        if (verify_report.ok) {
            char badge[64]{};
            std::snprintf(badge, sizeof(badge), "VERIFY: PASS (%d/%d)",
                          verify_report.checks_passed, verify_report.checks_run);
            DrawCompactRulePill(badge,
                                ImVec4(0.12f, 0.44f, 0.26f, 0.96f),
                                ImVec4(0.68f, 0.98f, 0.78f, 1.0f));
        } else {
            char badge[64]{};
            std::snprintf(badge, sizeof(badge), "VERIFY: FAIL (%zu errors)",
                          verify_report.errors.size());
            DrawCompactRulePill(badge,
                                ImVec4(0.62f, 0.14f, 0.14f, 0.98f),
                                ImVec4(1.0f, 0.82f, 0.82f, 1.0f));
        }
    } else {
        ImGui::TextDisabled("VERIFY: Waiting for active Mahjong hand...");
    }

    ImGui::SameLine(0.0f, 10.0f);
    if (ImGui::SmallButton("Dump Snapshot")) {
        out_dump_snapshot_requested = true;
    }

    if (state.active) {
        for (const auto& err : verify_report.errors) {
            ImGui::TextColored(ImVec4(1.00f, 0.38f, 0.38f, 1.0f), "  ERR: %s", err.c_str());
        }
        for (const auto& warn : verify_report.warnings) {
            ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.30f, 1.0f), "  WARN: %s", warn.c_str());
        }
        for (const auto& note : verify_report.notes) {
            ImGui::TextColored(ImVec4(0.42f, 0.88f, 0.98f, 1.0f), "  NOTE: %s", note.c_str());
        }
    }

    ImGui::End();
    if (!open && cfg.debug_view) {
        cfg.debug_view = false;
        out_save_needed = true;
    }
}

} // namespace

bool HandleHotkeys(HWND game_hwnd, Config& cfg, mj::ObjectiveMode& current_goal, bool& out_save_needed) {
    out_save_needed = false;
    if (!game_hwnd) {
        return false;
    }

    const int keys[4] = { cfg.toggle_key, cfg.goal_key, cfg.debug_key, cfg.reload_key };
    const bool focused = (GetForegroundWindow() == game_hwnd);
    bool changed = false;

    for (int i = 0; i < 4; ++i) {
        const bool down = (keys[i] > 0) && ((GetAsyncKeyState(keys[i]) & 0x8000) != 0);
        const bool rising = down && !g_prev_key_state[i];
        g_prev_key_state[i] = down;

        if (!focused || !rising) {
            continue;
        }

        switch (i) {
        case 0: // Toggle overlay (F8)
            cfg.enabled = !cfg.enabled;
            out_save_needed = true;
            changed = true;
            LogInfo("Overlay toggled: %s", cfg.enabled ? "ON" : "OFF");
            break;
        case 1: { // Cycle goal (F9)
            const int next = (static_cast<int>(current_goal) + 1) % 6;
            current_goal = static_cast<mj::ObjectiveMode>(next);
            cfg.default_goal = next;
            out_save_needed = true;
            changed = true;
            LogInfo("Objective cycled to: %s", mj::ObjectiveModeName(current_goal));
            break;
        }
        case 2: // Toggle debug inspector (F10)
            cfg.debug_view = !cfg.debug_view;
            out_save_needed = true;
            changed = true;
            LogInfo("Debug inspector toggled: %s", cfg.debug_view ? "ON" : "OFF");
            break;
        case 3: // Reload INI (F11)
            if (LoadConfig(cfg)) {
                current_goal = static_cast<mj::ObjectiveMode>(std::clamp(cfg.default_goal, 0, 5));
                changed = true;
                LogInfo("Reloaded config from INI");
            } else {
                LogWarn("ReloadConfig failed: INI file not found");
            }
            break;
        default:
            break;
        }
    }

    return changed;
}

void RenderOverlay(Config& cfg,
                   mj::ObjectiveMode& current_goal,
                   const mj::GameState& state,
                   const mj::AdviceResult& advice,
                   const mem::RawMemoryDebug& debug,
                   const mj::InvariantReport& verify_report,
                   bool& out_goal_or_completion_changed,
                   bool& out_save_needed,
                   bool& out_dump_snapshot_requested) {
    out_goal_or_completion_changed = false;
    out_save_needed = false;
    out_dump_snapshot_requested = false;

    const float scale = std::clamp(cfg.scale, 0.65f, 2.0f);

    if (cfg.enabled) {
        ImGui::SetNextWindowPos(ImVec2(cfg.overlay_x, cfg.overlay_y), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowBgAlpha(std::clamp(cfg.opacity, 0.25f, 1.0f));

        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.08f, 0.11f, 0.94f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.24f, 0.34f, 0.32f, 0.90f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));

        constexpr ImGuiWindowFlags win_flags =
            ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing;

        if (ImGui::Begin("##KiwamiMahjongAdvisor", nullptr, win_flags)) {
            ImGui::SetWindowFontScale(scale);

            if (!state.active) {
                ImGui::TextColored(ImVec4(0.64f, 0.92f, 0.80f, 1.0f), "Kiwami Mahjong Advisor");
                ImGui::SameLine(0.0f, 12.0f);
                ImGui::TextDisabled("Waiting for Mahjong table...  (F8 Hide | F9 Goal | F10 Debug)");
                RenderGoalPills(cfg, current_goal, advice, out_goal_or_completion_changed, out_save_needed);
            } else {
                const auto dora_table = mj::ComputeDoraTable(state.dora_indicators);
                const auto remaining_live = mj::ComputeRemainingLive(state);

                RenderHeader(state, dora_table, scale);
                ImGui::Separator();
                RenderGoalPills(cfg, current_goal, advice, out_goal_or_completion_changed, out_save_needed);
                ImGui::Spacing();
                RenderActionBanner(state, advice);
                ImGui::Spacing();
                RenderHandStrip(state, advice, dora_table, scale);

                if (!advice.candidates.empty()) {
                    ImGui::Spacing();
                    RenderCandidatesTable(advice);
                }

                if (advice.best_ittsu.suit >= 0 &&
                    (advice.effective_goal == mj::ObjectiveMode::FullStraight || advice.best_ittsu.shanten <= 3)) {
                    ImGui::Spacing();
                    RenderIttsuProgress(state, advice.best_ittsu, remaining_live);
                }

                if (advice.active_tenpai.is_tenpai) {
                    ImGui::Spacing();
                    RenderTenpaiDetails(advice.active_tenpai);
                }

                if (state.Human().turn_mode == 1 || !advice.call_options.empty()) {
                    RenderCallOptions(advice);
                }

                if (!advice.goal_note.empty()) {
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.76f, 0.88f, 0.98f, 0.95f), "%s", advice.goal_note.c_str());
                }
            }
        }
        ImGui::End();

        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    }

    if (cfg.debug_view) {
        RenderDebugInspector(cfg, state, debug, verify_report, out_save_needed, out_dump_snapshot_requested);
    }
}

} // namespace overlay
