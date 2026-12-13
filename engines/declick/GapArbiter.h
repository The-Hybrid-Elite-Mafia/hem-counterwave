#pragma once
// Per-gap competition referee (spec Section 08: GENERATE CANDIDATES -> COMPARE -> VALIDATE).
//
// On real songs there is no clean reference, so the referee builds one locally: it hides
// short stretches of TRUSTED audio of the same length right next to the suspect gap
// ("holdouts"), asks every contender to rebuild them (with the real gap masked as untrusted),
// and measures each contender's error against the samples it was not shown. The contender
// with the lowest holdout error rebuilds the real gap; near-ties go to the simpler method.
//
// Abstention: if the suspect samples already sit within the winner's measured holdout error
// (the "defect" is not distinguishable from what the model cannot predict anyway), the
// referee abstains and the original samples are kept.
#include "engines/declick/ArInterpolators.h"

#include <span>
#include <string>
#include <vector>

namespace cw::declick {

// Simplicity rank used for tie-breaks and by the laboratory verdict (lower = simpler).
int simplicityRank(Method m) noexcept;

struct ArbiterConfig {
    // Forward/backward AR is left out by default (patent caution, docs/RESEARCH_MANIFEST.md).
    std::vector<Method> contenders{Method::CubicHermite, Method::Lsar, Method::JanssenIterative, Method::SparseDct};
    double tieDb = 0.5;          // holdout scores within this of the best count as a tie -> simpler method wins
    double perfectDb = -60.0;    // holdout errors below this are all "perfect" (differences there are numerical noise)
    double abstainMarginDb = 6.0; // abstain unless the gap departs from the estimate by more than this above holdout error
    bool allowAbstain = true;
};

struct ArbiterScore {
    Method method = Method::Lsar;
    bool ok = false;
    double holdoutErrorDb = 0.0; // holdout error energy re holdout signal energy (dB, lower = better)
    std::string failureReason;
};

struct ArbiterResult {
    bool ok = false;            // an estimate is available (or abstention was decided)
    bool abstained = false;
    bool usedHoldouts = false;  // false = no trusted holdout fitted, fell back to the first working contender
    Method method = Method::Lsar;
    GapResult chosen;
    std::vector<ArbiterScore> scores;
    double departureDb = 0.0;   // (suspect samples - estimate) energy re expected holdout error energy for this length
    std::string reason;
};

ArbiterResult arbitrateGap(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& req,
                           const ArbiterConfig& cfg = {});

} // namespace cw::declick
