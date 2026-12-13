#include "engines/declick/ArInterpolators.h"

#include "engines/declick/GapCandidates.h"
#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Linalg.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cw::declick {

const char* toString(Method m) noexcept {
    switch (m) {
    case Method::Lsar: return "lsar";
    case Method::ForwardBackwardAr: return "fwd-bwd-ar";
    case Method::LinearBaseline: return "linear-baseline";
    case Method::CubicHermite: return "cubic-hermite";
    case Method::JanssenIterative: return "janssen-iterative";
    case Method::SparseDct: return "sparse-dct-omp";
    }
    return "?";
}

std::vector<double> coefficientAutocorrelation(std::span<const double> a) {
    const std::size_t p = a.size() - 1;
    std::vector<double> ra(p + 1, 0.0);
    for (std::size_t d = 0; d <= p; ++d)
        for (std::size_t k = 0; k + d <= p; ++k) ra[d] += a[k] * a[k + d];
    return ra;
}

namespace {

// Split [from, to) into maximal runs of trusted samples (mask==0), excluding the gap.
std::vector<std::span<const double>> trustedSegments(std::span<const double> x, std::span<const unsigned char> mask,
                                                     std::size_t from, std::size_t to, std::size_t gapStart,
                                                     std::size_t gapEnd) {
    std::vector<std::span<const double>> segs;
    std::size_t runStart = from;
    auto flush = [&](std::size_t end) {
        if (end > runStart) segs.emplace_back(x.data() + runStart, end - runStart);
    };
    for (std::size_t i = from; i < to; ++i) {
        const bool bad = (i >= gapStart && i < gapEnd) || (!mask.empty() && mask[i]);
        if (bad) { flush(i); runStart = i + 1; }
    }
    flush(to);
    return segs;
}

GapResult linearBaseline(std::span<const double> x, const GapRequest& r) {
    GapResult g;
    const double left = r.start > 0 ? x[r.start - 1] : 0.0;
    const double right = r.start + r.length < x.size() ? x[r.start + r.length] : left;
    g.estimate.resize(r.length);
    for (std::size_t i = 0; i < r.length; ++i) {
        const double t = static_cast<double>(i + 1) / static_cast<double>(r.length + 1);
        g.estimate[i] = left + t * (right - left);
    }
    g.ok = true;
    return g;
}

} // namespace

GapResult reconstructGap(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& r,
                         Method method) {
    GapResult g;
    const std::size_t N = x.size();
    if (r.length == 0 || r.start + r.length > N) { g.failureReason = "gap outside signal"; return g; }
    if (method == Method::LinearBaseline) return linearBaseline(x, r);
    if (method == Method::CubicHermite) return candidates::cubicHermite(x, mask, r);
    if (method == Method::JanssenIterative) return candidates::janssenIterative(x, mask, r);
    if (method == Method::SparseDct) return candidates::sparseDctOmp(x, mask, r);

    const std::size_t gs = r.start, ge = r.start + r.length;
    const std::size_t ctx = std::max(r.contextSamples, 4 * r.arOrder);
    const std::size_t c0 = gs >= ctx ? gs - ctx : 0;
    const std::size_t c1 = std::min(N, ge + ctx);
    auto segs = trustedSegments(x, mask, c0, c1, gs, ge);
    std::size_t usable = 0;
    for (auto& s : segs) usable += s.size();
    // Order cannot exceed what the context supports.
    std::size_t p = std::min(r.arOrder, usable / 4);
    if (p < 2) { g.failureReason = "insufficient clean context for AR estimation"; return g; }
    auto model = ar::burg(segs, p);
    if (!model.ok) { g.failureReason = "AR estimation failed"; return g; }
    const auto& a = model.a;

    if (method == Method::ForwardBackwardAr) {
        // Forward extrapolation from the left, backward from the right, crossfaded.
        const std::size_t L = r.length;
        std::vector<double> fwd(L), bwd(L);
        if (gs < p || ge + p > N) { g.failureReason = "gap too close to signal edge for fwd/bwd extrapolation"; return g; }
        std::vector<double> hist(x.begin() + static_cast<std::ptrdiff_t>(gs - p), x.begin() + static_cast<std::ptrdiff_t>(gs));
        for (std::size_t i = 0; i < L; ++i) {
            double s = 0.0;
            for (std::size_t k = 1; k <= p; ++k) s -= a[k] * hist[hist.size() - k];
            fwd[i] = s;
            hist.push_back(s);
        }
        std::vector<double> fut(x.begin() + static_cast<std::ptrdiff_t>(ge), x.begin() + static_cast<std::ptrdiff_t>(ge + p));
        // fut[0] is the sample right after the gap; predict backwards.
        std::vector<double> rev(fut.rbegin(), fut.rend()); // rev.back() == x[ge]
        for (std::size_t i = 0; i < L; ++i) {
            double s = 0.0;
            for (std::size_t k = 1; k <= p; ++k) s -= a[k] * rev[rev.size() - k];
            bwd[L - 1 - i] = s;
            rev.push_back(s);
        }
        g.estimate.resize(L);
        for (std::size_t i = 0; i < L; ++i) {
            const double t = (static_cast<double>(i) + 0.5) / static_cast<double>(L);
            const double w = 0.5 + 0.5 * std::cos(std::numbers::pi * t); // 1 -> 0
            g.estimate[i] = w * fwd[i] + (1.0 - w) * bwd[i];
        }
        g.ok = true;
        return g;
    }

    // ---- LSAR (Janssen et al.)
    const std::size_t L = r.length;
    const auto ra = coefficientAutocorrelation(a);
    const bool interior = gs >= p && ge + p <= N;
    la::Matrix R(L);
    std::vector<double> b(L, 0.0);
    if (interior) {
        for (std::size_t i = 0; i < L; ++i)
            for (std::size_t j = 0; j < L; ++j) {
                const std::size_t d = i > j ? i - j : j - i;
                R(i, j) = d <= p ? ra[d] : 0.0;
            }
        for (std::size_t i = 0; i < L; ++i) {
            const std::size_t n = gs + i;
            double s = 0.0;
            for (std::size_t d = 1; d <= p; ++d) {
                if (n >= d && n - d < gs) s += ra[d] * x[n - d];     // known samples to the left
                if (n + d >= ge && n + d < N) s += ra[d] * x[n + d]; // known samples to the right
            }
            b[i] = s;
        }
    } else {
        // Near a file edge: build the prediction-error equations explicitly, keeping only
        // rows whose full support lies inside the signal.
        const std::size_t rowFrom = std::max(gs, p);
        const std::size_t rowTo = std::min(N - 1, ge - 1 + p); // inclusive
        for (std::size_t n = rowFrom; n <= rowTo; ++n) {
            // e[n] = sum_k a_k x[n-k]: split into missing (in gap) and known parts.
            double known = 0.0;
            std::vector<std::pair<std::size_t, double>> miss;
            for (std::size_t k = 0; k <= p; ++k) {
                const std::size_t idx = n - k;
                if (idx >= gs && idx < ge) miss.emplace_back(idx - gs, a[k]);
                else known += a[k] * x[idx];
            }
            for (auto& [i, ai] : miss) {
                for (auto& [j, aj] : miss) R(i, j) += ai * aj;
                b[i] += ai * known;
            }
        }
    }
    double load = 0.0;
    if (!la::solveSpd(R, b, &load)) { g.failureReason = "LSAR normal equations singular"; return g; }
    g.estimate.resize(L);
    for (std::size_t i = 0; i < L; ++i) g.estimate[i] = -b[i];
    g.diagonalLoad = load;
    g.ok = true;
    return g;
}

} // namespace cw::declick
