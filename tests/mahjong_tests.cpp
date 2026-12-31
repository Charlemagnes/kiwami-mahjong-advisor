#include <array>
#include <cstdio>
#include <iostream>
#include <string>
#include <type_traits>
#include <vector>

#include "core/advisor.h"
#include "core/live_verifier.h"
#include "core/shanten.h"
#include "core/tiles.h"
#include "core/yaku_scorer.h"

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

mj::Meld MakeChiMeld(int base_tile34) {
    mj::Meld m;
    m.type = mj::MeldType::Chi;
    m.is_open = true;
    m.base_tile34 = base_tile34;
    for (int i = 0; i < 3; ++i) {
        mj::TileInstance ti;
        ti.tile34 = base_tile34 + i;
        m.tiles.push_back(ti);
    }
    return m;
}

mj::Meld MakePonMeld(int tile34, bool is_open = true) {
    mj::Meld m;
    m.type = is_open ? mj::MeldType::Pon : mj::MeldType::Ankan;
    m.is_open = is_open;
    m.base_tile34 = tile34;
    const int n = is_open ? 3 : 4;
    for (int i = 0; i < n; ++i) {
        mj::TileInstance ti;
        ti.tile34 = tile34;
        m.tiles.push_back(ti);
    }
    return m;
}

mj::TileInstance MakeTile(int tile34, bool red5 = false, bool riichi_flag = false) {
    mj::TileInstance ti;
    ti.tile34 = tile34;
    ti.is_red5 = red5;
    ti.riichi_or_called_flag = riichi_flag;
    return ti;
}

mj::GameState MakeBaseGameState(const std::string& hand_notation) {
    mj::GameState st;
    st.active = true;
    st.round_wind = 0;
    st.kyoku = 0;
    st.honba = 0;
    st.wall_remaining = 50;
    st.dealer_seat = 0;
    st.current_turn_seat = 0;
    st.human_seat = 0;
    st.hovered_hand_idx = 0;
    st.kuitan_enabled = true;
    st.red_dora_enabled = true;
    st.min_han = 1;
    for (int seat = 0; seat < 4; ++seat) {
        st.players[seat].seat = seat;
        st.players[seat].seat_wind = seat;
        st.players[seat].player_type = (seat == 0) ? 0 : 1;
        st.players[seat].score = 25000;
        st.players[seat].riichi_state = 0;
        st.players[seat].turn_mode = (seat == 0) ? 0 : 2;
    }
    st.Human().hand = mj::ParseHandNotation(hand_notation);
    return st;
}

mj::CompletionFlags NoGoals() {
    mj::CompletionFlags c;
    c.need_10_wins = false;
    c.need_5_mangan = false;
    c.need_1_haneman = false;
    c.need_riichi_ippatsu = false;
    c.need_full_straight = false;
    c.need_100k_points = false;
    return c;
}

// ---------------------------------------------------------------------------
// 1. Tile mapping & notation tests
// ---------------------------------------------------------------------------
void TestTileMappingAndNotation() {
    // 0..35 Manzu -> canonical 0..8
    EXPECT_EQ(mj::KiwamiTileIdToTile34(0), 0);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(16), 4);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(35), 8);

    // 36..71 Souzu (Kiwami suit 1 = Souzu!) -> canonical 18..26
    EXPECT_EQ(mj::KiwamiTileIdToTile34(36), 18);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(52), 22);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(71), 26);

    // 72..107 Pinzu (Kiwami suit 2 = Pinzu!) -> canonical 9..17
    EXPECT_EQ(mj::KiwamiTileIdToTile34(72), 9);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(88), 13);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(89), 13);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(107), 17);

    // 108..123 Winds -> canonical 27..30
    EXPECT_EQ(mj::KiwamiTileIdToTile34(108), 27);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(112), 28);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(116), 29);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(120), 30);

    // 124..135 Dragons -> canonical 31..33
    EXPECT_EQ(mj::KiwamiTileIdToTile34(124), 31);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(128), 32);
    EXPECT_EQ(mj::KiwamiTileIdToTile34(132), 33);

    // All 4 Kiwami red fives: 16 (5m), 52 (5s), 88 & 89 (5p)
    CHECK(mj::IsKiwamiRedFive(16, true));
    CHECK(mj::IsKiwamiRedFive(52, true));
    CHECK(mj::IsKiwamiRedFive(88, true));
    CHECK(mj::IsKiwamiRedFive(89, true));
    CHECK(!mj::IsKiwamiRedFive(17, true));
    CHECK(!mj::IsKiwamiRedFive(53, true));
    CHECK(!mj::IsKiwamiRedFive(90, true));
    CHECK(!mj::IsKiwamiRedFive(16, false));
    CHECK(!mj::IsKiwamiRedFive(52, false));
    CHECK(!mj::IsKiwamiRedFive(88, false));
    CHECK(!mj::IsKiwamiRedFive(89, false));

    // Dora indicator wraparound
    EXPECT_EQ(mj::DoraFromIndicator(8), 0);   // 9m -> 1m
    EXPECT_EQ(mj::DoraFromIndicator(17), 9);  // 9p -> 1p
    EXPECT_EQ(mj::DoraFromIndicator(26), 18); // 9s -> 1s
    EXPECT_EQ(mj::DoraFromIndicator(30), 27); // N  -> E
    EXPECT_EQ(mj::DoraFromIndicator(33), 31); // Rd -> Wh
    EXPECT_EQ(mj::DoraFromIndicator(0), 1);   // 1m -> 2m
    EXPECT_EQ(mj::DoraFromIndicator(27), 28); // E  -> S
    EXPECT_EQ(mj::DoraFromIndicator(31), 32); // Wh -> Gr

    // ParseHandNotation
    const auto parsed = mj::ParseHandNotation("123m456p789s11z0p");
    EXPECT_EQ(static_cast<int>(parsed.size()), 12);
    EXPECT_EQ(parsed[0].tile34, 0);   // 1m
    EXPECT_EQ(parsed[3].tile34, 12);  // 4p
    EXPECT_EQ(parsed[6].tile34, 24);  // 7s
    EXPECT_EQ(parsed[9].tile34, 27);  // 1z (E)
    EXPECT_EQ(parsed[11].tile34, 13); // 0p -> 5p
    CHECK(parsed[11].is_red5);
    CHECK(!parsed[4].is_red5);
}

// ---------------------------------------------------------------------------
// 2. Shanten tests
// ---------------------------------------------------------------------------
void TestShanten() {
    // Winning 14-tile hand (agari = -1)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123m456m789p234s55z"));
        EXPECT_EQ(mj::CalcStandardShanten(c, 0), -1);
        EXPECT_EQ(mj::CalcShanten(c, 0).overall, -1);
    }
    // Tenpai 13-tile hand (0)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123m456m789p23s55z"));
        EXPECT_EQ(mj::CalcStandardShanten(c, 0), 0);
        EXPECT_EQ(mj::CalcShanten(c, 0).overall, 0);
    }
    // 1-shanten
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123m456m78p23s557z"));
        EXPECT_EQ(mj::CalcStandardShanten(c, 0), 1);
    }
    // Multi-shanten
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("147m258p369s1234z"));
        CHECK(mj::CalcStandardShanten(c, 0) >= 3);
    }
    // Open meld tenpai (10 closed + 1 open meld)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("456m789p23s55z"));
        EXPECT_EQ(mj::CalcStandardShanten(c, 1), 0);
        EXPECT_EQ(mj::CalcShanten(c, 1).chiitoitsu, mj::kImpossibleShanten);
        EXPECT_EQ(mj::CalcShanten(c, 1).kokushi, mj::kImpossibleShanten);
    }
    // Chiitoitsu normal tenpai (0)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("112233m445566p7s"));
        EXPECT_EQ(mj::CalcChiitoitsuShanten(c, 0), 0);
    }
    // Chiitoitsu: 4-of-a-kind must NOT count as 2 pairs (5 pairs, 6 kinds => 6 - 5 + (7 - 6) = 2)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("1111223344556m"));
        EXPECT_EQ(mj::CalcChiitoitsuShanten(c, 0), 2);
    }
    // Kokushi Musou tenpai (0) and agari (-1)
    {
        const auto t13 = mj::BuildCounts34(mj::ParseHandNotation("19m19p19s1234567z"));
        EXPECT_EQ(mj::CalcKokushiShanten(t13, 0), 0);
        const auto t14 = mj::BuildCounts34(mj::ParseHandNotation("19m19p19s12345677z"));
        EXPECT_EQ(mj::CalcKokushiShanten(t14, 0), -1);
    }
}

// ---------------------------------------------------------------------------
// 3. Ittsu shanten tests
// ---------------------------------------------------------------------------
void TestIttsuShanten() {
    std::array<int, mj::kNumTileTypes> zero_vis{};

    // Closed 13-tile Ittsu tenpai (missing 9s)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("12345678s111m44z"));
        const auto r = mj::CalcIttsuShanten(c, {}, 2, zero_vis);
        CHECK(!r.dead_suit);
        EXPECT_EQ(r.shanten, 0);
    }
    // Open 123s Chi Ittsu (10 closed tiles, 1 open Chi 123s)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("45678s111m44z"));
        const std::vector<mj::Meld> melds = {MakeChiMeld(18)}; // 123s
        const auto r = mj::CalcIttsuShanten(c, melds, 2, zero_vis);
        CHECK(!r.dead_suit);
        CHECK(r.shanten <= 1);
        EXPECT_EQ(r.shanten, 0);
    }
    // 2 non-ittsu open melds -> dead_suit
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("12345s44z"));
        const std::vector<mj::Meld> melds = {MakePonMeld(0), MakePonMeld(9)}; // 1m pon, 1p pon
        const auto r = mj::CalcIttsuShanten(c, melds, 2, zero_vis);
        CHECK(r.dead_suit);
    }
    // 0 remaining live copies of missing tile (9s = 26) -> dead_suit
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("12345678s111m44z"));
        auto vis = zero_vis;
        vis[26] = 4; // all four 9s already visible
        const auto r = mj::CalcIttsuShanten(c, {}, 2, vis);
        CHECK(r.dead_suit);
    }
}

// ---------------------------------------------------------------------------
// 4. Flush shanten tests
// ---------------------------------------------------------------------------
void TestFlushShanten() {
    // Mixed hand with honors: Honitsu < Chinitsu
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123456789m112z3p"));
        const int hon = mj::CalcFlushShanten(c, {}, 0, false);
        const int chi = mj::CalcFlushShanten(c, {}, 0, true);
        CHECK(hon < chi);
    }
    // Off-suit open meld -> impossible
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123456789m2z"));
        const std::vector<mj::Meld> melds = {MakePonMeld(9)}; // 1p pon
        EXPECT_EQ(mj::CalcFlushShanten(c, melds, 0, false), mj::kImpossibleShanten);
        EXPECT_EQ(mj::CalcFlushShanten(c, melds, 0, true), mj::kImpossibleShanten);
    }
}

// ---------------------------------------------------------------------------
// 5. Yaku / Han / Fu / Score tests
// ---------------------------------------------------------------------------
void TestYakuAndScoring() {
    // Pinfu Tsumo (20fu 2han)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123m456m789p234s44z"));
        mj::WinContext ctx;
        ctx.is_tsumo = true;
        ctx.seat_wind = 0;  // E
        ctx.round_wind = 0; // E (4z = N is non-yakuhai)
        const auto r = mj::EvaluateWinHand(c, {}, 21, ctx); // win on 4s (ryanmen)
        CHECK(r.valid);
        EXPECT_EQ(r.fu, 20);
        EXPECT_EQ(r.total_han, 2);
    }
    // Pinfu Ron (30fu 1han)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123m456m789p234s44z"));
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        ctx.seat_wind = 0;
        ctx.round_wind = 0;
        const auto r = mj::EvaluateWinHand(c, {}, 21, ctx); // win on 4s
        CHECK(r.valid);
        EXPECT_EQ(r.fu, 30);
        EXPECT_EQ(r.total_han, 1);
    }
    // Tanyao open with kuitan ON vs OFF
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("345p567s666m88p"));
        const std::vector<mj::Meld> melds = {MakeChiMeld(1)}; // 234m open
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        ctx.kuitan_enabled = true;
        const auto on = mj::EvaluateWinHand(c, melds, 16, ctx); // win on 8p
        CHECK(on.valid);
        ctx.kuitan_enabled = false;
        const auto off = mj::EvaluateWinHand(c, melds, 16, ctx);
        CHECK(!off.valid);
    }
    // Ittsu closed (2han) vs open (1han)
    {
        const auto c_closed = mj::BuildCounts34(mj::ParseHandNotation("123456789m222p44z"));
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        ctx.seat_wind = 0;
        ctx.round_wind = 0;
        const auto r_closed = mj::EvaluateWinHand(c_closed, {}, 30, ctx); // win on N
        CHECK(r_closed.valid);
        EXPECT_EQ(r_closed.yaku_han, 2);

        const auto c_open = mj::BuildCounts34(mj::ParseHandNotation("456789m222p44z"));
        const std::vector<mj::Meld> melds = {MakeChiMeld(0)}; // open 123m
        const auto r_open = mj::EvaluateWinHand(c_open, melds, 30, ctx);
        CHECK(r_open.valid);
        EXPECT_EQ(r_open.yaku_han, 1);
    }
    // Honitsu closed (3han) vs open (2han)
    {
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        ctx.seat_wind = 1;  // S (so E=1z and N=4z are non-yakuhai)
        ctx.round_wind = 1;
        const auto c_hon_closed = mj::BuildCounts34(mj::ParseHandNotation("111234567m11144z"));
        const auto r_closed = mj::EvaluateWinHand(c_hon_closed, {}, 30, ctx);
        CHECK(r_closed.valid);
        EXPECT_EQ(r_closed.yaku_han, 3);

        const auto c_hon_open = mj::BuildCounts34(mj::ParseHandNotation("111234567m44z"));
        const std::vector<mj::Meld> melds = {MakePonMeld(27)}; // open E pon (non-yakuhai)
        const auto r_open = mj::EvaluateWinHand(c_hon_open, melds, 30, ctx);
        CHECK(r_open.valid);
        EXPECT_EQ(r_open.yaku_han, 2);
    }
    // Chinitsu closed (6han) vs open (5han)
    {
        const auto c_closed = mj::BuildCounts34(mj::ParseHandNotation("11123456788899m"));
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        const auto r_closed = mj::EvaluateWinHand(c_closed, {}, 8, ctx); // win on 9m
        CHECK(r_closed.valid);
        EXPECT_EQ(r_closed.yaku_han, 6);
        EXPECT_EQ(r_closed.tier, mj::LimitTier::Haneman);
        EXPECT_EQ(r_closed.ron_points, 12000);

        const auto c_open = mj::BuildCounts34(mj::ParseHandNotation("23456788899m"));
        const std::vector<mj::Meld> melds = {MakePonMeld(0)}; // open 111m
        const auto r_open = mj::EvaluateWinHand(c_open, melds, 8, ctx);
        CHECK(r_open.valid);
        EXPECT_EQ(r_open.yaku_han, 5);
        EXPECT_EQ(r_open.tier, mj::LimitTier::Mangan);
        EXPECT_EQ(r_open.ron_points, 8000);
    }
    // Mangan: 5han ko=8000 / oya=12000
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("111234567m11144z"));
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        ctx.seat_wind = 1;
        ctx.round_wind = 1;
        ctx.dora_count = 2; // 3 (Honitsu) + 2 (dora) = 5 han
        const auto ko = mj::EvaluateWinHand(c, {}, 30, ctx);
        CHECK(ko.valid);
        EXPECT_EQ(ko.total_han, 5);
        EXPECT_EQ(ko.tier, mj::LimitTier::Mangan);
        EXPECT_EQ(ko.ron_points, 8000);

        ctx.is_dealer = true;
        const auto oya = mj::EvaluateWinHand(c, {}, 30, ctx);
        CHECK(oya.valid);
        EXPECT_EQ(oya.ron_points, 12000);
    }
    // Mangan: 4han 40fu = 8000 ko ron
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("222m333p456789s44z"));
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        ctx.is_riichi = true;
        ctx.seat_wind = 0;
        ctx.round_wind = 0;
        ctx.dora_count = 3; // e.g. 222m are dora
        const auto r = mj::EvaluateWinHand(c, {}, 30, ctx); // tanki on 4z -> 40fu
        CHECK(r.valid);
        EXPECT_EQ(r.total_han, 4);
        EXPECT_EQ(r.fu, 40);
        EXPECT_EQ(r.tier, mj::LimitTier::Mangan);
        EXPECT_EQ(r.ron_points, 8000);
    }
    // Yakuman: Kokushi Musou = 32000 ko ron (win on 1m singleton, not 13-wait)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("19m19p19s12345677z"));
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        const auto r = mj::EvaluateWinHand(c, {}, 0, ctx);
        CHECK(r.valid);
        EXPECT_EQ(r.tier, mj::LimitTier::Yakuman);
        EXPECT_EQ(r.ron_points, 32000);
    }
    // Dora requires yaku (0 yaku + 3 dora = invalid)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("333p456789s44z"));
        const std::vector<mj::Meld> melds = {MakePonMeld(1)}; // open 222m
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        ctx.seat_wind = 0;
        ctx.round_wind = 0;
        ctx.dora_count = 3;
        const auto r = mj::EvaluateWinHand(c, melds, 30, ctx);
        CHECK(!r.valid);
    }
    // Two-Han Minimum rule (1 yaku han + 2 dora with min_han = 2 -> invalid)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("345p567s666m88p"));
        const std::vector<mj::Meld> melds = {MakeChiMeld(1)}; // open 234m (Tanyao = 1 yaku han)
        mj::WinContext ctx;
        ctx.is_tsumo = false;
        ctx.kuitan_enabled = true;
        ctx.dora_count = 2;
        ctx.min_han = 2;
        const auto r = mj::EvaluateWinHand(c, melds, 16, ctx);
        CHECK(!r.valid);
    }
}

// ---------------------------------------------------------------------------
// 6. Tenpai & Furiten tests
// ---------------------------------------------------------------------------
void TestTenpaiAndFuriten() {
    std::array<int, mj::kNumTileTypes> zero_dora{};
    std::array<int, mj::kNumTileTypes> live;
    live.fill(4);

    // Ryanmen wait: 23s waits on 1s (18) and 4s (21) -> 8 live waits
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123m456m789p23s44z"));
        mj::WinContext ctx;
        ctx.seat_wind = 0;
        ctx.round_wind = 0;
        const auto info = mj::AnalyzeTenpai(c, {}, ctx, zero_dora, 0, live, {});
        CHECK(info.is_tenpai);
        CHECK(!info.is_furiten);
        EXPECT_EQ(static_cast<int>(info.waits.size()), 2);
        EXPECT_EQ(info.total_live_waits, 8);
    }
    // Furiten detection including 0-live-copy discarded wait (1s discarded & 0 live left)
    {
        const auto c = mj::BuildCounts34(mj::ParseHandNotation("123m456m789p23s44z"));
        auto live_zero_1s = live;
        live_zero_1s[18] = 0; // 1s has 0 live copies left
        const std::vector<mj::TileInstance> discards = {MakeTile(18)}; // discarded 1s
        mj::WinContext ctx;
        ctx.seat_wind = 0;
        ctx.round_wind = 0;
        const auto info = mj::AnalyzeTenpai(c, {}, ctx, zero_dora, 0, live_zero_1s, discards);
        CHECK(info.is_tenpai);
        CHECK(info.is_furiten);
    }
}

// ---------------------------------------------------------------------------
// 7. Advisor tests for all goals + defense
// ---------------------------------------------------------------------------
void TestAdvisor() {
    // Red 5 protection: normal 5p MUST be discarded over red 0p (both orders)
    {
        auto st = MakeBaseGameState("123m456m789s23p5p5p0p");
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.recommended_hand_index, 12); // rightmost normal 5p at idx 12, red 0p at idx 13
    }
    {
        auto st = MakeBaseGameState("123m456m789s23p0p5p5p");
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.recommended_hand_index, 13); // red 0p at idx 11, rightmost normal 5p at idx 13
    }
    {
        // Even when 5p is not the best overall discard, its candidate must select normal 5p over red 0p
        auto st = MakeBaseGameState("123m456m789s123p5p0p");
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        bool found_5p = false;
        for (const auto& c : adv.candidates) {
            if (c.tile.tile34 == 13) {
                found_5p = true;
                EXPECT_EQ(c.hand_index, 12);
                CHECK(!c.tile.is_red5);
            }
        }
        CHECK(found_5p);
    }
    {
        auto st = MakeBaseGameState("123m456m789s123p0p5p");
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        bool found_5p = false;
        for (const auto& c : adv.candidates) {
            if (c.tile.tile34 == 13) {
                found_5p = true;
                EXPECT_EQ(c.hand_index, 13);
                CHECK(!c.tile.is_red5);
            }
        }
        CHECK(found_5p);
    }

    // RiichiIppatsu: recommends RiichiDiscard and prefers widest wait
    {
        // Closed tenpai: discard 9p (idx 13) for 23s ryanmen wait (8 live) instead of 2s/3s
        auto st = MakeBaseGameState("123m456m789p23s44z9p");
        st.Human().available_actions = mj::ActionMask::kRiichi;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::RiichiIppatsu, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::RiichiDiscard);
        EXPECT_EQ(adv.recommended_hand_index, 13);
        EXPECT_EQ(adv.active_tenpai.total_live_waits, 8);
    }

    // FullStraight: preserves 1..9 suit tiles and recommends aligned 456s Chi while rejecting 234s Chi
    {
        auto st = MakeBaseGameState("2356789s111m44z9m");
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kChi | mj::ActionMask::kPass;
        st.last_discard = MakeTile(21); // 4s
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::FullStraight, NoGoals());
        CHECK(adv.valid);
        bool saw_456_rec = false;
        bool saw_234_rej = false;
        for (const auto& opt : adv.call_options) {
            if (opt.action_mask == mj::ActionMask::kChi) {
                if (opt.label.find("4s-5s-6s") != std::string::npos) {
                    saw_456_rec = opt.recommended;
                }
                if (opt.label.find("2s-3s-4s") != std::string::npos) {
                    saw_234_rej = !opt.recommended;
                }
            }
        }
        CHECK(saw_456_rec);
        CHECK(saw_234_rej);
    }

    // Mangan / Haneman: keeps Dora instead of discarding lone Dora
    {
        // Dora indicator 8m -> 9m (tile 8) is Dora. Hand has 9m and non-dora 1z (E).
        auto st = MakeBaseGameState("123m456p789s222p9m1z");
        st.dora_indicators = {MakeTile(7)}; // 8m indicator -> 9m dora
        const auto adv_m = mj::EvaluateGameState(st, mj::ObjectiveMode::Mangan, NoGoals());
        CHECK(adv_m.valid);
        CHECK(adv_m.candidates.front().tile.tile34 != 8); // must keep dora 9m!

        const auto adv_h = mj::EvaluateGameState(st, mj::ObjectiveMode::Haneman, NoGoals());
        CHECK(adv_h.valid);
        CHECK(adv_h.candidates.front().tile.tile34 != 8); // must keep dora 9m!
    }

    // Auto goal selection based on completion flags and hand
    {
        // FullStraight
        auto st_fs = MakeBaseGameState("12345678s111m44z9p");
        mj::CompletionFlags comp_fs = NoGoals();
        comp_fs.need_full_straight = true;
        EXPECT_EQ(mj::ResolveEffectiveGoal(mj::ObjectiveMode::Auto, st_fs, comp_fs),
                  mj::ObjectiveMode::FullStraight);

        // Haneman (3 dora via red 5s + upper dora)
        auto st_han = MakeBaseGameState("123m456p789s0m0p0s1z2z");
        mj::CompletionFlags comp_han = NoGoals();
        comp_han.need_1_haneman = true;
        EXPECT_EQ(mj::ResolveEffectiveGoal(mj::ObjectiveMode::Auto, st_han, comp_han),
                  mj::ObjectiveMode::Haneman);

        // Mangan (2 dora)
        auto st_man = MakeBaseGameState("123m456p789s0m0p1z2z3z");
        mj::CompletionFlags comp_man = NoGoals();
        comp_man.need_5_mangan = true;
        EXPECT_EQ(mj::ResolveEffectiveGoal(mj::ObjectiveMode::Auto, st_man, comp_man),
                  mj::ObjectiveMode::Mangan);

        // RiichiIppatsu (closed hand)
        auto st_ri = MakeBaseGameState("123m456p789s123z45z");
        mj::CompletionFlags comp_ri = NoGoals();
        comp_ri.need_riichi_ippatsu = true;
        EXPECT_EQ(mj::ResolveEffectiveGoal(mj::ObjectiveMode::Auto, st_ri, comp_ri),
                  mj::ObjectiveMode::RiichiIppatsu);

        // WinFast (no active goals)
        EXPECT_EQ(mj::ResolveEffectiveGoal(mj::ObjectiveMode::Auto, st_ri, NoGoals()),
                  mj::ObjectiveMode::WinFast);
    }

    // Call prompt Ron warning when cheap win misses FullStraight or Haneman
    {
        auto st = MakeBaseGameState("123m456m789p23s44z");
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kRon | mj::ActionMask::kPass;
        st.last_discard = MakeTile(21); // 4s -> Pinfu 1 han

        const auto adv_fs = mj::EvaluateGameState(st, mj::ObjectiveMode::FullStraight, NoGoals());
        CHECK(adv_fs.valid);
        CHECK(adv_fs.is_warning);

        const auto adv_han = mj::EvaluateGameState(st, mj::ObjectiveMode::Haneman, NoGoals());
        CHECK(adv_han.valid);
        CHECK(adv_han.is_warning);

        const auto adv_wf = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_wf.valid);
        CHECK(!adv_wf.is_warning);
        EXPECT_EQ(adv_wf.primary_action, mj::ActionKind::Ron);
    }

    // Defense EvaluateSafety: Genbutsu (Safe), Suji (Low), Dora vs Riichi (High)
    {
        auto st = MakeBaseGameState("123m456m789p14s77z");
        st.players[1].riichi_state = 3; // South in Riichi (Ippatsu)
        st.players[1].discards = {MakeTile(0), MakeTile(3)}; // 1m (genbutsu), 4m (makes 1m/7m suji)
        st.dora_indicators = {MakeTile(1)}; // 2m indicator -> 3m (tile 2) is Dora!

        const auto genbutsu = mj::EvaluateSafety(0, st); // 1m
        EXPECT_EQ(genbutsu.level, mj::DangerLevel::Safe);
        CHECK(genbutsu.genbutsu_all);
        EXPECT_EQ(genbutsu.score, 100);

        const auto suji = mj::EvaluateSafety(6, st); // 7m (suji via 4m)
        EXPECT_EQ(suji.level, mj::DangerLevel::Low);
        CHECK(!suji.genbutsu_all);

        const auto dora = mj::EvaluateSafety(2, st); // 3m (dora!)
        EXPECT_EQ(dora.level, mj::DangerLevel::High);
        CHECK(dora.score < suji.score);
    }
}

mj::TileInstance MakeKiwamiTile(int kiwami_id, bool riichi_flag = false) {
    mj::TileInstance ti;
    ti.kiwami_id = kiwami_id;
    ti.tile34 = mj::KiwamiTileIdToTile34(kiwami_id);
    ti.is_red5 = mj::IsKiwamiRedFive(kiwami_id, true);
    ti.riichi_or_called_flag = riichi_flag;
    return ti;
}

mj::GameState MakeValid4PlayerLiveState() {
    mj::GameState st;
    st.active = true;
    st.round_wind = 0;
    st.kyoku = 0;
    st.honba = 0;
    st.riichi_sticks = 0;
    st.wall_remaining = 69; // 53 in hands + 69 wall = 122
    st.dealer_seat = 0;
    st.current_turn_seat = 0;
    st.human_seat = 0;
    st.hovered_hand_idx = 0;
    st.kuitan_enabled = true;
    st.red_dora_enabled = true;
    st.min_han = 1;
    st.dora_indicators = {MakeKiwamiTile(53)}; // 5s indicator

    int next_id = 0;
    for (int seat = 0; seat < 4; ++seat) {
        auto& p = st.players[seat];
        p.seat = seat;
        p.seat_wind = seat;
        p.player_type = (seat == 0) ? 0 : 1;
        p.score = 25000;
        p.riichi_state = 0;
        p.turn_mode = (seat == 0) ? 0 : 2;
        const int count = (seat == 0) ? 14 : 13;
        for (int i = 0; i < count; ++i) {
            p.hand.push_back(MakeKiwamiTile(next_id++));
        }
    }
    return st;
}

// ---------------------------------------------------------------------------
// 8. Live verifier tests
// ---------------------------------------------------------------------------
void TestLiveVerifier() {
    // Valid 4-player active game with unique kiwami_ids passes all checks.
    {
        const auto st = MakeValid4PlayerLiveState();
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(report.ok);
        CHECK(report.errors.empty());
        CHECK(report.warnings.empty());
        CHECK(report.checks_run > 0);
        EXPECT_EQ(report.checks_passed, report.checks_run);

        // FormatSnapshotJson produces a single-line JSON object with required keys.
        const std::string json = mj::FormatSnapshotJson(st, adv, report);
        CHECK(!json.empty());
        EXPECT_EQ(json.front(), '{');
        EXPECT_EQ(json.back(), '}');
        CHECK(json.find("\"verify\"") != std::string::npos);
        CHECK(json.find("\"players\"") != std::string::npos);
        CHECK(json.find("\"advice\"") != std::string::npos);
        CHECK(json.find('\n') == std::string::npos);
        CHECK(json.find('\r') == std::string::npos);
    }

    // Duplicate kiwami_id across two players' hands fails.
    {
        auto st = MakeValid4PlayerLiveState();
        st.players[1].hand[0] = st.players[0].hand[0];
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(!report.ok);
        CHECK(!report.errors.empty());
    }

    // Called tile in both a meld and a flagged discard produces a note (not an error)
    // and ComputeVisibleCounts does NOT double-count it.
    {
        auto st = MakeValid4PlayerLiveState();
        st.players[0].hand.resize(11);
        mj::Meld chi;
        chi.type = mj::MeldType::Chi;
        chi.is_open = true;
        chi.tiles = {MakeKiwamiTile(56), MakeKiwamiTile(60), MakeKiwamiTile(64)}; // 6s, 7s, 8s
        chi.base_tile34 = chi.tiles[0].tile34;
        st.players[0].melds.push_back(chi);
        st.players[3].discards.push_back(MakeKiwamiTile(56, true)); // called 6s flagged

        const auto vis = mj::ComputeVisibleCounts(st);
        EXPECT_EQ(vis[chi.tiles[0].tile34], 1); // 6s counted once, NOT twice

        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(report.ok);
        CHECK(report.errors.empty());
        CHECK(!report.notes.empty());
    }

    // Duplicate seat wind fails.
    {
        auto st = MakeValid4PlayerLiveState();
        st.players[1].seat_wind = 0; // duplicate East
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(!report.ok);
    }

    // Non-100k score sum (e.g. substory table starting at 10k each) emits a warning while ok == true.
    {
        auto st = MakeValid4PlayerLiveState();
        for (int s = 0; s < 4; ++s) {
            st.players[s].score = 10000;
        }
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(report.ok);
        CHECK(report.errors.empty());
        CHECK(!report.warnings.empty());
    }

    // Invalid hand count (12 tiles) fails.
    {
        auto st = MakeValid4PlayerLiveState();
        st.players[2].hand.resize(12);
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(!report.ok);
    }
}

// ---------------------------------------------------------------------------
// 9. Riichi state & declaring tests
// ---------------------------------------------------------------------------
void TestRiichiStateAndDeclaring() {
    auto check_flags = [](int state, bool decl, bool riichi, bool ippatsu, bool dbl) {
        mj::PlayerState p;
        p.riichi_state = state;
        EXPECT_EQ(p.IsDeclaringRiichi(), decl);
        EXPECT_EQ(p.IsRiichi(), riichi);
        EXPECT_EQ(p.IsIppatsu(), ippatsu);
        EXPECT_EQ(p.IsDoubleRiichi(), dbl);
    };
    check_flags(0, false, false, false, false);
    check_flags(1, false, false, false, false);
    check_flags(2, true,  false, false, false);
    check_flags(3, false, true,  true,  false);
    check_flags(4, false, true,  false, false);
    check_flags(5, false, true,  true,  true);

    // Declaring Riichi (riichi_state == 2): discarding 2m (tile34 == 1) reaches tenpai;
    // discarding rightmost 4m (index 13) leaves 1-shanten.
    {
        auto st = MakeBaseGameState("111223m77s12378p4m");
        st.Human().riichi_state = 2;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Discard);
        CHECK(!adv.candidates.empty());
        EXPECT_EQ(adv.candidates.front().tile.tile34, 1);
        CHECK(adv.recommended_hand_index != 13);
    }
}

// ---------------------------------------------------------------------------
// 10. Open-hand zero-yaku prevention tests
// ---------------------------------------------------------------------------
void TestOpenHandZeroYakuPrevention() {
    // East 1 exact state: open Chi 678s, discarding 1m preserves Tanyao (NOT 7m).
    {
        auto st = MakeBaseGameState("2m3m5m7m7m2p2p5p6p7p1m");
        st.Human().melds.push_back(MakeChiMeld(23)); // 6s, 7s, 8s
        st.Human().riichi_state = 1;
        st.kuitan_enabled = true;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Discard);
        CHECK(!adv.candidates.empty());
        EXPECT_EQ(adv.candidates.front().tile.tile34, 0);
    }

    // Open 0-yaku tenpai in turn_mode = 2 warns NO YAKU.
    {
        auto st = MakeBaseGameState("12357m22567p");
        st.Human().melds.push_back(MakeChiMeld(23)); // 6s, 7s, 8s
        st.Human().riichi_state = 1;
        st.Human().turn_mode = 2;
        st.kuitan_enabled = true;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        CHECK(adv.is_warning);
        CHECK(adv.primary_title.find("NO YAKU") != std::string::npos);
    }

    // Kuitan OFF: recommends Pass on Chi 7s.
    {
        auto st = MakeBaseGameState("2357m68s2255678p");
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kChi | mj::ActionMask::kPass;
        st.last_discard = MakeTile(24); // 7s
        st.kuitan_enabled = false;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Pass);
    }
}

// ---------------------------------------------------------------------------
// 11. Live verifier improvement tests
// ---------------------------------------------------------------------------
void TestLiveVerifierImprovements() {
    // Unflagged called discard in discards[] overlapping meld tile -> note, not error.
    {
        auto st = MakeValid4PlayerLiveState();
        st.players[0].hand.resize(11);
        mj::Meld chi;
        chi.type = mj::MeldType::Chi;
        chi.is_open = true;
        chi.tiles = {MakeKiwamiTile(56), MakeKiwamiTile(60), MakeKiwamiTile(64)}; // 6s, 7s, 8s
        chi.base_tile34 = chi.tiles[0].tile34;
        st.players[0].melds.push_back(chi);
        st.players[3].discards.push_back(MakeKiwamiTile(56, false)); // unflagged overlap

        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(report.ok);
        CHECK(report.errors.empty());
        CHECK(!report.notes.empty());
    }

    // Dealing phase (wall_remaining = 100, partial hands).
    {
        auto st = MakeValid4PlayerLiveState();
        st.wall_remaining = 100;
        for (int s = 0; s < 4; ++s) {
            st.players[s].hand.resize(4);
        }
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(report.ok);
        CHECK(report.errors.empty());
        EXPECT_EQ(adv.primary_title, std::string("DEALING..."));
    }

    // Round-over with Ron tile overlap and total scores + riichi sticks == 98000.
    {
        auto st = MakeValid4PlayerLiveState();
        st.Human().available_actions = mj::ActionMask::kRoundEnd;
        st.players[1].discards.push_back(st.players[0].hand.back()); // Ron tile overlap
        st.players[0].score = 23000;
        st.players[1].score = 25000;
        st.players[2].score = 25000;
        st.players[3].score = 25000;
        st.riichi_sticks = 0;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(report.ok);
        CHECK(report.errors.empty());
        CHECK(report.warnings.empty());
        EXPECT_EQ(adv.primary_title, std::string("ROUND OVER"));
    }

    // Raw hint with mismatched raw_scores_table vs raw_ctrl_scores (players use ctrl_scores).
    {
        auto st = MakeValid4PlayerLiveState();
        mj::RawVerifyHint hint;
        hint.has_hint = true;
        hint.raw_scores_table[0] = 25000;
        hint.raw_scores_table[1] = 25000;
        hint.raw_scores_table[2] = 25000;
        hint.raw_scores_table[3] = 25000;
        hint.raw_ctrl_scores[0] = 24000;
        hint.raw_ctrl_scores[1] = 26000;
        hint.raw_ctrl_scores[2] = 25000;
        hint.raw_ctrl_scores[3] = 25000;
        for (int s = 0; s < 4; ++s) {
            st.players[s].score = hint.raw_ctrl_scores[s];
        }
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv, &hint);
        CHECK(report.ok);
        CHECK(report.warnings.empty());
    }

    // Raw hint with known PE timestamp 0x5C8A75EC.
    {
        const auto st = MakeValid4PlayerLiveState();
        mj::RawVerifyHint hint;
        hint.has_hint = true;
        hint.timestamp_matches = true;
        hint.pe_timestamp = 0x5C8A75ECu;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv, &hint);
        CHECK(report.ok);
        CHECK(report.errors.empty());
    }
}

// ---------------------------------------------------------------------------
// 12. Pon / Kan / Defense / Match-over tests
// ---------------------------------------------------------------------------
void TestPonKanDefenseAndMatchOver() {
    // 1. Pon bitmask 0x04 (kPass | kPon, East 2 Rd Pon regression).
    {
        EXPECT_EQ(mj::ActionMask::kPon, 0x04u);
        EXPECT_EQ(mj::ActionMask::kKan, 0x08u);

        auto st = MakeBaseGameState("2367m23479p45s77z");
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        st.last_discard = MakeTile(33); // Rd
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Pon);
        EXPECT_EQ(adv.primary_title, std::string("CALL PON Rd"));
        bool found_pon_rec = false;
        for (const auto& opt : adv.call_options) {
            if (opt.action_mask == mj::ActionMask::kPon && opt.recommended) {
                found_pon_rec = true;
            }
        }
        CHECK(found_pon_rec);
    }

    // 2. Daiminkan bitmask 0x08 (kPass | kKan) and combined kPass | kPon | kKan.
    {
        auto st = MakeBaseGameState("2367m23479p4s777z");
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kKan;
        st.last_discard = MakeTile(33); // Rd
        const auto adv_kan = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_kan.valid);
        EXPECT_EQ(adv_kan.primary_action, mj::ActionKind::Pass);
        bool found_kan_label = false;
        bool found_pon = false;
        for (const auto& opt : adv_kan.call_options) {
            if (opt.action_mask == mj::ActionMask::kKan && opt.label == std::string("CALL KAN Rd")) {
                found_kan_label = true;
            }
            if (opt.action_mask == mj::ActionMask::kPon) {
                found_pon = true;
            }
        }
        CHECK(found_kan_label);
        CHECK(!found_pon);

        st.Human().available_actions =
            mj::ActionMask::kPass | mj::ActionMask::kPon | mj::ActionMask::kKan;
        const auto adv_both = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_both.valid);
        EXPECT_EQ(adv_both.primary_action, mj::ActionKind::Pon);
        EXPECT_EQ(adv_both.primary_title, std::string("CALL PON Rd"));
    }

    // 3. Self Kan bitmask 0x08 (turn_mode = 0, kKan) + Riichi suppression.
    {
        auto st = MakeBaseGameState("236m23479p45s7777z");
        st.Human().turn_mode = 0;
        st.Human().available_actions = mj::ActionMask::kKan;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        bool found_self_ankan = false;
        for (const auto& opt : adv.call_options) {
            if (opt.action_mask == mj::ActionMask::kKan &&
                opt.label == std::string("SELF ANKAN Rd")) {
                found_self_ankan = true;
            }
        }
        CHECK(found_self_ankan);

        st.players[1].riichi_state = 4;
        const auto adv_riichi = mj::EvaluateGameState(st, mj::ObjectiveMode::Mangan, NoGoals());
        CHECK(adv_riichi.valid);
        bool found_self_ankan_suppressed = false;
        for (const auto& opt : adv_riichi.call_options) {
            if (opt.action_mask == mj::ActionMask::kKan &&
                opt.label == std::string("SELF ANKAN Rd")) {
                found_self_ankan_suppressed = !opt.recommended;
            }
        }
        CHECK(found_self_ankan_suppressed);
    }

    // 4. No cheap opens into opponent Riichi (Chi & Pon), while allowing immediate Tenpai Yakuhai Pon.
    {
        // Chi
        auto st_chi = MakeBaseGameState("23568m46p234678s");
        st_chi.Human().turn_mode = 1;
        st_chi.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kChi;
        st_chi.last_discard = MakeTile(13); // 5p
        st_chi.wall_remaining = 27;

        const auto adv_no_riichi =
            mj::EvaluateGameState(st_chi, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_no_riichi.valid);
        EXPECT_EQ(adv_no_riichi.primary_action, mj::ActionKind::Chi);

        st_chi.players[3].riichi_state = 4;
        const auto adv_vs_riichi =
            mj::EvaluateGameState(st_chi, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_vs_riichi.valid);
        EXPECT_EQ(adv_vs_riichi.primary_action, mj::ActionKind::Pass);

        // Pon non-tenpai vs Riichi
        auto st_pon_nt = MakeBaseGameState("2479m248p1368s77z");
        st_pon_nt.Human().turn_mode = 1;
        st_pon_nt.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        st_pon_nt.last_discard = MakeTile(33); // Rd
        st_pon_nt.players[2].riichi_state = 4;
        const auto adv_pon_nt =
            mj::EvaluateGameState(st_pon_nt, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_pon_nt.valid);
        EXPECT_EQ(adv_pon_nt.primary_action, mj::ActionKind::Pass);

        // Pon immediate-tenpai Yakuhai vs Riichi
        auto st_pon_tp = MakeBaseGameState("234m567p23s889p77z");
        st_pon_tp.Human().turn_mode = 1;
        st_pon_tp.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        st_pon_tp.last_discard = MakeTile(33); // Rd
        st_pon_tp.players[2].riichi_state = 4;
        const auto adv_pon_tp =
            mj::EvaluateGameState(st_pon_tp, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_pon_tp.valid);
        EXPECT_EQ(adv_pon_tp.primary_action, mj::ActionKind::Pon);
    }

    // 5. Betaori Full Fold vs Opponent Riichi.
    {
        // Closed 2-shanten hand
        auto st_closed = MakeBaseGameState("123m56p23s79s13m8p99p");
        st_closed.wall_remaining = 25;
        st_closed.players[2].riichi_state = 4;
        st_closed.players[2].discards = {MakeTile(1)}; // 2m Genbutsu
        const auto adv_closed =
            mj::EvaluateGameState(st_closed, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_closed.valid);
        EXPECT_EQ(adv_closed.primary_action, mj::ActionKind::Discard);
        CHECK(!adv_closed.candidates.empty());
        EXPECT_EQ(adv_closed.candidates.front().tile.tile34, 1);
        CHECK(adv_closed.candidates.front().safety.genbutsu_all);
        EXPECT_EQ(adv_closed.primary_title, std::string("DISCARD 2m"));
        CHECK(adv_closed.primary_subtitle.find("Fold vs Riichi") != std::string::npos);

        // Open 2-shanten hand
        auto st_open = MakeBaseGameState("2368m179p26s3m1z");
        st_open.Human().melds.push_back(MakeChiMeld(12)); // 456p
        st_open.Human().riichi_state = 1;
        st_open.wall_remaining = 25;
        st_open.players[2].riichi_state = 4;
        st_open.players[2].discards = {MakeTile(2)}; // 3m Genbutsu
        const auto adv_open =
            mj::EvaluateGameState(st_open, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_open.valid);
        EXPECT_EQ(adv_open.primary_action, mj::ActionKind::Discard);
        CHECK(!adv_open.candidates.empty());
        EXPECT_EQ(adv_open.candidates.front().tile.tile34, 2);
        CHECK(adv_open.candidates.front().safety.genbutsu_all);

        // Late cheap 1-shanten hand
        auto st_late = MakeBaseGameState("123m456p23s78s99p4p5m");
        st_late.wall_remaining = 14;
        st_late.players[2].riichi_state = 4;
        st_late.players[2].discards = {MakeTile(17)}; // 9p Genbutsu
        const auto adv_late =
            mj::EvaluateGameState(st_late, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_late.valid);
        EXPECT_EQ(adv_late.primary_action, mj::ActionKind::Discard);
        CHECK(!adv_late.candidates.empty());
        EXPECT_EQ(adv_late.candidates.front().tile.tile34, 17);
        CHECK(adv_late.candidates.front().safety.genbutsu_all);
    }

    // 6. Push Tenpai vs Opponent Riichi (must NOT fold good-wait Tenpai).
    {
        auto st = MakeBaseGameState("123m456m789p23s44z9p");
        st.Human().available_actions = mj::ActionMask::kRiichi;
        st.players[1].riichi_state = 4;
        st.players[1].discards = {MakeTile(0)}; // 1m Genbutsu
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::RiichiDiscard);
        EXPECT_EQ(adv.recommended_hand_index, 13);
    }

    // 7. Match-over (act = 0x0100, turn_mode = 2).
    {
        auto st = MakeValid4PlayerLiveState();
        st.Human().turn_mode = 2;
        st.Human().available_actions = mj::ActionMask::kMatchEnd;
        st.players[0].score = 23000;
        st.players[1].score = 25000;
        st.players[2].score = 25000;
        st.players[3].score = 25000;
        st.riichi_sticks = 0;

        CHECK(st.IsMatchOver());
        CHECK(!st.IsRoundOver());
        CHECK(st.IsRoundOrMatchOver());
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        EXPECT_EQ(adv.primary_title, std::string("MATCH OVER"));
        CHECK(report.ok);
        CHECK(report.errors.empty());
        CHECK(report.warnings.empty());
    }
}

void TestToitoiAndRonSettlement() {
    // 1. East 2 H1 #543 exact Toitoi regression ([Pon 9m, Pon 5m] + [4m 8m 8m 8m 1s 3p 4p 5p]).
    {
        auto st = MakeBaseGameState("4m8m8m8m1s3p4p5p");
        st.Human().seat_wind = 2;
        st.round_wind = 0;
        st.Human().riichi_state = 1;
        st.Human().melds = {MakePonMeld(8), MakePonMeld(4)};
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Discard);
        CHECK(!adv.candidates.empty());
        const int best = adv.candidates.front().tile.tile34;
        CHECK(best != 7);
        CHECK(best != 3);
        CHECK(best != 18);
        CHECK(best >= 11 && best <= 13);
        CHECK(adv.primary_subtitle.find("Toitoi") != std::string::npos);
    }

    // 2. East 2 H1 #505 exact Toitoi + Yakuhai backup regression
    //    ([Pon 9m] + [3m 4m 5m 5m 8m 8m 8m 3p 4p 5p 1z]).
    {
        auto st = MakeBaseGameState("3m4m5m5m8m8m8m3p4p5p1z");
        st.Human().seat_wind = 2;
        st.round_wind = 0;
        st.Human().riichi_state = 1;
        st.Human().melds = {MakePonMeld(8)};
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Discard);
        CHECK(!adv.candidates.empty());
        const int best = adv.candidates.front().tile.tile34;
        CHECK(best != 27);
        CHECK(best != 7);
        CHECK(best != 4);
    }

    // 3. Open hand with a Chi meld cannot pivot to Toitoi (HasChiMeld guard).
    {
        auto st = MakeBaseGameState("4m8m8m8m1s77z9p");
        st.Human().melds = {MakeChiMeld(10), MakePonMeld(8)};
        st.Human().riichi_state = 1;
        st.Human().seat_wind = 2;
        st.round_wind = 0;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Discard);
        CHECK(!adv.candidates.empty());
        CHECK(adv.candidates.front().tile.tile34 != 33);
        CHECK(adv.primary_subtitle.find("Toitoi") == std::string::npos);
    }

    // 4. Transient Ron-animation score-sum settlement (East 3 H2 #609).
    {
        auto st = MakeValid4PlayerLiveState();
        st.Human().turn_mode = 2;
        st.Human().available_actions = 0x4000u;
        st.riichi_sticks = 0;
        st.players[0].score = 26000;
        st.players[1].score = 23000;
        st.players[2].score = 22000;
        st.players[3].score = 27000;
        const mj::TileInstance win_tile = st.players[0].hand.back();
        st.last_discard = win_tile;
        st.players[2].discards.push_back(win_tile);
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        const auto report = mj::VerifyLiveState(st, adv);
        CHECK(report.ok);
        CHECK(report.errors.empty());
        CHECK(report.warnings.empty());
        CHECK(!report.notes.empty());
    }
}

void TestEfficiencyToitoiPonAndRiichi() {
    // 1. South 1 H1 Wall=68 Chiitoitsu-trap regression.
    {
        auto st = MakeBaseGameState("159m166788s15p134z");
        st.round_wind = 1;
        st.Human().seat_wind = 1;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Discard);
        CHECK(!adv.candidates.empty());
        const int best = adv.candidates.front().tile.tile34;
        CHECK(best != 24);
        CHECK(best == 29 || best == 30);
    }

    // 2. South 1 H1 Wall=52 4-pair tie-breaker regression.
    {
        auto st = MakeBaseGameState("14599m126688s115p");
        st.round_wind = 1;
        st.Human().seat_wind = 1;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Discard);
        CHECK(!adv.candidates.empty());
        const int best = adv.candidates.front().tile.tile34;
        EXPECT_EQ(best, 0);
    }

    // 3. East 1 H0 Wall=2 4th-Pon immediate Toitoi Tenpai.
    {
        auto st = MakeBaseGameState("33p14z");
        st.Human().melds = {MakePonMeld(4), MakePonMeld(18), MakePonMeld(17)};
        st.Human().riichi_state = 1;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        st.last_discard = MakeTile(11);
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Pon);
        EXPECT_EQ(adv.primary_title, std::string("CALL PON 3p"));
    }

    // 4. East 1 H0 Wall=13 3rd-Pon Open Toitoi progression.
    {
        auto st = MakeBaseGameState("4s3599p14z");
        st.Human().melds = {MakePonMeld(4), MakePonMeld(18)};
        st.Human().riichi_state = 1;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        st.last_discard = MakeTile(17);
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Pon);
        EXPECT_EQ(adv.primary_title, std::string("CALL PON 9p"));
    }

    // 5. Open hand rejected Pon must NOT say "Keep closed".
    {
        auto st = MakeBaseGameState("24m67s33p1278p");
        st.Human().melds = {MakeChiMeld(3)};
        st.Human().riichi_state = 1;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        st.last_discard = MakeTile(11);
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Pass);
        CHECK(adv.primary_subtitle.find("Keep closed") == std::string::npos);
    }

    // 6. WinFast Riichi threshold (Dealer 5+ han Damaten + true 4-han Dealer vs Non-Dealer + Non-Dealer 3-han).
    {
        // Dealer 5+ han (closed Mangan/Haneman: Ittsu + Iipeikou + Pinfu + Red 5p + Dora 1p) stays Damaten
        auto st_mangan = MakeBaseGameState("11m112344056678p");
        st_mangan.dora_indicators = {MakeTile(17)};
        st_mangan.dealer_seat = 0;
        st_mangan.human_seat = 0;
        st_mangan.Human().available_actions = mj::ActionMask::kRiichi;
        const auto adv_mangan = mj::EvaluateGameState(st_mangan, mj::ObjectiveMode::WinFast, NoGoals());
        EXPECT_EQ(adv_mangan.primary_action, mj::ActionKind::Discard);
        CHECK(!adv_mangan.candidates.empty());
        EXPECT_EQ(adv_mangan.candidates.front().tile.tile34, 9);

        // True 4-han good-wait hand (2m, 5m, 7p dora + Pinfu = exact 4 han, 8 live waits)
        auto st4 = MakeBaseGameState("123m456m789p23s44z9p");
        st4.dora_indicators = {MakeTile(0), MakeTile(3), MakeTile(14)};
        st4.dealer_seat = 0;
        st4.human_seat = 0;
        st4.Human().available_actions = mj::ActionMask::kRiichi;
        const auto adv_dealer4 = mj::EvaluateGameState(st4, mj::ObjectiveMode::WinFast, NoGoals());
        EXPECT_EQ(adv_dealer4.primary_action, mj::ActionKind::RiichiDiscard);
        EXPECT_EQ(adv_dealer4.recommended_hand_index, 13);

        // Same 4-han hand as Non-Dealer stays Damaten
        st4.dealer_seat = 1;
        st4.players[0].seat_wind = 1;
        st4.players[1].seat_wind = 0;
        const auto adv_nondealer4 = mj::EvaluateGameState(st4, mj::ObjectiveMode::WinFast, NoGoals());
        EXPECT_EQ(adv_nondealer4.primary_action, mj::ActionKind::Discard);
        EXPECT_EQ(adv_nondealer4.recommended_hand_index, 13);

        // Non-Dealer 3-han good-wait hand (2m, 5m dora + Pinfu = exact 3 han, 8 live waits)
        auto st3 = MakeBaseGameState("123m456m789p23s44z9p");
        st3.dealer_seat = 1;
        st3.players[0].seat_wind = 1;
        st3.players[1].seat_wind = 0;
        st3.dora_indicators = {MakeTile(0), MakeTile(3)};
        st3.Human().available_actions = mj::ActionMask::kRiichi;
        const auto adv3 = mj::EvaluateGameState(st3, mj::ObjectiveMode::WinFast, NoGoals());
        EXPECT_EQ(adv3.primary_action, mj::ActionKind::RiichiDiscard);
        EXPECT_EQ(adv3.recommended_hand_index, 13);
    }
}

void TestNonCursorFingerprintNormalization() {
    const auto goal = mj::ObjectiveMode::WinFast;
    const auto comp = NoGoals();

    // 1. Closed 2-shanten hand: spurious kRiichi (0x0010) vs 0x0000 match.
    {
        auto st_a = MakeBaseGameState("123m456p78s135m9p24z");
        st_a.Human().turn_mode = 0;
        st_a.Human().score = 25000;
        st_a.wall_remaining = 50;
        EXPECT_EQ(mj::CalcShanten(mj::BuildCounts34(st_a.Human().hand), 0).overall, 2);
        auto st_b = st_a;
        st_a.Human().available_actions = mj::ActionMask::kRiichi;
        st_b.Human().available_actions = 0x0000u;
        EXPECT_EQ(mj::ComputeNonCursorStateFingerprint(st_a, goal, comp),
                  mj::ComputeNonCursorStateFingerprint(st_b, goal, comp));
    }

    // 2. Open hand (1 open Chi meld): spurious kRiichi (0x0010) vs 0x0000 match.
    {
        auto st_a = MakeBaseGameState("456m789p23s55z9p");
        st_a.Human().melds.push_back(MakeChiMeld(0));
        st_a.Human().turn_mode = 0;
        st_a.Human().score = 25000;
        st_a.wall_remaining = 50;
        auto st_b = st_a;
        st_a.Human().available_actions = mj::ActionMask::kRiichi;
        st_b.Human().available_actions = 0x0000u;
        EXPECT_EQ(mj::ComputeNonCursorStateFingerprint(st_a, goal, comp),
                  mj::ComputeNonCursorStateFingerprint(st_b, goal, comp));
    }

    // 3. Tsumo high-bit flicker: 0x40040 vs 0x0040 match.
    {
        auto st_a = MakeBaseGameState("123m456m789p234s44z");
        st_a.Human().turn_mode = 0;
        auto st_b = st_a;
        st_a.Human().available_actions = 0x40040u;
        st_b.Human().available_actions = 0x0040u;
        EXPECT_EQ(mj::ComputeNonCursorStateFingerprint(st_a, goal, comp),
                  mj::ComputeNonCursorStateFingerprint(st_b, goal, comp));
    }

    // 4. Wait-mode high-bit flicker: 0x4000 vs 0x8000 match.
    {
        auto st_a = MakeBaseGameState("123m456m789p23s44z");
        st_a.Human().turn_mode = 2;
        auto st_b = st_a;
        st_a.Human().available_actions = 0x4000u;
        st_b.Human().available_actions = 0x8000u;
        EXPECT_EQ(mj::ComputeNonCursorStateFingerprint(st_a, goal, comp),
                  mj::ComputeNonCursorStateFingerprint(st_b, goal, comp));
    }

    // 5. Genuine closed tenpai: kRiichi (0x0010) vs 0x0000 differ.
    {
        auto st_a = MakeBaseGameState("123m456m789p23s44z9p");
        st_a.Human().turn_mode = 0;
        st_a.Human().score = 25000;
        st_a.wall_remaining = 40;
        EXPECT_EQ(mj::CalcShanten(mj::BuildCounts34(st_a.Human().hand), 0).overall, 0);
        auto st_b = st_a;
        st_a.Human().available_actions = mj::ActionMask::kRiichi;
        st_b.Human().available_actions = 0x0000u;
        CHECK(mj::ComputeNonCursorStateFingerprint(st_a, goal, comp) !=
              mj::ComputeNonCursorStateFingerprint(st_b, goal, comp));
    }

    // 6. Distinct real call flags: kPass | kChi vs kPass | kPon differ.
    {
        auto st_a = MakeBaseGameState("123m456m789p23s44z");
        st_a.Human().turn_mode = 1;
        auto st_b = st_a;
        st_a.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kChi;
        st_b.Human().available_actions = mj::ActionMask::kPass | mj::ActionMask::kPon;
        CHECK(mj::ComputeNonCursorStateFingerprint(st_a, goal, comp) !=
              mj::ComputeNonCursorStateFingerprint(st_b, goal, comp));
    }
}

void TestPostKakanAndRyanshibariGoalNote() {
    // 1. Transient 13-tile post-Kakan frame (turn_mode == 0, 3 open melds, 4 concealed tiles)
    //    must fall through to IDLE / WAITING as TENPAI instead of recommending a discard.
    {
        auto st = MakeBaseGameState("7m8m6s6s");
        st.Human().turn_mode = 0;
        st.Human().riichi_state = 1;
        st.Human().available_actions = mj::ActionMask::kKan;
        st.hovered_hand_idx = -1;

        mj::Meld kan_gr;
        kan_gr.type = mj::MeldType::Daiminkan;
        kan_gr.is_open = true;
        kan_gr.base_tile34 = 32; // Gr
        for (int i = 0; i < 4; ++i) {
            kan_gr.tiles.push_back(MakeTile(32));
        }

        st.Human().melds = {MakeChiMeld(15), kan_gr, MakeChiMeld(12)}; // 789p, GrGrGrGr, 456p
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Wait);
        EXPECT_EQ(adv.recommended_hand_index, -1);
        CHECK(adv.primary_title.find("TENPAI") != std::string::npos);
    }

    // 2. Ryanshibari (min_han == 2) WinFast goal_note surfaces "2-han min" for turn_mode 0 and 2.
    {
        auto st = MakeBaseGameState("123m456m789p23s44z9p");
        st.honba = 5;
        st.min_han = 2;
        st.Human().turn_mode = 0;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv.valid);
        CHECK(adv.goal_note.find("2-han min") != std::string::npos);

        auto st_wait = MakeBaseGameState("123m456m789p23s44z");
        st_wait.honba = 5;
        st_wait.min_han = 2;
        st_wait.Human().turn_mode = 2;
        const auto adv_wait = mj::EvaluateGameState(st_wait, mj::ObjectiveMode::WinFast, NoGoals());
        CHECK(adv_wait.valid);
        CHECK(adv_wait.goal_note.find("2-han min") != std::string::npos);
    }
}

void TestFullStraightStrategyImprovements() {
    // 1. Repro South 2 H1 L7652: non-goal Tsumo under FullStraight recommends cutting 7m for Ittsu tenpai.
    {
        auto st = MakeBaseGameState("1233357789m567p6m");
        st.Human().turn_mode = 0;
        st.Human().available_actions = mj::ActionMask::kTsumo | mj::ActionMask::kRiichi;
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::FullStraight, NoGoals());
        CHECK(adv.valid);
        CHECK(adv.is_warning);
        CHECK(adv.recommended_hand_index >= 0);
        EXPECT_EQ(st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].tile34, 6);
        CHECK(adv.primary_title.find("SKIP TSUMO") != std::string::npos);
        CHECK(adv.primary_title.find("7m") != std::string::npos);
        CHECK(adv.active_tenpai.has_ittsu_wait);
    }

    // 2. Repro East 1 H0 L6172: explicit FullStraight does not prematurely fold vs Riichi on live straight hand.
    {
        auto st = MakeBaseGameState("79m309s20679p1143z");
        st.wall_remaining = 46;
        st.players[1].riichi_state = 3;
        st.players[1].discards = {MakeTile(15)}; // 7p genbutsu
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::FullStraight, NoGoals());
        CHECK(adv.valid);
        CHECK(adv.primary_subtitle.find("Fold vs Riichi") == std::string::npos);
        CHECK(adv.recommended_hand_index >= 0);
        CHECK(st.Human().hand[static_cast<size_t>(adv.recommended_hand_index)].tile34 != 15);
    }

    // 3. Repro East 2 H1 L6278: explicit FullStraight passes early non-Yakuhai 2s Pon.
    {
        auto st = MakeBaseGameState("9m12256s345668p1z");
        st.wall_remaining = 64;
        st.Human().turn_mode = 1;
        st.Human().available_actions = mj::ActionMask::kPon | mj::ActionMask::kPass;
        st.last_discard = MakeTile(19); // 2s
        const auto adv = mj::EvaluateGameState(st, mj::ObjectiveMode::FullStraight, NoGoals());
        CHECK(adv.valid);
        EXPECT_EQ(adv.primary_action, mj::ActionKind::Pass);
    }
}

} // namespace

int main() {
    TestTileMappingAndNotation();
    TestShanten();
    TestIttsuShanten();
    TestFlushShanten();
    TestYakuAndScoring();
    TestTenpaiAndFuriten();
    TestAdvisor();
    TestLiveVerifier();
    TestRiichiStateAndDeclaring();
    TestOpenHandZeroYakuPrevention();
    TestLiveVerifierImprovements();
    TestPonKanDefenseAndMatchOver();
    TestToitoiAndRonSettlement();
    TestEfficiencyToitoiPonAndRiichi();
    TestNonCursorFingerprintNormalization();
    TestPostKakanAndRyanshibariGoalNote();
    TestFullStraightStrategyImprovements();

    std::cout << "Ran " << g_checks_run << " checks, "
              << (g_checks_run - g_checks_failed) << " passed, "
              << g_checks_failed << " failed.\n";
    return (g_checks_failed == 0) ? 0 : 1;
}
