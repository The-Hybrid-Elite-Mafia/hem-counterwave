#pragma once
// Gap reconstruction ("audio inpainting") methods for short missing/corrupt regions.
//
//  - LSAR: least-squares AR interpolation (Janssen, Veldhuis & Vries, 1986).
//    Minimises the total squared AR prediction error over every equation that
//    touches a missing sample. Closed form: R x_m = -b with
//      R[i][j] = ra(i-j),  b_i = sum_{known j} ra(i-j) x_j,
//      ra(d)   = sum_k a_k a_{k+|d|}  (autocorrelation of the AR coefficients).
//  - Forward/backward AR extrapolation with a raised-cosine crossfade: a simpler
//    competing method used in the algorithm-competition tests.
//  - Linear interpolation: naive baseline, used ONLY in tests to prove the real
//    methods beat it. It is never offered as a restoration engine.
#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace cw::declick {

// Phase N adds three more contenders (engines/declick/GapCandidates.h). The values of the
// first three are unchanged.
enum class Method { Lsar = 0, ForwardBackwardAr = 1, LinearBaseline = 2, CubicHermite = 3, JanssenIterative = 4, SparseDct = 5 };
const char* toString(Method m) noexcept;

struct GapRequest {
    std::size_t start = 0;
    std::size_t length = 0;
    std::size_t arOrder = 32;
    std::size_t contextSamples = 512; // clean context taken on each side for AR estimation
};

struct GapResult {
    std::vector<double> estimate; // length == request.length
    bool ok = false;
    std::string failureReason;
    double diagonalLoad = 0.0;
};

// 'mask' marks samples that must NOT be trusted as context (other suspected defects).
// mask may be empty (= everything outside the gap is trusted).
GapResult reconstructGap(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& req,
                         Method method);

// Exposed for independent verification.
std::vector<double> coefficientAutocorrelation(std::span<const double> a);

} // namespace cw::declick
