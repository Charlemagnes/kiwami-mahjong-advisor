#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/advisor.h"
#include "core/tiles.h"

namespace mj {

struct RawVerifyHint {
    bool has_hint = false;
    bool timestamp_matches = true;
    uint32_t pe_timestamp = 0;
    int32_t raw_hovered_idx = -1;
    int32_t raw_scores_table[4] = {};
    int32_t raw_ctrl_scores[4] = {};
};

struct InvariantReport {
    bool ok = true;
    int checks_run = 0;
    int checks_passed = 0;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
    std::vector<std::string> notes;
};

InvariantReport VerifyLiveState(const GameState& state,
                                const AdviceResult& advice,
                                const RawVerifyHint* hint = nullptr);

uint64_t ComputeNonCursorStateFingerprint(const GameState& state,
                                          ObjectiveMode requested_goal,
                                          const CompletionFlags& completion);

std::string FormatVerifySummaryLine(const GameState& state,
                                    const AdviceResult& advice,
                                    const InvariantReport& report);

std::string FormatSnapshotJson(const GameState& state,
                               const AdviceResult& advice,
                               const InvariantReport& report,
                               const RawVerifyHint* hint = nullptr);

bool AppendSnapshotJsonl(const std::string& file_path,
                         const std::string& json_line);

} // namespace mj
