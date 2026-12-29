#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/advisor.h"
#include "core/mjai_tracker.h"
#include "core/tiles.h"

namespace mj {

class MortalEngine {
public:
    MortalEngine();
    ~MortalEngine();
    MortalEngine(const MortalEngine&) = delete;
    MortalEngine& operator=(const MortalEngine&) = delete;

    // Synchronous API (for tests)
    bool InitSync(const std::string& runtime_dir, int num_threads, std::string& out_status);
    bool InitBridgeOnlySync(const std::string& runtime_dir, std::string& out_status);
    void Shutdown();
    bool IsReady() const;
    bool IsBridgeReady() const;
    bool IsSpReady() const;
    std::string GetStatus() const;

    bool SyncAndEvaluate(const MjaiTracker::UpdateOutput& mjai_update,
                         const GameState& state,
                         const AdviceResult& baseline,
                         AdviceResult& out_advice,
                         double& out_latency_ms,
                         std::string& out_note);

    bool EvaluateGoalSync(const MjaiTracker::UpdateOutput& mjai_update,
                          const GameState& state,
                          const AdviceResult& baseline,
                          const CompletionFlags& completion,
                          bool use_mortal_ai,
                          bool use_sp_goal_solver,
                          AdviceResult& out_advice,
                          double& out_latency_ms,
                          std::string& out_note,
                          bool& out_used_sp);

    // Asynchronous background-thread API (for dx11_hook.cpp — zero FPS impact)
    void StartAsyncInit(const std::string& runtime_dir, int num_threads);
    void SubmitSyncOnly(const MjaiTracker::UpdateOutput& mjai_update);
    void SubmitEvaluation(uint64_t fingerprint,
                          const MjaiTracker::UpdateOutput& mjai_update,
                          const GameState& state,
                          const AdviceResult& baseline,
                          const CompletionFlags& completion = {},
                          bool use_mortal_ai = true,
                          bool use_sp_goal_solver = true);
    bool TryConsumeResult(uint64_t expected_fingerprint,
                          AdviceResult& out_advice,
                          double& out_latency_ms,
                          std::string& out_note,
                          bool* out_used_sp = nullptr);

private:
    struct Runtime;
    struct PendingSync {
        bool round_reset = false;
        bool synced = false;
        int player_id = 0;
        std::vector<std::string> events;
    };

    bool InitBridgeOnlyLocked(const std::string& runtime_dir, std::string& out_status);
    bool InitRuntimeLocked(const std::string& runtime_dir, int num_threads, std::string& out_status);
    void DestroyRuntimeLocked();
    void ApplySyncLocked(const PendingSync& sync, std::string& out_note);
    bool EvaluateLocked(const GameState& state,
                        const AdviceResult& baseline,
                        AdviceResult& out_advice,
                        double& out_latency_ms,
                        std::string& out_note);
    bool EvaluateSpGoalLocked(const GameState& state,
                              const AdviceResult& baseline,
                              AdviceResult& out_advice,
                              double& out_latency_ms,
                              std::string& out_note,
                              float& out_best_prob,
                              bool& out_guard_blocked,
                              bool& out_sp_usable);
    bool EvaluateUnifiedLocked(const GameState& state,
                               const AdviceResult& baseline,
                               const CompletionFlags& completion,
                               bool use_mortal_ai,
                               bool use_sp_goal_solver,
                               AdviceResult& out_advice,
                               double& out_latency_ms,
                               std::string& out_note,
                               bool& out_used_sp);
    void WorkerLoop();
    void EnsureWorkerStartedLocked();

    mutable std::mutex mutex_;
    std::mutex runtime_mutex_;
    std::condition_variable cv_;
    std::thread worker_;

    std::atomic<bool> ready_{false};
    std::atomic<bool> bridge_ready_{false};
    std::atomic<bool> sp_ready_{false};
    bool stop_requested_ = false;
    std::string status_ = "Idle";

    bool init_pending_ = false;
    std::string pending_runtime_dir_;
    int pending_num_threads_ = 4;

    // FIFO queue of MJAI updates so coalescing rapid eval requests never drops an event.
    std::vector<PendingSync> pending_syncs_;

    // At most one latest pending evaluation job.
    bool has_pending_eval_ = false;
    uint64_t pending_fp_ = 0;
    GameState pending_state_{};
    AdviceResult pending_baseline_{};
    CompletionFlags pending_completion_{};
    bool pending_use_mortal_ = true;
    bool pending_use_sp_ = true;

    // Latest completed evaluation result.
    bool has_result_ = false;
    uint64_t result_fp_ = 0;
    AdviceResult result_advice_{};
    double result_ms_ = 0.0;
    std::string result_note_;
    bool result_used_sp_ = false;

    std::unique_ptr<Runtime> runtime_;
};

} // namespace mj
