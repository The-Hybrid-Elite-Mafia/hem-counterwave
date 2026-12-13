#pragma once
// Additional, independently implemented gap-reconstruction contenders for the competitive
// algorithm laboratory (spec Section 08, Module 01 candidate list). Each one is a complete,
// working method on its own; the laboratory measures which one earns a place in the engine.
//
//  - Cubic Hermite interpolation: a cubic between the two gap borders whose end slopes are
//    estimated from the neighbouring samples (second-order one-sided differences). Cheap; only follows the
//    lowest frequencies across a gap.
//  - Janssen iterative AR interpolation (after Janssen, Veldhuis & Vries 1986, iterative form):
//    estimate AR(p) over one frame that INCLUDES the current gap estimate (zeros at first),
//    solve the least-squares equations for every unknown sample in the frame, re-estimate,
//    repeat (8 times). The model is fitted with Burg rather than the paper's autocorrelation
//    method: measured 2026-12-13 on a 3-sine test, the autocorrelation method reached 9.6 dB on a
//    48-sample gap, Burg 29.8 dB. Differs from the default LSAR, which fits Burg to clean
//    context only and solves once.
//  - Sparse time-frequency reconstruction: orthogonal matching pursuit (Pati, Rezaiifar &
//    Krishnaprasad 1993) in a twice-overcomplete DCT dictionary over one frame centred on the
//    gap, fitted to the trusted samples only, then evaluated inside the gap (the "audio
//    inpainting" set-up of Adler et al. 2012, single-frame form).
#include "engines/declick/ArInterpolators.h"

#include <span>

namespace cw::declick::candidates {

GapResult cubicHermite(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& req);
GapResult janssenIterative(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& req,
                           int iterations = 8);
GapResult sparseDctOmp(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& req);

// Frame length used by sparseDctOmp for a gap of 'length' samples (exposed for the NumPy reference check).
std::size_t sparseFrameLength(std::size_t length);

} // namespace cw::declick::candidates
