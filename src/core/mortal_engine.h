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
    void Shutdown();
    bool IsReady() const;
    std::string GetStatus() const;

    bool SyncAndEvaluate(const MjaiTracker::UpdateOutput& mjai_update,
                         const GameState& state,
                         const AdviceResult& baseline,
                         AdviceResult& out_advice,
                         double& out_latency_ms,
                         std::string& out_note);

    // Asynchronous background-thread API (for dx11_hook.cpp — zero FPS impact)
    void StartAsyncInit(const std::string& runtime_dir, int num_threads);
    void SubmitSyncOnly(const MjaiTracker::UpdateOutput& mjai_update);
    void SubmitEvaluation(uint64_t fingerprint,
                          const MjaiTracker::UpdateOutput& mjai_update,
                          const GameState& state,
                          const AdviceResult& baseline);
    bool TryConsumeResult(uint64_t expected_fingerprint,
                          AdviceResult& out_advice,
                          double& out_latency_ms,
                          std::string& out_note);

private:
    struct Runtime;
    struct PendingSync {
        bool round_reset = false;
        bool synced = false;
        int player_id = 0;
        std::vector<std::string> events;
    };

    bool InitRuntimeLocked(const std::string& runtime_dir, int num_threads, std::string& out_status);
    void DestroyRuntimeLocked();
    void ApplySyncLocked(const PendingSync& sync, std::string& out_note);
    bool EvaluateLocked(const GameState& state,
                        const AdviceResult& baseline,
                        AdviceResult& out_advice,
                        double& out_latency_ms,
                        std::string& out_note);
    void WorkerLoop();
    void EnsureWorkerStartedLocked();

    mutable std::mutex mutex_;
    std::mutex runtime_mutex_;
    std::condition_variable cv_;
    std::thread worker_;

    std::atomic<bool> ready_{false};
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

    // Latest completed evaluation result.
    bool has_result_ = false;
    uint64_t result_fp_ = 0;
    AdviceResult result_advice_{};
    double result_ms_ = 0.0;
    std::string result_note_;

    std::unique_ptr<Runtime> runtime_;
};

} // namespace mj
