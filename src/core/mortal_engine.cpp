#include "core/mortal_engine.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "core/onnxruntime_c_api.h"

namespace mj {

namespace {

constexpr size_t kObsChannels = 1012;
constexpr size_t kObsTiles = 34;
constexpr size_t kObsLen = kObsChannels * kObsTiles;
constexpr size_t kNumActions = 46;
constexpr size_t kErrBufCap = 512;

struct MortalCans {
    uint8_t can_discard;
    uint8_t can_chi_low;
    uint8_t can_chi_mid;
    uint8_t can_chi_high;
    uint8_t can_pon;
    uint8_t can_daiminkan;
    uint8_t can_kakan;
    uint8_t can_ankan;
    uint8_t can_riichi;
    uint8_t can_tsumo_agari;
    uint8_t can_ron_agari;
    uint8_t can_ryukyoku;
    uint8_t target_actor;
    uint8_t num_kan_candidates;
    uint8_t last_kawa_tile;
    uint8_t is_riichi_declared;
};

using MortalStateCreateFn = void* (*)(uint8_t player_id);
using MortalStateCloneFn = void* (*)(const void* handle);
using MortalStateDestroyFn = void (*)(void* handle);
using MortalStateUpdateFn = int32_t (*)(void* handle, const char* mjai_json, char* err_buf, size_t err_cap);
using MortalStateCanActFn = int32_t (*)(const void* handle);
using MortalStateGetCansFn = int32_t (*)(const void* handle, MortalCans* out_cans);
using MortalStateGetKanTilesFn = int32_t (*)(const void* handle, uint8_t* out_tiles, size_t cap);
using MortalStateEncodeV4Fn = int32_t (*)(const void* handle,
                                          uint8_t at_kan_select,
                                          float* out_obs,
                                          size_t obs_len,
                                          uint8_t* out_mask,
                                          size_t mask_len,
                                          char* err_buf,
                                          size_t err_cap);
using MortalStateBriefInfoFn = int32_t (*)(const void* handle, char* out_buf, size_t out_cap);

// objective values:
// 0 = StandardEV, 1 = ManganProb, 2 = HanemanProb, 3 = FullStraightProb, 4 = RiichiIppatsuProb
struct MortalSpRequest {
    uint8_t tehai[34];           // concealed hand tile counts (excluding melds)
    uint8_t akas_in_hand[3];     // 0/1 for red 5m, 5p, 5s in concealed hand
    uint8_t tiles_seen[34];      // total visible counts (hand + melds + discards + dora indicators)
    uint8_t akas_seen[3];        // 0/1 for red 5m, 5p, 5s seen anywhere
    uint8_t chis[4];             // lowest tile34 of each open Chi meld
    uint8_t num_chis;
    uint8_t pons[4];             // tile34 of each Pon meld
    uint8_t num_pons;
    uint8_t minkans[4];          // tile34 of each open Kan (Daiminkan/Kakan)
    uint8_t num_minkans;
    uint8_t ankans[4];           // tile34 of each closed Ankan
    uint8_t num_ankans;
    uint8_t dora_indicators[5];  // revealed upper dora indicator tile34s (0..33)
    uint8_t num_dora_indicators;
    uint8_t bakaze;              // 27..30 (E/S/W/N)
    uint8_t jikaze;              // 27..30 (E/S/W/N)
    uint8_t is_menzen;           // 0/1 (no chis/pons/minkans; ankan stays menzen)
    uint8_t can_riichi;          // 0/1 (closed && score >= 1000 && wall >= 4 && !already_riichi)
    uint8_t is_furiten;          // 0/1 (disables opponent Ron in immediate Ippatsu cycle)
    uint8_t kuitan_enabled;      // 0/1
    uint8_t min_han;             // 1 or 2
    uint8_t num_doras_in_fuuro;  // upper dora + red5 in melds + any 2nd red5p in hand
    uint8_t can_discard;         // 1 = 3n+2 discard eval, 0 = 3n+1 draw-only eval (Pass baseline)
    uint8_t tsumos_left;         // 1..17
    uint8_t objective;           // 0..4
    int8_t  ittsu_suit;          // -1 = auto best alive suit(s), 0=m, 1=p, 2=s
    uint8_t double_riichi_ok;    // 0/1
    uint8_t haitei_ok;           // 0/1
};

struct MortalSpCandidate {
    uint8_t tile;                  // 0..33, or 34=5mr, 35=5pr, 36=5sr, or 37=None (can_discard==0)
    int8_t  shanten_after;         // general shanten (or ittsu shanten for FullStraight)
    uint8_t shanten_down;          // 0/1
    uint8_t recommend_riichi;      // 0/1 (only when can_riichi==1 && shanten_after==0)
    float   goal_prob;             // 0.0..1.0 exact goal probability (max of riichi_now / dama_hold)
    float   goal_prob_riichi_now;  // 0.0..1.0 if declaring Riichi immediately (when tenpai && can_riichi)
    float   goal_prob_dama_hold;   // 0.0..1.0 if holding Dama for tegawari (when tenpai && can_riichi)
    float   win_prob;              // 0.0..1.0 overall win probability
    float   tenpai_prob;           // 0.0..1.0 tenpai probability
    float   exp_points;            // expected points (secondary info)
    uint8_t num_required_tiles;    // immediate live ukeire count
    int8_t  ittsu_suit_used;       // 0..2 for FullStraight, else -1
    uint8_t _pad[2];
};

struct MortalSpResult {
    uint32_t count;                // 0..14
    int8_t   cur_shanten;          // current shanten (general or best ittsu)
    uint8_t  usable;               // 1 if DP ran (shanten <= 3), 0 if shanten >= 4 / impossible
    int8_t   best_ittsu_suit;      // 0..2 for FullStraight, else -1
    uint8_t  _pad;
    MortalSpCandidate candidates[14];
};

static_assert(sizeof(MortalSpRequest) == 114, "MortalSpRequest ABI mismatch");
static_assert(sizeof(MortalSpCandidate) == 32, "MortalSpCandidate ABI mismatch");
static_assert(sizeof(MortalSpResult) == 456, "MortalSpResult ABI mismatch");

using MortalSpEvaluateFn = int32_t (*)(const MortalSpRequest* req,
                                       MortalSpResult* out_res,
                                       char* err_buf,
                                       size_t err_cap);

using OrtGetApiBaseFn = const OrtApiBase*(ORT_API_CALL*)(void);

struct BridgeApi {
    MortalStateCreateFn create = nullptr;
    MortalStateCloneFn clone = nullptr;
    MortalStateDestroyFn destroy = nullptr;
    MortalStateUpdateFn update = nullptr;
    MortalStateCanActFn can_act = nullptr;
    MortalStateGetCansFn get_cans = nullptr;
    MortalStateGetKanTilesFn get_kan_tiles = nullptr;
    MortalStateEncodeV4Fn encode_v4 = nullptr;
    MortalStateBriefInfoFn brief_info = nullptr;
    MortalSpEvaluateFn sp_evaluate = nullptr;

    bool IsComplete() const {
        return create && clone && destroy && update && can_act && get_cans &&
               get_kan_tiles && encode_v4 && brief_info;
    }
};

struct HandleGuard {
    const BridgeApi* api = nullptr;
    void* handle = nullptr;

    HandleGuard(const BridgeApi* a, void* h) : api(a), handle(h) {}

    ~HandleGuard() {
        if (api && api->destroy && handle) {
            api->destroy(handle);
        }
    }

    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;
};

template <typename Fn>
bool LoadProc(HMODULE mod, const char* name, Fn& out_fn) {
    FARPROC proc = GetProcAddress(mod, name);
    if (!proc) {
        out_fn = nullptr;
        return false;
    }
    out_fn = reinterpret_cast<Fn>(proc);
    return true;
}

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (needed <= 1) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), needed);
    return wide;
}

std::string ConsumeOrtStatus(const OrtApi* ort, OrtStatus* status) {
    if (!status) {
        return {};
    }
    const char* msg = ort ? ort->GetErrorMessage(status) : nullptr;
    std::string out = msg ? msg : "ONNX Runtime error";
    if (ort) {
        ort->ReleaseStatus(status);
    }
    return out;
}

std::pair<int, bool> ActionIndexToTile(int action_idx) {
    if (action_idx == 34) return {4, true};
    if (action_idx == 35) return {13, true};
    if (action_idx == 36) return {22, true};
    return {action_idx, false};
}

int Red5ActionIndexForTile34(int tile34) {
    if (tile34 == 4) return 34;
    if (tile34 == 13) return 35;
    if (tile34 == 22) return 36;
    return -1;
}

int PickDiscardActionForCandidate(const DiscardCandidate& cand, const std::array<uint8_t, kNumActions>& mask) {
    if (cand.tile.is_red5) {
        const int red_idx = Red5ActionIndexForTile34(cand.tile.tile34);
        if (red_idx >= 0 && red_idx < static_cast<int>(kNumActions) && mask[static_cast<size_t>(red_idx)] != 0) {
            return red_idx;
        }
    }
    if (cand.tile.tile34 >= 0 && cand.tile.tile34 < 34) {
        return cand.tile.tile34;
    }
    return -1;
}

int FindHandIndexForTile(const std::vector<TileInstance>& hand, int tile34, bool is_red5) {
    if (is_red5) {
        for (int i = static_cast<int>(hand.size()) - 1; i >= 0; --i) {
            const auto& t = hand[static_cast<size_t>(i)];
            if (t.tile34 == tile34 && t.is_red5) {
                return i;
            }
        }
    } else {
        for (int i = static_cast<int>(hand.size()) - 1; i >= 0; --i) {
            const auto& t = hand[static_cast<size_t>(i)];
            if (t.tile34 == tile34 && !t.is_red5) {
                return i;
            }
        }
    }

    for (int i = static_cast<int>(hand.size()) - 1; i >= 0; --i) {
        if (hand[static_cast<size_t>(i)].tile34 == tile34) {
            return i;
        }
    }
    return -1;
}

std::array<double, kNumActions> ComputeMaskedSoftmax(const std::array<float, kNumActions>& q,
                                                     const std::array<uint8_t, kNumActions>& mask,
                                                     int start_idx = 0,
                                                     int end_idx = static_cast<int>(kNumActions)) {
    std::array<double, kNumActions> probs{};
    double max_q = -std::numeric_limits<double>::infinity();
    bool any_valid = false;
    for (int i = start_idx; i < end_idx; ++i) {
        const size_t idx = static_cast<size_t>(i);
        if (mask[idx] != 0 && std::isfinite(q[idx])) {
            max_q = std::max(max_q, static_cast<double>(q[idx]));
            any_valid = true;
        }
    }
    if (!any_valid) {
        return probs;
    }

    double sum = 0.0;
    for (int i = start_idx; i < end_idx; ++i) {
        const size_t idx = static_cast<size_t>(i);
        if (mask[idx] != 0 && std::isfinite(q[idx])) {
            const double e = std::exp(static_cast<double>(q[idx]) - max_q);
            probs[idx] = e;
            sum += e;
        }
    }
    if (sum > 0.0) {
        for (int i = start_idx; i < end_idx; ++i) {
            probs[static_cast<size_t>(i)] /= sum;
        }
    }
    return probs;
}

int ArgMaxMasked(const std::array<float, kNumActions>& q,
                 const std::array<uint8_t, kNumActions>& mask,
                 int start_idx = 0,
                 int end_idx = static_cast<int>(kNumActions)) {
    int best_idx = -1;
    float best_q = -std::numeric_limits<float>::infinity();
    for (int i = start_idx; i < end_idx; ++i) {
        const size_t idx = static_cast<size_t>(i);
        if (mask[idx] != 0 && std::isfinite(q[idx])) {
            if (best_idx < 0 || q[idx] > best_q) {
                best_idx = i;
                best_q = q[idx];
            }
        }
    }
    return best_idx;
}

std::string FormatPct(double prob) {
    const int pct = std::clamp(static_cast<int>(std::round(prob * 100.0)), 0, 100);
    return std::to_string(pct);
}

void ClearRecommended(std::vector<CallAdvice>& options) {
    for (auto& opt : options) {
        opt.recommended = false;
    }
}

void RerankCandidatesByQ(std::vector<DiscardCandidate>& candidates,
                         const std::array<float, kNumActions>& q,
                         const std::array<uint8_t, kNumActions>& mask,
                         const std::array<double, kNumActions>& probs,
                         const char* label_prefix) {
    for (auto& cand : candidates) {
        const int idx = PickDiscardActionForCandidate(cand, mask);
        if (idx >= 0 && idx < static_cast<int>(kNumActions) &&
            mask[static_cast<size_t>(idx)] != 0 && std::isfinite(q[static_cast<size_t>(idx)])) {
            cand.utility_score = static_cast<double>(q[static_cast<size_t>(idx)]);
            const std::string pct = FormatPct(probs[static_cast<size_t>(idx)]);
            cand.reason = std::string(label_prefix) + pct + "% | " + cand.reason;
        } else {
            cand.utility_score = -1e9;
        }
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const DiscardCandidate& a, const DiscardCandidate& b) {
                         return a.utility_score > b.utility_score;
                     });
}

bool MatchChiConsume(const CallAdvice& opt, int d, int chi_action) {
    if (opt.action_mask != ActionMask::kChi || opt.consume_hand_tiles34.size() != 2) {
        return false;
    }
    std::array<int, 2> actual = {opt.consume_hand_tiles34[0], opt.consume_hand_tiles34[1]};
    if (actual[0] > actual[1]) {
        std::swap(actual[0], actual[1]);
    }
    std::array<int, 2> expected{};
    if (chi_action == 38) {
        expected = {d + 1, d + 2};
    } else if (chi_action == 39) {
        expected = {d - 1, d + 1};
    } else if (chi_action == 40) {
        expected = {d - 2, d - 1};
    } else {
        return false;
    }
    return actual == expected;
}

std::string JoinPath(const std::string& dir, const char* filename) {
    if (dir.empty()) {
        return filename;
    }
    const char back = dir.back();
    if (back == '\\' || back == '/') {
        return dir + filename;
    }
    return dir + "\\" + filename;
}

uint8_t ObjectiveToSpCode(ObjectiveMode goal) {
    switch (goal) {
        case ObjectiveMode::Mangan:        return 1;
        case ObjectiveMode::Haneman:       return 2;
        case ObjectiveMode::FullStraight:  return 3;
        case ObjectiveMode::RiichiIppatsu: return 4;
        default:                           return 0;
    }
}

float GoalAutoPivotThreshold(ObjectiveMode goal) {
    switch (goal) {
        case ObjectiveMode::FullStraight:  return 0.05f;
        case ObjectiveMode::Haneman:       return 0.05f;
        case ObjectiveMode::Mangan:        return 0.08f;
        case ObjectiveMode::RiichiIppatsu: return 0.04f;
        default:                           return 0.0f;
    }
}

int Red5SuitForTile34(int tile34) {
    if (tile34 == 4) return 0;
    if (tile34 == 13) return 1;
    if (tile34 == 22) return 2;
    return -1;
}

std::pair<int, bool> SpTileToTile34AndRed(uint8_t sp_tile) {
    if (sp_tile == 34) return {4, true};
    if (sp_tile == 35) return {13, true};
    if (sp_tile == 36) return {22, true};
    return {static_cast<int>(sp_tile), false};
}

std::string ExtractReasonBody(const std::string& reason) {
    const size_t sep = reason.find(" | ");
    if (sep != std::string::npos) {
        return reason.substr(sep + 3);
    }
    return reason;
}

struct SpRedDoraInfo {
    std::array<int, 3> hand_red_count{};
    std::array<uint8_t, 3> akas_in_hand{};
    std::array<uint8_t, 3> akas_seen{};
    int meld_doras = 0;

    int TotalFuuroDoras() const {
        int extra = 0;
        for (int s = 0; s < 3; ++s) {
            if (hand_red_count[static_cast<size_t>(s)] > 1) {
                extra += hand_red_count[static_cast<size_t>(s)] - 1;
            }
        }
        return meld_doras + extra;
    }
};

SpRedDoraInfo CollectSpRedDoraInfo(const GameState& state,
                                   const std::array<int, kNumTileTypes>& visible,
                                   const std::array<int, kNumTileTypes>& dora_table) {
    SpRedDoraInfo info{};
    const auto& human = state.Human();

    if (state.red_dora_enabled) {
        for (const auto& t : human.hand) {
            if (t.is_red5) {
                const int s = Red5SuitForTile34(t.tile34);
                if (s >= 0) {
                    const size_t su = static_cast<size_t>(s);
                    info.hand_red_count[su] += 1;
                    info.akas_in_hand[su] = 1;
                    info.akas_seen[su] = 1;
                }
            }
        }
    }

    for (const auto& m : human.melds) {
        for (const auto& t : m.tiles) {
            if (IsValidTile34(t.tile34)) {
                info.meld_doras += dora_table[static_cast<size_t>(t.tile34)];
            }
            if (state.red_dora_enabled && t.is_red5) {
                info.meld_doras += 1;
                const int s = Red5SuitForTile34(t.tile34);
                if (s >= 0) {
                    info.akas_seen[static_cast<size_t>(s)] = 1;
                }
            }
        }
    }

    if (state.red_dora_enabled) {
        for (const auto& pl : state.players) {
            for (const auto& t : pl.discards) {
                if (t.is_red5) {
                    const int s = Red5SuitForTile34(t.tile34);
                    if (s >= 0) {
                        info.akas_seen[static_cast<size_t>(s)] = 1;
                    }
                }
            }
            for (const auto& m : pl.melds) {
                for (const auto& t : m.tiles) {
                    if (t.is_red5) {
                        const int s = Red5SuitForTile34(t.tile34);
                        if (s >= 0) {
                            info.akas_seen[static_cast<size_t>(s)] = 1;
                        }
                    }
                }
            }
        }
        for (const auto& t : state.dora_indicators) {
            if (t.is_red5) {
                const int s = Red5SuitForTile34(t.tile34);
                if (s >= 0) {
                    info.akas_seen[static_cast<size_t>(s)] = 1;
                }
            }
        }
        constexpr std::array<int, 3> kFiveTiles = {4, 13, 22};
        for (size_t s = 0; s < 3; ++s) {
            if (visible[static_cast<size_t>(kFiveTiles[s])] >= 4) {
                info.akas_seen[s] = 1;
            }
        }
    }

    return info;
}

MortalSpRequest BuildSpRequest(const GameState& state,
                               const std::array<int, kNumTileTypes>& counts,
                               const std::vector<Meld>& melds,
                               const std::array<int, kNumTileTypes>& visible,
                               const std::array<uint8_t, 3>& akas_in_hand,
                               const std::array<uint8_t, 3>& akas_seen,
                               int num_doras_in_fuuro,
                               uint8_t can_discard,
                               uint8_t can_riichi,
                               ObjectiveMode goal,
                               int8_t ittsu_suit = -1) {
    MortalSpRequest req{};
    const auto& human = state.Human();

    for (size_t i = 0; i < 34; ++i) {
        const int th = std::clamp(counts[i], 0, 4);
        req.tehai[i] = static_cast<uint8_t>(th);
        req.tiles_seen[i] = static_cast<uint8_t>(std::clamp(visible[i], th, 4));
    }

    for (size_t s = 0; s < 3; ++s) {
        req.akas_in_hand[s] = akas_in_hand[s] ? 1 : 0;
        req.akas_seen[s] = akas_seen[s] ? 1 : 0;
    }

    for (const auto& m : melds) {
        if (!IsValidTile34(m.base_tile34)) {
            continue;
        }
        const uint8_t base = static_cast<uint8_t>(m.base_tile34);
        if (m.type == MeldType::Chi) {
            if (req.num_chis < 4) {
                req.chis[req.num_chis++] = base;
            }
        } else if (m.type == MeldType::Pon) {
            if (req.num_pons < 4) {
                req.pons[req.num_pons++] = base;
            }
        } else if (m.type == MeldType::Daiminkan || m.type == MeldType::Kakan) {
            if (req.num_minkans < 4) {
                req.minkans[req.num_minkans++] = base;
            }
        } else if (m.type == MeldType::Ankan) {
            if (req.num_ankans < 4) {
                req.ankans[req.num_ankans++] = base;
            }
        }
    }

    for (const auto& ind : state.dora_indicators) {
        if (req.num_dora_indicators >= 5) {
            break;
        }
        if (IsValidTile34(ind.tile34)) {
            req.dora_indicators[req.num_dora_indicators++] = static_cast<uint8_t>(ind.tile34);
        }
    }

    req.bakaze = static_cast<uint8_t>(27 + std::clamp(state.round_wind, 0, 3));
    req.jikaze = static_cast<uint8_t>(27 + std::clamp(human.seat_wind, 0, 3));
    req.is_menzen = (req.num_chis == 0 && req.num_pons == 0 && req.num_minkans == 0) ? 1 : 0;
    req.can_riichi = (req.is_menzen != 0 && can_riichi != 0) ? 1 : 0;
    req.is_furiten = human.furiten ? 1 : 0;
    req.kuitan_enabled = state.kuitan_enabled ? 1 : 0;
    req.min_han = static_cast<uint8_t>(std::clamp(state.min_han, 1, 2));
    req.num_doras_in_fuuro = static_cast<uint8_t>(std::clamp(num_doras_in_fuuro, 0, 255));
    req.can_discard = can_discard ? 1 : 0;
    req.tsumos_left = static_cast<uint8_t>(std::clamp((state.wall_remaining + 3) / 4, 1, 17));
    req.objective = ObjectiveToSpCode(goal);
    req.ittsu_suit = ittsu_suit;
    req.double_riichi_ok = (human.discards.empty() && state.wall_remaining >= 66 && req.is_menzen != 0) ? 1 : 0;
    req.haitei_ok = (state.wall_remaining <= 4) ? 1 : 0;
    return req;
}

int FindMatchingSpCandidate(const DiscardCandidate& cand, const MortalSpResult& res) {
    const int count = static_cast<int>(std::min<uint32_t>(res.count, 14));
    int exact_idx = -1;
    int fallback_idx = -1;
    for (int i = 0; i < count; ++i) {
        const auto [t34, is_red] = SpTileToTile34AndRed(res.candidates[i].tile);
        if (t34 != cand.tile.tile34) {
            continue;
        }
        if (is_red == cand.tile.is_red5) {
            exact_idx = i;
            break;
        }
        if (fallback_idx < 0) {
            fallback_idx = i;
        }
    }
    return (exact_idx >= 0) ? exact_idx : fallback_idx;
}

} // namespace

struct MortalEngine::Runtime {
    HMODULE bridge_dll = nullptr;
    HMODULE ort_dll = nullptr;
    BridgeApi bridge{};

    const OrtApi* ort = nullptr;
    OrtEnv* env = nullptr;
    OrtSessionOptions* session_opts = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* mem_info = nullptr;

    void* handle = nullptr;
    int handle_player_id = -1;
    bool state_ok = false;

    std::vector<float> obs_buf;

    bool RunInference(const std::array<uint8_t, kNumActions>& mask,
                      std::array<float, kNumActions>& out_q,
                      std::string& out_err) {
        if (!ort || !session || !mem_info || obs_buf.size() != kObsLen) {
            out_err = "ONNX session not ready";
            return false;
        }

        std::array<int64_t, 3> obs_shape = {1, static_cast<int64_t>(kObsChannels), static_cast<int64_t>(kObsTiles)};
        std::array<int64_t, 2> mask_shape = {1, static_cast<int64_t>(kNumActions)};

        OrtValue* obs_tensor = nullptr;
        OrtValue* mask_tensor = nullptr;
        OrtValue* out_tensor = nullptr;

        auto cleanup = [&]() {
            if (out_tensor) ort->ReleaseValue(out_tensor);
            if (mask_tensor) ort->ReleaseValue(mask_tensor);
            if (obs_tensor) ort->ReleaseValue(obs_tensor);
        };

        OrtStatus* st = ort->CreateTensorWithDataAsOrtValue(
            mem_info,
            obs_buf.data(),
            obs_buf.size() * sizeof(float),
            obs_shape.data(),
            obs_shape.size(),
            ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
            &obs_tensor);
        if (st) {
            out_err = "CreateTensor(obs): " + ConsumeOrtStatus(ort, st);
            cleanup();
            return false;
        }

        std::array<uint8_t, kNumActions> mask_copy = mask;
        st = ort->CreateTensorWithDataAsOrtValue(
            mem_info,
            mask_copy.data(),
            mask_copy.size() * sizeof(uint8_t),
            mask_shape.data(),
            mask_shape.size(),
            ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL,
            &mask_tensor);
        if (st) {
            out_err = "CreateTensor(mask): " + ConsumeOrtStatus(ort, st);
            cleanup();
            return false;
        }

        const char* input_names[] = {"obs", "mask"};
        const OrtValue* inputs[] = {obs_tensor, mask_tensor};
        const char* output_names[] = {"q"};

        st = ort->Run(session, nullptr, input_names, inputs, 2, output_names, 1, &out_tensor);
        if (st) {
            out_err = "OrtRun: " + ConsumeOrtStatus(ort, st);
            cleanup();
            return false;
        }

        float* q_data = nullptr;
        st = ort->GetTensorMutableData(out_tensor, reinterpret_cast<void**>(&q_data));
        if (st || !q_data) {
            out_err = st ? ("GetTensorMutableData: " + ConsumeOrtStatus(ort, st)) : "Null output tensor data";
            cleanup();
            return false;
        }

        for (size_t i = 0; i < kNumActions; ++i) {
            out_q[i] = q_data[i];
        }

        cleanup();
        return true;
    }
};

MortalEngine::MortalEngine() : runtime_(std::make_unique<Runtime>()) {}

MortalEngine::~MortalEngine() {
    Shutdown();
}

bool MortalEngine::InitBridgeOnlyLocked(const std::string& runtime_dir, std::string& out_status) {
    DestroyRuntimeLocked();

    const std::string bridge_path = JoinPath(runtime_dir, "mortal_bridge.dll");
    runtime_->bridge_dll = LoadLibraryA(bridge_path.c_str());
    if (!runtime_->bridge_dll) {
        out_status = "Missing mortal_bridge.dll";
        DestroyRuntimeLocked();
        return false;
    }

    auto& b = runtime_->bridge;
    LoadProc(runtime_->bridge_dll, "mortal_state_create", b.create);
    LoadProc(runtime_->bridge_dll, "mortal_state_clone", b.clone);
    LoadProc(runtime_->bridge_dll, "mortal_state_destroy", b.destroy);
    LoadProc(runtime_->bridge_dll, "mortal_state_update", b.update);
    LoadProc(runtime_->bridge_dll, "mortal_state_can_act", b.can_act);
    LoadProc(runtime_->bridge_dll, "mortal_state_get_cans", b.get_cans);
    LoadProc(runtime_->bridge_dll, "mortal_state_get_kan_tiles", b.get_kan_tiles);
    LoadProc(runtime_->bridge_dll, "mortal_state_encode_v4", b.encode_v4);
    LoadProc(runtime_->bridge_dll, "mortal_state_brief_info", b.brief_info);
    LoadProc(runtime_->bridge_dll, "mortal_sp_evaluate", b.sp_evaluate);
    if (!b.IsComplete()) {
        out_status = "Invalid mortal_bridge.dll exports";
        DestroyRuntimeLocked();
        return false;
    }

    bridge_ready_.store(true, std::memory_order_release);
    sp_ready_.store(b.sp_evaluate != nullptr, std::memory_order_release);
    out_status = (b.sp_evaluate != nullptr) ? "Ready (SP bridge only)" : "Bridge loaded (no SP export)";
    return true;
}

bool MortalEngine::InitRuntimeLocked(const std::string& runtime_dir, int num_threads, std::string& out_status) {
    std::string bridge_status;
    if (!InitBridgeOnlyLocked(runtime_dir, bridge_status)) {
        out_status = std::move(bridge_status);
        return false;
    }

    const int threads = std::clamp(num_threads, 1, 16);
    const std::string ort_path = JoinPath(runtime_dir, "onnxruntime.dll");
    const std::string model_path = JoinPath(runtime_dir, "mortal.onnx");

    auto release_ort_only = [&]() {
        if (runtime_->ort) {
            if (runtime_->mem_info) {
                runtime_->ort->ReleaseMemoryInfo(runtime_->mem_info);
                runtime_->mem_info = nullptr;
            }
            if (runtime_->session) {
                runtime_->ort->ReleaseSession(runtime_->session);
                runtime_->session = nullptr;
            }
            if (runtime_->session_opts) {
                runtime_->ort->ReleaseSessionOptions(runtime_->session_opts);
                runtime_->session_opts = nullptr;
            }
            if (runtime_->env) {
                runtime_->ort->ReleaseEnv(runtime_->env);
                runtime_->env = nullptr;
            }
        }
        runtime_->ort = nullptr;
        runtime_->obs_buf.clear();
        if (runtime_->ort_dll) {
            FreeLibrary(runtime_->ort_dll);
            runtime_->ort_dll = nullptr;
        }
        ready_.store(false, std::memory_order_release);
    };

    auto fail_ort = [&](const std::string& ort_err) -> bool {
        release_ort_only();
        if (sp_ready_.load(std::memory_order_acquire)) {
            out_status = "Ready (SP only — " + ort_err + ")";
            return true;
        }
        out_status = ort_err;
        return false;
    };

    runtime_->ort_dll = LoadLibraryA(ort_path.c_str());
    if (!runtime_->ort_dll) {
        return fail_ort("Missing onnxruntime.dll");
    }

    OrtGetApiBaseFn get_api_base = nullptr;
    if (!LoadProc(runtime_->ort_dll, "OrtGetApiBase", get_api_base) || !get_api_base) {
        return fail_ort("Missing OrtGetApiBase export");
    }

    const OrtApiBase* api_base = get_api_base();
    if (!api_base) {
        return fail_ort("OrtGetApiBase returned null");
    }

    runtime_->ort = api_base->GetApi(ORT_API_VERSION);
    if (!runtime_->ort) {
        return fail_ort("ONNX Runtime API version mismatch");
    }

    const OrtApi* ort = runtime_->ort;
    OrtStatus* st = ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "MortalEngine", &runtime_->env);
    if (st) {
        return fail_ort("CreateEnv: " + ConsumeOrtStatus(ort, st));
    }

    st = ort->CreateSessionOptions(&runtime_->session_opts);
    if (st) {
        return fail_ort("CreateSessionOptions: " + ConsumeOrtStatus(ort, st));
    }

    st = ort->SetIntraOpNumThreads(runtime_->session_opts, threads);
    if (st) {
        return fail_ort("SetIntraOpNumThreads: " + ConsumeOrtStatus(ort, st));
    }

    st = ort->SetInterOpNumThreads(runtime_->session_opts, 1);
    if (st) {
        return fail_ort("SetInterOpNumThreads: " + ConsumeOrtStatus(ort, st));
    }

    st = ort->SetSessionGraphOptimizationLevel(runtime_->session_opts, ORT_ENABLE_ALL);
    if (st) {
        return fail_ort("SetGraphOptLevel: " + ConsumeOrtStatus(ort, st));
    }

    const std::wstring wide_model = Utf8ToWide(model_path);
    if (wide_model.empty()) {
        return fail_ort("Invalid model path");
    }

    st = ort->CreateSession(runtime_->env, wide_model.c_str(), runtime_->session_opts, &runtime_->session);
    if (st) {
        return fail_ort("CreateSession: " + ConsumeOrtStatus(ort, st));
    }

    st = ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &runtime_->mem_info);
    if (st) {
        return fail_ort("CreateCpuMemoryInfo: " + ConsumeOrtStatus(ort, st));
    }

    runtime_->obs_buf.assign(kObsLen, 0.0f);
    ready_.store(true, std::memory_order_release);
    if (sp_ready_.load(std::memory_order_acquire)) {
        out_status = "Ready (Mortal-S42 + SP, " + std::to_string(threads) + "T)";
    } else {
        out_status = "Ready (Mortal-S42, " + std::to_string(threads) + "T)";
    }
    return true;
}

void MortalEngine::DestroyRuntimeLocked() {
    ready_.store(false, std::memory_order_release);
    bridge_ready_.store(false, std::memory_order_release);
    sp_ready_.store(false, std::memory_order_release);

    if (runtime_) {
        if (runtime_->handle && runtime_->bridge.destroy) {
            runtime_->bridge.destroy(runtime_->handle);
        }
        runtime_->handle = nullptr;
        runtime_->handle_player_id = -1;
        runtime_->state_ok = false;

        if (runtime_->ort) {
            if (runtime_->mem_info) {
                runtime_->ort->ReleaseMemoryInfo(runtime_->mem_info);
                runtime_->mem_info = nullptr;
            }
            if (runtime_->session) {
                runtime_->ort->ReleaseSession(runtime_->session);
                runtime_->session = nullptr;
            }
            if (runtime_->session_opts) {
                runtime_->ort->ReleaseSessionOptions(runtime_->session_opts);
                runtime_->session_opts = nullptr;
            }
            if (runtime_->env) {
                runtime_->ort->ReleaseEnv(runtime_->env);
                runtime_->env = nullptr;
            }
        }
        runtime_->ort = nullptr;
        runtime_->bridge = {};
        runtime_->obs_buf.clear();

        if (runtime_->ort_dll) {
            FreeLibrary(runtime_->ort_dll);
            runtime_->ort_dll = nullptr;
        }
        if (runtime_->bridge_dll) {
            FreeLibrary(runtime_->bridge_dll);
            runtime_->bridge_dll = nullptr;
        }
    }
}

bool MortalEngine::InitSync(const std::string& runtime_dir, int num_threads, std::string& out_status) {
    Shutdown();
    std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
    const bool ok = InitRuntimeLocked(runtime_dir, num_threads, out_status);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = out_status;
    }
    return ok;
}

bool MortalEngine::InitBridgeOnlySync(const std::string& runtime_dir, std::string& out_status) {
    Shutdown();
    std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
    const bool ok = InitBridgeOnlyLocked(runtime_dir, out_status);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = out_status;
    }
    return ok;
}

void MortalEngine::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_requested_ = true;
        init_pending_ = false;
        pending_syncs_.clear();
        has_pending_eval_ = false;
        has_result_ = false;
        result_used_sp_ = false;
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    {
        std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
        DestroyRuntimeLocked();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_requested_ = false;
        status_ = "Shutdown";
    }
}

bool MortalEngine::IsReady() const {
    return ready_.load(std::memory_order_acquire);
}

bool MortalEngine::IsBridgeReady() const {
    return bridge_ready_.load(std::memory_order_acquire);
}

bool MortalEngine::IsSpReady() const {
    return sp_ready_.load(std::memory_order_acquire);
}

std::string MortalEngine::GetStatus() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void MortalEngine::ApplySyncLocked(const PendingSync& sync, std::string& out_note) {
    if (!ready_.load(std::memory_order_acquire) || !runtime_->bridge.IsComplete()) {
        return;
    }

    if (sync.round_reset || !runtime_->handle || runtime_->handle_player_id != sync.player_id) {
        if (runtime_->handle) {
            runtime_->bridge.destroy(runtime_->handle);
            runtime_->handle = nullptr;
        }
        const uint8_t pid = static_cast<uint8_t>(std::clamp(sync.player_id, 0, 3));
        runtime_->handle = runtime_->bridge.create(pid);
        runtime_->handle_player_id = static_cast<int>(pid);
        runtime_->state_ok = (runtime_->handle != nullptr);
    }

    if (!sync.synced) {
        runtime_->state_ok = false;
        if (out_note.empty()) {
            out_note = "MJAI not synced";
        }
        return;
    }

    if (!runtime_->handle || !runtime_->state_ok) {
        return;
    }

    char err_buf[kErrBufCap]{};
    for (const auto& ev : sync.events) {
        err_buf[0] = '\0';
        const int32_t rc = runtime_->bridge.update(runtime_->handle, ev.c_str(), err_buf, sizeof(err_buf));
        if (rc != 0) {
            runtime_->state_ok = false;
            out_note = std::string("mortal_state_update failed: ") + (err_buf[0] ? err_buf : "unknown error");
            return;
        }
    }
}

bool MortalEngine::EvaluateLocked(const GameState& state,
                                  const AdviceResult& baseline,
                                  AdviceResult& out_advice,
                                  double& out_latency_ms,
                                  std::string& out_note) {
    out_latency_ms = 0.0;
    if (!ready_.load(std::memory_order_acquire) || !runtime_->handle || !runtime_->state_ok) {
        if (out_note.empty()) {
            out_note = ready_.load(std::memory_order_acquire) ? "Mortal state desynced" : "Mortal not ready";
        }
        return false;
    }

    if (!baseline.valid || state.Human().turn_mode == 2 || baseline.primary_action == ActionKind::Wait) {
        return false;
    }

    if (state.min_han >= 2) {
        // Mortal-S42 is Tenhou 1-han min; leave out_note empty so no LogWarn fires.
        return false;
    }

    if (runtime_->bridge.can_act(runtime_->handle) == 0) {
        out_note = "Mortal state cannot act yet";
        return false;
    }

    const auto t0 = std::chrono::steady_clock::now();

    std::array<uint8_t, kNumActions> mask{};
    char err_buf[kErrBufCap]{};
    const int32_t enc_rc = runtime_->bridge.encode_v4(
        runtime_->handle,
        0,
        runtime_->obs_buf.data(),
        runtime_->obs_buf.size(),
        mask.data(),
        mask.size(),
        err_buf,
        sizeof(err_buf));
    if (enc_rc != 0) {
        out_note = std::string("encode_v4 failed: ") + (err_buf[0] ? err_buf : "unknown error");
        return false;
    }

    const auto& human = state.Human();
    const auto& hand = human.hand;
    const uint32_t acts = human.available_actions;
    const int mode = human.turn_mode;

    if ((baseline.primary_action == ActionKind::Tsumo || baseline.primary_action == ActionKind::Ron) &&
        mask[43] == 0) {
        out_note = "Mortal missed live win action";
        return false;
    }

    if (mode == 0) {
        mask[38] = mask[39] = mask[40] = mask[41] = mask[45] = 0;
        if ((acts & ActionMask::kRiichi) == 0) {
            mask[37] = 0;
        }
        if ((acts & ActionMask::kKan) == 0) {
            mask[42] = 0;
        }
        if ((acts & ActionMask::kTsumo) == 0) {
            mask[43] = 0;
        }
        if ((acts & ActionMask::kNineTerm) == 0) {
            mask[44] = 0;
        }
        for (int a = 0; a <= 36; ++a) {
            if (mask[static_cast<size_t>(a)] != 0) {
                const auto [t34, red] = ActionIndexToTile(a);
                if (FindHandIndexForTile(hand, t34, red) < 0) {
                    mask[static_cast<size_t>(a)] = 0;
                }
            }
        }
    } else if (mode == 1) {
        for (int a = 0; a <= 37; ++a) {
            mask[static_cast<size_t>(a)] = 0;
        }
        mask[44] = 0;
        if (acts != 0) {
            if ((acts & ActionMask::kChi) == 0) {
                mask[38] = mask[39] = mask[40] = 0;
            }
            if ((acts & ActionMask::kPon) == 0) {
                mask[41] = 0;
            }
            if ((acts & ActionMask::kKan) == 0) {
                mask[42] = 0;
            }
            if ((acts & ActionMask::kRon) == 0) {
                mask[43] = 0;
            }
            if ((acts & ActionMask::kPass) == 0) {
                mask[45] = 0;
            }
        }
    }

    if (!std::any_of(mask.begin(), mask.end(), [](uint8_t v) { return v != 0; })) {
        out_note = "Mortal mask mismatched live actions";
        return false;
    }

    std::array<float, kNumActions> q{};
    std::string run_err;
    if (!runtime_->RunInference(mask, q, run_err)) {
        out_note = run_err;
        return false;
    }

    const int best_action = ArgMaxMasked(q, mask);
    if (best_action < 0) {
        out_note = "No legal Mortal action";
        return false;
    }

    const auto probs = ComputeMaskedSoftmax(q, mask);
    const std::string best_pct = FormatPct(probs[static_cast<size_t>(best_action)]);

    out_advice = baseline;
    if (best_action >= 38) {
        out_advice.recommended_hand_index = -1;
        out_advice.cursor_delta = 0;
        out_advice.cursor_on_best = false;
    }

    if (best_action >= 0 && best_action <= 36) {
        const auto [tile34, is_red5] = ActionIndexToTile(best_action);
        const int matched_idx = FindHandIndexForTile(hand, tile34, is_red5);
        const bool actual_red5 =
            (matched_idx >= 0 && matched_idx < static_cast<int>(hand.size()))
                ? (state.red_dora_enabled && hand[static_cast<size_t>(matched_idx)].is_red5)
                : is_red5;
        out_advice.primary_action = ActionKind::Discard;
        out_advice.primary_title = std::string("DISCARD ") + Tile34ToShortName(tile34, actual_red5);
        out_advice.recommended_hand_index = matched_idx;
        out_advice.cursor_delta =
            (matched_idx >= 0 && state.hovered_hand_idx >= 0) ? (matched_idx - state.hovered_hand_idx) : 0;
        out_advice.cursor_on_best = (matched_idx >= 0 && state.hovered_hand_idx == matched_idx);

        RerankCandidatesByQ(out_advice.candidates, q, mask, probs, "Mortal ");
        if (!out_advice.candidates.empty()) {
            out_advice.primary_subtitle = out_advice.candidates.front().reason;
        } else {
            out_advice.primary_subtitle = "Mortal " + best_pct + "%";
        }
    } else if (best_action == 37) {
        // Riichi: clone handle, push reach event, encode v4, run 2nd ONNX pass to pick discard.
        HandleGuard clone_guard{&runtime_->bridge, runtime_->bridge.clone(runtime_->handle)};
        if (!clone_guard.handle) {
            out_note = "mortal_state_clone failed";
            return false;
        }
        const std::string reach_ev =
            std::string("{\"type\":\"reach\",\"actor\":") + std::to_string(state.human_seat) + "}";
        err_buf[0] = '\0';
        if (runtime_->bridge.update(clone_guard.handle, reach_ev.c_str(), err_buf, sizeof(err_buf)) != 0) {
            out_note = std::string("reach clone update failed: ") + (err_buf[0] ? err_buf : "unknown error");
            return false;
        }

        std::array<uint8_t, kNumActions> riichi_mask{};
        err_buf[0] = '\0';
        if (runtime_->bridge.encode_v4(
                clone_guard.handle,
                0,
                runtime_->obs_buf.data(),
                runtime_->obs_buf.size(),
                riichi_mask.data(),
                riichi_mask.size(),
                err_buf,
                sizeof(err_buf)) != 0) {
            out_note = std::string("reach encode_v4 failed: ") + (err_buf[0] ? err_buf : "unknown error");
            return false;
        }

        std::array<float, kNumActions> riichi_q{};
        if (!runtime_->RunInference(riichi_mask, riichi_q, run_err)) {
            out_note = "reach " + run_err;
            return false;
        }

        const int best_discard = ArgMaxMasked(riichi_q, riichi_mask, 0, 37);
        if (best_discard < 0) {
            out_note = "No legal Riichi discard";
            return false;
        }

        const auto riichi_probs = ComputeMaskedSoftmax(riichi_q, riichi_mask, 0, 37);
        const auto [tile34, is_red5] = ActionIndexToTile(best_discard);
        const int matched_idx = FindHandIndexForTile(hand, tile34, is_red5);
        const bool actual_red5 =
            (matched_idx >= 0 && matched_idx < static_cast<int>(hand.size()))
                ? (state.red_dora_enabled && hand[static_cast<size_t>(matched_idx)].is_red5)
                : is_red5;

        out_advice.primary_action = ActionKind::RiichiDiscard;
        out_advice.primary_title = std::string("DECLARE RIICHI + DISCARD ") + Tile34ToShortName(tile34, actual_red5);
        out_advice.recommended_hand_index = matched_idx;
        out_advice.cursor_delta =
            (matched_idx >= 0 && state.hovered_hand_idx >= 0) ? (matched_idx - state.hovered_hand_idx) : 0;
        out_advice.cursor_on_best = (matched_idx >= 0 && state.hovered_hand_idx == matched_idx);

        RerankCandidatesByQ(out_advice.candidates, riichi_q, riichi_mask, riichi_probs, "Riichi ");
        if (!out_advice.candidates.empty()) {
            out_advice.candidates.front().recommend_riichi = true;
            std::string top_reason = out_advice.candidates.front().reason;
            const size_t sep = top_reason.find(" | ");
            if (sep != std::string::npos) {
                top_reason = top_reason.substr(sep + 3);
            }
            out_advice.primary_subtitle = "Mortal Riichi " + best_pct + "% | " + top_reason;
        } else {
            out_advice.primary_subtitle = "Mortal Riichi " + best_pct + "%";
        }
    } else if (best_action == 38 || best_action == 39 || best_action == 40) {
        ClearRecommended(out_advice.call_options);
        const int d = state.last_discard.tile34;
        std::string label = "CALL CHI";
        bool found = false;
        for (auto& opt : out_advice.call_options) {
            if (MatchChiConsume(opt, d, best_action)) {
                opt.recommended = true;
                label = opt.label;
                found = true;
                break;
            }
        }
        if (!found) {
            for (auto& opt : out_advice.call_options) {
                if (opt.action_mask == ActionMask::kChi) {
                    opt.recommended = true;
                    label = opt.label;
                    break;
                }
            }
        }
        out_advice.primary_action = ActionKind::Chi;
        out_advice.primary_title = label;
        out_advice.primary_subtitle = "Mortal AI (" + best_pct + "%)";
    } else if (best_action == 41) {
        ClearRecommended(out_advice.call_options);
        std::string label = "CALL PON";
        for (auto& opt : out_advice.call_options) {
            if (opt.action_mask == ActionMask::kPon) {
                opt.recommended = true;
                label = opt.label;
                break;
            }
        }
        out_advice.primary_action = ActionKind::Pon;
        out_advice.primary_title = label;
        out_advice.primary_subtitle = "Mortal AI (" + best_pct + "%)";
    } else if (best_action == 42) {
        ClearRecommended(out_advice.call_options);
        std::string label = "CALL KAN";
        if (state.Human().turn_mode == 1) {
            for (auto& opt : out_advice.call_options) {
                if (opt.action_mask == ActionMask::kKan) {
                    opt.recommended = true;
                    label = opt.label;
                    break;
                }
            }
        } else {
            MortalCans cans{};
            int chosen_tile34 = -1;
            if (runtime_->bridge.get_cans(runtime_->handle, &cans) == 0 && cans.num_kan_candidates > 0) {
                std::vector<uint8_t> kan_tiles(std::max<size_t>(cans.num_kan_candidates, 4), 0);
                const int32_t count = runtime_->bridge.get_kan_tiles(
                    runtime_->handle, kan_tiles.data(), kan_tiles.size());
                if (cans.num_kan_candidates > 1) {
                    std::array<uint8_t, kNumActions> kan_mask{};
                    err_buf[0] = '\0';
                    if (runtime_->bridge.encode_v4(
                            runtime_->handle,
                            1,
                            runtime_->obs_buf.data(),
                            runtime_->obs_buf.size(),
                            kan_mask.data(),
                            kan_mask.size(),
                            err_buf,
                            sizeof(err_buf)) == 0) {
                        std::array<float, kNumActions> kan_q{};
                        std::string kan_err;
                        if (runtime_->RunInference(kan_mask, kan_q, kan_err)) {
                            const int best_kan = ArgMaxMasked(kan_q, kan_mask, 0, 34);
                            if (best_kan >= 0) {
                                chosen_tile34 = best_kan;
                            }
                        }
                    }
                }
                if (chosen_tile34 < 0 && count > 0) {
                    chosen_tile34 = static_cast<int>(kan_tiles[0]);
                }
            }

            bool found = false;
            if (chosen_tile34 >= 0) {
                for (auto& opt : out_advice.call_options) {
                    if (opt.action_mask == ActionMask::kKan &&
                        std::find(opt.consume_hand_tiles34.begin(),
                                  opt.consume_hand_tiles34.end(),
                                  chosen_tile34) != opt.consume_hand_tiles34.end()) {
                        opt.recommended = true;
                        label = opt.label;
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                for (auto& opt : out_advice.call_options) {
                    if (opt.action_mask == ActionMask::kKan) {
                        opt.recommended = true;
                        label = opt.label;
                        break;
                    }
                }
            }
        }
        out_advice.primary_action = ActionKind::Kan;
        out_advice.primary_title = label;
        out_advice.primary_subtitle = "Mortal AI (" + best_pct + "%)";
    } else if (best_action == 43) {
        ClearRecommended(out_advice.call_options);
        if (state.Human().turn_mode == 0) {
            out_advice.primary_action = ActionKind::Tsumo;
            out_advice.primary_title = "CALL TSUMO!";
            for (auto& opt : out_advice.call_options) {
                if (opt.action_mask == ActionMask::kTsumo) {
                    opt.recommended = true;
                    break;
                }
            }
        } else {
            out_advice.primary_action = ActionKind::Ron;
            out_advice.primary_title = "CALL RON!";
            for (auto& opt : out_advice.call_options) {
                if (opt.action_mask == ActionMask::kRon) {
                    opt.recommended = true;
                    break;
                }
            }
        }
        out_advice.is_warning = false;
        out_advice.primary_subtitle = "Mortal AI (" + best_pct + "%) | " + baseline.primary_subtitle;
    } else if (best_action == 44) {
        ClearRecommended(out_advice.call_options);
        for (auto& opt : out_advice.call_options) {
            if (opt.action_mask == ActionMask::kNineTerm) {
                opt.recommended = true;
                break;
            }
        }
        out_advice.primary_action = ActionKind::NineTerminalDraw;
        out_advice.primary_title = "9-TERMINAL DRAW";
        out_advice.primary_subtitle = "Mortal AI (" + best_pct + "%)";
    } else if (best_action == 45) {
        ClearRecommended(out_advice.call_options);
        for (auto& opt : out_advice.call_options) {
            if (opt.action_mask == ActionMask::kPass) {
                opt.recommended = true;
                break;
            }
        }
        out_advice.primary_action = ActionKind::Pass;
        out_advice.primary_title = "PASS";
        out_advice.primary_subtitle = "Mortal AI (" + best_pct + "%)";
    }

    const auto t1 = std::chrono::steady_clock::now();
    out_latency_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    out_advice.goal_note = "Mortal-S42 AI (" + std::to_string(static_cast<int>(std::round(out_latency_ms))) + " ms)";
    return true;
}

bool MortalEngine::EvaluateSpGoalLocked(const GameState& state,
                                        const AdviceResult& baseline,
                                        AdviceResult& out_advice,
                                        double& out_latency_ms,
                                        std::string& out_note,
                                        float& out_best_prob,
                                        bool& out_guard_blocked,
                                        bool& out_sp_usable) {
    out_latency_ms = 0.0;
    out_best_prob = -1.0f;
    out_guard_blocked = false;
    out_sp_usable = false;

    if (!sp_ready_.load(std::memory_order_acquire) || !runtime_->bridge.sp_evaluate) {
        if (out_note.empty()) {
            out_note = "SP solver not ready";
        }
        return false;
    }

    const auto& human = state.Human();
    const ObjectiveMode goal = baseline.effective_goal;

    const float min_usable_prob = (goal == ObjectiveMode::FullStraight) ? 1e-5f : 0.001f;

    // Guards: never override winning calls, warnings, locked riichi, or active Betaori folds.
    const bool is_non_goal_tsumo_skip =
        (human.turn_mode == 0) &&
        ((human.available_actions & ActionMask::kTsumo) != 0) &&
        baseline.is_warning;
    if (!is_non_goal_tsumo_skip &&
        (baseline.primary_action == ActionKind::Tsumo ||
         baseline.primary_action == ActionKind::Ron ||
         baseline.is_warning)) {
        out_guard_blocked = true;
        return false;
    }
    if (human.turn_mode == 0 &&
        (human.IsRiichi() || baseline.primary_subtitle.rfind("Fold vs Riichi", 0) == 0)) {
        out_guard_blocked = true;
        return false;
    }

    const auto t0 = std::chrono::steady_clock::now();
    const auto counts = BuildCounts34(human.hand);
    const auto visible = ComputeVisibleCounts(state);
    const auto dora_table = ComputeDoraTable(state.dora_indicators);
    const auto red_info = CollectSpRedDoraInfo(state, visible, dora_table);
    const std::string gshort = ObjectiveModeShortName(goal);
    const std::string gname = ObjectiveModeName(goal);

    if (human.turn_mode == 0) {
        const bool can_riichi =
            human.IsClosed() &&
            !human.IsRiichi() &&
            !human.IsDeclaringRiichi() &&
            human.score >= 1000 &&
            state.wall_remaining >= 4 &&
            (human.available_actions == 0 || (human.available_actions & ActionMask::kRiichi) != 0);

        const MortalSpRequest req = BuildSpRequest(
            state,
            counts,
            human.melds,
            visible,
            red_info.akas_in_hand,
            red_info.akas_seen,
            red_info.TotalFuuroDoras(),
            1,
            can_riichi ? 1 : 0,
            goal,
            -1);

        MortalSpResult res{};
        char err_buf[kErrBufCap]{};
        const int32_t rc = runtime_->bridge.sp_evaluate(&req, &res, err_buf, sizeof(err_buf));
        if (rc != 0) {
            out_note = std::string("mortal_sp_evaluate failed: ") + (err_buf[0] ? err_buf : "unknown error");
            return false;
        }

        out_sp_usable = (res.usable != 0);
        const uint32_t n = std::min<uint32_t>(res.count, 14);
        float max_goal_prob = 0.0f;
        for (uint32_t i = 0; i < n; ++i) {
            max_goal_prob = std::max(max_goal_prob, res.candidates[i].goal_prob);
        }
        out_best_prob = out_sp_usable ? max_goal_prob : 0.0f;

        if (!out_sp_usable || n == 0 || out_best_prob < min_usable_prob) {
            return false;
        }

        out_advice = baseline;
        if (out_advice.candidates.empty()) {
            return false;
        }

        struct RankedCand {
            DiscardCandidate cand;
            bool has_sp = false;
            MortalSpCandidate sp{};
            double rank_score = -1e9;
            double base_utility = 0.0;
        };

        std::vector<RankedCand> ranked;
        ranked.reserve(out_advice.candidates.size());
        for (const auto& c : out_advice.candidates) {
            RankedCand item{};
            item.cand = c;
            item.base_utility = c.utility_score;
            const int sp_idx = FindMatchingSpCandidate(c, res);
            if (sp_idx >= 0) {
                item.has_sp = true;
                item.sp = res.candidates[sp_idx];
                double safety_mult = 1.0;
                if (baseline.any_riichi_opponent) {
                    const double max_drop =
                        (goal == ObjectiveMode::FullStraight && baseline.requested_goal == ObjectiveMode::FullStraight)
                            ? 0.02
                            : 0.15;
                    safety_mult = 1.0 - max_drop * (static_cast<double>(100 - item.cand.safety.score) / 100.0);
                }
                item.rank_score = static_cast<double>(item.sp.goal_prob) * safety_mult;
                item.cand.reason = "SP " + FormatPct(item.sp.goal_prob) + "% | " + item.cand.reason;
                item.cand.utility_score = item.rank_score;
            } else {
                item.rank_score = -1e9;
                item.cand.utility_score = -1e9;
            }
            if (human.IsDeclaringRiichi() && item.cand.shanten.overall > 0) {
                item.rank_score = -1e9;
                item.cand.utility_score = -1e9;
                item.cand.recommend_riichi = false;
            }
            ranked.push_back(std::move(item));
        }

        std::stable_sort(ranked.begin(), ranked.end(),
                         [](const RankedCand& a, const RankedCand& b) {
                             if (a.rank_score != b.rank_score) return a.rank_score > b.rank_score;
                             const float aw = a.has_sp ? a.sp.win_prob : 0.0f;
                             const float bw = b.has_sp ? b.sp.win_prob : 0.0f;
                             if (aw != bw) return aw > bw;
                             const float at = a.has_sp ? a.sp.tenpai_prob : 0.0f;
                             const float bt = b.has_sp ? b.sp.tenpai_prob : 0.0f;
                             if (at != bt) return at > bt;
                             return a.base_utility > b.base_utility;
                         });

        out_advice.candidates.clear();
        out_advice.candidates.reserve(ranked.size());
        for (auto& item : ranked) {
            out_advice.candidates.push_back(std::move(item.cand));
        }

        auto& best = out_advice.candidates.front();
        const bool best_has_sp = ranked.front().has_sp;
        const MortalSpCandidate best_sp = ranked.front().sp;

        const bool want_riichi =
            !human.IsDeclaringRiichi() &&
            can_riichi &&
            best_has_sp &&
            best.shanten.overall == 0 &&
            !best.tenpai.is_furiten &&
            best.tenpai.total_live_waits > 0 &&
            best_sp.recommend_riichi != 0 &&
            (goal != ObjectiveMode::FullStraight || best.tenpai.has_ittsu_wait);

        best.recommend_riichi = want_riichi;
        out_advice.recommended_hand_index = best.hand_index;
        out_advice.cursor_delta =
            (best.hand_index >= 0 && state.hovered_hand_idx >= 0) ? (best.hand_index - state.hovered_hand_idx) : 0;
        out_advice.cursor_on_best = (best.hand_index >= 0 && state.hovered_hand_idx == best.hand_index);

        const std::string tile_name = Tile34ToShortName(best.tile.tile34, best.tile.is_red5);
        if (want_riichi) {
            out_advice.primary_action = ActionKind::RiichiDiscard;
            out_advice.primary_title = is_non_goal_tsumo_skip
                ? ("SKIP TSUMO - DECLARE RIICHI + DISCARD " + tile_name)
                : ("DECLARE RIICHI + DISCARD " + tile_name);
        } else {
            out_advice.primary_action = ActionKind::Discard;
            out_advice.primary_title = is_non_goal_tsumo_skip
                ? ("SKIP TSUMO - DISCARD " + tile_name)
                : ("DISCARD " + tile_name);
        }

        const std::string base_reason = ExtractReasonBody(best.reason);
        if (best_has_sp &&
            best.shanten.overall == 0 &&
            can_riichi &&
            !want_riichi &&
            best_sp.goal_prob_dama_hold > best_sp.goal_prob_riichi_now) {
            out_advice.primary_subtitle =
                "SP Hold Dama " + FormatPct(best_sp.goal_prob_dama_hold) +
                "% vs " + FormatPct(best_sp.goal_prob_riichi_now) + "% now | " + base_reason;
        } else if (want_riichi) {
            out_advice.primary_subtitle =
                "SP Riichi " + gshort + " " + FormatPct(best_sp.goal_prob) + "% | " + base_reason;
        } else if (best_has_sp) {
            out_advice.primary_subtitle =
                "SP " + gshort + " " + FormatPct(best_sp.goal_prob) +
                "% (tenpai " + FormatPct(best_sp.tenpai_prob) + "%) | " + base_reason;
        }
        if (is_non_goal_tsumo_skip) {
            out_advice.is_warning = true;
            out_advice.primary_subtitle = "Skip non-goal Tsumo! | " + out_advice.primary_subtitle;
        }

        if (best.shanten.overall == 0) {
            out_advice.active_tenpai = best.tenpai;
        }

        const auto t1 = std::chrono::steady_clock::now();
        out_latency_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const std::string ms_str = std::to_string(static_cast<int>(std::round(out_latency_ms)));
        const std::string best_pct = FormatPct(best_has_sp ? best_sp.goal_prob : out_best_prob);
        if (goal == ObjectiveMode::FullStraight && !baseline.goal_note.empty()) {
            out_advice.goal_note = baseline.goal_note + " | SP " + best_pct + "% (" + ms_str + " ms)";
        } else {
            out_advice.goal_note = "SP " + gname + " DP (" + best_pct + "%, " + ms_str + " ms)";
        }
        return true;
    }

    if (human.turn_mode == 1) {
        // Breaking closed hand breaks Riichi+Ippatsu; keep baseline PASS without pivoting.
        if (goal == ObjectiveMode::RiichiIppatsu) {
            out_guard_blocked = true;
            return false;
        }

        bool has_chi_or_pon = false;
        for (const auto& opt : baseline.call_options) {
            if (opt.action_mask == ActionMask::kChi || opt.action_mask == ActionMask::kPon) {
                has_chi_or_pon = true;
                break;
            }
        }
        if (!has_chi_or_pon) {
            out_guard_blocked = true;
            return false;
        }

        const bool pass_can_riichi =
            human.IsClosed() && human.score >= 1000 && state.wall_remaining >= 4;
        const MortalSpRequest pass_req = BuildSpRequest(
            state,
            counts,
            human.melds,
            visible,
            red_info.akas_in_hand,
            red_info.akas_seen,
            red_info.TotalFuuroDoras(),
            0,
            pass_can_riichi ? 1 : 0,
            goal,
            -1);

        MortalSpResult pass_res{};
        char err_buf[kErrBufCap]{};
        const int32_t pass_rc = runtime_->bridge.sp_evaluate(&pass_req, &pass_res, err_buf, sizeof(err_buf));
        if (pass_rc != 0) {
            out_note = std::string("mortal_sp_evaluate(pass) failed: ") + (err_buf[0] ? err_buf : "unknown error");
            return false;
        }

        bool any_usable = (pass_res.usable != 0);
        const float p_pass = (pass_res.usable != 0 && pass_res.count > 0)
            ? pass_res.candidates[0].goal_prob
            : 0.0f;

        out_advice = baseline;
        int best_call_idx = -1;
        float best_p_call = 0.0f;
        bool best_call_is_aligned_ittsu = false;
        int best_call_shanten = 99;
        bool best_call_is_yakuhai_pon = false;

        const int disc_t34 = state.last_discard.tile34;
        if (!IsValidTile34(disc_t34)) {
            out_guard_blocked = true;
            return false;
        }

        const auto is_aligned_ittsu_chi = [disc_t34](const CallAdvice& opt) {
            if (opt.action_mask != ActionMask::kChi ||
                opt.consume_hand_tiles34.size() != 2 ||
                !IsSuitTile(disc_t34)) {
                return false;
            }
            const int lo = std::min({opt.consume_hand_tiles34[0], opt.consume_hand_tiles34[1], disc_t34});
            const int r = lo % 9;
            return r == 0 || r == 3 || r == 6;
        };
        const auto is_yakuhai_pon = [disc_t34, &state, &human](const CallAdvice& opt) {
            if (opt.action_mask != ActionMask::kPon) {
                return false;
            }
            return disc_t34 >= 31 ||
                   disc_t34 == 27 + state.round_wind ||
                   disc_t34 == 27 + human.seat_wind;
        };
        const int pass_shanten = (pass_res.usable != 0) ? static_cast<int>(pass_res.cur_shanten) : 4;

        for (size_t i = 0; i < out_advice.call_options.size(); ++i) {
            const auto& opt = out_advice.call_options[i];
            if (opt.action_mask != ActionMask::kChi && opt.action_mask != ActionMask::kPon) {
                continue;
            }
            if (baseline.any_riichi_opponent && opt.shanten_after >= 2 &&
                !(goal == ObjectiveMode::FullStraight && baseline.requested_goal == ObjectiveMode::FullStraight)) {
                continue;
            }
            if (opt.consume_hand_tiles34.size() != 2) {
                continue;
            }

            auto after_counts = counts;
            auto after_melds = human.melds;
            auto after_hand_red = red_info.hand_red_count;
            auto after_akas_in_hand = red_info.akas_in_hand;
            int after_meld_doras = red_info.meld_doras;

            bool valid_consume = true;
            for (const int ct : opt.consume_hand_tiles34) {
                if (!IsValidTile34(ct) || after_counts[static_cast<size_t>(ct)] <= 0) {
                    valid_consume = false;
                    break;
                }
                after_counts[static_cast<size_t>(ct)] -= 1;
                after_meld_doras += dora_table[static_cast<size_t>(ct)];
                const int s = Red5SuitForTile34(ct);
                if (state.red_dora_enabled && s >= 0) {
                    const size_t su = static_cast<size_t>(s);
                    if (after_counts[static_cast<size_t>(ct)] < after_hand_red[su]) {
                        after_hand_red[su] -= 1;
                        after_meld_doras += 1;
                        after_akas_in_hand[su] = (after_hand_red[su] >= 1) ? 1 : 0;
                    }
                }
            }
            if (!valid_consume) {
                continue;
            }

            after_meld_doras += dora_table[static_cast<size_t>(disc_t34)];
            if (state.red_dora_enabled && state.last_discard.is_red5) {
                after_meld_doras += 1;
            }

            int extra_hand_red = 0;
            for (size_t s = 0; s < 3; ++s) {
                if (after_hand_red[s] > 1) {
                    extra_hand_red += after_hand_red[s] - 1;
                }
            }

            Meld m{};
            m.is_open = true;
            if (opt.action_mask == ActionMask::kChi) {
                m.type = MeldType::Chi;
                m.base_tile34 = std::min({opt.consume_hand_tiles34[0], opt.consume_hand_tiles34[1], disc_t34});
            } else {
                m.type = MeldType::Pon;
                m.base_tile34 = disc_t34;
            }
            after_melds.push_back(std::move(m));

            const MortalSpRequest call_req = BuildSpRequest(
                state,
                after_counts,
                after_melds,
                visible,
                after_akas_in_hand,
                red_info.akas_seen,
                after_meld_doras + extra_hand_red,
                1,
                0,
                goal,
                -1);

            MortalSpResult call_res{};
            err_buf[0] = '\0';
            const int32_t call_rc = runtime_->bridge.sp_evaluate(&call_req, &call_res, err_buf, sizeof(err_buf));
            if (call_rc != 0) {
                continue;
            }

            if (call_res.usable != 0) {
                any_usable = true;
                const bool call_is_aligned = is_aligned_ittsu_chi(opt);
                const bool call_is_yakuhai = is_yakuhai_pon(opt);
                if (goal == ObjectiveMode::FullStraight &&
                    human.IsClosed() &&
                    opt.action_mask == ActionMask::kPon &&
                    !call_is_yakuhai &&
                    call_res.cur_shanten >= 3 &&
                    state.wall_remaining > 45) {
                    continue;
                }
                const uint32_t cn = std::min<uint32_t>(call_res.count, 14);
                float max_call_p = 0.0f;
                for (uint32_t j = 0; j < cn; ++j) {
                    max_call_p = std::max(max_call_p, call_res.candidates[j].goal_prob);
                }
                if (best_call_idx < 0 || max_call_p > best_p_call) {
                    best_p_call = max_call_p;
                    best_call_idx = static_cast<int>(i);
                    best_call_is_aligned_ittsu = call_is_aligned;
                    best_call_shanten = static_cast<int>(call_res.cur_shanten);
                    best_call_is_yakuhai_pon = call_is_yakuhai;
                }
            }
        }

        out_sp_usable = any_usable;
        out_best_prob = any_usable ? std::max(p_pass, best_p_call) : 0.0f;
        if (!any_usable || out_best_prob < min_usable_prob) {
            return false;
        }

        bool take_call = false;
        if (best_call_idx >= 0) {
            if (goal == ObjectiveMode::FullStraight) {
                const bool shanten_improved = (best_call_shanten < pass_shanten);
                if (best_call_is_aligned_ittsu && shanten_improved) {
                    if (!human.IsClosed()) {
                        // Already open: zero Menzen/Riichi cost, take any aligned Ittsu Chi that helps!
                        take_call = (best_p_call > 0.0f && best_p_call >= p_pass);
                    } else {
                        take_call = (best_p_call > p_pass * 1.05f && best_p_call >= 0.002f);
                    }
                } else {
                    const bool early_closed_ok =
                        !human.IsClosed() || best_call_is_yakuhai_pon ||
                        best_call_shanten <= 2 || state.wall_remaining <= 45;
                    take_call = early_closed_ok && shanten_improved &&
                                (best_p_call > p_pass * 1.15f) && (best_p_call >= 0.01f);
                }
            } else {
                take_call = (best_p_call > p_pass * 1.15f) && (best_p_call >= 0.03f);
            }
        }
        ClearRecommended(out_advice.call_options);
        if (take_call) {
            auto& chosen = out_advice.call_options[static_cast<size_t>(best_call_idx)];
            chosen.recommended = true;
            out_advice.primary_action = (chosen.action_mask == ActionMask::kChi) ? ActionKind::Chi : ActionKind::Pon;
            out_advice.primary_title = chosen.label;
            out_advice.primary_subtitle =
                "SP " + gshort + " " + FormatPct(best_p_call) + "% vs " + FormatPct(p_pass) + "% pass";
        } else {
            for (auto& opt : out_advice.call_options) {
                if (opt.action_mask == ActionMask::kPass) {
                    opt.recommended = true;
                    break;
                }
            }
            out_advice.primary_action = ActionKind::Pass;
            out_advice.primary_title = "PASS";
            if (human.IsClosed()) {
                out_advice.primary_subtitle =
                    "SP Keep closed (" + FormatPct(p_pass) + "% vs " + FormatPct(best_p_call) + "% open)";
            } else {
                out_advice.primary_subtitle =
                    "SP Pass (" + FormatPct(p_pass) + "% vs " + FormatPct(best_p_call) + "% call)";
            }
        }

        const auto t1 = std::chrono::steady_clock::now();
        out_latency_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const std::string ms_str = std::to_string(static_cast<int>(std::round(out_latency_ms)));
        const std::string best_pct = FormatPct(out_best_prob);
        if (goal == ObjectiveMode::FullStraight && !baseline.goal_note.empty()) {
            out_advice.goal_note = baseline.goal_note + " | SP " + best_pct + "% (" + ms_str + " ms)";
        } else {
            out_advice.goal_note = "SP " + gname + " DP (" + best_pct + "%, " + ms_str + " ms)";
        }
        return true;
    }

    return false;
}

bool MortalEngine::EvaluateUnifiedLocked(const GameState& state,
                                         const AdviceResult& baseline,
                                         const CompletionFlags& completion,
                                         bool use_mortal_ai,
                                         bool use_sp_goal_solver,
                                         AdviceResult& out_advice,
                                         double& out_latency_ms,
                                         std::string& out_note,
                                         bool& out_used_sp) {
    out_used_sp = false;
    out_latency_ms = 0.0;
    if (!baseline.valid || state.Human().turn_mode == 2 || baseline.primary_action == ActionKind::Wait) {
        return false;
    }

    if (baseline.effective_goal == ObjectiveMode::WinFast) {
        if (use_mortal_ai && ready_.load(std::memory_order_acquire)) {
            return EvaluateLocked(state, baseline, out_advice, out_latency_ms, out_note);
        }
        return false;
    }

    if (!use_sp_goal_solver || !sp_ready_.load(std::memory_order_acquire)) {
        return false;
    }

    float best_prob = -1.0f;
    bool guard_blocked = false;
    bool sp_usable = false;
    const bool sp_ok = EvaluateSpGoalLocked(
        state, baseline, out_advice, out_latency_ms, out_note, best_prob, guard_blocked, sp_usable);

    if (guard_blocked) {
        return false;
    }

    const bool had_error = (!sp_ok && best_prob < 0.0f);
    if (!had_error && baseline.requested_goal == ObjectiveMode::Auto) {
        const float threshold = GoalAutoPivotThreshold(baseline.effective_goal);
        const bool should_pivot =
            (sp_usable && best_prob < threshold) ||
            (!sp_usable && best_prob == 0.0f && state.wall_remaining <= 28);
        if (should_pivot) {
            const std::string pct_str = FormatPct(std::max(0.0f, best_prob));
            const char* gshort = ObjectiveModeShortName(baseline.effective_goal);
            AdviceResult winfast_base = EvaluateGameState(state, ObjectiveMode::WinFast, completion);
            if (use_mortal_ai && ready_.load(std::memory_order_acquire) &&
                EvaluateLocked(state, winfast_base, out_advice, out_latency_ms, out_note)) {
                out_advice.effective_goal = ObjectiveMode::WinFast;
                out_advice.goal_note = std::string("Auto -> Mortal-S42 (") + gshort + " " + pct_str + "% < min)";
                out_used_sp = false;
                return true;
            }
            out_advice = std::move(winfast_base);
            out_advice.effective_goal = ObjectiveMode::WinFast;
            out_advice.goal_note = std::string("Auto -> Win Fast (") + gshort + " " + pct_str + "% < min)";
            out_used_sp = false;
            return true;
        }
    }

    if (sp_ok) {
        out_used_sp = true;
        return true;
    }
    return false;
}

bool MortalEngine::SyncAndEvaluate(const MjaiTracker::UpdateOutput& mjai_update,
                                   const GameState& state,
                                   const AdviceResult& baseline,
                                   AdviceResult& out_advice,
                                   double& out_latency_ms,
                                   std::string& out_note) {
    out_latency_ms = 0.0;
    out_note.clear();

    std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
    PendingSync sync;
    sync.round_reset = mjai_update.round_reset;
    sync.synced = mjai_update.synced;
    sync.player_id = mjai_update.player_id;
    sync.events = mjai_update.events;
    ApplySyncLocked(sync, out_note);

    if (!baseline.valid || state.Human().turn_mode == 2) {
        return false;
    }

    return EvaluateLocked(state, baseline, out_advice, out_latency_ms, out_note);
}

bool MortalEngine::EvaluateGoalSync(const MjaiTracker::UpdateOutput& mjai_update,
                                    const GameState& state,
                                    const AdviceResult& baseline,
                                    const CompletionFlags& completion,
                                    bool use_mortal_ai,
                                    bool use_sp_goal_solver,
                                    AdviceResult& out_advice,
                                    double& out_latency_ms,
                                    std::string& out_note,
                                    bool& out_used_sp) {
    out_latency_ms = 0.0;
    out_note.clear();
    out_used_sp = false;

    std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
    PendingSync sync;
    sync.round_reset = mjai_update.round_reset;
    sync.synced = mjai_update.synced;
    sync.player_id = mjai_update.player_id;
    sync.events = mjai_update.events;
    ApplySyncLocked(sync, out_note);

    return EvaluateUnifiedLocked(
        state, baseline, completion, use_mortal_ai, use_sp_goal_solver,
        out_advice, out_latency_ms, out_note, out_used_sp);
}

void MortalEngine::EnsureWorkerStartedLocked() {
    if (!worker_.joinable()) {
        stop_requested_ = false;
        worker_ = std::thread(&MortalEngine::WorkerLoop, this);
    }
}

void MortalEngine::StartAsyncInit(const std::string& runtime_dir, int num_threads) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_runtime_dir_ = runtime_dir;
        pending_num_threads_ = std::clamp(num_threads, 1, 16);
        init_pending_ = true;
        status_ = "Loading Mortal...";
        EnsureWorkerStartedLocked();
    }
    cv_.notify_one();
}

void MortalEngine::SubmitSyncOnly(const MjaiTracker::UpdateOutput& mjai_update) {
    if (!mjai_update.round_reset && mjai_update.events.empty() && mjai_update.synced) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        PendingSync sync;
        sync.round_reset = mjai_update.round_reset;
        sync.synced = mjai_update.synced;
        sync.player_id = mjai_update.player_id;
        sync.events = mjai_update.events;
        pending_syncs_.push_back(std::move(sync));
        EnsureWorkerStartedLocked();
    }
    cv_.notify_one();
}

void MortalEngine::SubmitEvaluation(uint64_t fingerprint,
                                    const MjaiTracker::UpdateOutput& mjai_update,
                                    const GameState& state,
                                    const AdviceResult& baseline,
                                    const CompletionFlags& completion,
                                    bool use_mortal_ai,
                                    bool use_sp_goal_solver) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (mjai_update.round_reset || !mjai_update.events.empty() || !mjai_update.synced) {
            PendingSync sync;
            sync.round_reset = mjai_update.round_reset;
            sync.synced = mjai_update.synced;
            sync.player_id = mjai_update.player_id;
            sync.events = mjai_update.events;
            pending_syncs_.push_back(std::move(sync));
        }

        has_pending_eval_ = true;
        pending_fp_ = fingerprint;
        pending_state_ = state;
        pending_baseline_ = baseline;
        pending_completion_ = completion;
        pending_use_mortal_ = use_mortal_ai;
        pending_use_sp_ = use_sp_goal_solver;
        EnsureWorkerStartedLocked();
    }
    cv_.notify_one();
}

bool MortalEngine::TryConsumeResult(uint64_t expected_fingerprint,
                                    AdviceResult& out_advice,
                                    double& out_latency_ms,
                                    std::string& out_note,
                                    bool* out_used_sp) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!has_result_ || result_fp_ != expected_fingerprint) {
        return false;
    }
    out_advice = std::move(result_advice_);
    out_latency_ms = result_ms_;
    out_note = std::move(result_note_);
    if (out_used_sp) {
        *out_used_sp = result_used_sp_;
    }
    has_result_ = false;
    return true;
}

void MortalEngine::WorkerLoop() {
    for (;;) {
        bool do_init = false;
        std::string init_dir;
        int init_threads = 4;

        std::vector<PendingSync> syncs_to_apply;

        bool do_eval = false;
        uint64_t eval_fp = 0;
        GameState eval_state{};
        AdviceResult eval_baseline{};
        CompletionFlags eval_completion{};
        bool eval_use_mortal = true;
        bool eval_use_sp = true;

        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() {
                return stop_requested_ || init_pending_ || !pending_syncs_.empty() || has_pending_eval_;
            });

            if (stop_requested_) {
                return;
            }

            if (init_pending_) {
                do_init = true;
                init_dir = pending_runtime_dir_;
                init_threads = pending_num_threads_;
                init_pending_ = false;
            } else if (!pending_syncs_.empty()) {
                syncs_to_apply.swap(pending_syncs_);
            } else if (has_pending_eval_) {
                do_eval = true;
                eval_fp = pending_fp_;
                eval_state = std::move(pending_state_);
                eval_baseline = std::move(pending_baseline_);
                eval_completion = pending_completion_;
                eval_use_mortal = pending_use_mortal_;
                eval_use_sp = pending_use_sp_;
                has_pending_eval_ = false;
            }
        }

        if (do_init) {
            std::string st;
            {
                std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
                InitRuntimeLocked(init_dir, init_threads, st);
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                status_ = std::move(st);
            }
            continue;
        }

        if (!syncs_to_apply.empty()) {
            std::string sync_note;
            {
                std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
                for (const auto& sync : syncs_to_apply) {
                    ApplySyncLocked(sync, sync_note);
                }
            }
            if (!sync_note.empty()) {
                std::lock_guard<std::mutex> lock(mutex_);
                status_ = std::move(sync_note);
            }
            continue;
        }

        if (do_eval) {
            AdviceResult advice;
            double latency_ms = 0.0;
            std::string note;
            bool used_sp = false;
            bool ok = false;
            {
                std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
                ok = EvaluateUnifiedLocked(eval_state, eval_baseline, eval_completion,
                                           eval_use_mortal, eval_use_sp,
                                           advice, latency_ms, note, used_sp);
            }
            if (ok) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!has_pending_eval_) {
                    has_result_ = true;
                    result_fp_ = eval_fp;
                    result_advice_ = std::move(advice);
                    result_ms_ = latency_ms;
                    result_note_ = std::move(note);
                    result_used_sp_ = used_sp;
                }
            } else if (!note.empty()) {
                std::lock_guard<std::mutex> lock(mutex_);
                status_ = std::move(note);
            }
        }
    }
}

} // namespace mj
