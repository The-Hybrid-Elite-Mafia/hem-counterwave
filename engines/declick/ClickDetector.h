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
//  7. Repair list (item 11), stereo files (in the engine): the same detector, at 1.5 times the threshold, also runs on the side signal (L-R)/2.
//     Centre-panned music (kick, snare, bass, lead vocal) cancels there, so a click that sits in ONE channel under a
//     drum hit stands out against far less music. A side event is given to the channel that shows it; it counts only
//     if that channel's own statistic reaches half the threshold and the other channel shows less than half of that.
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

// Detect on one channel. Events get channel index 'ch'. scoreOut, when given, receives the per-sample statistic
// (the smaller of the normalised forward and backward errors) the events were cut from.
std::vector<DetectedEvent> detectClicks(const std::vector<double>& x, int ch, const DetectorConfig& cfg,
                                        double* meanSigmaOut = nullptr, std::vector<double>* scoreOut = nullptr);

} // namespace cw::declick
