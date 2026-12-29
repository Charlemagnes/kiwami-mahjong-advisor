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

bool MortalEngine::InitRuntimeLocked(const std::string& runtime_dir, int num_threads, std::string& out_status) {
    DestroyRuntimeLocked();
    ready_.store(false, std::memory_order_release);

    const int threads = std::clamp(num_threads, 1, 16);
    const std::string bridge_path = JoinPath(runtime_dir, "mortal_bridge.dll");
    const std::string ort_path = JoinPath(runtime_dir, "onnxruntime.dll");
    const std::string model_path = JoinPath(runtime_dir, "mortal.onnx");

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
    if (!b.IsComplete()) {
        out_status = "Invalid mortal_bridge.dll exports";
        DestroyRuntimeLocked();
        return false;
    }

    runtime_->ort_dll = LoadLibraryA(ort_path.c_str());
    if (!runtime_->ort_dll) {
        out_status = "Missing onnxruntime.dll";
        DestroyRuntimeLocked();
        return false;
    }

    OrtGetApiBaseFn get_api_base = nullptr;
    if (!LoadProc(runtime_->ort_dll, "OrtGetApiBase", get_api_base) || !get_api_base) {
        out_status = "Missing OrtGetApiBase export";
        DestroyRuntimeLocked();
        return false;
    }

    const OrtApiBase* api_base = get_api_base();
    if (!api_base) {
        out_status = "OrtGetApiBase returned null";
        DestroyRuntimeLocked();
        return false;
    }

    runtime_->ort = api_base->GetApi(ORT_API_VERSION);
    if (!runtime_->ort) {
        out_status = "ONNX Runtime API version mismatch";
        DestroyRuntimeLocked();
        return false;
    }

    const OrtApi* ort = runtime_->ort;
    OrtStatus* st = ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "MortalEngine", &runtime_->env);
    if (st) {
        out_status = "CreateEnv: " + ConsumeOrtStatus(ort, st);
        DestroyRuntimeLocked();
        return false;
    }

    st = ort->CreateSessionOptions(&runtime_->session_opts);
    if (st) {
        out_status = "CreateSessionOptions: " + ConsumeOrtStatus(ort, st);
        DestroyRuntimeLocked();
        return false;
    }

    st = ort->SetIntraOpNumThreads(runtime_->session_opts, threads);
    if (st) {
        out_status = "SetIntraOpNumThreads: " + ConsumeOrtStatus(ort, st);
        DestroyRuntimeLocked();
        return false;
    }

    st = ort->SetInterOpNumThreads(runtime_->session_opts, 1);
    if (st) {
        out_status = "SetInterOpNumThreads: " + ConsumeOrtStatus(ort, st);
        DestroyRuntimeLocked();
        return false;
    }

    st = ort->SetSessionGraphOptimizationLevel(runtime_->session_opts, ORT_ENABLE_ALL);
    if (st) {
        out_status = "SetGraphOptLevel: " + ConsumeOrtStatus(ort, st);
        DestroyRuntimeLocked();
        return false;
    }

    const std::wstring wide_model = Utf8ToWide(model_path);
    if (wide_model.empty()) {
        out_status = "Invalid model path";
        DestroyRuntimeLocked();
        return false;
    }

    st = ort->CreateSession(runtime_->env, wide_model.c_str(), runtime_->session_opts, &runtime_->session);
    if (st) {
        out_status = "CreateSession: " + ConsumeOrtStatus(ort, st);
        DestroyRuntimeLocked();
        return false;
    }

    st = ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &runtime_->mem_info);
    if (st) {
        out_status = "CreateCpuMemoryInfo: " + ConsumeOrtStatus(ort, st);
        DestroyRuntimeLocked();
        return false;
    }

    runtime_->obs_buf.assign(kObsLen, 0.0f);
    ready_.store(true, std::memory_order_release);
    out_status = "Ready (Mortal-S42, " + std::to_string(threads) + "T)";
    return true;
}

void MortalEngine::DestroyRuntimeLocked() {
    ready_.store(false, std::memory_order_release);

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

void MortalEngine::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_requested_ = true;
        init_pending_ = false;
        pending_syncs_.clear();
        has_pending_eval_ = false;
        has_result_ = false;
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

    if (!baseline.valid || state.Human().turn_mode == 2) {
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
    const auto& hand = state.Human().hand;

    if (best_action >= 0 && best_action <= 36) {
        const auto [tile34, is_red5] = ActionIndexToTile(best_action);
        const int matched_idx = FindHandIndexForTile(hand, tile34, is_red5);
        out_advice.primary_action = ActionKind::Discard;
        out_advice.primary_title = std::string("DISCARD ") + Tile34ToShortName(tile34, is_red5);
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

        out_advice.primary_action = ActionKind::RiichiDiscard;
        out_advice.primary_title = std::string("DECLARE RIICHI + DISCARD ") + Tile34ToShortName(tile34, is_red5);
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
                                    const AdviceResult& baseline) {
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
        EnsureWorkerStartedLocked();
    }
    cv_.notify_one();
}

bool MortalEngine::TryConsumeResult(uint64_t expected_fingerprint,
                                    AdviceResult& out_advice,
                                    double& out_latency_ms,
                                    std::string& out_note) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!has_result_ || result_fp_ != expected_fingerprint) {
        return false;
    }
    out_advice = std::move(result_advice_);
    out_latency_ms = result_ms_;
    out_note = std::move(result_note_);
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
            bool ok = false;
            {
                std::lock_guard<std::mutex> rt_lock(runtime_mutex_);
                ok = EvaluateLocked(eval_state, eval_baseline, advice, latency_ms, note);
            }
            if (ok) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!has_pending_eval_) {
                    has_result_ = true;
                    result_fp_ = eval_fp;
                    result_advice_ = std::move(advice);
                    result_ms_ = latency_ms;
                    result_note_ = std::move(note);
                }
            } else if (!note.empty()) {
                std::lock_guard<std::mutex> lock(mutex_);
                status_ = std::move(note);
            }
        }
    }
}

} // namespace mj
