#pragma once
// Impulsive-defect (click/pop) detector based on autoregressive prediction error.
//
// Method (after Vaseghi & Rayner; Godsill & Rayner, "Digital Audio Restoration", ch. 5):
//  1. Fit an AR(p) model (Burg) to each analysis block plus p samples of margin.
//  2. Compute the forward and the backward prediction errors.
//  3. Scale each by a robust noise estimate: sigma = 1.4826 * median(|e|).
//  4. A sample is a click candidate only if BOTH the forward and backward
//     normalised errors exceed the threshold K. The forward error smears a click
//     over the following p samples and the backward error over the preceding p
//     samples, so the intersection localises the click itself.
//  5. The first and last p samples of the file are not scored (only one-sided evidence exists there),
//     and events whose peak is below -60 dBFS are dropped as inaudible.
//  6. Candidates are padded, merged across short gaps, and anything longer than
//     the maximum click length is reported as "long-transient" so the engine abstains.
#include "core/audio/AudioBuffer.h"
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::declick {

struct DetectorConfig {
    double thresholdK = 8.0;        // robust-sigma multiples
    std::size_t arOrder = 32;
    std::size_t blockSamples = 2048;
    std::size_t padSamples = 2;
    std::size_t mergeGapSamples = 8;
    std::size_t maxClickSamples = 96;
    double minEventPeak = 0.001;    // -60 dBFS: quieter events are inaudible and not reported
};

// Detect on one channel. Events get channel index 'ch'.
std::vector<DetectedEvent> detectClicks(const std::vector<double>& x, int ch, const DetectorConfig& cfg,
                                        double* meanSigmaOut = nullptr);

} // namespace cw::declick
