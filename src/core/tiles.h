#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

// Canonical tile34 representation used throughout core/:
//   0..8  = 1m..9m (Manzu / Characters)
//   9..17 = 1p..9p (Pinzu / Circles)
//  18..26 = 1s..9s (Souzu / Bamboo)
//  27..30 = E, S, W, N (Winds)
//  31..33 = Wh, Gr, Rd (Dragons: White/Haku, Green/Hatsu, Red/Chun)
constexpr int kNumTileTypes = 34;

constexpr bool IsValidTile34(int t34) {
    return t34 >= 0 && t34 < kNumTileTypes;
}

constexpr bool IsSuitTile(int t34) {
    return t34 >= 0 && t34 < 27;
}

constexpr bool IsHonorTile(int t34) {
    return t34 >= 27 && t34 < 34;
}

constexpr bool IsWindTile(int t34) {
    return t34 >= 27 && t34 <= 30;
}

constexpr bool IsDragonTile(int t34) {
    return t34 >= 31 && t34 <= 33;
}

constexpr int TileSuit(int t34) {
    // 0 = Manzu (m), 1 = Pinzu (p), 2 = Souzu (s), 3 = Honors (z)
    return t34 / 9;
}

constexpr int TileNumber(int t34) {
    // 0..8 for suited tiles (representing 1..9), 0..3 for winds, 0..2 for dragons
    return t34 < 27 ? (t34 % 9) : (t34 < 31 ? (t34 - 27) : (t34 - 31));
}

constexpr bool IsTerminal(int t34) {
    if (!IsSuitTile(t34)) return false;
    const int n = t34 % 9;
    return n == 0 || n == 8;
}

constexpr bool IsTerminalOrHonor(int t34) {
    return IsHonorTile(t34) || IsTerminal(t34);
}

constexpr bool IsSimple(int t34) {
    if (!IsSuitTile(t34)) return false;
    const int n = t34 % 9;
    return n >= 1 && n <= 7;
}

struct TileInstance {
    int kiwami_id = -1; // 0..135 in Yakuza Kiwami
    int tile34 = -1;    // 0..33 canonical
    bool is_red5 = false;
    int dora_value = 0; // total dora count (red5 + revealed dora indicators)
    bool riichi_or_called_flag = false; // discard bit 0x100 in PlayerTiles::discards
    bool is_called_discard = false;
};

enum class MeldType : int {
    Pon = 1,
    Chi = 2,
    Ankan = 3,
    Daiminkan = 4,
    Kakan = 5, // upgraded Pon (4 tiles, meld_type == 1 in raw memory)
};

struct Meld {
    MeldType type = MeldType::Pon;
    std::vector<TileInstance> tiles; // 3 for Pon/Chi, 4 for Ankan/Daiminkan/Kakan
    bool is_open = true;             // false only for Ankan
    int base_tile34 = -1;            // lowest tile34 (start of Chi, or repeated tile)
};

enum class ObjectiveMode : int {
    Auto = 0,
    WinFast = 1,
    RiichiIppatsu = 2,
    FullStraight = 3,
    Mangan = 4,
    Haneman = 5,
};

const char* ObjectiveModeName(ObjectiveMode mode);
const char* ObjectiveModeShortName(ObjectiveMode mode);

struct CompletionFlags {
    bool need_10_wins = true;
    bool need_5_mangan = true;
    bool need_1_haneman = true;
    bool need_riichi_ippatsu = true;
    bool need_full_straight = true;
    bool need_100k_points = true;
};

struct PlayerState {
    int seat = 0;         // 0..3
    int player_type = 1;  // 0 = Human, 1 = CPU, 2 = Remote/Other
    int score = 25000;
    int seat_wind = 0;    // 0=E, 1=S, 2=W, 3=N
    // 0=closed, 1=open, 2=declaring riichi (stick unpaid), 3=riichi(ippatsu), 4=riichi(post-ippatsu), 5=double riichi
    int riichi_state = 0;
    bool furiten = false;
    uint32_t available_actions = 0;
    int turn_mode = 2;    // 0=self turn, 1=call prompt, 2=waiting/idle

    std::vector<TileInstance> hand;
    std::vector<TileInstance> discards;
    std::vector<Meld> melds;

    bool IsDeclaringRiichi() const {
        return riichi_state == 2;
    }
    bool IsRiichi() const {
        return riichi_state == 3 || riichi_state == 4 || riichi_state == 5;
    }
    bool IsIppatsu() const {
        return riichi_state == 3 || riichi_state == 5;
    }
    bool IsDoubleRiichi() const {
        return riichi_state == 5;
    }
    bool IsClosed() const;
    int OpenMeldCount() const {
        return static_cast<int>(melds.size());
    }
};

// Action bitmasks from PlayerCtrl::available_actions
namespace ActionMask {
    constexpr uint32_t kPass      = 0x01;
    constexpr uint32_t kChi       = 0x02;
    constexpr uint32_t kPon       = 0x04;
    constexpr uint32_t kKan       = 0x08; // turn_mode==0: Self Kan (Ankan/Kakan); turn_mode==1: Daiminkan
    constexpr uint32_t kRiichi    = 0x10;
    constexpr uint32_t kRon       = 0x20;
    constexpr uint32_t kTsumo     = 0x40;
    constexpr uint32_t kMatchEnd  = 0x0100;
    constexpr uint32_t kNineTerm  = 0x0200;
    constexpr uint32_t kRoundEnd  = 0x0500;
}

struct GameState {
    bool active = false;
    int match_phase = 0;
    int round_wind = 0;      // 0=E, 1=S, 2=W, 3=N
    int kyoku = 0;           // 0..3 -> displays as 1..4
    int honba = 0;
    int riichi_sticks = 0;
    int wall_remaining = 0;
    int dealer_seat = 0;
    int current_turn_seat = 0;
    int human_seat = 0;
    int hovered_hand_idx = -1; // cursor index in human hand (0..13)

    TileInstance last_discard;
    std::vector<TileInstance> dora_indicators; // revealed upper dora indicator tiles

    uint32_t rules_flags = 0x4DEF;
    bool kuitan_enabled = true;   // rules_flags & 0x01
    bool red_dora_enabled = true; // rules_flags & 0x4000
    int min_han = 1;              // 1 normally, 2 if Two-Han Minimum active

    std::array<PlayerState, 4> players;

    const PlayerState& Human() const { return players[human_seat]; }
    PlayerState& Human() { return players[human_seat]; }

    bool IsDealingOrPreDeal() const {
        return !active || wall_remaining == 0 || wall_remaining > 70;
    }
    bool IsRoundOver() const {
        return human_seat >= 0 && human_seat < 4 &&
               (players[human_seat].available_actions & ActionMask::kRoundEnd) == ActionMask::kRoundEnd;
    }
    bool IsMatchOver() const {
        return human_seat >= 0 && human_seat < 4 &&
               players[human_seat].turn_mode == 2 &&
               players[human_seat].available_actions == ActionMask::kMatchEnd;
    }
    bool IsRoundOrMatchOver() const {
        return IsRoundOver() || IsMatchOver();
    }
};

// Kiwami-specific tile mapping (CRITICAL: Kiwami suit 1 = Souzu, suit 2 = Pinzu!)
//   0..35   : Manzu  (1m..9m), tile 16 = Red 5m
//   36..71  : Souzu  (1s..9s), tile 52 = Red 5s
//   72..107 : Pinzu  (1p..9p), tiles 88, 89 = Red 5p
//   108..123: Winds  (E, S, W, N)
//   124..135: Dragons (White, Green, Red)
int KiwamiTileIdToTile34(int kiwami_id);
bool IsKiwamiRedFive(int kiwami_id, bool red_dora_enabled);
int DoraFromIndicator(int indicator34);
const char* Tile34ToShortName(int t34, bool red5 = false);
const char* WindName(int wind); // 0=East, 1=South, 2=West, 3=North
const char* WindShortName(int wind); // 0=E, 1=S, 2=W, 3=N
const char* SuitName(int suit); // 0=Manzu, 1=Pinzu, 2=Souzu, 3=Honors

// Parse standard Riichi notation (e.g., "123m456p789s11z0p") into TileInstance vector.
// '0' denotes a Red 5 in that suit.
std::vector<TileInstance> ParseHandNotation(std::string_view notation);

std::array<int, kNumTileTypes> BuildCounts34(const std::vector<TileInstance>& tiles);
std::array<int, kNumTileTypes> ComputeVisibleCounts(const GameState& state);
std::array<int, kNumTileTypes> ComputeRemainingLive(const GameState& state);
std::array<int, kNumTileTypes> ComputeDoraTable(const std::vector<TileInstance>& dora_indicators);
int CountDoraInHand(const std::vector<TileInstance>& hand,
                    const std::vector<Meld>& melds,
                    const std::array<int, kNumTileTypes>& dora_table,
                    bool red_dora_enabled);
int CountDoraInTiles(const std::vector<TileInstance>& tiles,
                     const std::array<int, kNumTileTypes>& dora_table,
                     bool red_dora_enabled);

// Stable fingerprint of the visible decision state (for overlay caching).
uint64_t ComputeStateFingerprint(const GameState& state,
                                 ObjectiveMode requested_goal,
                                 const CompletionFlags& completion);

} // namespace mj
