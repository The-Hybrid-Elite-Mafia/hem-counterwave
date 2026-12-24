#include "engines/declip/Declip.h"

#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Stft.h"
#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numeric>
#include <span>

namespace cw::declip {

DeclipConfig configForRate(double sr) {
    DeclipConfig c;
    c.blockSize = sr <= 64000.0 ? 1024 : (sr <= 128000.0 ? 2048 : 4096);
    c.hop = c.blockSize / 4;
    const std::size_t scale = c.blockSize / 1024; // the AR step covers the same time at every rate
    c.arMaxRun *= scale;
    c.arOrder *= scale;
    c.arContext = c.blockSize;
    return c;
}

ClipAnalysis analyzeClipping(const std::vector<double>& x, const DeclipConfig& cfg) {
    ClipAnalysis a;
    a.mask.assign(x.size(), 0);
    if (x.empty()) return a;
    const double hi = *std::max_element(x.begin(), x.end()), lo = *std::min_element(x.begin(), x.end());
    constexpr std::size_t kMinPlateau = 3; // an unclipped peak almost never repeats its exact extreme 3 times in a row
    auto polarity = [&](double extreme, signed char sign) -> double {
        if (sign > 0 ? !(extreme > 0.0) : !(extreme < 0.0)) return 0.0;
        const double level = extreme * (1.0 - 1e-6);
        auto at = [&](std::size_t i) { return sign > 0 ? x[i] >= level : x[i] <= level; };
        std::size_t plateaus = 0;
        for (std::size_t i = 0; i < x.size();) {
            if (!at(i)) { ++i; continue; }
            std::size_t j = i;
            while (j < x.size() && at(j)) ++j;
            if (j - i >= kMinPlateau) ++plateaus;
            i = j;
        }
        // Second rule, for short-run material (cymbals, noise): the exact extreme is a pile-up. At least 8 samples
        // sit there and they outnumber, 2 to 1, all samples between 98% and that extreme (a sine or any smooth peak
        // has more samples just under its peak than at it).
        std::size_t atExtreme = 0, under = 0;
        for (double v : x) {
            const double a2 = sign > 0 ? v : -v, e2 = sign > 0 ? extreme : -extreme, l2 = sign > 0 ? level : -level;
            if (a2 >= l2) ++atExtreme;
            else if (a2 >= 0.98 * e2) ++under;
        }
        bool pileUp = atExtreme >= 8 && atExtreme >= 2 * under;
        if (pileUp && plateaus < cfg.minRuns) {
            // v1.3.1 (QA harness): an exactly repeating waveform (a 19 + 20 kHz test tone at 48 kHz repeats every 48
            // samples; a sample-exact loop) repeats its extreme exactly too, and 6000 single peaks were "repaired".
            // Clipping flattens different music to one level, so the samples around each hit differ. When most hits
            // are exact copies of the previous hit's surroundings (+-16 samples), it is repetition, not clipping.
            constexpr std::size_t kCtx = 16;
            const double tol = 1e-5 * std::fabs(extreme); // float rounding of a computed tone may differ by an ulp
            std::size_t prev = x.size(), hits = 0, copies = 0;
            for (std::size_t i = kCtx; i + kCtx < x.size(); ++i) {
                if (!at(i)) continue;
                if (prev < x.size() && i > prev + kCtx) {
                    ++hits;
                    bool same = true;
                    for (std::size_t d = 0; d <= 2 * kCtx && same; ++d) same = std::fabs(x[prev - kCtx + d] - x[i - kCtx + d]) <= tol;
                    copies += same ? 1 : 0;
                }
                prev = i;
            }
            if (hits > 0 && 2 * copies >= hits) pileUp = false;
        }
        if (plateaus < cfg.minRuns && !pileUp) return 0.0;
        for (std::size_t i = 0; i < x.size(); ++i)
            if (at(i)) a.mask[i] = sign;
        return level;
    };
    // Fallback (v1.3.1, QA harness): a click or two louder than the clip level hides it from the rules above, which
    // only look at the extreme (10 clicks hid all 575 clipped samples of a test song). Only when they find nothing:
    // the most frequent exact plateau value (runs of >= 3 identical samples) at >= half the extreme is the clip level
    // when it has >= minRuns runs and what lies beyond it is a few short excursions (clicks: at most max(2, runs/4)
    // excursions, none longer than 8 samples, fewer samples than the plateaus). Music has no repeated exact value with
    // only spikes above it, so the path songs took before is unchanged.
    auto hiddenPolarity = [&](double extreme, signed char sign) -> double {
        if (sign > 0 ? !(extreme > 0.0) : !(extreme < 0.0)) return 0.0;
        const double ext = std::fabs(extreme);
        std::vector<std::pair<double, std::size_t>> runsAt; // (level, run length)
        for (std::size_t i = 0; i < x.size();) {
            const double v = x[i];
            std::size_t j = i + 1;
            while (j < x.size() && std::fabs(x[j] - v) <= 1e-9 * std::fabs(v)) ++j;
            if (j - i >= kMinPlateau && sign * v >= 0.5 * ext) runsAt.emplace_back(v, j - i);
            i = j;
        }
        if (runsAt.empty()) return 0.0;
        std::sort(runsAt.begin(), runsAt.end());
        double bestLevel = 0.0;
        std::size_t bestRuns = 0, bestSamples = 0;
        for (std::size_t i = 0; i < runsAt.size();) {
            std::size_t j = i, n = 0;
            while (j < runsAt.size() && std::fabs(runsAt[j].first - runsAt[i].first) <= 1e-9 * std::fabs(runsAt[i].first)) n += runsAt[j++].second;
            if (j - i > bestRuns) { bestRuns = j - i; bestSamples = n; bestLevel = runsAt[i].first; }
            i = j;
        }
        if (bestRuns < cfg.minRuns) return 0.0;
        const double level = bestLevel * (1.0 - 1e-6);
        const double over = bestLevel * (1.0 + 1e-6);
        auto beyond = [&](std::size_t i) { return sign > 0 ? x[i] > over : x[i] < over; };
        std::size_t excursions = 0, longest = 0, beyondSamples = 0;
        for (std::size_t i = 0; i < x.size();) {
            if (!beyond(i)) { ++i; continue; }
            std::size_t j = i;
            while (j < x.size() && beyond(j)) ++j;
            ++excursions;
            longest = std::max(longest, j - i);
            beyondSamples += j - i;
            i = j;
        }
        if (excursions > std::max<std::size_t>(2, bestRuns / 4) || longest > 8 || beyondSamples >= bestSamples) return 0.0;
        for (std::size_t i = 0; i < x.size(); ++i)
            if ((sign > 0 ? x[i] >= level : x[i] <= level) && !beyond(i)) a.mask[i] = sign;
        return level;
    };
    a.posLevel = polarity(hi, 1);
    a.negLevel = polarity(lo, -1);
    if (a.posLevel == 0.0) a.posLevel = hiddenPolarity(hi, 1);
    if (a.negLevel == 0.0) a.negLevel = hiddenPolarity(lo, -1);
    for (std::size_t i = 0; i < x.size();) {
        if (!a.mask[i]) { ++i; continue; }
        std::size_t j = i;
        while (j < x.size() && a.mask[j] == a.mask[i]) ++j;
        ++a.runs;
        a.clippedSamples += j - i;
        a.longestRun = std::max(a.longestRun, j - i);
        i = j;
    }
    return a;
}

namespace {

struct SpadeBlock {
    std::size_t n, m;
    stft::FftPlan plan;
    std::vector<std::complex<double>> buf, z, u, ax;
    std::vector<double> mag;
    std::vector<std::size_t> order;
    explicit SpadeBlock(std::size_t blockSize)
        : n(blockSize), m(2 * blockSize), plan(2 * blockSize), buf(m), z(m), u(m), ax(m), mag(m / 2 + 1), order(m / 2 + 1) {}

    // A x: unitary DFT of x zero-padded to 2n
    void analysis(const std::vector<double>& x, std::vector<std::complex<double>>& out) {
        const double s = 1.0 / std::sqrt(static_cast<double>(m));
        for (std::size_t i = 0; i < n; ++i) out[i] = x[i] * s;
        for (std::size_t i = n; i < m; ++i) out[i] = 0.0;
        plan.forward(out);
    }
    // A^H c (first n samples, real part)
    void synthesis(std::vector<std::complex<double>>& c, std::vector<double>& x) {
        plan.inverse(c); // includes 1/m
        const double s = std::sqrt(static_cast<double>(m));
        for (std::size_t i = 0; i < n; ++i) x[i] = c[i].real() * s;
    }
    // keep the k largest conjugate pairs of v (in place)
    void hardThreshold(std::vector<std::complex<double>>& v, std::size_t k) {
        const std::size_t half = m / 2;
        if (k > half) return;
        for (std::size_t j = 0; j <= half; ++j) mag[j] = std::norm(v[j]);
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::nth_element(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(k), order.end(),
                         [&](std::size_t a, std::size_t b) { return mag[a] > mag[b]; });
        for (std::size_t r = k; r <= half; ++r) {
            const std::size_t j = order[r];
            v[j] = 0.0;
            if (j != 0 && j != half) v[m - j] = 0.0;
        }
    }
};

// consistency set: reliable samples equal the observation; a clipped sample is at least as large (in its own
// polarity) as the observed clipped value
void project(std::vector<double>& x, const std::vector<double>& y, const signed char* mask, double cap) {
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (mask[i] == 0) x[i] = y[i];
        else if (mask[i] > 0) x[i] = std::clamp(x[i], y[i], cap * y[i]);
        else x[i] = std::clamp(x[i], cap * y[i], y[i]);
    }
}

} // namespace

std::vector<double> spadeDeclip(const std::vector<double>& x, const ClipAnalysis& clip, const DeclipConfig& cfg, DeclipStats* stats) {
    std::vector<double> out = x;
    if (!clip.clipped() || x.size() < cfg.blockSize) return out;
    const std::size_t n = cfg.blockSize, len = x.size();
    SpadeBlock sb(n);
    const auto hann = stft::hannPeriodic(n);
    std::vector<double> acc(len, 0.0), wacc(len, 0.0);
    std::vector<double> y(n), xb(n), tmp(n);
    DeclipStats st;
    std::vector<std::size_t> starts;
    for (std::size_t s = 0; s + n <= len; s += cfg.hop) starts.push_back(s);
    if (starts.empty() || starts.back() + n < len) starts.push_back(len - n);
    for (const std::size_t s : starts) {
        bool any = false;
        for (std::size_t i = s; i < s + n && !any; ++i) any = clip.mask[i] != 0;
        if (!any) continue;
        ++st.blocks;
        for (std::size_t i = 0; i < n; ++i) y[i] = x[s + i];
        const double ynorm = std::sqrt(std::inner_product(y.begin(), y.end(), y.begin(), 0.0));
        const double tol = cfg.relativeTolerance * std::max(ynorm, 1e-12);
        xb = y;
        std::fill(sb.u.begin(), sb.u.end(), std::complex<double>(0.0));
        sb.analysis(xb, sb.ax);
        std::size_t k = 1, it = 0;
        bool converged = false;
        for (; it < cfg.maxIterations; ++it) {
            for (std::size_t j = 0; j < sb.m; ++j) sb.z[j] = sb.ax[j] + sb.u[j];
            sb.hardThreshold(sb.z, k);
            for (std::size_t j = 0; j < sb.m; ++j) sb.buf[j] = sb.z[j] - sb.u[j];
            sb.synthesis(sb.buf, xb);
            project(xb, y, clip.mask.data() + s, cfg.maxOvershoot);
            sb.analysis(xb, sb.ax);
            double r2 = 0.0;
            for (std::size_t j = 0; j < sb.m; ++j) r2 += std::norm(sb.ax[j] - sb.z[j]);
            if (std::sqrt(r2) <= tol) { converged = true; ++it; break; }
            for (std::size_t j = 0; j < sb.m; ++j) sb.u[j] += sb.ax[j] - sb.z[j];
            k += std::max<std::size_t>(1, k / cfg.growthDivisor); // sparsity grows by 1, then by 5% per iteration
        }
        st.iterationsTotal += it;
        st.blocksNotConverged += converged ? 0 : 1;
        for (std::size_t i = 0; i < n; ++i) {
            if (!clip.mask[s + i]) continue;
            const double w = hann[i] + 1e-3;
            acc[s + i] += w * xb[i];
            wacc[s + i] += w;
        }
    }
    for (std::size_t i = 0; i < len; ++i)
        if (clip.mask[i] && wacc[i] > 0.0) {
            const double v = acc[i] / wacc[i]; // rounding of the blend must not cross back under the observation
            out[i] = clip.mask[i] > 0 ? std::max(v, x[i]) : std::min(v, x[i]);
            st.restoredPeak = std::max(st.restoredPeak, std::fabs(out[i]));
        }
    if (stats) *stats = st;
    return out;
}

namespace {
// phi(a) / (1 - Phi(a)): how many standard deviations the mean of a Gaussian lies above its own mean when all that is
// known is that the value is at least a deviations above it (inverse Mills ratio; series for large a)
double millsRatio(double a) {
    if (a > 8.0) {
        const double a2 = a * a;
        return a + 1.0 / a - 2.0 / (a * a2) + 10.0 / (a2 * a2 * a);
    }
    const double phi = 0.3989422804014327 * std::exp(-0.5 * a * a); // 1 / sqrt(2 pi)
    return phi / std::max(0.5 * std::erfc(0.7071067811865476 * a), 1e-300);
}
} // namespace

void refineShortRuns(const std::vector<double>& x, const ClipAnalysis& clip, const DeclipConfig& cfg, std::vector<double>& est,
                     DeclipStats* stats) {
    const std::size_t N = x.size(), p = cfg.arOrder, ctx = cfg.arContext;
    if (!clip.clipped() || cfg.arMaxRun == 0 || p < 2 || ctx < 4 * p || est.size() != N || clip.mask.size() != N) return;
    // todo: +1 / -1 on the samples of short runs that are still to be rebuilt. Everything else is known signal:
    // samples that never clipped, long runs (they hold the A-SPADE estimate) and short runs already rebuilt.
    std::vector<signed char> todo(N, 0);
    std::size_t runs = 0;
    for (std::size_t i = 0; i < N;) {
        if (!clip.mask[i]) { ++i; continue; }
        std::size_t j = i;
        while (j < N && clip.mask[j] == clip.mask[i]) ++j;
        if (j - i <= cfg.arMaxRun) {
            for (std::size_t k = i; k < j; ++k) todo[k] = clip.mask[k];
            ++runs;
        }
        i = j;
    }
    if (!runs) return;
    std::vector<double> work = est;
    for (std::size_t i = 0; i < N; ++i)
        if (todo[i]) work[i] = x[i];
    const double settle = 1e-7 * std::max(std::fabs(clip.posLevel), std::fabs(clip.negLevel));
    std::vector<double> w, err;
    std::vector<signed char> m; // per window sample: 0 known, +1 / -1 unknown in this group, 2 unknown but not in this group
    std::vector<std::span<const double>> segs;
    std::size_t rebuilt = 0;
    for (std::size_t i = 0; i < N; ++i) {
        if (!todo[i]) continue;
        // a group: short runs whose prediction equations share samples (gaps of less than the order), at most ctx long
        const std::size_t s = i;
        std::size_t e = i + 1;
        for (std::size_t k = e; k < N && k < e + p && e - s < ctx; ++k)
            if (todo[k]) e = k + 1;
        const std::size_t w0 = s > ctx ? s - ctx : 0, w1 = std::min(N, e + ctx), L = w1 - w0;
        w.assign(work.begin() + static_cast<std::ptrdiff_t>(w0), work.begin() + static_cast<std::ptrdiff_t>(w1));
        m.assign(L, 0);
        for (std::size_t g = 0; g < L; ++g)
            if (todo[w0 + g]) m[g] = (w0 + g >= s && w0 + g < e) ? todo[w0 + g] : static_cast<signed char>(2);
        err.assign(L, 0.0);
        bool solved = false;
        for (std::size_t pass = 0; pass < cfg.arPasses; ++pass) {
            // the model is fitted to the stretches without unknown samples; from the second pass on this group's own
            // estimates count as signal
            auto outside = [&](std::size_t g) { return pass == 0 ? m[g] != 0 : m[g] == 2; };
            segs.clear();
            std::size_t usable = 0;
            for (std::size_t k = 0, rs = 0; k <= L; ++k) {
                if (k < L && !outside(k)) continue;
                if (k > rs + p) { segs.emplace_back(w.data() + rs, k - rs); usable += k - rs; }
                rs = k + 1;
            }
            const std::size_t pp = std::min(p, usable / 4);
            if (pp < 2) break;
            const auto model = ar::burg(segs, pp);
            if (!model.ok) break;
            const auto& a = model.a;
            // prediction error of the window; its scale comes from the equations that touch no unknown sample
            double se = 0.0;
            std::size_t ne = 0;
            for (std::size_t n = pp; n < L; ++n) {
                double v = 0.0;
                bool clean = true;
                for (std::size_t k = 0; k <= pp; ++k) { v += a[k] * w[n - k]; clean = clean && !outside(n - k); }
                err[n] = v;
                if (clean) { se += v * v; ++ne; }
            }
            if (ne < 8) break;
            const double sigma = std::sqrt(se / static_cast<double>(ne));
            if (pass == 0) {
                // tonal surroundings (the model predicts most of the signal): the sparse estimate stays
                double sp = 0.0;
                std::size_t np = 0;
                for (std::size_t n = 0; n < L; ++n)
                    if (!m[n]) { sp += w[n] * w[n]; ++np; }
                const double gain = np ? (sp / static_cast<double>(np)) / std::max(sigma * sigma, 1e-300) : 0.0;
                if (gain >= std::pow(10.0, cfg.arMaxGainDb / 10.0)) break;
            }
            for (std::size_t sweep = 0; sweep < cfg.arSweeps; ++sweep) {
                double moved = 0.0;
                for (std::size_t g = s - w0; g < e - w0; ++g) {
                    if (m[g] != 1 && m[g] != -1) continue;
                    // the equations that contain sample g are quadratic in it: least-squares value mu, spread sd
                    double q = 0.0, r = 0.0;
                    for (std::size_t k = 0; k <= pp && g + k < L; ++k) {
                        if (g + k < pp) continue;
                        q += a[k] * a[k];
                        r += a[k] * (err[g + k] - a[k] * w[g]);
                    }
                    if (!(q > 0.0)) continue;
                    const double mu = -r / q, sd = sigma / std::sqrt(q), th = x[w0 + g];
                    double v = mu;
                    if (sd > 1e-12 * std::fabs(th)) v = m[g] > 0 ? mu + sd * millsRatio((th - mu) / sd) : mu - sd * millsRatio((mu - th) / sd);
                    v = m[g] > 0 ? std::clamp(v, th, cfg.maxOvershoot * th) : std::clamp(v, cfg.maxOvershoot * th, th);
                    const double d = v - w[g];
                    if (d == 0.0) continue;
                    for (std::size_t k = 0; k <= pp && g + k < L; ++k)
                        if (g + k >= pp) err[g + k] += a[k] * d;
                    w[g] = v;
                    moved = std::max(moved, std::fabs(d));
                }
                if (moved <= settle) break;
            }
            solved = true;
        }
        for (std::size_t g = s; g < e; ++g) {
            if (!todo[g]) continue;
            if (solved) { est[g] = w[g - w0]; ++rebuilt; }
            work[g] = est[g]; // a group that could not be modelled keeps its A-SPADE values
            todo[g] = 0;
        }
    }
    if (stats) {
        stats->shortRuns = runs;
        stats->shortRunSamples = rebuilt;
        stats->restoredPeak = 0.0;
        for (std::size_t i = 0; i < N; ++i)
            if (clip.mask[i]) stats->restoredPeak = std::max(stats->restoredPeak, std::fabs(est[i]));
    }
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "Share of the reconstruction that replaces the clipped samples"},
        {"max_iterations", "Iteration cap per block", Unit::Count, 20.0, 2000.0, 500.0, "Upper bound on A-SPADE iterations"},
    };
}
} // namespace

DeclipEngine::DeclipEngine() : params_(makeSpecs()) {}

EngineCapabilities DeclipEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.declip";
    c.name = "CounterWave Declip";
    c.version = "0.1.0";
    c.algorithm = "Exact-plateau hard-clip detection; A-SPADE sparse reconstruction (Kitic et al. 2015) with a 2x "
                  "redundant DFT Parseval frame and exact consistency projection, Hann-weighted block blending; "
                  "clipped peaks of one or two samples in non-tonal surroundings rebuilt from an autoregressive model "
                  "with the clipping bound (expected value of the cut-off Gaussian)";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = true;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DeclipEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> DeclipEngine::setParameter(const std::string& id, double v) {
    if (id == "max_iterations" && v != std::floor(v)) return std::unexpected("parameter 'max_iterations' must be a whole number");
    return params_.set(id, v);
}
std::expected<double, std::string> DeclipEngine::parameter(const std::string& id) const { return params_.get(id); }
void DeclipEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string DeclipEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> DeclipEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

DeclipConfig DeclipEngine::config() const {
    auto c = configForRate(sampleRate_);
    c.maxIterations = static_cast<std::size_t>(params_.at("max_iterations"));
    return c;
}

DetectionResult DeclipEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.declip";
    const auto cfg = config();
    for (int c = 0; c < in.channels(); ++c) {
        const auto a = analyzeClipping(in.channel(c), cfg);
        const std::string ch = std::to_string(c);
        r.diagnostics["clipped_samples_ch" + ch] = static_cast<double>(a.clippedSamples);
        r.diagnostics["clip_runs_ch" + ch] = static_cast<double>(a.runs);
        r.diagnostics["longest_run_ch" + ch] = static_cast<double>(a.longestRun);
        r.diagnostics["clip_level_pos_ch" + ch] = a.posLevel;
        r.diagnostics["clip_level_neg_ch" + ch] = a.negLevel;
        for (std::size_t i = 0; i < a.mask.size();) {
            if (!a.mask[i]) { ++i; continue; }
            std::size_t j = i;
            while (j < a.mask.size() && a.mask[j] == a.mask[i]) ++j;
            DetectedEvent ev;
            ev.channel = c;
            ev.start = i;
            ev.length = j - i;
            ev.kind = "clip";
            ev.confidence = j - i >= 3 ? 0.9 : 0.6;
            ev.peakScore = a.mask[i] > 0 ? a.posLevel : a.negLevel;
            r.events.push_back(ev);
            i = j;
        }
    }
    return r;
}

std::expected<ProcessReport, std::string> DeclipEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        auto a = analyzeClipping(x, cfg);
        // keep only approved runs
        std::vector<signed char> keep(x.size(), 0);
        std::size_t evs = 0;
        for (const auto& e : approved.events) {
            if (e.channel != c || e.kind != "clip") continue;
            for (std::size_t i = e.start; i < std::min(x.size(), e.start + e.length); ++i) keep[i] = a.mask[i];
            ++evs;
        }
        if (!evs) continue;
        a.mask = std::move(keep);
        DeclipStats st;
        auto est = spadeDeclip(x, a, cfg, &st);
        refineShortRuns(x, a, cfg, est, &st);
        auto& o = out.channel(c);
        for (std::size_t i = 0; i < x.size(); ++i) {
            if (!a.mask[i]) continue;
            const double v = x[i] + w * (est[i] - x[i]);
            if (v != x[i]) { o[i] = v; ++rep.samplesModified; ++rep.samplesEstimated; }
        }
        rep.eventsRepaired += evs;
        char buf[280];
        std::snprintf(buf, sizeof buf,
                      "channel %d: %zu blocks, %.0f iterations per block, %zu not converged, %zu single peaks (%zu samples of them rebuilt "
                      "by the AR model), restored peak %.2f dBFS%s",
                      c, st.blocks, st.blocks ? static_cast<double>(st.iterationsTotal) / static_cast<double>(st.blocks) : 0.0,
                      st.blocksNotConverged, st.shortRuns, st.shortRunSamples, st.restoredPeak > 0.0 ? 20.0 * std::log10(st.restoredPeak) : -300.0,
                      st.restoredPeak > 1.0 ? " (above full scale: export as 32-bit float or lower the gain)" : "");
        rep.notes.emplace_back(buf);
    }
    return rep;
}

} // namespace cw::declip
