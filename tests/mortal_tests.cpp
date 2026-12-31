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

    // 6. Kiwami Kakan encoded as MeldType::Daiminkan (4 tiles) for both human and opponent
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 70);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        // Human: 123m 456p 789s 12z 66z (pair of Gr / F = tile34 32)
        st.Human().hand = alloc.AllocNotation("123m456p789s12z66z");
        for (int opp = 1; opp < 4; ++opp) {
            st.players[static_cast<size_t>(opp)].hand.resize(13);
        }
        auto out = tracker.ProcessState(st);
        CHECK(out.synced);
        CHECK(ContainsEventType(out, "start_kyoku"));

        // Human draws 1s -> discards 1s
        const auto h_draw1 = alloc.Alloc(18);
        st.wall_remaining = 69;
        st.current_turn_seat = 0;
        st.Human().hand.push_back(h_draw1);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        RemoveOneByKiwamiId(st.Human().hand, h_draw1.kiwami_id);
        st.Human().discards.push_back(h_draw1);
        st.last_discard = h_draw1;
        st.current_turn_seat = 1;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "dahai"));

        // Opponent 1 draws and discards Gr (32) -> Human calls Pon
        const auto gr_opp = alloc.Alloc(32);
        st.wall_remaining = 68;
        st.current_turn_seat = 1;
        st.players[1].hand.push_back(gr_opp);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        st.players[1].hand.pop_back();
        st.players[1].discards.push_back(gr_opp);
        st.last_discard = gr_opp;
        st.current_turn_seat = 0;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "dahai"));

        mj::TileInstance gr_a = st.Human().hand[11];
        mj::TileInstance gr_b = st.Human().hand[12];
        RemoveOneByKiwamiId(st.Human().hand, gr_a.kiwami_id);
        RemoveOneByKiwamiId(st.Human().hand, gr_b.kiwami_id);
        mj::Meld h_pon;
        h_pon.type = mj::MeldType::Pon;
        h_pon.is_open = true;
        h_pon.base_tile34 = 32;
        h_pon.tiles = { gr_opp, gr_a, gr_b };
        st.Human().melds.push_back(h_pon);
        st.players[1].discards.back().is_called_discard = true;
        st.Human().turn_mode = 0;
        st.Human().available_actions = 0;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "pon"));

        // Human discards 2z (S)
        const auto h_disc2 = st.Human().hand.back();
        st.Human().hand.pop_back();
        st.Human().discards.push_back(h_disc2);
        st.last_discard = h_disc2;
        st.current_turn_seat = 1;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "dahai"));

        // Opponent 1 draws and discards 9m -> Opponent 2 calls Pon on 9m
        const auto m9_a = alloc.Alloc(8);
        const auto m9_b = alloc.Alloc(8);
        const auto m9_c = alloc.Alloc(8);
        const auto m9_d = alloc.Alloc(8);
        st.wall_remaining = 67;
        st.current_turn_seat = 1;
        st.players[1].hand.push_back(m9_a);
        out = tracker.ProcessState(st);
        st.players[1].hand.pop_back();
        st.players[1].discards.push_back(m9_a);
        st.last_discard = m9_a;
        st.current_turn_seat = 2;
        out = tracker.ProcessState(st);

        mj::Meld opp_pon;
        opp_pon.type = mj::MeldType::Pon;
        opp_pon.is_open = true;
        opp_pon.base_tile34 = 8;
        opp_pon.tiles = { m9_a, m9_b, m9_c };
        st.players[2].melds.push_back(opp_pon);
        st.players[2].hand.resize(10);
        st.players[1].discards.back().is_called_discard = true;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "pon"));

        // Opponent 2 discards 9s
        const auto opp2_d = alloc.Alloc(26);
        st.players[2].discards.push_back(opp2_d);
        st.last_discard = opp2_d;
        st.current_turn_seat = 3;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "dahai"));

        // Opponent 3 draws & discards 9p
        const auto opp3_d = alloc.Alloc(17);
        st.wall_remaining = 66;
        st.current_turn_seat = 3;
        st.players[3].hand.push_back(opp3_d);
        out = tracker.ProcessState(st);
        st.players[3].hand.pop_back();
        st.players[3].discards.push_back(opp3_d);
        st.last_discard = opp3_d;
        st.current_turn_seat = 0;
        out = tracker.ProcessState(st);

        // Human draws 4th Gr and upgrades Pon -> Daiminkan (4 tiles) -> must emit "kakan"
        const auto gr_4 = alloc.Alloc(32);
        st.wall_remaining = 65;
        st.current_turn_seat = 0;
        st.Human().hand.push_back(gr_4);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        RemoveOneByKiwamiId(st.Human().hand, gr_4.kiwami_id);
        st.Human().melds[0].type = mj::MeldType::Daiminkan;
        st.Human().melds[0].tiles.push_back(gr_4);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "kakan"));

        // Human draws rinshan 1s and discards it
        const auto rinshan = alloc.Alloc(18);
        st.wall_remaining = 64;
        st.Human().hand.push_back(rinshan);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        RemoveOneByKiwamiId(st.Human().hand, rinshan.kiwami_id);
        st.Human().discards.push_back(rinshan);
        st.last_discard = rinshan;
        st.current_turn_seat = 1;
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "dahai"));

        // Opponent 1 draws & discards 1p
        const auto opp1_1p = alloc.Alloc(9);
        st.wall_remaining = 63;
        st.current_turn_seat = 1;
        st.players[1].hand.push_back(opp1_1p);
        out = tracker.ProcessState(st);
        st.players[1].hand.pop_back();
        st.players[1].discards.push_back(opp1_1p);
        st.last_discard = opp1_1p;
        st.current_turn_seat = 2;
        out = tracker.ProcessState(st);

        // Opponent 2 draws 4th 9m and upgrades Pon -> Daiminkan (4 tiles) -> must emit "kakan"
        st.wall_remaining = 62;
        st.current_turn_seat = 2;
        st.players[2].hand.push_back(m9_d);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        st.players[2].hand.pop_back();
        st.players[2].melds[0].type = mj::MeldType::Daiminkan;
        st.players[2].melds[0].tiles.push_back(m9_d);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "kakan"));
    }

    // 7. Dual Red 5p dynamic "5pr" assignment
    {
        // 7a. kiwami_id=88 is dora_marker ("5p"), human holds kiwami_id=89 (emits "5pr")
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 70);
        st.dora_indicators.push_back(MakeKiwamiTile(88, true));
        TileAllocator alloc;
        auto hand = alloc.AllocNotation("123m46p789s1234z"); // 12 tiles
        hand.push_back(MakeKiwamiTile(89, true)); // 13th tile: 2nd red 5p
        st.Human().hand = std::move(hand);
        auto out = tracker.ProcessState(st);
        CHECK(out.synced);
        const std::string sk = FindEventContaining(out, "\"type\":\"start_kyoku\"");
        CHECK(!sk.empty());
        CHECK(sk.find("\"dora_marker\":\"5p\"") != std::string::npos);
        CHECK(sk.find("\"5pr\"") != std::string::npos);

        // Human draws 1m and discards kiwami_id=89 -> dahai must emit "pai":"5pr"
        const auto drawn = alloc.Alloc(0);
        st.wall_remaining = 69;
        st.current_turn_seat = 0;
        st.Human().hand.push_back(drawn);
        out = tracker.ProcessState(st);
        CHECK(ContainsEventType(out, "tsumo"));

        RemoveOneByKiwamiId(st.Human().hand, 89);
        st.Human().discards.push_back(MakeKiwamiTile(89, true));
        st.last_discard = st.Human().discards.back();
        st.current_turn_seat = 1;
        out = tracker.ProcessState(st);
        CHECK(!FindEventContaining(out, "\"type\":\"dahai\"", "\"pai\":\"5pr\"").empty());
    }

    {
        // 7b. Human holds BOTH 88 and 89 -> exactly ONE "5pr" and ONE "5p" in start_kyoku
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 70);
        TileAllocator alloc;
        st.dora_indicators.push_back(alloc.Alloc(0));
        auto hand = alloc.AllocNotation("123m4p789s1234z"); // 11 tiles
        hand.push_back(MakeKiwamiTile(88, true));
        hand.push_back(MakeKiwamiTile(89, true));
        st.Human().hand = std::move(hand);
        const auto out = tracker.ProcessState(st);
        CHECK(out.synced);
        const std::string sk = FindEventContaining(out, "\"type\":\"start_kyoku\"");
        CHECK(!sk.empty());
        const auto count_substr = [](const std::string& hay, const std::string& needle) -> int {
            int count = 0;
            size_t pos = 0;
            while ((pos = hay.find(needle, pos)) != std::string::npos) {
                ++count;
                pos += needle.size();
            }
            return count;
        };
        EXPECT_EQ(count_substr(sk, "\"5pr\""), 1);
        EXPECT_EQ(count_substr(sk, "\"5p\""), 1);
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

    // Scenario E: Full Kakan-as-Daiminkan end-to-end + Ryanshibari (min_han == 2) bypass
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 70);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        st.Human().hand = alloc.AllocNotation("123m456p789s12z66z");
        auto combined = tracker.ProcessState(st);
        CHECK(combined.synced);

        auto append_events = [&](const mj::MjaiTracker::UpdateOutput& step) {
            combined.synced = step.synced;
            combined.player_id = step.player_id;
            combined.events.insert(combined.events.end(), step.events.begin(), step.events.end());
        };

        // Human draws & discards 1s
        const auto h_d1 = alloc.Alloc(18);
        st.wall_remaining = 69;
        st.current_turn_seat = 0;
        st.Human().hand.push_back(h_d1);
        append_events(tracker.ProcessState(st));

        RemoveOneByKiwamiId(st.Human().hand, h_d1.kiwami_id);
        st.Human().discards.push_back(h_d1);
        st.last_discard = h_d1;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));

        // Seat 1 draws & discards Gr (32) -> Human calls Pon
        const auto gr_opp = alloc.Alloc(32);
        st.wall_remaining = 68;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));
        st.players[1].discards.push_back(gr_opp);
        st.last_discard = gr_opp;
        st.current_turn_seat = 0;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        append_events(tracker.ProcessState(st));

        mj::TileInstance gr_a = st.Human().hand[11];
        mj::TileInstance gr_b = st.Human().hand[12];
        RemoveOneByKiwamiId(st.Human().hand, gr_a.kiwami_id);
        RemoveOneByKiwamiId(st.Human().hand, gr_b.kiwami_id);
        mj::Meld h_pon;
        h_pon.type = mj::MeldType::Pon;
        h_pon.is_open = true;
        h_pon.base_tile34 = 32;
        h_pon.tiles = { gr_opp, gr_a, gr_b };
        st.Human().melds.push_back(h_pon);
        st.players[1].discards.back().is_called_discard = true;
        st.Human().turn_mode = 0;
        st.Human().available_actions = 0;
        append_events(tracker.ProcessState(st));

        // Human discards 2z
        const auto h_d2 = st.Human().hand.back();
        st.Human().hand.pop_back();
        st.Human().discards.push_back(h_d2);
        st.last_discard = h_d2;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));

        // Opponents 1, 2, 3 draw & discard
        const auto o1 = alloc.Alloc(8);
        st.wall_remaining = 67;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));
        st.players[1].discards.push_back(o1);
        st.last_discard = o1;
        st.current_turn_seat = 2;
        append_events(tracker.ProcessState(st));

        const auto o2 = alloc.Alloc(26);
        st.wall_remaining = 66;
        st.current_turn_seat = 2;
        append_events(tracker.ProcessState(st));
        st.players[2].discards.push_back(o2);
        st.last_discard = o2;
        st.current_turn_seat = 3;
        append_events(tracker.ProcessState(st));

        const auto o3 = alloc.Alloc(17);
        st.wall_remaining = 65;
        st.current_turn_seat = 3;
        append_events(tracker.ProcessState(st));
        st.players[3].discards.push_back(o3);
        st.last_discard = o3;
        st.current_turn_seat = 0;
        append_events(tracker.ProcessState(st));

        // Human draws 4th Gr, upgrades Pon -> Daiminkan (4 tiles), draws rinshan 1s
        const auto gr_4 = alloc.Alloc(32);
        st.wall_remaining = 64;
        st.current_turn_seat = 0;
        st.Human().hand.push_back(gr_4);
        append_events(tracker.ProcessState(st));

        RemoveOneByKiwamiId(st.Human().hand, gr_4.kiwami_id);
        st.Human().melds[0].type = mj::MeldType::Daiminkan;
        st.Human().melds[0].tiles.push_back(gr_4);
        append_events(tracker.ProcessState(st));

        const auto rinshan = alloc.Alloc(18);
        st.wall_remaining = 63;
        st.Human().hand.push_back(rinshan);
        append_events(tracker.ProcessState(st));

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        const bool ok = run_eval("KakanDaiminkan", combined, st, adv, ms, note);
        CHECK(ok);
        CHECK(adv.primary_action == mj::ActionKind::Discard);
        CHECK(adv.recommended_hand_index >= 0 &&
              adv.recommended_hand_index < static_cast<int>(st.Human().hand.size()));

        // Ryanshibari (min_han == 2) bypass: SyncAndEvaluate returns false with empty note
        st.min_han = 2;
        mj::MjaiTracker::UpdateOutput no_upd;
        no_upd.synced = true;
        no_upd.player_id = 0;
        mj::AdviceResult ryan_adv;
        double ryan_ms = 0.0;
        std::string ryan_note;
        const bool ryan_ok = run_eval("RyanshibariBypass", no_upd, st, ryan_adv, ryan_ms, ryan_note);
        CHECK(!ryan_ok);
        CHECK(ryan_note.empty());

        const auto ryan_base = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, completion);
        bool used_sp = false;
        const bool goal_ok = engine.EvaluateGoalSync(
            no_upd, st, ryan_base, completion, true, true,
            ryan_adv, ryan_ms, ryan_note, used_sp);
        CHECK(!goal_ok);
    }

    // Scenario F: Illegal Ron blocked by available_actions guard (East 3 H7 L1422 repro)
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 70);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        // Human: 123m 56m 456p 789s 55z (open Pon Wh later, tenpai waiting on 4m/7m)
        st.Human().hand = alloc.AllocNotation("123m56m456p789s55z");
        st.Human().turn_mode = 2;
        auto combined = tracker.ProcessState(st);
        CHECK(combined.synced);

        auto append_events = [&](const mj::MjaiTracker::UpdateOutput& step) {
            combined.synced = step.synced;
            combined.player_id = step.player_id;
            combined.events.insert(combined.events.end(), step.events.begin(), step.events.end());
        };

        // Human draws & discards 1s
        const auto h_d = alloc.Alloc(18);
        st.wall_remaining = 69;
        st.current_turn_seat = 0;
        st.Human().hand.push_back(h_d);
        append_events(tracker.ProcessState(st));
        RemoveOneByKiwamiId(st.Human().hand, h_d.kiwami_id);
        st.Human().discards.push_back(h_d);
        st.last_discard = h_d;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));

        // Seat 1 draws & discards Wh (31) -> Human calls Pon
        const auto wh_opp = alloc.Alloc(31);
        st.wall_remaining = 68;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));
        st.players[1].discards.push_back(wh_opp);
        st.last_discard = wh_opp;
        st.current_turn_seat = 0;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        append_events(tracker.ProcessState(st));

        mj::TileInstance wh_a = st.Human().hand[11];
        mj::TileInstance wh_b = st.Human().hand[12];
        RemoveOneByKiwamiId(st.Human().hand, wh_a.kiwami_id);
        RemoveOneByKiwamiId(st.Human().hand, wh_b.kiwami_id);
        mj::Meld wh_pon;
        wh_pon.type = mj::MeldType::Pon;
        wh_pon.is_open = true;
        wh_pon.base_tile34 = 31;
        wh_pon.tiles = { wh_opp, wh_a, wh_b };
        st.Human().melds.push_back(wh_pon);
        st.players[1].discards.back().is_called_discard = true;
        st.Human().turn_mode = 0;
        st.Human().available_actions = 0;
        append_events(tracker.ProcessState(st));

        // Human discards 1m (from 123m? wait, keep tenpai: draw 9p? No, just discard 9s? Even simpler: hand 123m 56m 456p 78s -> wait on 4m/7m after Pon)
        // Human currently has 123m 56m 456p 789s (11 tiles). Discard 9s -> 10 tiles (not tenpai), instead discard 1m leaves 23m 56m 456p 789s (wait 1m/4m/7m!)
        const auto m1 = st.Human().hand[0];
        RemoveOneByKiwamiId(st.Human().hand, m1.kiwami_id);
        st.Human().discards.push_back(m1);
        st.last_discard = m1;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));

        // Seat 1 & 2 discard safe tiles
        const auto o1 = alloc.Alloc(27);
        st.wall_remaining = 67;
        st.current_turn_seat = 1;
        append_events(tracker.ProcessState(st));
        st.players[1].discards.push_back(o1);
        st.last_discard = o1;
        st.current_turn_seat = 2;
        append_events(tracker.ProcessState(st));

        const auto o2 = alloc.Alloc(28);
        st.wall_remaining = 66;
        st.current_turn_seat = 2;
        append_events(tracker.ProcessState(st));
        st.players[2].discards.push_back(o2);
        st.last_discard = o2;
        st.current_turn_seat = 3;
        append_events(tracker.ProcessState(st));

        // Seat 3 discards 4m (winning tile), but live Kiwami offers only kPass | kChi (NO kRon!)
        const auto m4_opp = alloc.Alloc(3);
        st.wall_remaining = 65;
        st.current_turn_seat = 3;
        append_events(tracker.ProcessState(st));
        st.players[3].discards.push_back(m4_opp);
        st.last_discard = m4_opp;
        st.current_turn_seat = 0;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kChi;
        st.min_han = 1;
        append_events(tracker.ProcessState(st));

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        const bool ok = run_eval("IllegalRonBlocked", combined, st, adv, ms, note);
        if (ok) {
            CHECK(adv.primary_action != mj::ActionKind::Ron);
            if (adv.primary_action != mj::ActionKind::Discard &&
                adv.primary_action != mj::ActionKind::RiichiDiscard) {
                CHECK(adv.recommended_hand_index == -1);
                CHECK(!adv.cursor_on_best);
            }
        }
    }

    // Scenario G: Illegal Kan blocked when acts == 0 & Missed live win guard
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 69);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        // Human has 4x Wh (5z = tile34 31) in hand, mode == 0, acts == 0 (NO kKan)
        st.Human().hand = alloc.AllocNotation("123m456p789s1z5555z");
        st.Human().available_actions = 0;
        auto upd = tracker.ProcessState(st);
        CHECK(upd.synced);

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        const bool ok = run_eval("IllegalKanBlocked", upd, st, adv, ms, note);
        CHECK(ok);
        CHECK(adv.primary_action != mj::ActionKind::Kan);

        // Missed live win guard: baseline says Tsumo on a state where Mortal mask[43] == 0
        mj::MjaiTracker::UpdateOutput no_upd;
        no_upd.synced = true;
        no_upd.player_id = 0;
        auto win_base = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, completion);
        win_base.valid = true;
        win_base.primary_action = mj::ActionKind::Tsumo;
        mj::AdviceResult win_adv;
        double win_ms = 0.0;
        std::string win_note;
        const bool win_ok = engine.SyncAndEvaluate(no_upd, st, win_base, win_adv, win_ms, win_note);
        CHECK(!win_ok);
    }

    // Scenario H: Dual Red 5p (kiwami_id = 89) end-to-end & banner label check
    {
        TileAllocator alloc;
        mj::MjaiTracker tracker;
        auto st = MakeBaseState(0, 0, 69);
        st.dora_indicators.push_back(MakeKiwamiTile(88, true)); // dora_marker = 5p
        auto hand = alloc.AllocNotation("123m46p789s1234z");    // 12 tiles
        hand.push_back(MakeKiwamiTile(89, true));               // red 5p (13th)
        hand.push_back(alloc.Alloc(31));                        // P (14th)
        st.Human().hand = std::move(hand);
        auto upd = tracker.ProcessState(st);
        CHECK(upd.synced);
        const std::string sk = FindEventContaining(upd, "\"type\":\"start_kyoku\"");
        CHECK(!sk.empty());
        CHECK(sk.find("\"5pr\"") != std::string::npos);

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        const bool ok = run_eval("DualRed5p", upd, st, adv, ms, note);
        CHECK(ok);
        CHECK(adv.primary_action == mj::ActionKind::Discard);
        if (adv.recommended_hand_index >= 0 &&
            adv.recommended_hand_index < static_cast<int>(st.Human().hand.size()) &&
            st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].is_red5 &&
            st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].tile34 == 13) {
            CHECK(adv.primary_title == "DISCARD 0p");
        }
    }

    if (eval_count > 0) {
        std::cout << "  Average Mortal inference latency: " << std::fixed << std::setprecision(1)
                  << (total_ms / eval_count) << " ms (" << eval_count << " scenarios)\n";
    }

    engine.Shutdown();
}

void TestSpGoalSolver(const std::string& runtime_dir) {
    std::cout << "[TEST] TestSpGoalSolver (dir=" << runtime_dir << ")\n";

    // 1. Bridge-only init (SP solver without loading Mortal-S42 weights)
    mj::MortalEngine engine;
    std::string status;
    const bool bridge_ok = engine.InitBridgeOnlySync(runtime_dir, status);
    std::cout << "  InitBridgeOnlySync: " << (bridge_ok ? "OK" : "FAILED")
              << " (" << status << ")\n";
    CHECK(bridge_ok);
    CHECK(engine.IsBridgeReady());
    CHECK(engine.IsSpReady());
    CHECK(!engine.IsReady());
    if (!bridge_ok) {
        return;
    }

    auto print_sp = [](const char* label, bool ok, bool used_sp,
                       const mj::AdviceResult& adv, double ms,
                       const std::string& note) {
        std::string sub_short = adv.primary_subtitle;
        if (sub_short.size() > 72) {
            sub_short = sub_short.substr(0, 69) + "...";
        }
        std::cout << "  [SP] " << label
                  << " ok=" << (ok ? "true" : "false")
                  << " used_sp=" << (used_sp ? "true" : "false")
                  << " goal=" << mj::ObjectiveModeShortName(adv.effective_goal)
                  << " title=\"" << adv.primary_title << "\""
                  << " sub=\"" << sub_short << "\""
                  << " ms=" << std::fixed << std::setprecision(1) << ms;
        if (!note.empty()) {
            std::cout << " note=\"" << note << "\"";
        }
        std::cout << "\n";
    };

    auto run_sp = [&](const char* label,
                      mj::MortalEngine& eng,
                      const mj::MjaiTracker::UpdateOutput& upd,
                      const mj::GameState& st,
                      mj::ObjectiveMode goal,
                      const mj::CompletionFlags& comp,
                      bool use_mortal_ai,
                      bool use_sp_goal_solver,
                      mj::AdviceResult& out_adv,
                      double& out_ms,
                      std::string& out_note,
                      bool& out_used_sp) -> bool {
        const auto baseline = mj::EvaluateGameState(st, goal, comp);
        const bool ok = eng.EvaluateGoalSync(
            upd, st, baseline, comp, use_mortal_ai, use_sp_goal_solver,
            out_adv, out_ms, out_note, out_used_sp);
        print_sp(label, ok, out_used_sp, out_adv, out_ms, out_note);
        return ok;
    };

    const mj::MjaiTracker::UpdateOutput empty_upd;
    const auto win_fast_comp = WinFastOnly();

    // One-time warm-up to absorb LazyLock table decompression before steady-state latency checks
    {
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m -> dora 2m
        st.Human().hand = alloc.AllocNotation("222m456p406s78s11z9m");
        st.Human().available_actions = mj::ActionMask::kRiichi;

        const auto baseline = mj::EvaluateGameState(st, mj::ObjectiveMode::Mangan, win_fast_comp);
        mj::AdviceResult warmup_adv;
        double warmup_ms = 0.0;
        std::string warmup_note;
        bool warmup_used_sp = false;
        const bool warmup_ok = engine.EvaluateGoalSync(
            empty_upd, st, baseline, win_fast_comp, false, true,
            warmup_adv, warmup_ms, warmup_note, warmup_used_sp);
        std::cout << "  SP cold table warmup: " << std::fixed << std::setprecision(1)
                  << warmup_ms << " ms (ok=" << (warmup_ok ? "true" : "false") << ")\n";
    }

    // 2. Mangan mode (ObjectiveMode::Mangan)
    {
        // 2.1 Self turn: closed 5-han tenpai (3 dora 222m + red 5s + Riichi)
        // Hand (14): 222m(3) + 456p(3) + 406s(3) + 78s(2) + 11z(2) + 9m(1) = 14
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m -> dora 2m
        st.Human().hand = alloc.AllocNotation("222m456p406s78s11z9m");
        st.Human().available_actions = mj::ActionMask::kRiichi;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("Mangan_Tenpai", engine, empty_upd, st,
                               mj::ObjectiveMode::Mangan, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::RiichiDiscard);
        CHECK(adv.recommended_hand_index >= 0 &&
              adv.recommended_hand_index < static_cast<int>(st.Human().hand.size()) &&
              st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].tile34 == 8); // 9m
        CHECK(ms < 100.0);
    }

    {
        // 2.2 Call prompt: should PASS to stay closed (open Chi yields only Tanyao + red5 = 2 han)
        // Hand (13): 234m(3) + 345p(3) + 40s(2) + 67s(2) + 22p(2) + 8s(1) = 13
        TileAllocator alloc;
        auto st = MakeBaseState(1, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(8)); // 9m -> dora 1m (none in hand)
        st.Human().hand = alloc.AllocNotation("234m345p40s67s22p8s");
        const auto s3 = alloc.Alloc(20); // 3s
        st.players[3].discards.push_back(s3);
        st.last_discard = s3;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kChi | mj::ActionMask::kPass;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("Mangan_CallPass", engine, empty_upd, st,
                               mj::ObjectiveMode::Mangan, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::Pass);
        CHECK(ms < 100.0);
    }

    {
        // 2.3 Call prompt: should CALL PON Yakuhai (5z + 222m dora + red5s = 5 han Mangan tenpai)
        // Hand (13): 55z(2) + 222m(3) + 406s(3) + 78s(2) + 33p(2) + 1s(1) = 13
        TileAllocator alloc;
        auto st = MakeBaseState(1, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m -> dora 2m
        st.Human().hand = alloc.AllocNotation("55z222m406s78s33p1s");
        const auto wh = alloc.Alloc(31); // 5z (White dragon)
        st.players[1].discards.push_back(wh);
        st.last_discard = wh;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPon | mj::ActionMask::kPass;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("Mangan_CallPon", engine, empty_upd, st,
                               mj::ObjectiveMode::Mangan, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::Pon);
        CHECK(ms < 100.0);
    }

    // 3. Haneman mode (ObjectiveMode::Haneman)
    {
        // 3.1 Closed 5-han tenpai -> RiichiDiscard
        // Hand (14): 222m(3) + 456p(3) + 406s(3) + 78s(2) + 11z(2) + 9m(1) = 14
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m -> dora 2m
        st.Human().hand = alloc.AllocNotation("222m456p406s78s11z9m");
        st.Human().available_actions = mj::ActionMask::kRiichi;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("Haneman_Tenpai", engine, empty_upd, st,
                               mj::ObjectiveMode::Haneman, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::RiichiDiscard);
        CHECK(ms < 100.0);
    }

    {
        // 3.2 Closed 1-shanten Honitsu + Ittsu + dora path -> discard off-suit 9p
        // Hand (14): 123m(3) + 456m(3) + 78m(2) + 06m(2) + 9m(1) + 11z(2) + 9p(1) = 14
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 48);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m -> dora 2m
        st.Human().hand = alloc.AllocNotation("123m456m78m06m9m11z9p");

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("Haneman_Flush1Sh", engine, empty_upd, st,
                               mj::ObjectiveMode::Haneman, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.recommended_hand_index >= 0 &&
              adv.recommended_hand_index < static_cast<int>(st.Human().hand.size()) &&
              st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].tile34 == 17); // 9p
        CHECK(ms < 100.0);
    }

    // 4. Riichi Ippatsu mode (ObjectiveMode::RiichiIppatsu)
    {
        // 4.1 Wide 8-wait ryanmen tenpai (6s/9s) -> RiichiDiscard
        // Hand (14): 234m(3) + 456p(3) + 123s(3) + 78s(2) + 22z(2) + 9m(1) = 14
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        st.Human().hand = alloc.AllocNotation("234m456p123s78s22z9m");
        st.Human().available_actions = mj::ActionMask::kRiichi;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("RiichiIppatsu_Wide", engine, empty_upd, st,
                               mj::ObjectiveMode::RiichiIppatsu, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::RiichiDiscard);
        CHECK(ms < 100.0);
    }

    {
        // 4.2 Early bad 1-wait kanchan tenpai (only 1 live 4s) with strong 1-tile tegawari ->
        // either Hold Dama or pivot to 1-shanten avoids blindly Riichi'ing the 1-live-wait kanchan
        // Hand (14): 234m(3) + 456p(3) + 35s(2) + 789s(3) + 22z(2) + 9m(1) = 14
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 56);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        st.Human().hand = alloc.AllocNotation("234m456p35s789s22z9m");
        // Three 4s visible in opponent discards -> only 1 live 4s
        st.players[1].discards.push_back(alloc.Alloc(21)); // 4s
        st.players[2].discards.push_back(alloc.Alloc(21)); // 4s
        st.players[3].discards.push_back(alloc.Alloc(21)); // 4s
        st.Human().available_actions = mj::ActionMask::kRiichi;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("RiichiIppatsu_HoldDama", engine, empty_upd, st,
                               mj::ObjectiveMode::RiichiIppatsu, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::Discard);
        CHECK(adv.primary_subtitle.find("Hold Dama") != std::string::npos ||
              (!adv.candidates.empty() && adv.candidates.front().shanten.overall == 1));
        CHECK(ms < 100.0);
    }

    {
        // 4.3 Call prompt in RiichiIppatsu -> MUST PASS
        // Hand (13): 234m(3) + 456p(3) + 45s(2) + 78s(2) + 22z(2) + 1m(1) = 13
        TileAllocator alloc;
        auto st = MakeBaseState(1, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        st.Human().hand = alloc.AllocNotation("234m456p45s78s22z1m");
        const auto s3 = alloc.Alloc(20); // 3s
        st.players[3].discards.push_back(s3);
        st.last_discard = s3;
        st.Human().turn_mode = 1;
        st.Human().available_actions =
            mj::ActionMask::kChi | mj::ActionMask::kPon | mj::ActionMask::kPass;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const auto base = mj::EvaluateGameState(st, mj::ObjectiveMode::RiichiIppatsu, win_fast_comp);
        const bool ok = run_sp("RiichiIppatsu_CallPass", engine, empty_upd, st,
                               mj::ObjectiveMode::RiichiIppatsu, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(!ok);
        CHECK(!used_sp);
        CHECK(base.primary_action == mj::ActionKind::Pass);
    }

    // 5. Full Straight (ObjectiveMode::FullStraight) mode
    {
        // 5.1 Scarce missing rank (3m: 1 live) vs abundant rank (7m: 4 live)
        // Hand (14): 12m(2) + 456m(3) + 89m(2) + 33p(2) + 55p(2) + 11z(2) + 7s(1) = 14
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(9)); // 1p
        st.Human().hand = alloc.AllocNotation("12m456m89m33p55p11z7s");
        st.players[1].discards.push_back(alloc.Alloc(2)); // 3m
        st.players[2].discards.push_back(alloc.Alloc(2)); // 3m
        st.players[3].discards.push_back(alloc.Alloc(2)); // 3m

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("FullStraight_ScarceRank", engine, empty_upd, st,
                               mj::ObjectiveMode::FullStraight, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.goal_note.find("Target Manzu (m)") != std::string::npos);
        CHECK(ms < 100.0);
    }

    {
        // 5.2 Call prompt: aligned Chi (123m) -> CALL CHI
        // Hand (13): 12m(2) + 456m(3) + 78m(2) + 33p(2) + 55p(2) + 11z(2) = 13
        TileAllocator alloc;
        auto st = MakeBaseState(1, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(9)); // 1p
        st.Human().hand = alloc.AllocNotation("12m456m78m33p55p11z");
        const auto m3 = alloc.Alloc(2); // 3m
        st.players[3].discards.push_back(m3);
        st.last_discard = m3;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kChi | mj::ActionMask::kPass;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("FullStraight_AlignedChi", engine, empty_upd, st,
                               mj::ObjectiveMode::FullStraight, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::Chi);
        CHECK(ms < 100.0);
    }

    {
        // 5.3 Call prompt: misaligned-only Chi (2m-3m-4m) -> PASS
        // Hand (13): 34m(2) + 56m(2) + 789m(3) + 33p(2) + 55p(2) + 11z(2) = 13
        TileAllocator alloc;
        auto st = MakeBaseState(1, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(9)); // 1p
        st.Human().hand = alloc.AllocNotation("34m56m789m33p55p11z");
        const auto m2 = alloc.Alloc(1); // 2m
        st.players[3].discards.push_back(m2);
        st.last_discard = m2;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kChi | mj::ActionMask::kPass;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("FullStraight_MisalignedChi", engine, empty_upd, st,
                               mj::ObjectiveMode::FullStraight, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::Pass);
        CHECK(ms < 100.0);
    }

    {
        // 5.4 Bug #1 repro (South 2 H0 L7496): Tenpai vs opponent Riichi
        // Open CHI 4s-5s-6s, concealed 1266789s6666p (11 + 3 = 14), Wall = 4
        TileAllocator alloc;
        auto st = MakeBaseState(1, 0, 4);
        st.dora_indicators.push_back(alloc.Alloc(9)); // 1p
        mj::Meld chi;
        chi.type = mj::MeldType::Chi;
        chi.is_open = true;
        chi.base_tile34 = 21; // 4s
        chi.tiles = {alloc.Alloc(21), alloc.Alloc(22), alloc.Alloc(23)}; // 4s-5s-6s
        st.Human().melds.push_back(std::move(chi));
        st.Human().hand = alloc.AllocNotation("1266789s6666p");
        st.players[1].riichi_state = 3;
        st.players[1].discards.push_back(alloc.Alloc(26)); // 9s genbutsu

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("FullStraight_TenpaiVsRiichi", engine, empty_upd, st,
                               mj::ObjectiveMode::FullStraight, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.recommended_hand_index >= 0);
        if (adv.recommended_hand_index >= 0) {
            const int disc = st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].tile34;
            CHECK(disc == 14); // 6p
            CHECK(disc != 26); // not 9s genbutsu
        }
        CHECK(ms < 100.0);
    }

    {
        // 5.5 Bug #1 repro (East 3 H4 L6718): 2-shanten vs opponent Riichi
        // Open CHI 7p-8p-9p, concealed 123m123069s44z (11 + 3 = 14), Wall = 49
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 49);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        mj::Meld chi;
        chi.type = mj::MeldType::Chi;
        chi.is_open = true;
        chi.base_tile34 = 15; // 7p
        chi.tiles = {alloc.Alloc(15), alloc.Alloc(16), alloc.Alloc(17)}; // 7p-8p-9p
        st.Human().melds.push_back(std::move(chi));
        st.Human().hand = alloc.AllocNotation("123m123069s44z");
        st.players[1].riichi_state = 3;
        st.players[1].discards.push_back(alloc.Alloc(30)); // N genbutsu

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("FullStraight_2ShantenVsRiichi", engine, empty_upd, st,
                               mj::ObjectiveMode::FullStraight, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.recommended_hand_index >= 0);
        if (adv.recommended_hand_index >= 0) {
            const int disc = st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].tile34;
            CHECK(disc != 30); // not N genbutsu
            CHECK(!(disc >= 18 && disc <= 26)); // not any Souzu tile
        }
        CHECK(ms < 100.0);
    }

    {
        // 5.6 Bug #2 repro (East 2 H3 L6601): Open aligned Chi 7m-8m-9m at Wall=30
        // Open PON 2p, concealed 1266689m778s (10 + 3 = 13), Kamicha discards 7m
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 30);
        st.dora_indicators.push_back(alloc.Alloc(18)); // 1s
        mj::Meld pon;
        pon.type = mj::MeldType::Pon;
        pon.is_open = true;
        pon.base_tile34 = 10; // 2p
        pon.tiles = {alloc.Alloc(10), alloc.Alloc(10), alloc.Alloc(10)}; // 2p
        st.Human().melds.push_back(std::move(pon));
        st.Human().hand = alloc.AllocNotation("1266689m778s");
        const auto m7 = alloc.Alloc(6); // 7m
        st.players[3].discards.push_back(m7);
        st.last_discard = m7;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kChi | mj::ActionMask::kPass;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("FullStraight_OpenAlignedChiWall30", engine, empty_upd, st,
                               mj::ObjectiveMode::FullStraight, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.primary_action == mj::ActionKind::Chi);
        CHECK(ms < 100.0);
    }

    {
        // 5.7 Bug #5 repro (South 2 H1 L7652): Non-goal Tsumo discard highlight
        // Closed hand 1233357789m567p6m (14), Wall = 7
        TileAllocator alloc;
        auto st = MakeBaseState(1, 0, 7);
        st.dora_indicators.push_back(alloc.Alloc(18)); // 1s
        st.Human().hand = alloc.AllocNotation("1233357789m567p6m");
        st.Human().turn_mode = 0;
        st.Human().available_actions = mj::ActionMask::kTsumo | mj::ActionMask::kRiichi;

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("FullStraight_NonGoalTsumoSkip", engine, empty_upd, st,
                               mj::ObjectiveMode::FullStraight, win_fast_comp,
                               false, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(used_sp);
        CHECK(adv.is_warning == true);
        CHECK(adv.recommended_hand_index >= 0);
        if (adv.recommended_hand_index >= 0) {
            CHECK(st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].tile34 == 6); // 7m
        }
        CHECK(adv.primary_title.find("SKIP TSUMO") != std::string::npos);
        CHECK(adv.primary_title.find("7m") != std::string::npos);
        CHECK(ms < 100.0);
    }

    // 7. Safety & Win-Prompt Guards (evaluated on SP engine)
    {
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 44);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        st.Human().hand = alloc.AllocNotation("222m456p406s78s11z9m");
        const auto base = mj::EvaluateGameState(st, mj::ObjectiveMode::Mangan, win_fast_comp);

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;

        // 7.1 Opponent Riichi Betaori fold guard
        mj::AdviceResult fold_base = base;
        fold_base.primary_subtitle = "Fold vs Riichi: 1m is genbutsu";
        const bool fold_ok = engine.EvaluateGoalSync(
            empty_upd, st, fold_base, win_fast_comp, false, true,
            adv, ms, note, used_sp);
        std::cout << "  [SP] Guard_BetaoriFold ok=" << (fold_ok ? "true" : "false")
                  << " used_sp=" << (used_sp ? "true" : "false") << "\n";
        CHECK(!fold_ok);

        // 7.2 Valid goal-hitting Tsumo guard
        mj::AdviceResult tsumo_base = base;
        tsumo_base.primary_action = mj::ActionKind::Tsumo;
        tsumo_base.is_warning = false;
        const bool tsumo_ok = engine.EvaluateGoalSync(
            empty_upd, st, tsumo_base, win_fast_comp, false, true,
            adv, ms, note, used_sp);
        std::cout << "  [SP] Guard_ValidTsumo ok=" << (tsumo_ok ? "true" : "false")
                  << " used_sp=" << (used_sp ? "true" : "false") << "\n";
        CHECK(!tsumo_ok);

        // 7.3 Missing-goal Ron warning guard
        mj::AdviceResult warn_base = base;
        warn_base.primary_action = mj::ActionKind::Pass;
        warn_base.is_warning = true;
        const bool warn_ok = engine.EvaluateGoalSync(
            empty_upd, st, warn_base, win_fast_comp, false, true,
            adv, ms, note, used_sp);
        std::cout << "  [SP] Guard_MissingGoalRonWarn ok=" << (warn_ok ? "true" : "false")
                  << " used_sp=" << (used_sp ? "true" : "false") << "\n";
        CHECK(!warn_ok);
    }

    engine.Shutdown();

    // 6. Auto Mode Viability Pivot (ObjectiveMode::Auto) with full Mortal-S42 + SP engine
    mj::MortalEngine full_engine;
    std::string full_status;
    const bool full_ok = full_engine.InitSync(runtime_dir, 4, full_status);
    std::cout << "  InitSync (Auto pivot): " << (full_ok ? "OK" : "FAILED")
              << " (" << full_status << ")\n";
    CHECK(full_ok);
    if (!full_ok) {
        return;
    }

    mj::CompletionFlags ittsu_comp = WinFastOnly();
    ittsu_comp.need_full_straight = true;

    {
        // 6.1 Late-round (wall_remaining = 12) 3-shanten Full Straight -> pivot to Mortal-S42
        // Hand (14): 124578m(6) + 24p(2) + 77p(2) + 68s(2) + 3z(1) + 5z(1) = 14 (ittsu_shanten == 3)
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 12);
        st.dora_indicators.push_back(alloc.Alloc(0)); // 1m
        st.Human().hand = alloc.AllocNotation("124578m24p77p68s3z5z");
        // Verify ResolveEffectiveGoal truly starts in FullStraight before pivoting!
        CHECK(mj::ResolveEffectiveGoal(mj::ObjectiveMode::Auto, st, ittsu_comp) == mj::ObjectiveMode::FullStraight);

        mj::MjaiTracker::UpdateOutput upd;
        upd.round_reset = true;
        upd.synced = true;
        upd.player_id = 0;
        upd.events.push_back(
            R"({"type":"start_kyoku","bakaze":"E","dora_marker":"1m","kyoku":1,"honba":0,"kyotaku":0,"oya":0,"scores":[25000,25000,25000,25000],"tehais":[["1m","2m","4m","5m","7m","8m","2p","4p","7p","7p","6s","8s","W"],["?","?","?","?","?","?","?","?","?","?","?","?","?"],["?","?","?","?","?","?","?","?","?","?","?","?","?"],["?","?","?","?","?","?","?","?","?","?","?","?","?"]]})");
        upd.events.push_back(R"({"type":"tsumo","actor":0,"pai":"P"})");

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("Auto_LatePivotMortal", full_engine, upd, st,
                               mj::ObjectiveMode::Auto, ittsu_comp,
                               true, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(adv.effective_goal == mj::ObjectiveMode::WinFast);
        CHECK(!used_sp);
        CHECK(adv.goal_note.find("Auto -> Mortal-S42") != std::string::npos);
        CHECK(ms < 100.0);
    }

    {
        // 6.2 Early-round (wall_remaining = 56) 1-shanten Full Straight -> stay on SP FullStraight
        // Hand (14): 12m(2) + 456m(3) + 78m(2) + 33p(2) + 55p(2) + 11z(2) + 9s(1) = 14
        TileAllocator alloc;
        auto st = MakeBaseState(0, 0, 56);
        st.dora_indicators.push_back(alloc.Alloc(9)); // 1p
        st.Human().hand = alloc.AllocNotation("12m456m78m33p55p11z9s");

        mj::AdviceResult adv;
        double ms = 0.0;
        std::string note;
        bool used_sp = false;
        const bool ok = run_sp("Auto_EarlyFullStraight", full_engine, empty_upd, st,
                               mj::ObjectiveMode::Auto, ittsu_comp,
                               true, true, adv, ms, note, used_sp);
        CHECK(ok);
        CHECK(adv.effective_goal == mj::ObjectiveMode::FullStraight);
        CHECK(used_sp);
        CHECK(ms < 100.0);
    }

    full_engine.Shutdown();
}

} // namespace

int main(int argc, char** argv) {
    TestMjaiTracker();
    TestMortalMissingRuntime();

    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        TestMortalEndToEnd(argv[1]);
        TestSpGoalSolver(argv[1]);
    } else {
        std::cout << "[SKIP] TestMortalEndToEnd (pass runtime directory as argv[1])\n";
    }

    std::cout << "\nSummary: " << g_checks_run << " checks run, "
              << g_checks_failed << " failed.\n";
    return (g_checks_failed == 0) ? 0 : 1;
}
