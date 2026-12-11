#pragma once
// Objective measurements used by tests, benchmarks and reports.
#include "core/audio/AudioBuffer.h"

#include <cstddef>
#include <vector>

namespace cw::metrics {

// 10 log10( sum ref^2 / sum (ref-test)^2 ). +inf when identical.
double snrDb(const std::vector<double>& ref, const std::vector<double>& test);
// SNR restricted to [start, start+len) regions.
double regionSnrDb(const std::vector<double>& ref, const std::vector<double>& test,
                   const std::vector<std::pair<std::size_t, std::size_t>>& regions);
double maxAbsDiff(const AudioBuffer& a, const AudioBuffer& b);
bool bitIdentical(const AudioBuffer& a, const AudioBuffer& b);
// Number of samples that differ in any way.
std::size_t differingSamples(const AudioBuffer& a, const AudioBuffer& b);

} // namespace cw::metrics
