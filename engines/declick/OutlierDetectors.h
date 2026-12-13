#pragma once
// Competing click DETECTORS for the competitive algorithm laboratory (spec Module 01 list:
// "Robust sample derivative detection", "Hampel-style outlier detection", "Median absolute
// deviation analysis"). The production detector is the AR prediction-error detector in
// ClickDetector.h; these two are simpler, independently implemented alternatives so the lab
// can measure whether the extra complexity of the AR detector is justified.
//
//  - Hampel filter on the first difference d[n] = x[n] - x[n-1]: a sample is an outlier when
//    |d[n] - median(window)| > K * 1.4826 * MAD(window) (Hampel 1974; Pearson 2002).
//  - Robust second-derivative detector: s[n] = x[n+1] - 2x[n] + x[n-1], flagged when |s[n]|
//    exceeds K robust sigmas (1.4826 * median|s|) of its block.
//
// Both produce the same event format as detectClicks (padded, merged, events longer than the
// maximum click length marked "long-transient" and left alone, quiet events dropped).
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::declick {

struct OutlierConfig {
    double thresholdK = 8.0;
    std::size_t windowSamples = 33;   // Hampel window (odd); derivative detector block = 64 * window
    std::size_t padSamples = 2;
    std::size_t mergeGapSamples = 8;
    std::size_t maxClickSamples = 96;
    double minEventPeak = 0.001;
};

std::vector<DetectedEvent> detectHampel(const std::vector<double>& x, int ch, const OutlierConfig& cfg);
std::vector<DetectedEvent> detectDerivativeMad(const std::vector<double>& x, int ch, const OutlierConfig& cfg);

} // namespace cw::declick
