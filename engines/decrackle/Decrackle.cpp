#include "engines/decrackle/Decrackle.h"

#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Linalg.h"
#include "core/numerics/Parallel.h"
#include "engines/declick/ArInterpolators.h"
#include "engines/declick/SideCheck.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <span>

namespace cw::decrackle {

namespace {

constexpr std::size_t kSub = 32; // granularity of the local median scale

// Linear interpolation across masked runs of v[0, n) (used only as a starting point for model fitting).
void fillLinear(std::vector<double>& v, const unsigned char* mask, std::size_t n) {
    std::size_t i = 0;
    while (i < n) {
        if (!mask[i]) { ++i; continue; }
        const std::size_t s = i;
        while (i < n && mask[i]) ++i;
        const double a = s > 0 ? v[s - 1] : (i < n ? v[i] : 0.0);
        const double b = i < n ? v[i] : a;
        const double span = static_cast<double>(i - s + 1);
        for (std::size_t k = s; k < i; ++k) v[k] = a + (b - a) * static_cast<double>(k - s + 1) / span;
    }
}

// AR fit on x[w0,w1) with the masked samples replaced by a smooth estimate. Dense crackle leaves no clean run
// longer than the model order, so excluding samples (as the click detector does) would starve the fit.
std::vector<double> fitArFilled(const std::vector<double>& v, std::size_t p) {
    auto m = ar::burg(std::span<const double>(v.data(), v.size()), p);
    if (!m.ok) return {};
    return m.a;
}

// Local robust scale of |e| on [from, to), per kSub block: 1.4826 x the LARGER of the median |e| just before and
// just after the block (each over span/2 samples, a guard of 'guard' samples away). Medians ignore crackle, and taking
// the louder side means the onset of a pluck or a hit is judged against its own loud side, so it is not flagged.
void localSigma(const std::vector<double>& e, std::size_t from, std::size_t to, std::size_t span, std::size_t guard,
                std::vector<double>& out) {
    out.assign(e.size(), 0.0);
    std::vector<double> tmp;
    auto med = [&](std::size_t lo, std::size_t hi) {
        lo = std::max(lo, from);
        hi = std::min(hi, to);
        if (hi <= lo + 8) return 0.0;
        tmp.clear();
        for (std::size_t i = lo; i < hi; ++i) tmp.push_back(std::fabs(e[i]));
        auto mid = tmp.begin() + static_cast<std::ptrdiff_t>(tmp.size() / 2);
        std::nth_element(tmp.begin(), mid, tmp.end());
        return 1.4826 * *mid;
    };
    const std::size_t half = span / 2;
    for (std::size_t s = from; s < to; s += kSub) {
        const std::size_t sEnd = std::min(to, s + kSub);
        const std::size_t lhi = s > guard ? s - guard : 0, llo = lhi > half ? lhi - half : 0;
        const std::size_t rlo = sEnd + guard, rhi = rlo + half;
        const double centre = med(s > half / 2 ? s - half / 2 : 0, sEnd + half / 2);
        const double sg = std::max({centre, med(llo, lhi), med(rlo, rhi)});
        for (std::size_t i = s; i < sEnd; ++i) out[i] = sg;
    }
}

// Raises scale[i] to 1.2533 x the larger mean |e| just before / just after sample i (guard p/2 + 4, width 2p).
// Samples already marked as crackle are left out of the means, so one crackle does not hide its neighbours,
// while a pluck or hit onset (never marked) keeps protecting itself.
void sideMean(const std::vector<double>& e, const std::vector<unsigned char>& marked, std::size_t p, std::vector<double>& scale) {
    const std::size_t n = e.size(), guard = p / 2 + 4, width = std::max<std::size_t>(2 * p, 64);
    std::vector<double> pre(n + 1, 0.0);
    std::vector<std::size_t> cnt(n + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const bool use = !marked[i];
        pre[i + 1] = pre[i] + (use ? std::fabs(e[i]) : 0.0);
        cnt[i + 1] = cnt[i] + (use ? 1 : 0);
    }
    auto mean = [&](std::size_t lo, std::size_t hi) {
        const std::size_t c = cnt[hi] - cnt[lo];
        return c ? (pre[hi] - pre[lo]) / static_cast<double>(c) : 0.0;
    };
    for (std::size_t i = 0; i < n; ++i) {
        double left = 0.0, right = 0.0;
        if (i > guard) {
            const std::size_t hi = i - guard, lo = hi > width ? hi - width : 0;
            if (hi > lo) left = mean(lo, hi);
        }
        if (i + guard + 1 < n) {
            const std::size_t lo = i + guard + 1, hi = std::min(n, lo + width);
            if (hi > lo) right = mean(lo, hi);
        }
        scale[i] = std::max({scale[i], 1.2533 * std::max(left, right), 1e-7});
    }
}

} // namespace

bool jointLsar(std::vector<double>& x, const std::vector<unsigned char>& mask, std::size_t w0, std::size_t w1,
               const std::vector<double>& a) {
    const std::size_t p = a.size() - 1;
    if (w1 <= w0 + 2 * p) return true;
    std::vector<std::size_t> unk;
    for (std::size_t i = w0 + p; i + p < w1; ++i)
        if (mask[i]) unk.push_back(i);
    if (unk.empty()) return true;
    const auto ra = declick::coefficientAutocorrelation(a); // ra[d], d = 0..p
    const std::size_t m = unk.size();
    la::Matrix R(m);
    std::vector<double> b(m, 0.0);
    for (std::size_t r = 0; r < m; ++r) {
        const std::size_t i = unk[r];
        for (std::size_t c = 0; c < m; ++c) {
            const std::size_t j = unk[c];
            const std::size_t d = i > j ? i - j : j - i;
            R(r, c) = d <= p ? ra[d] : 0.0;
        }
        double acc = 0.0;
        const std::size_t lo = i - p, hi = i + p;
        for (std::size_t j = lo; j <= hi; ++j) {
            if (mask[j] && j >= w0 + p && j + p < w1) continue; // unknown
            const std::size_t d = i > j ? i - j : j - i;
            acc += ra[d] * x[j];
        }
        b[r] = -acc;
    }
    if (!la::solveSpd(std::move(R), b)) return false;
    for (std::size_t r = 0; r < m; ++r) x[unk[r]] = b[r];
    return true;
}

namespace {

// Repairs every masked sample of work[w0, w1): linear fill -> AR fit -> joint LSAR, then refit on the repaired
// window and solve again (the second model no longer sees the crackle or the crude fill).
bool repairWindow(std::vector<double>& work, const std::vector<unsigned char>& mask, std::size_t w0, std::size_t w1, std::size_t p) {
    std::vector<double> v(work.begin() + static_cast<std::ptrdiff_t>(w0), work.begin() + static_cast<std::ptrdiff_t>(w1));
    fillLinear(v, mask.data() + w0, w1 - w0);
    for (int it = 0; it < 2; ++it) {
        auto a = fitArFilled(v, p);
        if (a.empty()) return false;
        std::copy(v.begin(), v.end(), work.begin() + static_cast<std::ptrdiff_t>(w0));
        if (!jointLsar(work, mask, w0, w1, a)) return false;
        std::copy(work.begin() + static_cast<std::ptrdiff_t>(w0), work.begin() + static_cast<std::ptrdiff_t>(w1), v.begin());
    }
    return true;
}

// Marks crackle in the core [b0,b1) of one window. mask[0] belongs to sample 'first' (0, or the window's own start). Returns false if the
// block was abstained.
bool markBlock(const std::vector<double>& x, std::size_t b0, std::size_t b1, const CrackleConfig& cfg,
               std::vector<unsigned char>& mask, std::size_t first, std::size_t& runsOut) {
    const std::size_t N = x.size(), p = cfg.arOrder;
    const std::size_t margin = p + cfg.localSamples / 2 + cfg.maxRun;
    const std::size_t w0 = b0 >= margin ? b0 - margin : 0;
    const std::size_t w1 = std::min(N, b1 + margin);
    const std::size_t len = w1 - w0;
    if (len < 4 * p + 1) return true;
    double energy = 0.0;
    for (std::size_t i = w0; i < w1; ++i) energy += x[i] * x[i];
    if (!(energy > 1e-20 * static_cast<double>(len))) return true;

    std::vector<unsigned char> local(mask.begin() + static_cast<std::ptrdiff_t>(w0 - first), mask.begin() + static_cast<std::ptrdiff_t>(w1 - first));
    std::vector<double> ef(len), eb(len), sf, sb, z(len);
    std::span<const double> win(x.data() + w0, len);
    std::size_t runs = 0, rawMarked = 0;
    for (int pass = 0; pass < cfg.passes; ++pass) {
        std::vector<double> filled(win.begin(), win.end());
        fillLinear(filled, local.data(), len);
        auto model = ar::burg(std::span<const double>(filled.data(), len), p);
        if (!model.ok) return true;
        std::fill(ef.begin(), ef.end(), 0.0);
        std::fill(eb.begin(), eb.end(), 0.0);
        ar::forwardError(win, model.a, ef);
        ar::backwardError(win, model.a, eb);
        localSigma(ef, p, len, cfg.localSamples, p / 2 + 4, sf);
        localSigma(eb, 0, len - p, cfg.localSamples, p / 2 + 4, sb);
        // Two-sided MEAN scale as well (as in the click detector): the onset of a pluck or hit is loud on one side
        // only, and medians alone can miss it when the decay right after it is very predictable.
        sideMean(ef, local, p, sf);
        sideMean(eb, local, p, sb);
        for (std::size_t i = 0; i < len; ++i) {
            const bool edge = (i < p && w0 == 0) || (i + p >= len && w1 == N) || i < p || i + p >= len;
            if (edge || !(sf[i] > 0.0) || !(sb[i] > 0.0)) { z[i] = 0.0; continue; }
            z[i] = std::min(std::fabs(ef[i]) / sf[i], std::fabs(eb[i]) / sb[i]);
        }
        // group candidates inside the core
        runs = 0;
        rawMarked = 0;
        const std::size_t c0 = b0 - w0, c1 = b1 - w0;
        std::size_t i = c0;
        while (i < c1) {
            if (z[i] <= cfg.thresholdK) { ++i; continue; }
            std::size_t s = i, last = i;
            ++i;
            while (i < c1 && i <= last + 3) { if (z[i] > cfg.thresholdK) last = i; ++i; }
            // hysteresis: grow while the statistic stays above half the threshold (catches the crackle's tail)
            const double low = 0.5 * cfg.thresholdK;
            while (s > c0 && z[s - 1] > low && last - s < cfg.maxRun + 4) --s;
            while (last + 1 < c1 && z[last + 1] > low && last - s < cfg.maxRun + 4) ++last;
            i = std::max(i, last + 1);
            const std::size_t lenRun = last - s + 1;
            if (lenRun > cfg.maxRun + 4) continue; // a click or music, not crackle
            double pk = 0.0;
            for (std::size_t k = s; k <= last; ++k) pk = std::max(pk, std::fabs(win[k]));
            if (pk < cfg.minEventPeak) continue;
            rawMarked += lenRun;
            const std::size_t ms = s > cfg.padSamples ? s - cfg.padSamples : 0, me = std::min(len - 1, last + cfg.padSamples);
            for (std::size_t k = ms; k <= me; ++k) local[k] = 1;
            ++runs;
        }
    }
    // density gate on the core
    if (static_cast<double>(rawMarked) > cfg.maxDensity * static_cast<double>(b1 - b0)) return false;
    // Neighbouring crackles can merge into one long masked stretch. Interpolating long stretches is no longer
    // reliable on bright material (measured: errors larger than the crackle itself), so they are left alone.
    const std::size_t longest = cfg.maxRun + 2 * cfg.padSamples;
    std::size_t i = 0;
    while (i < len) {
        if (!local[i]) { ++i; continue; }
        const std::size_t s = i;
        while (i < len && local[i]) ++i;
        if (i - s > longest) std::fill(local.begin() + static_cast<std::ptrdiff_t>(s), local.begin() + static_cast<std::ptrdiff_t>(i), static_cast<unsigned char>(0));
    }
    for (std::size_t k = b0; k < b1; ++k) mask[k - first] = local[k - w0];
    runsOut += runs;
    return true;
}

// ---------------------------------------------------------------- repair list, item 9: the interpolation test

constexpr std::size_t kMaxBurstCap = 6; // widest burst the interpolation test can try
constexpr double kInterpolationK = 1.6; // interpolation-test threshold per unit of the "sensitivity_k" control
constexpr double kSingleChannelBar = 1.5; // a file that is not stereo has no second channel to prove a crackle with

// Local robust scale of |e| on [from, to), per kSub block: 1.4826 x the median |e| of the unmarked samples within
// span/2 on each side of the block.
void centredSigma(const std::vector<double>& e, const std::vector<unsigned char>& marked, std::size_t from, std::size_t to,
                  std::size_t span, std::vector<double>& out) {
    out.assign(e.size(), 0.0);
    std::vector<double> tmp;
    const std::size_t half = span / 2;
    for (std::size_t s = from; s < to; s += kSub) {
        const std::size_t sEnd = std::min(to, s + kSub);
        const std::size_t lo = s > from + half ? s - half : from, hi = std::min(to, sEnd + half);
        tmp.clear();
        for (std::size_t i = lo; i < hi; ++i)
            if (!marked[i]) tmp.push_back(std::fabs(e[i]));
        if (tmp.size() < 16) continue;
        auto mid = tmp.begin() + static_cast<std::ptrdiff_t>(tmp.size() / 2);
        std::nth_element(tmp.begin(), mid, tmp.end());
        const double sg = 1.4826 * *mid;
        for (std::size_t i = s; i < sEnd; ++i) out[i] = sg;
    }
}

// Inverse of the w x w Toeplitz matrix of ra[0..w-1] (Gauss-Jordan; the matrix is symmetric positive definite for an
// AR model's coefficient autocorrelation). Returns false if a pivot is not positive.
bool invertToeplitz(const std::vector<double>& ra, std::size_t w, double inv[kMaxBurstCap][kMaxBurstCap]) {
    double m[kMaxBurstCap][2 * kMaxBurstCap];
    for (std::size_t i = 0; i < w; ++i)
        for (std::size_t j = 0; j < w; ++j) {
            m[i][j] = ra[i > j ? i - j : j - i];
            m[i][w + j] = i == j ? 1.0 : 0.0;
        }
    for (std::size_t c = 0; c < w; ++c) {
        const double pv = m[c][c];
        if (!(pv > 1e-12 * ra[0])) return false;
        for (std::size_t j = 0; j < 2 * w; ++j) m[c][j] /= pv;
        for (std::size_t r = 0; r < w; ++r) {
            if (r == c) continue;
            const double f = m[r][c];
            for (std::size_t j = 0; j < 2 * w; ++j) m[r][j] -= f * m[c][j];
        }
    }
    for (std::size_t i = 0; i < w; ++i)
        for (std::size_t j = 0; j < w; ++j) inv[i][j] = m[i][w + j];
    return true;
}

// Marks crackle in the core [b0,b1) of one window with the leave-out interpolation test (Decrackle.h, steps 2'-4').
// Returns false if the block was abstained.
//
// With the forward prediction error e[n] = sum_k a[k] v[n-k], an added burst n on the samples S = [t, t+w) shows as
// e = H n + (the music's own error), where column j of H is the prediction filter a shifted to t+j. The least-squares
// estimate of n is R^-1 u, with u[i] = sum_k a[k] e[t+i+k] (the error correlated with the filter: the matched filter
// for a single added sample) and R the Toeplitz matrix of the filter's autocorrelation. That estimate IS the
// difference between the samples and their two-sided LSAR interpolation, and u'R^-1 u is the whitened energy it
// explains (chi-squared with w degrees of freedom on music alone, in units of the error variance).
bool markBlockInterp(const std::vector<double>& x, std::size_t b0, std::size_t b1, const CrackleConfig& cfg,
                     std::vector<unsigned char>& mask, std::size_t first, std::size_t& runsOut) {
    const std::size_t N = x.size(), p = cfg.arOrder;
    const std::size_t W = std::clamp<std::size_t>(cfg.maxBurst, 1, kMaxBurstCap);
    const std::size_t margin = p + cfg.localSamples / 2 + cfg.maxRun;
    const std::size_t w0 = b0 >= margin ? b0 - margin : 0;
    const std::size_t w1 = std::min(N, b1 + margin);
    const std::size_t len = w1 - w0;
    if (len < 4 * p + W + 1) return true;
    double energy = 0.0;
    for (std::size_t i = w0; i < w1; ++i) energy += x[i] * x[i];
    if (!(energy > 1e-20 * static_cast<double>(len))) return true;

    std::vector<unsigned char> local(mask.begin() + static_cast<std::ptrdiff_t>(w0 - first), mask.begin() + static_cast<std::ptrdiff_t>(w1 - first));
    std::span<const double> win(x.data() + w0, len);
    std::vector<double> v, ef(len), u(len), sg, pre2(len + 1);
    struct Candidate { double score; std::size_t t, w; };
    std::vector<Candidate> cand;
    const std::size_t c0 = b0 - w0, c1 = b1 - w0;
    const double bar = cfg.thresholdK * cfg.thresholdK;
    std::size_t runs = 0;
    for (int pass = 0; pass < cfg.passes; ++pass) {
        // the signal with everything marked so far repaired
        v.assign(win.begin(), win.end());
        bool anyMarked = false;
        for (auto m : local) anyMarked = anyMarked || m != 0;
        if (anyMarked && !repairWindow(v, local, 0, len, p)) {
            v.assign(win.begin(), win.end());
            fillLinear(v, local.data(), len);
        }
        auto model = ar::burg(std::span<const double>(v.data(), len), p);
        if (!model.ok) return true;
        std::fill(ef.begin(), ef.end(), 0.0);
        ar::forwardError(std::span<const double>(v.data(), len), model.a, ef);
        const auto ra = declick::coefficientAutocorrelation(model.a);
        centredSigma(ef, local, p, len, cfg.localSamples, sg);
        std::fill(u.begin(), u.end(), 0.0);
        for (std::size_t t = p; t + p < len; ++t) {
            double acc = 0.0;
            for (std::size_t k = 0; k <= p; ++k) acc += model.a[k] * ef[t + k];
            u[t] = acc;
        }
        double inv[kMaxBurstCap + 1][kMaxBurstCap][kMaxBurstCap];
        bool invOk[kMaxBurstCap + 1] = {};
        for (std::size_t w = 1; w <= W; ++w) invOk[w] = invertToeplitz(ra, w, inv[w]);
        for (std::size_t i = 0; i < len; ++i) pre2[i + 1] = pre2[i] + ef[i] * ef[i];

        cand.clear();
        for (std::size_t t = std::max(c0, 2 * p); t < c1 && t + p + W < len; ++t) {
            if (local[t] || !(sg[t] > 0.0)) continue;
            double best = 0.0;
            std::size_t bestW = 0;
            for (std::size_t w = 1; w <= W && t + w <= c1; ++w) {
                if (!invOk[w]) continue;
                double explained = 0.0;
                for (std::size_t i = 0; i < w; ++i)
                    for (std::size_t j = 0; j < w; ++j) explained += u[t + i] * inv[w][i][j] * u[t + j];
                // what the burst leaves unexplained in its own footprint, per sample: a noise burst or a hit starting
                // here leaves all of it, and is judged against that
                const double footprint = pre2[t + p + w] - pre2[t];
                const double left = std::max(0.0, footprint - explained) / static_cast<double>(p);
                const double score = explained / std::max(sg[t] * sg[t], left) - static_cast<double>(w - 1) * cfg.burstPenalty;
                if (score > best) { best = score; bestW = w; }
            }
            if (bestW && best > bar) cand.push_back({best, t, bestW});
        }
        std::sort(cand.begin(), cand.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
        bool added = false;
        for (const auto& c : cand) {
            bool clash = false;
            for (std::size_t k = c.t > 0 ? c.t - 1 : 0; k < std::min(len, c.t + c.w + 1) && !clash; ++k) clash = local[k] != 0;
            if (clash) continue; // its neighbour is repaired first; the next pass looks again
            double pk = 0.0;
            for (std::size_t k = c.t; k < c.t + c.w; ++k) pk = std::max(pk, std::fabs(win[k]));
            if (pk < cfg.minEventPeak) continue;
            for (std::size_t k = c.t; k < c.t + c.w; ++k) local[k] = 1;
            ++runs;
            added = true;
        }
        if (!added) break;
    }
    // density gate on the core
    std::size_t coreMarked = 0;
    for (std::size_t k = c0; k < c1; ++k) coreMarked += local[k];
    if (static_cast<double>(coreMarked) > cfg.maxDensity * static_cast<double>(b1 - b0)) return false;
    // merged stretches longer than a crackle are left alone, as in markBlock
    const std::size_t longest = cfg.maxRun + 2 * cfg.padSamples;
    std::size_t i = 0;
    while (i < len) {
        if (!local[i]) { ++i; continue; }
        const std::size_t s = i;
        while (i < len && local[i]) ++i;
        if (i - s > longest) std::fill(local.begin() + static_cast<std::ptrdiff_t>(s), local.begin() + static_cast<std::ptrdiff_t>(i), static_cast<unsigned char>(0));
    }
    for (std::size_t k = b0; k < b1; ++k) mask[k - first] = local[k - w0];
    runsOut += runs;
    return true;
}

} // namespace

// Every block is judged with the marks the block before it has just set (they reach into its margin), so the blocks belong in a row. To use every
// core all the same, all blocks are first judged as if nothing were marked before them; then every block whose neighbour did mark something in its
// margin is judged again with those marks, until each block has seen exactly what it would have seen in the row. The first block is right from the
// start and each round makes at least one more right, so this always ends, and it ends with the same marks as one block after another.
ChannelCrackle detectCrackle(const std::vector<double>& x, const CrackleConfig& cfg) {
    ChannelCrackle r;
    const std::size_t N = x.size();
    r.mask.assign(N, 0);
    const std::size_t B = N ? (N - 1) / cfg.blockSamples + 1 : 0, margin = cfg.arOrder + cfg.localSamples / 2 + cfg.maxRun;
    if (margin >= cfg.blockSamples) { // the margin reaches over more than one block: strictly in a row
        for (std::size_t b0 = 0; b0 < N; b0 += cfg.blockSamples) {
            const std::size_t b1 = std::min(N, b0 + cfg.blockSamples);
            ++r.blocks;
            const bool kept = cfg.interpolationTest ? markBlockInterp(x, b0, b1, cfg, r.mask, 0, r.runs) : markBlock(x, b0, b1, cfg, r.mask, 0, r.runs);
            if (!kept) ++r.blocksAbstained;
        }
    } else {
        struct Block { std::vector<unsigned char> before, own; std::size_t runs = 0; bool kept = true; }; // before: the marks it was judged with
        std::vector<Block> blocks(B);
        std::vector<std::size_t> todo(B);
        std::iota(todo.begin(), todo.end(), std::size_t{0});
        for (std::size_t round = 0; !todo.empty(); ++round) {
            const par::Share part(round == 0 ? 0.9 : 0.5);
            par::forEach(todo.size(), [&](std::size_t t) {
                Block& b = blocks[todo[t]];
                const std::size_t b0 = todo[t] * cfg.blockSamples, b1 = std::min(N, b0 + cfg.blockSamples), w0 = b0 >= margin ? b0 - margin : 0, w1 = std::min(N, b1 + margin);
                b.before.resize(b0 - w0, 0);
                // the window only, with the block at the same distance from its ends as in the song
                std::vector<unsigned char> mask(w1 - w0, 0);
                std::copy(b.before.begin(), b.before.end(), mask.begin());
                b.runs = 0;
                b.kept = cfg.interpolationTest ? markBlockInterp(x, b0, b1, cfg, mask, w0, b.runs) : markBlock(x, b0, b1, cfg, mask, w0, b.runs);
                b.own.assign(mask.begin() + static_cast<std::ptrdiff_t>(b0 - w0), mask.begin() + static_cast<std::ptrdiff_t>(b1 - w0));
            });
            todo.clear();
            for (std::size_t k = 1; k < B; ++k) {
                const auto& left = blocks[k - 1].own;
                auto& seen = blocks[k].before;
                const std::vector<unsigned char> now(left.end() - static_cast<std::ptrdiff_t>(std::min(seen.size(), left.size())), left.end());
                if (now == seen) continue;
                seen = now;
                todo.push_back(k);
            }
        }
        for (std::size_t k = 0; k < B; ++k) {
            std::copy(blocks[k].own.begin(), blocks[k].own.end(), r.mask.begin() + static_cast<std::ptrdiff_t>(k * cfg.blockSamples));
            r.runs += blocks[k].runs;
            ++r.blocks;
            if (!blocks[k].kept) ++r.blocksAbstained;
        }
    }
    for (auto m : r.mask) r.samplesMarked += m;
    return r;
}

std::vector<double> fillMasked(const std::vector<double>& x, const std::vector<unsigned char>& mask, const CrackleConfig& cfg) {
    std::vector<double> out = x;
    const std::size_t N = x.size(), p = cfg.arOrder, margin = 4 * p;
    par::forEach(N ? (N - 1) / cfg.blockSamples + 1 : 0, [&](std::size_t k) { // each block starts from the input and fills its own samples
        const std::size_t b0 = k * cfg.blockSamples, b1 = std::min(N, b0 + cfg.blockSamples);
        bool any = false;
        for (std::size_t i = b0; i < b1 && !any; ++i) any = mask[i] != 0;
        if (!any) return;
        const std::size_t w0 = b0 >= margin ? b0 - margin : 0, w1 = std::min(N, b1 + margin);
        std::vector<double> work(x.begin() + static_cast<std::ptrdiff_t>(w0), x.begin() + static_cast<std::ptrdiff_t>(w1));
        const std::vector<unsigned char> m(mask.begin() + static_cast<std::ptrdiff_t>(w0), mask.begin() + static_cast<std::ptrdiff_t>(w1));
        if (repairWindow(work, m, 0, w1 - w0, p))
            for (std::size_t i = b0; i < b1; ++i)
                if (mask[i]) out[i] = work[i - w0];
    });
    return out;
}

ChannelCrackle decrackleChannel(const std::vector<double>& x, const CrackleConfig& cfg, std::vector<double>& out) {
    ChannelCrackle r = detectCrackle(x, cfg);
    out = x;
    if (r.samplesMarked == 0) return r;
    const std::size_t N = x.size(), p = cfg.arOrder;
    const std::size_t margin = 4 * p;
    std::vector<double> work = x;
    for (std::size_t b0 = 0; b0 < N; b0 += cfg.blockSamples) {
        const std::size_t b1 = std::min(N, b0 + cfg.blockSamples);
        bool any = false;
        for (std::size_t i = b0; i < b1 && !any; ++i) any = r.mask[i] != 0;
        if (!any) continue;
        const std::size_t w0 = b0 >= margin ? b0 - margin : 0;
        const std::size_t w1 = std::min(N, b1 + margin);
        if (!repairWindow(work, r.mask, w0, w1, p)) continue;
        for (std::size_t i = b0; i < b1; ++i)
            if (r.mask[i]) out[i] = work[i];
        // restore the window outside the core so the next block starts from the input again
        for (std::size_t i = w0; i < w1; ++i)
            if (i < b0 || i >= b1) work[i] = x[i];
    }
    // samples that could not be estimated (window edges) keep their input value; mask reflects what changed
    for (std::size_t i = 0; i < N; ++i)
        if (r.mask[i] && out[i] == x[i]) { r.mask[i] = 0; --r.samplesMarked; }
    return r;
}

// ------------------------------------------------------------------ engine wrapper

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Correction strength", Unit::Percent, 0.0, 100.0, 0.0,
         "Weight w of the correction y = x + w(s_hat - x) on crackle samples. 0% leaves audio bit-identical."},
        {"sensitivity_k", "Detection threshold", Unit::Ratio, 3.0, 20.0, 5.0,
         "Local robust-sigma multiple the AR prediction error must exceed (higher = fewer detections)."},
        {"ar_order", "AR model order", Unit::Count, 8.0, 128.0, 48.0, "Order p of the autoregressive model."},
        {"max_run_samples", "Longest crackle", Unit::Count, 1.0, 16.0, 6.0,
         "Longer suspect runs are left to the click engine or treated as music."},
        {"max_density_pct", "Abstain above density", Unit::Percent, 0.5, 30.0, 10.0,
         "A block where more than this share of samples looks like crackle is left untouched."},
    };
}
} // namespace

DecrackleEngine::DecrackleEngine() : params_(makeSpecs()) {}

EngineCapabilities DecrackleEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.decrackle";
    c.name = "CounterWave Decrackle";
    c.version = "0.1.0";
    c.algorithm = "Iterative Burg AR(p) leave-out interpolation test for 1-3 sample bursts (matched filter in the "
                  "prediction-error domain, local median and footprint scaling), detection and interpolation iterated; "
                  "stereo: side-signal look and one-channel ownership test; density gate; joint multi-gap LSAR "
                  "(Janssen 1986) reconstruction";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = true;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DecrackleEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> DecrackleEngine::setParameter(const std::string& id, double v) {
    if ((id == "ar_order" || id == "max_run_samples") && v != std::floor(v)) return std::unexpected("parameter '" + id + "' must be a whole number");
    return params_.set(id, v);
}
std::expected<double, std::string> DecrackleEngine::parameter(const std::string& id) const { return params_.get(id); }
void DecrackleEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string DecrackleEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> DecrackleEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

CrackleConfig DecrackleEngine::config() const {
    CrackleConfig c;
    // Repair list, item 9. The "sensitivity_k" control keeps its range and its default of 5; the interpolation test
    // needs 1.6 times that for the same control position (8 at the default: see CrackleConfig::thresholdK).
    c.thresholdK = kInterpolationK * params_.at("sensitivity_k");
    c.arOrder = static_cast<std::size_t>(params_.at("ar_order"));
    c.maxRun = static_cast<std::size_t>(params_.at("max_run_samples"));
    c.maxDensity = params_.at("max_density_pct") / 100.0;
    const double scale = sampleRate_ / 44100.0;
    c.blockSamples = std::max<std::size_t>(8 * c.arOrder, static_cast<std::size_t>(2048.0 * scale));
    c.localSamples = std::max<std::size_t>(256, static_cast<std::size_t>(1024.0 * scale));
    // a crackle of 3 samples at 44.1/48 kHz is 6 samples at 96 kHz
    c.maxBurst = std::clamp<std::size_t>(static_cast<std::size_t>(std::lround(3.0 * sampleRate_ / 48000.0)), 3, kMaxBurstCap);
    return c;
}

namespace {

// One event per contiguous marked run of a channel mask.
void appendRuns(const std::vector<unsigned char>& mask, int channel, std::vector<DetectedEvent>& events) {
    std::size_t i = 0;
    while (i < mask.size()) {
        if (!mask[i]) { ++i; continue; }
        const std::size_t s = i;
        while (i < mask.size() && mask[i]) ++i;
        DetectedEvent ev;
        ev.channel = channel;
        ev.start = s;
        ev.length = i - s;
        ev.kind = "crackle";
        ev.confidence = 0.5;
        events.push_back(ev);
    }
}

// Burst protection (same rule family as the click engine). A dense burst of crackle events (>= 8, gaps <= 100 ms)
// that mostly happens in both channels at the same instant (within 0.3 ms) is a musical transient pattern (a
// hi-hat roll, a strum) and is reported as "protected-transient", never repaired. Found on a real Suno song on
// 2026-12-12: the producer's clean 7.9-8.4 s roll in "FUCK YOUR INDUSTRY" fired 94 crackle events at its stroke
// onsets, 81% of them stereo-coincident. Crackle that is independent per channel is rarely coincident (about 12%
// by chance at 200 crackles per second), so it stays repairable.
void protectBursts(std::vector<DetectedEvent>& events, double fs) {
    if (events.empty()) return;
    const auto maxGap = static_cast<std::size_t>(0.100 * fs);
    const auto coincide = std::max<std::size_t>(1, static_cast<std::size_t>(0.0003 * fs));
    std::vector<std::size_t> idx(events.size());
    for (std::size_t k = 0; k < idx.size(); ++k) idx[k] = k;
    std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return events[a].start < events[b].start; });
    std::size_t i = 0;
    while (i < idx.size()) {
        std::size_t j = i + 1;
        while (j < idx.size() && events[idx[j]].start <= events[idx[j - 1]].start + events[idx[j - 1]].length + maxGap) ++j;
        const std::size_t n = j - i;
        if (n >= 8) {
            std::size_t paired = 0;
            for (std::size_t a = i; a < j; ++a) {
                const auto& ea = events[idx[a]];
                bool found = false;
                for (std::size_t b = (a >= i + 16 ? a - 16 : i); b < std::min(j, a + 17) && !found; ++b) {
                    const auto& eb = events[idx[b]];
                    if (eb.channel == ea.channel) continue;
                    const std::size_t d = ea.start > eb.start ? ea.start - eb.start : eb.start - ea.start;
                    found = d <= coincide;
                }
                paired += found;
            }
            if (paired * 10 >= n * 6)
                for (std::size_t a = i; a < j; ++a) events[idx[a]].kind = "protected-transient";
        }
        i = j;
    }
}

} // namespace

DetectionResult DecrackleEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.decrackle";
    const auto cfg = config();
    const std::size_t N = in.frames();
    const bool stereo = in.channels() == 2 && N > 0;
    std::size_t runs = 0, abst = 0, blocks = 0;

    // ---- 1. What is crackle (repair list, items 9 and 17; Decrackle.h, steps 2'-6').
    // One channel on its own cannot prove that a spike is not the music, so a file that is not stereo is judged at
    // kSingleChannelBar times the bar. (QA mix, left channel only: the clean song changed by -50 dB at 1x, -56 dB at
    // 1.25x, -63 dB at 1.5x; 1.3.1 changed it by -52 dB.)
    auto look = cfg;
    if (!stereo) look.thresholdK *= kSingleChannelBar;
    std::vector<std::vector<unsigned char>> masks(static_cast<std::size_t>(in.channels())), oldMasks(masks.size());
    std::vector<ChannelCrackle> looks(masks.size());
    std::vector<double> side(stereo ? N : 0);
    for (std::size_t i = 0; i < side.size(); ++i) side[i] = 0.5 * (in.channel(0)[i] - in.channel(1)[i]);
    std::vector<unsigned char> sideMask;
    auto old = cfg; // the 1.3.1 look, used for the report only (step 2)
    old.interpolationTest = false;
    old.thresholdK = params_.at("sensitivity_k");
    old.passes = 3;
    {   // every look works on its own, so they run side by side
        std::vector<std::function<void()>> all;
        std::vector<double> worth;
        for (std::size_t c = 0; c < masks.size(); ++c) {
            all.push_back([&, c] { looks[c] = detectCrackle(in.channel(static_cast<int>(c)), look); });
            worth.push_back(1.0);
            if (masks.size() < 2) continue;
            all.push_back([&, c] { oldMasks[c] = detectCrackle(in.channel(static_cast<int>(c)), old).mask; });
            worth.push_back(0.6);
        }
        if (stereo) { all.push_back([&] { sideMask = detectCrackle(side, look).mask; }); worth.push_back(1.0); }
        const par::Share part(0.97);
        par::forEach(worth, [&](std::size_t i) { all[i](); });
    }
    for (std::size_t c = 0; c < masks.size(); ++c) {
        auto& d = looks[c];
        runs += d.runs;
        abst += d.blocksAbstained;
        blocks += d.blocks;
        masks[c] = std::move(d.mask);
    }
    // Stereo: whose crackle is it? Crackle sits in one channel. A centre-panned drum hit or a voice pulse sits in
    // both, and with a single channel to look at the two cannot be told apart: 1.3.1 changed the clean QA mix by
    // -54 dB re song at exactly those hits. So
    //   - the same test also runs on the side signal (L-R)/2, where the centre of the mix cancels and one-channel
    //     crackle stands far out (it finds 300-700 more crackles per 8 s of full mix);
    //   - every marked run, from the left, the right or the side look, is filled in both channels, and it is crackle
    //     of one channel only if the fill removes ownerRatio times more energy there than in the other.
    // A run that shows in both channels is the music. It is counted ("runs_in_both_channels") and left alone.
    std::size_t sharedRuns = 0, sideRuns = 0;
    if (stereo) {
        const auto& xl = in.channel(0);
        const auto& xr = in.channel(1);
        std::vector<unsigned char> any(N, 0);
        for (std::size_t i = 0; i < N; ++i) any[i] = static_cast<unsigned char>(masks[0][i] | masks[1][i] | sideMask[i]);
        std::vector<double> fl, fr;
        par::together({[&] { fl = fillMasked(xl, any, cfg); }, [&] { fr = fillMasked(xr, any, cfg); }});
        std::vector<unsigned char> own[2] = {std::vector<unsigned char>(N, 0), std::vector<unsigned char>(N, 0)};
        std::size_t i = 0;
        while (i < N) {
            if (!any[i]) { ++i; continue; }
            const std::size_t s = i;
            while (i < N && any[i]) ++i;
            double removed[2] = {0.0, 0.0};
            for (std::size_t k = s; k < i; ++k) {
                removed[0] += (xl[k] - fl[k]) * (xl[k] - fl[k]);
                removed[1] += (xr[k] - fr[k]) * (xr[k] - fr[k]);
            }
            const std::size_t ch = removed[0] >= removed[1] ? 0 : 1;
            if (!(removed[ch] > 0.0)) continue; // could not be filled (file edge): nothing to say
            if (removed[ch] >= cfg.ownerRatio * removed[1 - ch]) {
                bool ownLook = false;
                for (std::size_t k = s; k < i; ++k) ownLook = ownLook || masks[ch][k] != 0;
                sideRuns += ownLook ? 0 : 1;
                std::fill(own[ch].begin() + static_cast<std::ptrdiff_t>(s), own[ch].begin() + static_cast<std::ptrdiff_t>(i), static_cast<unsigned char>(1));
            } else {
                ++sharedRuns;
            }
        }
        masks[0] = std::move(own[0]);
        masks[1] = std::move(own[1]);
        // 1.3.3: and the side signal must hold it (SideCheck.h). The two fills above come from two models, and where the music has a corner
        // that both channels share, one of them may happen to follow it and the other not.
        std::vector<DetectedEvent> found;
        for (int c = 0; c < 2; ++c) appendRuns(masks[static_cast<std::size_t>(c)], c, found);
        AudioBuffer tried;
        ProcessReport ignored;
        std::vector<unsigned char> shared;
        repair(in, found, 1.0, tried, ignored, shared);
        for (std::size_t k = 0; k < found.size(); ++k) {
            if (!shared[k]) continue;
            auto& m = masks[static_cast<std::size_t>(found[k].channel)];
            std::fill_n(m.begin() + static_cast<std::ptrdiff_t>(found[k].start), found[k].length, static_cast<unsigned char>(0));
            ++sharedRuns;
        }
    }
    for (int c = 0; c < in.channels(); ++c) appendRuns(masks[static_cast<std::size_t>(c)], c, r.events);
    // The 1.3.1 burst rule still applies to what is left: one-channel events that keep arriving in both channels
    // within 0.3 ms of each other (a wide-miked roll, where the two channels are a few samples apart).
    if (in.channels() >= 2) protectBursts(r.events, in.sampleRate());

    // ---- 2. What is reported and left alone. The 1.3.1 look (single-sample forward/backward test at the control's
    // own bar) is much the better finder of dense stereo-coincident bursts: on the real Suno excerpts it puts 163
    // runs inside the corrupted 153.3-154.2 s (6 outside) and 92 inside the clean 7.85-8.45 s roll (2 outside), where
    // the interpolation test finds 0 and 8. It keeps running, for the report only: the bursts it protects are listed
    // as "protected-transient" exactly as in 1.3.1, and nothing it finds is repaired.
    std::size_t reportedOnly = 0;
    if (in.channels() >= 2) {
        std::vector<DetectedEvent> legacy;
        for (int c = 0; c < in.channels(); ++c) appendRuns(oldMasks[static_cast<std::size_t>(c)], c, legacy);
        protectBursts(legacy, in.sampleRate());
        for (const auto& ev : legacy) {
            if (ev.kind != "protected-transient") continue;
            const auto& m = masks[static_cast<std::size_t>(ev.channel)];
            bool listed = false;
            for (std::size_t k = ev.start; k < std::min(m.size(), ev.start + ev.length) && !listed; ++k) listed = m[k] != 0;
            if (listed) continue; // already an event of step 1
            r.events.push_back(ev);
            ++reportedOnly;
        }
    }

    std::size_t marked = 0, protectedEvents = 0;
    for (const auto& ev : r.events) {
        if (ev.kind == "crackle") marked += ev.length;
        else ++protectedEvents;
    }
    const double secs = in.sampleRate() > 0 ? in.durationSeconds() : 0.0;
    r.diagnostics["runs_in_both_channels"] = static_cast<double>(sharedRuns);
    r.diagnostics["runs_from_side_look"] = static_cast<double>(sideRuns);
    r.diagnostics["protected_reported_only"] = static_cast<double>(reportedOnly);
    r.diagnostics["protected_transients"] = static_cast<double>(protectedEvents);
    r.diagnostics["crackle_events"] = static_cast<double>(r.events.size() - protectedEvents);
    r.diagnostics["crackle_per_second"] = secs > 0 ? static_cast<double>(r.events.size() - protectedEvents) / secs / std::max(1, in.channels()) : 0.0;
    r.diagnostics["samples_marked"] = static_cast<double>(marked);
    r.diagnostics["blocks_abstained"] = static_cast<double>(abst);
    r.diagnostics["blocks"] = static_cast<double>(blocks);
    (void)runs;
    return r;
}

std::expected<ProcessReport, std::string> DecrackleEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                   AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    std::vector<unsigned char> shared;
    repair(in, approved.events, w, out, rep, shared);
    const auto left = std::count(shared.begin(), shared.end(), static_cast<unsigned char>(1));
    if (left > 0) rep.notes.push_back(std::to_string(left) + " spot(s) left alone: both channels carry the same there, so it is the music");
    return rep;
}

void DecrackleEngine::repair(const AudioBuffer& in, const std::vector<DetectedEvent>& approved, double w, AudioBuffer& out, ProcessReport& rep,
                             std::vector<unsigned char>& shared) const {
    out = in;
    const auto cfg = config();
    const std::size_t p = cfg.arOrder, margin = 4 * p;
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        std::vector<unsigned char> mask(x.size(), 0);
        std::size_t evs = 0;
        for (const auto& e : approved) {
            if (e.channel != c || e.kind != "crackle") continue;
            for (std::size_t k = e.start; k < std::min(x.size(), e.start + e.length); ++k) mask[k] = 1;
            ++evs;
        }
        if (!evs) continue;
        auto& y = out.channel(c);
        std::vector<unsigned char> failed((x.size() - 1) / cfg.blockSamples + 1, 0);
        par::forEach(failed.size(), [&](std::size_t block) { // each block starts from the input and repairs its own samples
            const std::size_t b0 = block * cfg.blockSamples, b1 = std::min(x.size(), b0 + cfg.blockSamples);
            bool any = false;
            for (std::size_t i = b0; i < b1 && !any; ++i) any = mask[i] != 0;
            if (!any) return;
            const std::size_t w0 = b0 >= margin ? b0 - margin : 0, w1 = std::min(x.size(), b1 + margin);
            std::vector<double> work(x.begin() + static_cast<std::ptrdiff_t>(w0), x.begin() + static_cast<std::ptrdiff_t>(w1));
            const std::vector<unsigned char> m(mask.begin() + static_cast<std::ptrdiff_t>(w0), mask.begin() + static_cast<std::ptrdiff_t>(w1));
            if (!repairWindow(work, m, 0, w1 - w0, p)) { failed[block] = 1; return; }
            for (std::size_t i = b0; i < b1; ++i)
                if (mask[i]) y[i] = x[i] + w * (work[i - w0] - x[i]);
        });
        for (auto f : failed) rep.eventsSkipped += f;
        rep.eventsRepaired += evs;
    }
    shared = declick::undoShared(in, out, approved, w, p);
    for (auto s : shared) {
        rep.eventsRepaired -= s;
        rep.eventsSkipped += s;
    }
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) rep.samplesModified += out.channel(c)[i] != in.channel(c)[i] ? 1u : 0u;
    rep.samplesEstimated += rep.samplesModified;
}

} // namespace cw::decrackle
