#pragma once
// Restoration plan + approval gate (spec workflow:
// IMPORT -> ANALYZE -> CLASSIFY -> PLAN -> APPROVE -> RESTORE -> VALIDATE -> EXPORT).
// Nothing is processed unless the action has been explicitly approved.
#include "core/analysis/SongAnalyzer.h"
#include "core/audio/AudioBuffer.h"

#include <expected>
#include <string>
#include <vector>

namespace cw {

struct PlannedAction {
    std::string engineId;
    std::string whatWasDetected;
    std::string whatWillChange;
    std::string whatIsPreserved;
    std::string whatIsEstimated;
    DetectionResult events;
    bool approved = false;
};

struct RestorationPlan {
    std::string sourceSha256;
    std::vector<PlannedAction> actions;
    std::vector<std::string> reportedButNotRepaired; // findings with no validated engine yet
};

RestorationPlan buildPlan(const AnalysisReport& report);
std::string toPlainText(const RestorationPlan& plan);

struct RestoreOutcome {
    AudioBuffer restored;
    AudioBuffer residual; // restored - original (exactly what was added/removed)
    ProcessReport report;
};

// strengthPercent: 0..100. Fails if the source hash does not match the plan, or if no action is approved.
std::expected<RestoreOutcome, std::string> executePlan(const AudioBuffer& original, const std::string& sourceSha256,
                                                       const RestorationPlan& plan, double strengthPercent,
                                                       double declickMethod = 0.0); // 0 = LSAR (default), 2 = compete (Phase N)

} // namespace cw
