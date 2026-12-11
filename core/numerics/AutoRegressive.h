#pragma once
// Autoregressive (all-pole) modelling.
//
// Convention: a = [1, a1, ..., ap]; prediction error e[n] = sum_{k=0..p} a[k] x[n-k].
// References (see docs/RESEARCH_MANIFEST.md for verification status):
//   - Levinson–Durbin recursion (Levinson 1947; Durbin 1960).
//   - Burg maximum-entropy estimator (Burg 1975), multi-segment form so that
//     samples suspected to be corrupt can be excluded from the estimate.
#include <cstddef>
#include <span>
#include <vector>

namespace cw::ar {

// Biased autocorrelation r[0..maxLag].
std::vector<double> autocorrelation(std::span<const double> x, std::size_t maxLag);

struct LevinsonResult {
    std::vector<double> a;          // size p+1, a[0] = 1
    std::vector<double> reflection; // size p
    double predictionErrorPower = 0.0;
    bool ok = false;
};
LevinsonResult levinsonDurbin(std::span<const double> r, std::size_t order);

struct BurgResult {
    std::vector<double> a; // size p+1, a[0] = 1
    double predictionErrorPower = 0.0;
    bool ok = false;
};
// Burg over several disjoint segments (each segment must be contiguous clean data).
// Segments shorter than order+1 are ignored.
BurgResult burg(const std::vector<std::span<const double>>& segments, std::size_t order);
BurgResult burg(std::span<const double> x, std::size_t order);

// Forward prediction error: out[n] = sum_k a[k] x[n-k] for n >= p, 0 otherwise.
void forwardError(std::span<const double> x, std::span<const double> a, std::span<double> out);
// Backward prediction error: out[n] = sum_k a[k] x[n+k] for n < N-p, 0 otherwise.
void backwardError(std::span<const double> x, std::span<const double> a, std::span<double> out);

} // namespace cw::ar
