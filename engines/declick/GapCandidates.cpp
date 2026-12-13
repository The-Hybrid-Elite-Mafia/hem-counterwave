#include "engines/declick/GapCandidates.h"

#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Fft.h"
#include "core/numerics/Linalg.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace cw::declick::candidates {

namespace {

bool trusted(std::span<const double> x, std::span<const unsigned char> mask, std::size_t i, std::size_t gs, std::size_t ge) {
    if (i >= x.size()) return false;
    if (i >= gs && i < ge) return false;
    return mask.empty() || mask[i] == 0;
}

} // namespace

// ---------------------------------------------------------------- cubic Hermite
GapResult cubicHermite(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& r) {
    GapResult g;
    const std::size_t N = x.size();
    if (r.length == 0 || r.start + r.length > N) { g.failureReason = "gap outside signal"; return g; }
    const std::size_t gs = r.start, ge = r.start + r.length;
    if (gs == 0 || ge >= N) { g.failureReason = "cubic Hermite needs a trusted sample on both sides of the gap"; return g; }
    const std::size_t i0 = gs - 1, i1 = ge;
    if (!trusted(x, mask, i0, gs, ge) || !trusted(x, mask, i1, gs, ge)) {
        g.failureReason = "gap border sample is itself suspect";
        return g;
    }
    // End slopes in units of "per sample", from trusted neighbours only: second-order one-sided differences,
    // exact for quadratics (first-order fallback when only one neighbour is trusted).
    double m0 = 0.0, m1 = 0.0;
    if (i0 >= 2 && trusted(x, mask, i0 - 1, gs, ge) && trusted(x, mask, i0 - 2, gs, ge)) m0 = (3.0 * x[i0] - 4.0 * x[i0 - 1] + x[i0 - 2]) / 2.0;
    else if (i0 >= 1 && trusted(x, mask, i0 - 1, gs, ge)) m0 = x[i0] - x[i0 - 1];
    if (i1 + 2 < N && trusted(x, mask, i1 + 1, gs, ge) && trusted(x, mask, i1 + 2, gs, ge)) m1 = (-3.0 * x[i1] + 4.0 * x[i1 + 1] - x[i1 + 2]) / 2.0;
    else if (i1 + 1 < N && trusted(x, mask, i1 + 1, gs, ge)) m1 = x[i1 + 1] - x[i1];
    const double D = static_cast<double>(r.length + 1); // distance in samples between the two borders
    g.estimate.resize(r.length);
    for (std::size_t i = 0; i < r.length; ++i) {
        const double t = static_cast<double>(i + 1) / D;
        const double t2 = t * t, t3 = t2 * t;
        const double h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t, h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
        g.estimate[i] = h00 * x[i0] + h10 * D * m0 + h01 * x[i1] + h11 * D * m1;
    }
    g.ok = true;
    return g;
}

// ---------------------------------------------------------------- Janssen iterative AR
GapResult janssenIterative(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& r, int iterations) {
    GapResult g;
    const std::size_t N = x.size();
    if (r.length == 0 || r.start + r.length > N) { g.failureReason = "gap outside signal"; return g; }
    if (iterations < 1) { g.failureReason = "iterations must be >= 1"; return g; }
    const std::size_t gs = r.start, ge = r.start + r.length;
    const std::size_t ctx = std::max(r.contextSamples, 4 * r.arOrder);
    const std::size_t f0 = gs >= ctx ? gs - ctx : 0;
    const std::size_t f1 = std::min(N, ge + ctx);
    const std::size_t F = f1 - f0;
    // Every untrusted sample inside the frame (the gap plus other suspects) is unknown.
    std::vector<long> missIdx(F, -1);
    std::vector<std::size_t> missPos;
    for (std::size_t i = 0; i < F; ++i)
        if (!trusted(x, mask, f0 + i, gs, ge)) {
            missIdx[i] = static_cast<long>(missPos.size());
            missPos.push_back(i);
        }
    const std::size_t M = missPos.size();
    if (F < M + 8) { g.failureReason = "insufficient clean context for Janssen iteration"; return g; }
    const std::size_t p = std::min(r.arOrder, (F - M) / 4);
    if (p < 2) { g.failureReason = "insufficient clean context for AR estimation"; return g; }

    std::vector<double> y(x.begin() + static_cast<std::ptrdiff_t>(f0), x.begin() + static_cast<std::ptrdiff_t>(f1));
    for (std::size_t m : missPos) y[m] = 0.0;
    double loadMax = 0.0;
    for (int it = 0; it < iterations; ++it) {
        auto model = ar::burg(y, p);
        if (!model.ok) { g.failureReason = "AR estimation failed (silent or degenerate frame)"; return g; }
        const auto& a = model.a;
        // Least squares over all prediction-error equations e[n] = sum_k a_k y[n-k], n = p .. F-1.
        la::Matrix R(M);
        std::vector<double> b(M, 0.0);
        std::vector<std::pair<std::size_t, double>> miss;
        for (std::size_t n = p; n < F; ++n) {
            double known = 0.0;
            miss.clear();
            for (std::size_t k = 0; k <= p; ++k) {
                const std::size_t idx = n - k;
                if (missIdx[idx] >= 0) miss.emplace_back(static_cast<std::size_t>(missIdx[idx]), a[k]);
                else known += a[k] * y[idx];
            }
            for (auto& [i, ai] : miss) {
                for (auto& [j, aj] : miss) R(i, j) += ai * aj;
                b[i] += ai * known;
            }
        }
        double load = 0.0;
        if (!la::solveSpd(R, b, &load)) { g.failureReason = "Janssen normal equations singular"; return g; }
        loadMax = std::max(loadMax, load);
        for (std::size_t m = 0; m < M; ++m) y[missPos[m]] = -b[m];
    }
    g.estimate.assign(y.begin() + static_cast<std::ptrdiff_t>(gs - f0), y.begin() + static_cast<std::ptrdiff_t>(ge - f0));
    for (double v : g.estimate)
        if (!std::isfinite(v)) { g.estimate.clear(); g.failureReason = "non-finite estimate"; return g; }
    g.diagonalLoad = loadMax;
    g.ok = true;
    return g;
}

// ---------------------------------------------------------------- sparse DCT / OMP
std::size_t sparseFrameLength(std::size_t length) {
    std::size_t f = 128;
    while (f < 8 * length && f < 1024) f *= 2;
    return f;
}

GapResult sparseDctOmp(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& r) {
    GapResult g;
    const std::size_t N = x.size();
    if (r.length == 0 || r.start + r.length > N) { g.failureReason = "gap outside signal"; return g; }
    const std::size_t gs = r.start, ge = r.start + r.length;
    std::size_t F = sparseFrameLength(r.length);
    while (F > N && F > 16) F /= 2; // stays a power of two (the correlations use an FFT)
    if (F < r.length + 16) { g.failureReason = "signal too short for the sparse frame"; return g; }
    // Frame centred on the gap, shifted to stay inside the signal.
    const std::size_t centre = gs + r.length / 2;
    std::size_t f0 = centre >= F / 2 ? centre - F / 2 : 0;
    if (f0 + F > N) f0 = N - F;

    std::vector<std::size_t> known;
    known.reserve(F);
    double knownEnergy = 0.0;
    for (std::size_t i = 0; i < F; ++i)
        if (trusted(x, mask, f0 + i, gs, ge)) {
            known.push_back(i);
            knownEnergy += x[f0 + i] * x[f0 + i];
        }
    const std::size_t Kn = known.size();
    if (Kn < 16) { g.failureReason = "insufficient trusted samples in the sparse frame"; return g; }
    g.estimate.assign(r.length, 0.0);
    if (knownEnergy == 0.0) { g.ok = true; return g; } // digital silence around the gap: silence is the sparsest fill

    // Atom k at frame sample n: cos(pi * (2n+1) * k / (4F)), k = 0 .. 2F-1 (twice-overcomplete DCT).
    // Correlations with every atom come from one FFT of length 8F: put r[n] at index 2n+1, then
    // sum_n r[n] cos(2 pi (2n+1) k / 8F) = Re(FFT[k]).
    const std::size_t A = 2 * F, period = 8 * F;
    std::vector<double> cosTab(period);
    for (std::size_t i = 0; i < period; ++i) cosTab[i] = std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(period));
    auto atom = [&](std::size_t k, std::size_t n) { return cosTab[((2 * n + 1) * k) % period]; };
    std::vector<std::complex<double>> z(period);
    auto correlate = [&](const std::vector<double>& valuesOnKnown, std::vector<double>& outRe) {
        std::fill(z.begin(), z.end(), std::complex<double>(0.0, 0.0));
        for (std::size_t j = 0; j < Kn; ++j) z[2 * known[j] + 1] = valuesOnKnown[j];
        fft::forward(z);
        outRe.resize(period);
        for (std::size_t k = 0; k < period; ++k) outRe[k] = z[k].real();
    };

    // Atom norms over the trusted samples: sum cos^2 = Kn/2 + (1/2) sum cos(2 theta).
    std::vector<double> norm(A, 0.0), tmp;
    correlate(std::vector<double>(Kn, 1.0), tmp);
    for (std::size_t k = 0; k < A; ++k) norm[k] = std::sqrt(std::max(0.0, 0.5 * static_cast<double>(Kn) + 0.5 * tmp[2 * k]));

    std::vector<double> target(Kn), resid(Kn);
    for (std::size_t j = 0; j < Kn; ++j) target[j] = resid[j] = x[f0 + known[j]];

    const std::size_t kMax = std::min<std::size_t>(Kn / 4, 96);
    const double stopEnergy = 1e-3 * knownEnergy; // -30 dB residual on the trusted samples
    std::vector<std::size_t> sel;
    std::vector<std::vector<double>> cols; // selected atoms on the trusted samples
    std::vector<double> gram;              // kMax x kMax, row-major, filled incrementally
    std::vector<double> atb;               // atoms . target
    gram.assign(kMax * kMax, 0.0);
    std::vector<unsigned char> used(A, 0);
    std::vector<double> coef;
    double residEnergy = knownEnergy;
    while (sel.size() < kMax && residEnergy > stopEnergy) {
        correlate(resid, tmp);
        std::size_t best = A;
        double bestVal = 0.0;
        for (std::size_t k = 0; k < A; ++k) {
            if (used[k] || norm[k] < 1e-9) continue;
            const double c = std::fabs(tmp[k]) / norm[k];
            if (c > bestVal) { bestVal = c; best = k; }
        }
        if (best == A) break;
        std::vector<double> col(Kn);
        for (std::size_t j = 0; j < Kn; ++j) col[j] = atom(best, known[j]);
        const std::size_t S = sel.size() + 1;
        for (std::size_t a2 = 0; a2 + 1 < S; ++a2) {
            double v = 0.0;
            for (std::size_t j = 0; j < Kn; ++j) v += cols[a2][j] * col[j];
            gram[a2 * kMax + (S - 1)] = gram[(S - 1) * kMax + a2] = v;
        }
        double self = 0.0, proj = 0.0;
        for (std::size_t j = 0; j < Kn; ++j) { self += col[j] * col[j]; proj += col[j] * target[j]; }
        gram[(S - 1) * kMax + (S - 1)] = self;
        // Least-squares refit on all selected atoms (normal equations).
        la::Matrix G(S);
        for (std::size_t r1 = 0; r1 < S; ++r1)
            for (std::size_t c1 = 0; c1 < S; ++c1) G(r1, c1) = gram[r1 * kMax + c1];
        std::vector<double> rhs = atb;
        rhs.push_back(proj);
        if (!la::solveSpd(G, rhs)) break; // new atom is numerically dependent on the chosen ones: stop
        used[best] = 1;
        sel.push_back(best);
        cols.push_back(std::move(col));
        atb.push_back(proj);
        coef = rhs;
        residEnergy = 0.0;
        for (std::size_t j = 0; j < Kn; ++j) {
            double fit = 0.0;
            for (std::size_t a2 = 0; a2 < S; ++a2) fit += coef[a2] * cols[a2][j];
            resid[j] = target[j] - fit;
            residEnergy += resid[j] * resid[j];
        }
    }
    for (std::size_t i = 0; i < r.length; ++i) {
        const std::size_t n = gs + i - f0;
        double v = 0.0;
        for (std::size_t a = 0; a < coef.size(); ++a) v += coef[a] * atom(sel[a], n);
        g.estimate[i] = v;
    }
    for (double v : g.estimate)
        if (!std::isfinite(v)) { g.estimate.clear(); g.failureReason = "non-finite estimate"; return g; }
    g.ok = true;
    return g;
}

} // namespace cw::declick::candidates
