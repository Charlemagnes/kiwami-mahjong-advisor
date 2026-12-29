#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <string>
#include <type_traits>
#include <vector>

#include "core/advisor.h"
#include "core/mjai_tracker.h"
#include "core/mortal_engine.h"
#include "core/tiles.h"

namespace {

int g_checks_run = 0;
int g_checks_failed = 0;

void CheckTrue(bool cond, const char* expr, const char* file, int line) {
    ++g_checks_run;
    if (!cond) {
        ++g_checks_failed;
        std::cerr << "[FAIL] " << file << ":" << line << " CHECK(" << expr << ")\n";
    }
}

template <typename T>
void PrintValue(std::ostream& os, const T& val) {
    if constexpr (std::is_enum_v<T>) {
        os << static_cast<std::underlying_type_t<T>>(val);
    } else {
        os << val;
    }
}

template <typename A, typename B>
void CheckEq(const A& actual, const B& expected, const char* expr_a, const char* expr_b,
             const char* file, int line) {
    ++g_checks_run;
    if (!(actual == expected)) {
        ++g_checks_failed;
        std::cerr << "[FAIL] " << file << ":" << line << " EXPECT_EQ(" << expr_a << ", " << expr_b
                  << ") got ";
        PrintValue(std::cerr, actual);
        std::cerr << " vs ";
        PrintValue(std::cerr, expected);
        std::cerr << "\n";
    }
}

#define CHECK(expr) CheckTrue((expr), #expr, __FILE__, __LINE__)
#define EXPECT_EQ(a, b) CheckEq((a), (b), #a, #b, __FILE__, __LINE__)

int BaseKiwamiIdForTile34(int t34) {
    if (t34 >= 0 && t34 < 9) {
        return t34 * 4;
    }
    if (t34 >= 9 && t34 < 18) {
        return 72 + (t34 - 9) * 4;
    }
    if (t34 >= 18 && t34 < 27) {
        return 36 + (t34 - 18) * 4;
    }
    if (t34 >= 27 && t34 < 31) {
        return 108 + (t34 - 27) * 4;
    }
    if (t34 >= 31 && t34 < 34) {
        return 124 + (t34 - 31) * 4;
    }
    return -1;
}

class TileAllocator {
public:
    mj::TileInstance Alloc(int t34, bool want_red = false) {
        mj::TileInstance ti;
        ti.tile34 = t34;
        const int base = BaseKiwamiIdForTile34(t34);
        if (base < 0) {
            return ti;
        }
        int chosen = -1;
        if (want_red && (t34 == 4 || t34 == 13 || t34 == 22)) {
            if (!used_[static_cast<size_t>(base)]) {
                chosen = base;
            }
        } else {
            for (int copy = 3; copy >= 0; --copy) {
                const int kid = base + copy;
                // Avoid dual red5p (88, 89) when allocating normal 5p if possible
                if (t34 == 13 && (kid == 88 || kid == 89)) {
                    continue;
                }
                if (!used_[static_cast<size_t>(kid)]) {
                    chosen = kid;
                    break;
                }
            }
            if (chosen < 0) {
                for (int copy = 0; copy < 4; ++copy) {
                    const int kid = base + copy;
                    if (!used_[static_cast<size_t>(kid)]) {
                        chosen = kid;
                        break;
                    }
                }
            }
        }
        if (chosen >= 0) {
            used_[static_cast<size_t>(chosen)] = true;
            ti.kiwami_id = chosen;
            ti.is_red5 = mj::IsKiwamiRedFive(chosen, true);
        }
        return ti;
    }

    std::vector<mj::TileInstance> AllocNotation(std::string_view notation) {
        const auto parsed = mj::ParseHandNotation(notation);
        std::vector<mj::TileInstance> out;
        out.reserve(parsed.size());
        for (const auto& t : parsed) {
            out.push_back(Alloc(t.tile34, t.is_red5));
        }
        return out;
    }

private:
    std::array<bool, 136> used_{};
};

mj::TileInstance MakeKiwamiTile(int kiwami_id, bool red_dora_enabled = true) {
    mj::TileInstance ti;
    ti.kiwami_id = kiwami_id;
    ti.tile34 = mj::KiwamiTileIdToTile34(kiwami_id);
    ti.is_red5 = mj::IsKiwamiRedFive(kiwami_id, red_dora_enabled);
    return ti;
}

mj::CompletionFlags WinFastOnly() {
    mj::CompletionFlags c;
    c.need_10_wins = false;
    c.need_5_mangan = false;
    c.need_1_haneman = false;
    c.need_riichi_ippatsu = false;
    c.need_full_straight = false;
    c.need_100k_points = false;
    return c;
}

mj::GameState MakeBaseState(int dealer_seat, int human_seat, int wall_remaining) {
    mj::GameState st;
    st.active = true;
    st.round_wind = 0; // East
    st.kyoku = 0;      // East 1
    st.honba = 0;
    st.riichi_sticks = 0;
    st.wall_remaining = wall_remaining;
    st.dealer_seat = dealer_seat;
    st.current_turn_seat = dealer_seat;
    st.human_seat = human_seat;
    st.hovered_hand_idx = 0;
    st.rules_flags = 0x4DEF;
    st.kuitan_enabled = true;
    st.red_dora_enabled = true;
    st.min_han = 1;
    for (int seat = 0; seat < 4; ++seat) {
        st.players[seat].seat = seat;
        st.players[seat].seat_wind = (seat - dealer_seat + 4) % 4;
        st.players[seat].player_type = (seat == human_seat) ? 0 : 1;
        st.players[seat].score = 25000;
        st.players[seat].riichi_state = 0;
        st.players[seat].turn_mode = (seat == human_seat) ? 0 : 2;
    }
    return st;
}

bool ContainsEventType(const mj::MjaiTracker::UpdateOutput& out, const std::string& type) {
    const std::string needle = "\"type\":\"" + type + "\"";
    for (const auto& ev : out.events) {
        if (ev.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

std::string FindEventContaining(const mj::MjaiTracker::UpdateOutput& out,
                                const std::string& substr1,
                                const std::string& substr2 = {}) {
    for (const auto& ev : out.events) {
        if (ev.find(substr1) != std::string::npos &&
            (substr2.empty() || ev.find(substr2) != std::string::npos)) {
            return ev;
        }
    }
    return {};
}

void RemoveOneByKiwamiId(std::vector<mj::TileInstance>& hand, int kiwami_id) {
    const auto it = std::find_if(hand.begin(), hand.end(),
                                 [kiwami_id](const mj::TileInstance& t) {
                                     return t.kiwami_id == kiwami_id;
                                 });
    if (it != hand.end()) {
        hand.erase(it);
    }
}

void TestMjaiTracker() {
    std::cout << "[TEST] TestMjaiTracker\n";

    // 1. Dual Red 5p normalization & honor naming
    {
        EXPECT_EQ(mj::TileToMjaiString(MakeKiwamiTile(88, true), true), std::string("5pr"));
        EXPECT_EQ(mj::MjaiTileIdFromTile(MakeKiwamiTile(88, true), true), 35);

        EXPECT_EQ(mj::TileToMjaiString(MakeKiwamiTile(89, true), true), std::string("5p"));
        EXPECT_EQ(mj::MjaiTileIdFromTile(MakeKiwamiTile(89, true), true), 13);

        EXPECT_EQ(mj::TileToMjaiString(MakeKiwamiTile(16, true), true), std::string("5mr"));
        EXPECT_EQ(mj::MjaiTileIdFromTile(MakeKiwamiTile(16, true), true), 34);

        EXPECT_EQ(mj::TileToMjaiString(MakeKiwamiTile(52, true), true), std::string("5sr"));
        EXPECT_EQ(mj::MjaiTileIdFromTile(MakeKiwamiTile(52, true), true), 36);

        // Honors must use P, F, C (not Wh, Gr, Rd)
        EXPECT_EQ(mj::TileToMjaiString(MakeKiwamiTile(124, true), true), std::string("P"));
        EXPECT_EQ(mj::TileToMjaiString(MakeKiwamiTile(128, true), true), std::string("F"));
        EXPECT_EQ(mj::TileToMjaiString(MakeKiwamiTile(132, true), true), std::string("C"));
        EXPECT_EQ(mj::MjaiTileIdFromTile(MakeKiwamiTile(124, true), true), 31);
        EXPECT_EQ(mj::MjaiTileIdFromTile(MakeKiwamiTile(128, true), true), 32);
        EXPECT_EQ(mj::MjaiTileIdFromTile(MakeKiwamiTile(132, true), true), 33);
    }

    // 2. start_kyoku at Wall=70 (no tsumo)
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 70);
        st.dora_indicators.push_back(alloc.Alloc(31)); // P
        st.Human().hand = alloc.AllocNotation("123m456p789s1234z");
        const auto out = tracker.ProcessState(st);
        CHECK(out.round_reset);
        CHECK(out.synced);
        CHECK(ContainsEventType(out, "start_kyoku"));
        CHECK(!ContainsEventType(out, "tsumo"));
        CHECK(!FindEventContaining(out, "\"dora_marker\":\"P\"").empty());
    }

    // 3. start_kyoku at Wall=69 dealer 14 tiles (emits start_kyoku + tsumo)
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 69);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        st.Human().hand = alloc.AllocNotation("123m456p789s12345z");
        // Keep exact 14 tiles: 123m (3) + 456p (3) + 789s (3) + 1234z (4) + 5z (1) = 14
        const auto out = tracker.ProcessState(st);
        CHECK(out.round_reset);
        CHECK(out.synced);
        CHECK(ContainsEventType(out, "start_kyoku"));
        CHECK(ContainsEventType(out, "tsumo"));
    }

    // 4. Full cycle: tsumo -> dahai (tsumogiri=true / false) -> pon -> chi -> ankan -> kakan -> dora -> reach
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 70);
        st.dora_indicators.push_back(alloc.Alloc(8)); // 9m
        st.Human().hand = alloc.AllocNotation("123m44p789s11123z");
        for (int opp = 1; opp < 4; ++opp) {
            st.players[static_cast<size_t>(opp)].hand.resize(13);
        }
        auto out = tracker.ProcessState(st);
        CHECK(out.synced);
        CHECK(ContainsEventType(out, "start_kyoku"));

        // Human draws 5s (tsumo)
        const auto drawn_tsumogiri = alloc.Alloc(22);
        st.wall_remaining = 69;
        st.current_turn_seat = 0;
        st.Human().hand.push_back(drawn_tsumogiri);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        // Human discards the just-drawn 5s (tsumogiri=true)
        RemoveOneByKiwamiId(st.Human().hand, drawn_tsumogiri.kiwami_id);
        st.Human().discards.push_back(drawn_tsumogiri);
        st.last_discard = drawn_tsumogiri;
        st.wall_remaining = 69;
        st.current_turn_seat = 1;
        out = tracker.ProcessState(st);
        const std::string ev_tsumogiri = FindEventContaining(out, "\"type\":\"dahai\"", "\"tsumogiri\":true");
        CHECK(!ev_tsumogiri.empty());

        // Seat 1 draws and discards 4p (for human pon)
        const auto opp1_draw = alloc.Alloc(12); // 4p
        st.wall_remaining = 68;
        st.current_turn_seat = 1;
        st.players[1].hand.push_back(opp1_draw);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        st.players[1].hand.pop_back();
        st.players[1].discards.push_back(opp1_draw);
        st.last_discard = opp1_draw;
        st.current_turn_seat = 0;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "dahai"));

        // Human calls PON on 4p
        mj::TileInstance p4_a = st.Human().hand[3]; // 4p
        mj::TileInstance p4_b = st.Human().hand[4]; // 4p
        RemoveOneByKiwamiId(st.Human().hand, p4_a.kiwami_id);
        RemoveOneByKiwamiId(st.Human().hand, p4_b.kiwami_id);
        mj::Meld pon_meld;
        pon_meld.type = mj::MeldType::Pon;
        pon_meld.is_open = true;
        pon_meld.base_tile34 = 12;
        pon_meld.tiles = { opp1_draw, p4_a, p4_b };
        st.Human().melds.push_back(pon_meld);
        st.players[1].discards.back().is_called_discard = true;
        st.Human().turn_mode = 0;
        st.Human().available_actions = 0;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "pon"));

        // Human discards 3z from hand (tedashi -> tsumogiri=false)
        const auto tedashi_tile = st.Human().hand.back();
        st.Human().hand.pop_back();
        st.Human().discards.push_back(tedashi_tile);
        st.last_discard = tedashi_tile;
        st.current_turn_seat = 3;
        out = tracker.ProcessState(st);
        const std::string ev_tedashi = FindEventContaining(out, "\"type\":\"dahai\"", "\"tsumogiri\":false");
        CHECK(!ev_tedashi.empty());

        // Seat 3 discards 4m -> Seat 0 calls CHI (2m-3m-4m)
        const auto opp3_d = alloc.Alloc(3); // 4m
        st.wall_remaining = 67;
        st.current_turn_seat = 3;
        st.players[3].hand.push_back(opp3_d);
        out = tracker.ProcessState(st);
        st.players[3].hand.pop_back();
        st.players[3].discards.push_back(opp3_d);
        st.last_discard = opp3_d;
        st.current_turn_seat = 0;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "dahai"));

        mj::TileInstance m2 = st.Human().hand[1];
        mj::TileInstance m3 = st.Human().hand[2];
        RemoveOneByKiwamiId(st.Human().hand, m2.kiwami_id);
        RemoveOneByKiwamiId(st.Human().hand, m3.kiwami_id);
        mj::Meld chi_meld;
        chi_meld.type = mj::MeldType::Chi;
        chi_meld.is_open = true;
        chi_meld.base_tile34 = 1; // 2m
        chi_meld.tiles = { opp3_d, m2, m3 };
        st.Human().melds.push_back(chi_meld);
        st.players[3].discards.back().is_called_discard = true;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "chi"));

        // Human discards after Chi (hand 8 -> 7, total 13 with 2 melds)
        const auto after_chi_disc = st.Human().hand.back();
        st.Human().hand.pop_back();
        st.Human().discards.push_back(after_chi_disc);
        st.last_discard = after_chi_disc;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "dahai"));

        // Human draws 4th E (27) and performs ANKAN (hand 7 -> 8, total 14 with 2 melds)
        const auto e4 = alloc.Alloc(27);
        st.wall_remaining = 66;
        st.current_turn_seat = 0;
        st.Human().hand.push_back(e4);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        mj::Meld ankan_meld;
        ankan_meld.type = mj::MeldType::Ankan;
        ankan_meld.is_open = false;
        ankan_meld.base_tile34 = 27;
        std::vector<mj::TileInstance> kept;
        for (const auto& t : st.Human().hand) {
            if (t.tile34 == 27 && ankan_meld.tiles.size() < 4) {
                ankan_meld.tiles.push_back(t);
            } else {
                kept.push_back(t);
            }
        }
        st.Human().hand = std::move(kept);
        st.Human().melds.push_back(ankan_meld);
        st.dora_indicators.push_back(alloc.Alloc(1)); // 2m (new dora)
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "ankan"));
        CHECK(ContainsEventType(out, "dora"));

        // Human draws 4th 4p (rinshan, hand 4 -> 5, total 14 with 3 melds) and upgrades PON to KAKAN
        const auto p4_d = alloc.Alloc(12);
        st.wall_remaining = 65;
        st.Human().hand.push_back(p4_d);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        RemoveOneByKiwamiId(st.Human().hand, p4_d.kiwami_id);
        st.Human().melds[0].type = mj::MeldType::Kakan;
        st.Human().melds[0].tiles.push_back(p4_d);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "kakan"));

        // Opponent seat 1 declares reach + dahai + reach_accepted
        const auto opp1_riichi_tile = alloc.Alloc(0); // 1m
        st.wall_remaining = 64;
        st.current_turn_seat = 1;
        st.players[1].hand.push_back(opp1_riichi_tile);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        mj::TileInstance opp_riichi_disc = opp1_riichi_tile;
        opp_riichi_disc.riichi_or_called_flag = true;
        st.players[1].hand.pop_back();
        st.players[1].riichi_state = 3;
        st.players[1].discards.push_back(opp_riichi_disc);
        st.last_discard = opp_riichi_disc;
        st.current_turn_seat = 2;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "reach"));
        CHECK(ContainsEventType(out, "dahai"));

        // Next seat's tsumo completes opponent reach -> reach_accepted
        const auto opp2_draw = alloc.Alloc(1); // 2m
        st.wall_remaining = 63;
        st.current_turn_seat = 2;
        st.players[2].hand.push_back(opp2_draw);
        st.players[1].score -= 1000;
        st.riichi_sticks = 1;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "reach_accepted"));

        // Human riichi_state == 2 emits reach
        st.Human().riichi_state = 2;
        st.current_turn_seat = 0;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "reach"));
    }

    // 5. Mid-round attach (wall=40 -> synced=false) then next round (wall=70 -> synced=true)
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 40);
        st.dora_indicators.push_back(alloc.Alloc(0));
        st.Human().hand = alloc.AllocNotation("123m456p789s1234z");
        auto out = tracker.ProcessState(st);
        CHECK(!out.synced);
        CHECK(!tracker.IsSynced());

        TileAllocator alloc2;
        auto st_next = MakeBaseState(1, 0, 70);
        st_next.kyoku = 1;
        st_next.dora_indicators.push_back(alloc2.Alloc(9)); // 1p
        st_next.Human().hand = alloc2.AllocNotation("123m456p789s1234z");
        out = tracker.ProcessState(st_next);
        CHECK(out.round_reset);
        CHECK(out.synced);
        CHECK(tracker.IsSynced());
        CHECK(ContainsEventType(out, "start_kyoku"));
    }
}

void TestMortalMissingRuntime() {
    std::cout << "[TEST] TestMortalMissingRuntime\n";
    mj::MortalEngine engine;
    std::string status;
    const bool ok = engine.InitSync("C:\\nonexistent_mortal_dir_12345", 4, status);
    CHECK(!ok);
    CHECK(!engine.IsReady());
    CHECK(!status.empty());
}

void TestMortalEndToEnd(const std::string& runtime_dir) {
    std::cout << "[TEST] TestMortalEndToEnd (dir=" << runtime_dir << ")\n";
    mj::MortalEngine engine;
    std::string status;
    const bool init_ok = engine.InitSync(runtime_dir, 4, status);
    std::cout << "  InitSync: " << (init_ok ? "OK" : "FAILED") << " (" << status << ")\n";
    CHECK(init_ok);
    if (!init_ok) {
        return;
    }

    const auto completion = WinFastOnly();
    double total_ms = 0.0;
    int eval_count = 0;

    auto run_eval = [&](const char* label,
                        mj::MjaiTracker::UpdateOutput& upd,
                        const mj::GameState& st,
                        mj::AdviceResult& out_adv,
                        double& out_ms,
                        std::string& out_note) -> bool {
        const auto baseline = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, completion);
        const bool ok = engine.SyncAndEvaluate(upd, st, baseline, out_adv, out_ms, out_note);
        std::cout << "  [" << label << "] ok=" << (ok ? 1 : 0)
                  << " title=\"" << out_adv.primary_title << "\""
                  << " idx=" << out_adv.recommended_hand_index
                  << " ms=" << std::fixed << std::setprecision(1) << out_ms
                  << " sub=\"" << out_adv.primary_subtitle << "\"";
        if (!out_note.empty()) {
            std::cout << " note=\"" << out_note << "\"";
        }
        std::cout << "\n";
        if (ok) {
            total_ms += out_ms;
            ++eval_count;
        }
        return ok;
    };

    // Scenario A: Opening 14-tile hand (East 1 H0, dealer, wall=69)
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 69);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m (dora 2m)
        st.Human().hand = alloc.AllocNotation("123m456p789s12345z");
        auto upd = tracker.ProcessState(st);
        CHECK(upd.synced);

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        const bool ok = run_eval("Opening", upd, st, adv, ms, note);
        CHECK(ok);
        CHECK(adv.primary_action == mj::ActionKind::Discard);
        CHECK(adv.recommended_hand_index >= 0 && adv.recommended_hand_index < 14);
        CHECK(adv.goal_note.find("Mortal") != std::string::npos);
        CHECK(!adv.candidates.empty());
        if (!adv.candidates.empty()) {
            CHECK(adv.candidates.front().reason.find("Mortal") != std::string::npos);
        }
    }

    // Scenario B: Closed tenpai Riichi hand (dealer 14 tiles 123m 456m 789p 23s 44z 9p with kRiichi)
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 69);
        st.dora_indicators.push_back(alloc.Alloc(1)); // 2m
        st.Human().hand = alloc.AllocNotation("123m456m789p23s44z9p");
        st.Human().available_actions = mj::ActionMask::kRiichi;
        auto upd = tracker.ProcessState(st);
        CHECK(upd.synced);

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        const bool ok = run_eval("RiichiTenpai", upd, st, adv, ms, note);
        CHECK(ok);
        CHECK(adv.primary_action == mj::ActionKind::RiichiDiscard ||
              adv.primary_action == mj::ActionKind::Discard);
        CHECK(adv.recommended_hand_index >= 0 && adv.recommended_hand_index < 14);
        for (const auto& c : adv.candidates) {
            CHECK(std::isfinite(c.utility_score));
        }
    }

    // Scenario C: Yakuhai Pon prompt (turn_mode == 1, kPass | kPon)
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 70);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        st.Human().hand = alloc.AllocNotation("123m456p78s123z55z"); // pair of P (5z = tile34 31)
        st.Human().turn_mode = 2;
        auto combined = tracker.ProcessState(st);
        CHECK(combined.synced);

        auto append_events = [&](const mj::MjaiTracker::UpdateOutput& step) {
            combined.synced = step.synced;
            combined.player_id = step.player_id;
            combined.events.insert(combined.events.end(), step.events.begin(), step.events.end());
        };

        // Seat 1 draws and discards P (5z)
        const auto white_tile = alloc.Alloc(31);
        st.wall_remaining = 69;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));

        st.players[1].discards.push_back(white_tile);
        st.last_discard = white_tile;
        st.current_turn_seat = 0;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        append_events(tracker.ProcessState(st));

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        const bool ok = run_eval("YakuhaiPon", combined, st, adv, ms, note);
        CHECK(ok);
        CHECK(adv.primary_action == mj::ActionKind::Pon ||
              adv.primary_action == mj::ActionKind::Pass);
    }

    // Scenario D: Opponent Riichi defense (genbutsu 1m in hand at 2-shanten)
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(1, 0, 70);
        st.dora_indicators.push_back(alloc.Alloc(18)); // 1s
        st.Human().hand = alloc.AllocNotation("1m45m26p89p35s8s123z");
        st.Human().turn_mode = 2;
        auto combined = tracker.ProcessState(st);
        CHECK(combined.synced);

        auto append_events = [&](const mj::MjaiTracker::UpdateOutput& step) {
            combined.synced = step.synced;
            combined.player_id = step.player_id;
            combined.events.insert(combined.events.end(), step.events.begin(), step.events.end());
        };

        // Opponent dealer (seat 1) draws and declares Riichi discarding 1m (genbutsu)
        const auto opp_1m = alloc.Alloc(0);
        st.wall_remaining = 69;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));

        mj::TileInstance opp_riichi_disc = opp_1m;
        opp_riichi_disc.riichi_or_called_flag = true;
        st.players[1].riichi_state = 3;
        st.players[1].discards.push_back(opp_riichi_disc);
        st.last_discard = opp_riichi_disc;
        st.current_turn_seat = 2;
        append_events(tracker.ProcessState(st));

        // Seat 2 draws & discards 9s
        const auto opp2_9s = alloc.Alloc(26);
        st.wall_remaining = 68;
        st.current_turn_seat = 2;
        append_events(tracker.ProcessState(st));
        st.players[2].discards.push_back(opp2_9s);
        st.last_discard = opp2_9s;
        st.current_turn_seat = 3;
        append_events(tracker.ProcessState(st));

        // Seat 3 draws & discards 9p
        const auto opp3_9p = alloc.Alloc(17);
        st.wall_remaining = 67;
        st.current_turn_seat = 3;
        append_events(tracker.ProcessState(st));
        st.players[3].discards.push_back(opp3_9p);
        st.last_discard = opp3_9p;
        st.current_turn_seat = 0;
        append_events(tracker.ProcessState(st));

        // Human draws 7z (Chun / C)
        const auto human_draw = alloc.Alloc(33);
        st.wall_remaining = 66;
        st.current_turn_seat = 0;
        st.Human().turn_mode = 0;
        st.Human().hand.push_back(human_draw);
        append_events(tracker.ProcessState(st));

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        const bool ok = run_eval("RiichiDefense", combined, st, adv, ms, note);
        CHECK(ok);
        CHECK(adv.primary_action == mj::ActionKind::Discard);
        CHECK(adv.recommended_hand_index >= 0 &&
              adv.recommended_hand_index < static_cast<int>(st.Human().hand.size()));
    }

    if (eval_count > 0) {
        std::cout << "  Average Mortal inference latency: " << std::fixed << std::setprecision(1)
                  << (total_ms / eval_count) << " ms (" << eval_count << " scenarios)\n";
    }

    engine.Shutdown();
}

} // namespace

int main(int argc, char** argv) {
    TestMjaiTracker();
    TestMortalMissingRuntime();

    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        TestMortalEndToEnd(argv[1]);
    } else {
        std::cout << "[SKIP] TestMortalEndToEnd (pass runtime directory as argv[1])\n";
    }

    std::cout << "\nSummary: " << g_checks_run << " checks run, "
              << g_checks_failed << " failed.\n";
    return (g_checks_failed == 0) ? 0 : 1;
}
