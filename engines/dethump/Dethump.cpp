#include "engines/dethump/Dethump.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/AutoRegressive.h"
#include "engines/declick/ArInterpolators.h"
#include "engines/declick/SideCheck.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <span>

namespace cw::dethump {

PulseConfig configForRate(double sampleRate) {
    PulseConfig c;
    const double s = sampleRate > 0 ? sampleRate / 44100.0 : 1.0;
    for (auto& L : c.lengths) L = std::max<std::size_t>(2, static_cast<std::size_t>(std::lround(static_cast<double>(L) * s)));
    std::sort(c.lengths.begin(), c.lengths.end());
    c.lengths.erase(std::unique(c.lengths.begin(), c.lengths.end()), c.lengths.end());
    c.blockSamples = std::max<std::size_t>(8 * c.arOrder, static_cast<std::size_t>(2048.0 * s));
    return c;
}

namespace {

std::vector<double> halfSine(std::size_t L) {
    std::vector<double> d(L);
    for (std::size_t i = 0; i < L; ++i) d[i] = std::sin(std::numbers::pi * (static_cast<double>(i) + 0.5) / static_cast<double>(L));
    return d;
}

struct TemplateFit {
    bool ok = false;
    std::size_t offset = 0, length = 0;
    double amplitude = 0.0;
    double originalPower = 0.0;   // whitened power per sample over the pulse window as it is
    double residualPower = 0.0;   // whitened residual power per sample over the pulse window after subtraction
    double innovationPower = 0.0; // AR prediction-error power of the clean context
    double explained = 0.0;       // whitened energy the fitted bump removes (total over the window)
    double stepExplained = 0.0;   // whitened energy the best LEVEL STEP inside the span removes instead (repair list)
};

// residual power allowed over the context innovation power for "the bump explains the pulse"
constexpr double kTemplateFitK = 3.0;
// Repair list, item 2. A candidate is a pulse only if its fitted bump is at least this share of the rms level of
// the 50 ms around it (-40 dB: a bump further down is masked by the music, and is not a pop), ...
constexpr double kMinPulseRelRms = 0.01;
// ... and the bump removes at least this many times the whitened energy a level step would. A square or saw edge, a
// hard note-off or a new note starting is a step, not a bump: measured on the QA mix and lab material (3 seeds), no
// music event of 2792 beat the step by more than 1.4 while fitting; 419 of 444 true pulses beat it by 2 or more.
constexpr double kBumpOverStep = 2.0;
// When the bump explains the event completely (what is left is at the music's own prediction error), a step that
// explained it as well would score the same; a bump that is 1.2 times better is then already not a step. Short
// pulses (8-20 samples) on bass-heavy music score 1.3-1.9 here, steps and synth edges 1.0 or less.
constexpr double kBumpOverStepFullFit = 1.2;

// Repair list, item 2: the second look under the detection bar (see detect()). A candidate that scores between this
// share of the bar and the bar ...
constexpr double kLowBarShare = 0.5;
constexpr std::size_t kLowBarMinLength = 16; // template lengths the second look runs (the detector's decimated half)
// ... is a pulse when the fitted bump, measured against the music's own prediction error right around it, stands this
// many sigma out (total whitened energy the bump removes over the innovation power, square root) ...
constexpr double kLowBarFitSigma = 8.0;
// ... its height is at least this share of the rms level of the 50 ms before and after it (the louder side) ...
constexpr double kLowBarRelLevel = 0.7;
// ... and the quieter of those two sides is at least this share of the louder one (the music carries on at the same
// level: a note or drum starting or stopping there is not a pop).
constexpr double kLowBarSides = 0.5;

// The pulse test shared by detection and its wider second look.
bool isPulseShaped(const TemplateFit& tf) {
    if (!tf.ok) return false;
    const bool excess = tf.originalPower > kTemplateFitK * tf.innovationPower;
    const bool full = tf.residualPower <= kTemplateFitK * tf.innovationPower;
    const bool most = full || tf.residualPower <= 0.5 * tf.originalPower;
    return excess && ((full && tf.explained >= kBumpOverStepFullFit * tf.stepExplained) ||
                      (most && tf.explained >= kBumpOverStep * tf.stepExplained));
}

// The bump explains the span completely and clearly better than a level step. Unlike isPulseShaped this does not ask
// for the span's whitened power PER SAMPLE to stand out: a long, smooth pulse (20-64 samples) spreads its whitened
// energy over the whole window and never does. What is asked instead (isStrongBump) is that the bump's TOTAL
// whitened energy stands far out of the music's prediction error.
bool isFullBump(const TemplateFit& tf) {
    return tf.ok && tf.residualPower <= kTemplateFitK * tf.innovationPower && tf.explained >= kBumpOverStep * tf.stepExplained;
}
bool isStrongBump(const TemplateFit& tf) {
    return tf.ok && tf.explained >= kLowBarFitSigma * kLowBarFitSigma * tf.innovationPower;
}

// Least-squares fit of one half-sine bump inside x[start, start+len) in the AR-whitened domain. The AR model comes
// from up to ctx clean samples on each side (other events masked out). Every bump length 3..len and every offset is
// tried; the fit with the largest whitened energy reduction wins.
TemplateFit fitPulseTemplate(const std::vector<double>& x, const std::vector<unsigned char>& mask, std::size_t start,
                             std::size_t len, std::size_t p, std::size_t ctx, std::size_t maxBump = 0) {
    TemplateFit r;
    const std::size_t N = x.size();
    if (len < 3 || start < p + 8 || start + len + p + 8 > N) return r;
    const std::size_t l0 = start > ctx ? start - ctx : 0, r1 = std::min(N, start + len + ctx);
    auto cleanRun = [&](std::size_t a, std::size_t b) {
        std::size_t s = a;
        for (std::size_t k = a; k < b; ++k) if (mask[k]) s = k + 1;
        return s;
    };
    const std::size_t ls = cleanRun(l0, start);
    std::size_t re = start + len;
    while (re < r1 && !mask[re]) ++re;
    std::vector<std::span<const double>> segs;
    if (start - ls > 2 * p) segs.emplace_back(x.data() + ls, start - ls);
    if (re - (start + len) > 2 * p) segs.emplace_back(x.data() + start + len, re - (start + len));
    if (segs.empty()) return r;
    const auto model = ar::burg(segs, p);
    if (!model.ok || !(model.predictionErrorPower > 0.0)) return r;
    // whitened window: the pulse span plus p samples after it (the filter's memory)
    const std::size_t w0 = start - p, w1 = start + len + p;
    std::vector<double> e(w1 - w0, 0.0);
    for (std::size_t n = p; n < e.size(); ++n) {
        double acc = 0.0;
        for (std::size_t k = 0; k <= p; ++k) acc += model.a[k] * x[w0 + n - k];
        e[n] = acc;
    }
    double eTot = 0.0;
    for (std::size_t n = p; n < e.size(); ++n) eTot += e[n] * e[n];
    double bestRed = 0.0;
    const std::size_t Ltop = maxBump > 0 ? std::min(len, maxBump) : len;
    for (std::size_t L = 3; L <= Ltop; ++L) {
        const auto d = halfSine(L);
        std::vector<double> h(L + p, 0.0);
        for (std::size_t k = 0; k <= p; ++k)
            for (std::size_t j = 0; j < L; ++j) h[k + j] += model.a[k] * d[j];
        double hn2 = 0.0;
        for (double v : h) hn2 += v * v;
        if (!(hn2 > 0.0)) continue;
        for (std::size_t off = 0; off + L <= len; ++off) {
            double acc = 0.0;
            for (std::size_t k = 0; k < h.size(); ++k) acc += e[p + off + k] * h[k];
            const double red = acc * acc / hn2;
            if (red > bestRed) { bestRed = red; r.offset = off; r.length = L; r.amplitude = acc / hn2; }
        }
    }
    if (r.length == 0) return r;
    // The other explanation: a level step somewhere in the span, d[j] = 1 from the step on. Whitened, that is the
    // running sum of the AR coefficients, cut at the end of the window.
    {
        std::vector<double> cs(p + 1);
        double sum = 0.0;
        for (std::size_t k = 0; k <= p; ++k) { sum += model.a[k]; cs[k] = sum; }
        for (std::size_t off = 0; off <= len; ++off) {
            double acc = 0.0, hn2 = 0.0;
            for (std::size_t n = p + off; n < e.size(); ++n) {
                const double h = cs[std::min(n - p - off, p)];
                acc += e[n] * h;
                hn2 += h * h;
            }
            if (hn2 > 0.0) r.stepExplained = std::max(r.stepExplained, acc * acc / hn2);
        }
    }
    r.explained = bestRed;
    const double nW = static_cast<double>(e.size() - p);
    r.originalPower = eTot / nW;
    r.residualPower = std::max(0.0, eTot - bestRed) / nW;
    r.innovationPower = model.predictionErrorPower;
    r.ok = std::isfinite(r.amplitude) && std::isfinite(r.residualPower);
    return r;
}

double robustSigma(const std::vector<double>& e, std::size_t from, std::size_t to) {
    std::vector<double> m;
    for (std::size_t i = from; i < to; ++i) m.push_back(std::fabs(e[i]));
    if (m.empty()) return 0.0;
    auto mid = m.begin() + static_cast<std::ptrdiff_t>(m.size() / 2);
    std::nth_element(m.begin(), mid, m.end());
    return 1.4826 * *mid;
}

} // namespace

namespace {
std::vector<PulseEvent> detectCore(const std::vector<double>& x, const std::vector<std::size_t>& lengths, std::size_t refineMax,
                                   const PulseConfig& cfg) {
    const std::size_t N = x.size(), p = cfg.arOrder;
    const std::size_t Lmax = std::max(refineMax, *std::max_element(lengths.begin(), lengths.end()));
    // refinement grid: every length from 3 to refineMax. In the whitened domain a smooth pulse's evidence sits in
    // its onset and end kinks, so the length has to be exact for both kinks to line up (measured: a 10% length
    // error loses most of the second kink).
    std::vector<std::size_t> grid;
    for (std::size_t L = 3; L <= refineMax; ++L) grid.push_back(L);
    const std::size_t width = std::max<std::size_t>(2 * p, 64);
    const std::size_t margin = 2 * p + Lmax + width;
    std::vector<std::vector<double>> shapes;
    for (auto L : lengths) shapes.push_back(halfSine(L));

    // One block of the song. flagged: its window's samples that earlier blocks have marked (they are left out of the model); what this block
    // finds is marked on top.
    const auto judge = [&](std::size_t b0, std::vector<unsigned char> flagged) {
        std::vector<PulseEvent> blockEvents;
        std::vector<double> e, pre, best, bestAmp;
        std::vector<std::size_t> bestL;
        const std::size_t b1 = std::min(N, b0 + cfg.blockSamples);
        const std::size_t w0 = b0 >= margin ? b0 - margin : 0, w1 = std::min(N, b1 + margin);
        const std::size_t len = w1 - w0;
        if (len < 4 * p + Lmax) return blockEvents;
        std::span<const double> win(x.data() + w0, len);
        double energy = 0.0;
        for (double v : win) energy += v * v;
        if (!(energy > 1e-20 * static_cast<double>(len))) return blockEvents;
        for (int pass = 0; pass < cfg.passes; ++pass) {
            std::vector<std::span<const double>> segs;
            std::size_t run = 0;
            for (std::size_t i = 0; i <= len; ++i)
                if (i == len || flagged[i]) { if (i > run) segs.emplace_back(win.data() + run, i - run); run = i + 1; }
            auto model = ar::burg(segs, p);
            if (!model.ok) break;
            e.assign(len, 0.0);
            ar::forwardError(win, model.a, e);
            const double sg = robustSigma(e, p, len);
            if (!(sg > 0.0)) break;
            pre.assign(len + 1, 0.0);
            for (std::size_t i = 0; i < len; ++i) pre[i + 1] = pre[i] + std::fabs(e[i]);
            auto meanAbs = [&](std::size_t lo, std::size_t hi) { return hi > lo ? (pre[hi] - pre[lo]) / static_cast<double>(hi - lo) : 0.0; };

            best.assign(len, 0.0);
            bestAmp.assign(len, 0.0);
            bestL.assign(len, 0);
            const std::size_t c0 = b0 - w0, c1 = b1 - w0;
            for (std::size_t si = 0; si < shapes.size(); ++si) {
                const auto& d = shapes[si];
                const std::size_t L = d.size();
                // whitened template h = a * d (full convolution, length L + p)
                std::vector<double> h(L + p, 0.0);
                for (std::size_t k = 0; k <= p; ++k)
                    for (std::size_t j = 0; j < L; ++j) h[k + j] += model.a[k] * d[j];
                double hn = 0.0;
                for (double v : h) hn += v * v;
                hn = std::sqrt(hn);
                if (!(hn > 0.0)) continue;
                for (std::size_t t = std::max(c0, p); t < c1 && t + L + p <= len; ++t) {
                    // file edges: one-sided evidence only, not scored
                    if ((w0 == 0 && t < 2 * p) || (w1 == N && t + L + 2 * p >= len)) continue;
                    double acc = 0.0;
                    for (std::size_t k = 0; k < h.size(); ++k) acc += e[t + k] * h[k];
                    // local scale: larger of the two sides around the pulse's footprint in e
                    const std::size_t lhi = t > p / 2 ? t - p / 2 : 0;
                    const std::size_t llo = lhi > width ? lhi - width : 0;
                    const std::size_t rlo = std::min(len, t + L + p + p / 2), rhi = std::min(len, rlo + width);
                    const double side = cfg.sideWeight * 1.2533 * std::max(meanAbs(llo, lhi), meanAbs(rlo, rhi));
                    const double sigma = std::max(sg, side);
                    const double z = std::fabs(acc) / (sigma * hn);
                    if (z > best[t]) { best[t] = z; bestL[t] = L; bestAmp[t] = acc / (hn * hn); }
                }
            }
            // local maxima above threshold, non-max suppression over each pulse's span
            std::vector<std::size_t> cand;
            for (std::size_t t = c0; t < c1; ++t)
                if (best[t] > cfg.thresholdK) cand.push_back(t);
            std::sort(cand.begin(), cand.end(), [&](std::size_t a, std::size_t b) { return best[a] > best[b]; });
            std::vector<unsigned char> taken(len, 0);
            bool added = false;
            for (std::size_t t0 : cand) {
                if (taken[t0]) continue;
                // Refine the extent: a detection often fires on the pulse's onset or end kink with a short template.
                // Search start offsets around it and the fine length grid for the best whitened least-squares fit,
                // so the event covers the whole pulse (leftover pulse edges would stay in the LSAR context).
                std::size_t t = t0, L = bestL[t0];
                double bestFit = -1.0, amp = bestAmp[t0];
                const std::size_t reach = std::max<std::size_t>(8, refineMax);
                for (std::size_t Lg : grid) {
                    const auto d = halfSine(Lg);
                    std::vector<double> h(Lg + p, 0.0);
                    for (std::size_t k = 0; k <= p; ++k)
                        for (std::size_t j = 0; j < Lg; ++j) h[k + j] += model.a[k] * d[j];
                    double hn2 = 0.0;
                    for (double v : h) hn2 += v * v;
                    if (!(hn2 > 0.0)) continue;
                    const std::size_t s0 = t0 > reach ? t0 - reach : 0;
                    for (std::size_t ts = std::max(s0, p); ts <= t0 + 8 && ts + h.size() <= len; ++ts) {
                        double acc = 0.0;
                        for (std::size_t k = 0; k < h.size(); ++k) acc += e[ts + k] * h[k];
                        // the candidate must reach the detection point (give or take a few samples)
                        if (ts + Lg + 8 < t0) continue;
                        const double fit = acc * acc / hn2;
                        if (fit > bestFit) { bestFit = fit; t = ts; L = Lg; amp = acc / hn2; }
                    }
                }
                bool clash = false;
                for (std::size_t k = t; k < std::min(len, t + L) && !clash; ++k) clash = taken[k] != 0;
                if (clash) continue;
                for (std::size_t k = (t > 2 ? t - 2 : 0); k < std::min(len, t + L + 2); ++k) taken[k] = 1;
                const std::size_t gs = w0 + t, ge = std::min(N, gs + L);
                double pk = 0.0;
                for (std::size_t k = gs; k < ge; ++k) pk = std::max(pk, std::fabs(x[k]));
                if (pk < cfg.minEventPeak) continue;
                bool dup = false;
                for (const auto& ev : blockEvents) dup = dup || (gs < ev.start + ev.length && ev.start < ge);
                if (dup) continue;
                const std::size_t ext = cfg.padSamples + L / 8;
                PulseEvent ev;
                ev.start = gs >= ext ? gs - ext : 0;
                ev.length = std::min(N, ge + ext) - ev.start;
                ev.templateLength = L;
                ev.score = best[t0];
                ev.amplitude = amp;
                blockEvents.push_back(ev);
                for (std::size_t k = std::max(w0, ev.start); k < std::min(w1, ev.start + ev.length); ++k) flagged[k - w0] = 1;
                added = true;
            }
            if (!added) break;
        }
        return blockEvents;
    };
    // The blocks belong in a row: each one leaves out what the ones before it have marked in its window. To use every core all the same, all of
    // them are first judged as if nothing were marked before them; then those that had something marked are judged again with those marks, until
    // every block has seen exactly what it would have seen in the row. The first block is right from the start and each round makes at least one
    // more right, so this always ends, with the same events.
    struct Block { std::vector<unsigned char> seen; std::vector<PulseEvent> found; };
    std::vector<Block> blocks(N ? (N - 1) / cfg.blockSamples + 1 : 0);
    const auto window = [&](std::size_t k) {
        const std::size_t b0 = k * cfg.blockSamples, b1 = std::min(N, b0 + cfg.blockSamples);
        return std::pair{b0 >= margin ? b0 - margin : 0, std::min(N, b1 + margin)};
    };
    std::vector<std::size_t> todo(blocks.size());
    for (std::size_t k = 0; k < todo.size(); ++k) {
        todo[k] = k;
        const auto [w0, w1] = window(k);
        blocks[k].seen.assign(w1 - w0, 0);
    }
    for (std::size_t round = 0; !todo.empty(); ++round) {
        const par::Share part(round == 0 ? 0.9 : 0.5);
        par::forEach(todo.size(), [&](std::size_t t) { blocks[todo[t]].found = judge(todo[t] * cfg.blockSamples, blocks[todo[t]].seen); });
        todo.clear();
        for (std::size_t k = 1; k < blocks.size(); ++k) {
            const auto [w0, w1] = window(k);
            std::vector<unsigned char> now(w1 - w0, 0);
            for (std::size_t j = k; j-- > 0 && (j + 2) * cfg.blockSamples + 2 * margin >= w0;) // no block marks anything further away than this
                for (const PulseEvent& ev : blocks[j].found)
                    for (std::size_t i = std::max(w0, ev.start); i < std::min(w1, ev.start + ev.length); ++i) now[i - w0] = 1;
            if (now == blocks[k].seen) continue;
            blocks[k].seen = std::move(now);
            todo.push_back(k);
        }
    }
    std::vector<PulseEvent> events;
    for (const Block& b : blocks) events.insert(events.end(), b.found.begin(), b.found.end());
    std::sort(events.begin(), events.end(), [](const PulseEvent& a, const PulseEvent& b) { return a.start < b.start; });
    // merge overlaps across block borders
    std::vector<PulseEvent> merged;
    for (const auto& ev : events) {
        if (!merged.empty() && ev.start <= merged.back().start + merged.back().length) {
            auto& m = merged.back();
            const std::size_t end = std::max(m.start + m.length, ev.start + ev.length);
            m.length = end - m.start;
            if (ev.score > m.score) { m.score = ev.score; m.templateLength = ev.templateLength; m.amplitude = ev.amplitude; }
        } else {
            merged.push_back(ev);
        }
    }
    return merged;
}

// Zero-phase windowed-sinc low-pass + decimation by D (output sample k = input sample k*D).
std::vector<double> decimate(const std::vector<double>& x, std::size_t D) {
    const int half = static_cast<int>(12 * D);
    const double fc = 0.8 * 0.5 / static_cast<double>(D); // cycles per input sample
    std::vector<double> h(static_cast<std::size_t>(2 * half + 1));
    double sum = 0.0;
    for (int k = -half; k <= half; ++k) {
        const double t = static_cast<double>(k);
        const double sinc = k == 0 ? 2.0 * fc : std::sin(2.0 * std::numbers::pi * fc * t) / (std::numbers::pi * t);
        const double w = 0.42 + 0.5 * std::cos(std::numbers::pi * t / (half + 1)) + 0.08 * std::cos(2.0 * std::numbers::pi * t / (half + 1));
        h[static_cast<std::size_t>(k + half)] = sinc * w;
        sum += sinc * w;
    }
    for (auto& v : h) v /= sum;
    const std::size_t n = x.size() / D;
    std::vector<double> y(n, 0.0);
    constexpr std::size_t kStretch = 4096;
    par::forEach((n + kStretch - 1) / kStretch, [&](std::size_t s) {
        for (std::size_t i = s * kStretch; i < std::min(n, (s + 1) * kStretch); ++i) {
            const auto c = static_cast<long long>(i * D);
            double acc = 0.0;
            for (int k = -half; k <= half; ++k) {
                const long long j = c + k;
                if (j >= 0 && j < static_cast<long long>(x.size())) acc += h[static_cast<std::size_t>(k + half)] * x[static_cast<std::size_t>(j)];
            }
            y[i] = acc;
        }
    });
    return y;
}
} // namespace

// Two rates: short templates on the full-rate signal; long templates on a 4x decimated low-pass copy, where the
// broadband part of the music (hi-hats, breath, cymbals) that hides a smooth pulse is filtered away.
std::vector<PulseEvent> detectPulses(const std::vector<double>& x, const PulseConfig& cfg) {
    constexpr std::size_t D = 4;
    std::vector<std::size_t> shortL, longL;
    for (auto L : cfg.lengths) (L >= 4 * D ? longL : shortL).push_back(L);
    std::vector<PulseEvent> all, slow;
    const std::size_t Lall = *std::max_element(cfg.lengths.begin(), cfg.lengths.end());
    const std::size_t refineFull = Lall + Lall / 2;
    par::together({[&] { if (!shortL.empty()) all = detectCore(x, shortL, refineFull, cfg); }, [&] {
        if (longL.empty() || x.size() <= 64 * D) return;
        const auto y = decimate(x, D);
        std::vector<std::size_t> lens;
        for (auto L : longL) lens.push_back(L / D);
        std::sort(lens.begin(), lens.end());
        lens.erase(std::unique(lens.begin(), lens.end()), lens.end());
        PulseConfig dc = cfg;
        dc.blockSamples = std::max<std::size_t>(8 * cfg.arOrder, cfg.blockSamples / D * 2);
        dc.padSamples = 1;
        for (auto e : detectCore(y, lens, refineFull / D, dc)) {
            e.start *= D;
            e.length = std::min(x.size() - std::min(x.size(), e.start), e.length * D);
            e.templateLength *= D;
            // the pulse amplitude check of detectCore ran on the filtered copy; re-check on the real signal
            double pk = 0.0;
            for (std::size_t k = e.start; k < e.start + e.length; ++k) pk = std::max(pk, std::fabs(x[k]));
            if (pk >= cfg.minEventPeak && e.length > 0) slow.push_back(e);
        }
    }});
    all.insert(all.end(), slow.begin(), slow.end());
    std::sort(all.begin(), all.end(), [](const PulseEvent& a, const PulseEvent& b) { return a.start < b.start; });
    std::vector<PulseEvent> merged;
    for (const auto& ev : all) {
        if (!merged.empty() && ev.start <= merged.back().start + merged.back().length) {
            auto& m = merged.back();
            const std::size_t end = std::max(m.start + m.length, ev.start + ev.length);
            m.length = end - m.start;
            if (ev.score > m.score) { m.score = ev.score; m.templateLength = ev.templateLength; m.amplitude = ev.amplitude; }
        } else {
            merged.push_back(ev);
        }
    }
    return merged;
}

// ------------------------------------------------------------------ engine wrapper

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Correction strength", Unit::Percent, 0.0, 100.0, 0.0,
         "Weight w of the correction y = x + w(s_hat - x). 0% leaves audio bit-identical."},
        {"sensitivity_k", "Detection threshold", Unit::Ratio, 4.0, 60.0, 12.0,
         "Matched-filter statistic a pulse must exceed (higher = fewer detections)."},
        {"ar_order", "AR model order", Unit::Count, 8.0, 96.0, 32.0, "Order p of the autoregressive model."},
        {"context_ms", "AR context per side", Unit::Milliseconds, 2.0, 100.0, 12.0,
         "Clean audio used on each side of a pulse to estimate the AR model for the repair."},
    };
}
} // namespace

DethumpEngine::DethumpEngine() : params_(makeSpecs()) {}

EngineCapabilities DethumpEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.dethump";
    c.name = "CounterWave Pulse / Thump";
    c.version = "0.1.0";
    c.algorithm = "Matched-filter GLRT for half-sine pulse templates in the Burg AR-whitened domain with two-sided local "
                  "scaling; LSAR (Janssen 1986) reconstruction of each pulse region";
    c.modifiesAudio = true;
    c.estimatesMissingData = true;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DethumpEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}
std::expected<void, std::string> DethumpEngine::setParameter(const std::string& id, double v) {
    if (id == "ar_order" && v != std::floor(v)) return std::unexpected("parameter 'ar_order' must be a whole number");
    return params_.set(id, v);
}
std::expected<double, std::string> DethumpEngine::parameter(const std::string& id) const { return params_.get(id); }
void DethumpEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string DethumpEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> DethumpEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

PulseConfig DethumpEngine::config() const {
    PulseConfig c = configForRate(sampleRate_);
    c.thresholdK = params_.at("sensitivity_k");
    c.arOrder = static_cast<std::size_t>(params_.at("ar_order"));
    c.blockSamples = std::max(c.blockSamples, 8 * c.arOrder);
    return c;
}

DetectionResult DethumpEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.dethump";
    const auto cfg = config();
    // Repair list, item 2: every candidate of the matched filter is checked against the engine's own model before
    // it is called a pulse. The matched filter measures how unlikely a sample pattern is, not how big it is: on a
    // very predictable full mix it fired on 217 events per channel in 12 s, nine in ten of them under -80 dBFS, the
    // rest the edges of synth waves and note changes. That flood tripped the roll protection below, which then
    // protected every real pulse too (QA gate 7, full mix: nothing repaired). Now:
    //   1. a candidate whose fitted bump is under 1% of the level around it is not an event at all;
    //   2. a candidate is a "pulse" only if the bump explains it (same rule as the repair) AND explains it clearly
    //      better than a level step (isPulseShaped); anything else is "protected-transient" and never repaired;
    //   3. the roll protection below counts confirmed pulses only.
    // The fit is the repair's own (same AR order and context), so what is called a pulse here is what the repair
    // subtracts. A candidate that cannot be fitted (no clean music on either side: the file edge, or wedged between
    // other candidates) cannot be shown to be a pulse and is protected.
    const std::size_t fitP = static_cast<std::size_t>(std::lround(params_.at("ar_order") * std::max(1.0, sampleRate_ / 48000.0)));
    const std::size_t fitCtx = std::max<std::size_t>(4 * fitP, toSamples(Milliseconds{params_.at("context_ms")}, Hertz{sampleRate_}));
    const auto half = static_cast<std::size_t>(0.05 * in.sampleRate());
    struct Channel { std::size_t inaudible = 0, notPulseShaped = 0, secondLook = 0; std::vector<DetectedEvent> events; };
    std::vector<Channel> channels(static_cast<std::size_t>(in.channels()));
    par::forEach(channels.size(), [&](std::size_t channel) { // the channels do not depend on each other
        const int c = static_cast<int>(channel);
        auto& [inaudible, notPulseShaped, secondLook, own] = channels[channel];
        const auto& x = in.channel(c);
        std::vector<double> sq(x.size() + 1, 0.0);
        for (std::size_t i = 0; i < x.size(); ++i) sq[i + 1] = sq[i] + x[i] * x[i];
        auto levelAround = [&](std::size_t start, std::size_t length) {
            const std::size_t a = start > half ? start - half : 0, b = std::min(x.size(), start + length + half);
            return b > a ? std::sqrt((sq[b] - sq[a]) / static_cast<double>(b - a)) : 0.0;
        };
        std::vector<PulseEvent> cand;
        std::vector<double> level;
        const auto mainAll = detectPulses(x, cfg);
        for (const auto& p : mainAll) {
            const double lv = levelAround(p.start, p.length);
            // far under the limit already by the detector's own amplitude: not worth a fit
            if (std::fabs(p.amplitude) < 0.1 * kMinPulseRelRms * lv) { ++inaudible; continue; }
            cand.push_back(p);
            level.push_back(lv);
        }
        std::vector<unsigned char> mask(x.size(), 0);
        for (const auto& p : cand)
            for (std::size_t k = p.start; k < std::min(x.size(), p.start + p.length); ++k) mask[k] = 1;
        std::vector<DetectedEvent> found;
        const std::size_t longest = cfg.lengths.empty() ? 0 : cfg.lengths.back() + cfg.lengths.back() / 2; // as refineFull
        enum class Kind : unsigned char { Event, Inaudible, NotShaped };
        std::vector<Kind> kinds(cand.size(), Kind::Event);
        found.resize(cand.size());
        par::forEach(cand.size(), [&](std::size_t i) { // every candidate is judged on its own; put together in order below
            PulseEvent p = cand[i];
            const TemplateFit tf = fitPulseTemplate(x, mask, p.start, p.length, fitP, fitCtx);
            std::string kind = "pulse";
            if (!isPulseShaped(tf) || std::fabs(tf.amplitude) < kMinPulseRelRms * level[i]) {
                // Second look, wider. The matched filter often fires on ONE kink of a long pulse (its start or its
                // end) and marks only that; the pulse itself then lies outside the marked span. Fit again over the
                // span widened by the longest pulse on each side. Only a bump that passes the same test there
                // counts, and the event is moved onto it.
                kind = "protected-transient";
                const std::size_t a = p.start > longest ? p.start - longest : 0;
                const std::size_t b = std::min(x.size(), p.start + p.length + longest);
                if (b > a + p.length) {
                    const TemplateFit wide = fitPulseTemplate(x, mask, a, b - a, fitP, fitCtx, longest);
                    if (isPulseShaped(wide) && std::fabs(wide.amplitude) >= kMinPulseRelRms * level[i]) {
                        const std::size_t ext = cfg.padSamples + wide.length / 8;
                        const std::size_t s0 = a + wide.offset;
                        p.start = std::max(a, s0 > ext ? s0 - ext : 0);
                        p.length = std::min(b, s0 + wide.length + ext) - p.start;
                        p.templateLength = wide.length;
                        p.amplitude = wide.amplitude;
                        kind = "pulse";
                    }
                }
                if (kind != "pulse") {
                    // no pulse here. If even the best bump in the marked span is under 1% of the level around it,
                    // there is nothing audible to report either: not an event.
                    if (tf.ok && std::fabs(tf.amplitude) < kMinPulseRelRms * level[i]) { kinds[i] = Kind::Inaudible; return; }
                    kinds[i] = Kind::NotShaped;
                }
            }
            DetectedEvent ev;
            ev.channel = c;
            ev.start = p.start;
            ev.length = p.length;
            ev.peakScore = p.score;
            ev.confidence = std::clamp(1.0 - cfg.thresholdK / p.score, 0.0, 1.0);
            ev.kind = kind;
            found[i] = std::move(ev);
        });
        {
            std::size_t kept = 0;
            for (std::size_t i = 0; i < cand.size(); ++i) {
                inaudible += kinds[i] == Kind::Inaudible ? 1u : 0u;
                notPulseShaped += kinds[i] == Kind::NotShaped ? 1u : 0u;
                if (kinds[i] == Kind::Inaudible) continue;
                if (kept != i) found[kept] = std::move(found[i]);
                ++kept;
            }
            found.resize(kept);
        }
        // Second look under the bar (repair list, item 2). Measured on the QA mix (the song the Windows build tests):
        // the pops still missed were big ones (1 to 10 times the level of the music around them) that the matched
        // filter scored at 6-12, under its bar of 12, because its noise scale is taken over a whole block and a drum
        // hit in the block raises it. Fitted with the AR model of the 12 ms right around them, the same pops stand
        // 8 to 40 sigma out. So the detector runs once more at half its bar, and a candidate it adds is a pulse only
        // if ALL of this holds (isFullBump, isStrongBump and the two level rules above):
        //   - the half-sine bump explains the span completely, and at least twice as well as a level step;
        //   - the bump stands at least 8 sigma out of the music's own prediction error there;
        //   - it is at least 0.7 times the rms level of the 50 ms before and after it (the louder side);
        //   - the music is at a similar level on both sides (quieter side at least half the louder).
        // Clean music under the same rule (QA mix, lab material, real Suno excerpts; numbers in
        // docs/REPAIR_RESEARCH.md): no candidate reached 7 sigma at 0.5 times the level or more. Candidates that
        // fail are not events at all (there are thousands per song, nearly all far under audibility).
        {
            PulseConfig low = cfg;
            low.thresholdK = kLowBarShare * cfg.thresholdK;
            // long templates only (the detector's low-passed, decimated half): every pop this look found in the
            // measurements was 16 samples or longer, and the full-rate half at this bar costs five times the whole
            // first look
            std::erase_if(low.lengths, [](std::size_t L) { return L < kLowBarMinLength; });
            auto rmsOf = [&](std::size_t a, std::size_t b) { return b > a ? std::sqrt((sq[b] - sq[a]) / static_cast<double>(b - a)) : 0.0; };
            const auto looks = low.lengths.empty() ? std::vector<PulseEvent>{} : detectPulses(x, low);
            std::vector<std::optional<DetectedEvent>> more(looks.size());
            constexpr std::size_t kTogether = 256; // so many share one copy of the marks (each one puts its own back before the next)
            par::forEach((looks.size() + kTogether - 1) / kTogether, [&](std::size_t stretch) {
              auto marks = mask;
              for (std::size_t at = stretch * kTogether; at < std::min(looks.size(), (stretch + 1) * kTogether); ++at) {
                PulseEvent q = looks[at];
                bool onMain = false;
                for (const auto& p : mainAll) {
                    if (p.start >= q.start + q.length + 8) break; // sorted by start
                    onMain = onMain || q.start < p.start + p.length + 8;
                }
                if (onMain) continue; // the first look has judged this spot already
                std::vector<std::size_t> set;
                for (std::size_t k = q.start; k < std::min(x.size(), q.start + q.length); ++k)
                    if (!marks[k]) { marks[k] = 1; set.push_back(k); }
                TemplateFit use = fitPulseTemplate(x, marks, q.start, q.length, fitP, fitCtx);
                std::size_t base = q.start;
                bool wideFit = false, ok = isFullBump(use);
                const std::size_t a = q.start > longest ? q.start - longest : 0;
                const std::size_t b = std::min(x.size(), q.start + q.length + longest);
                if (!ok && b > a + q.length) {
                    use = fitPulseTemplate(x, marks, a, b - a, fitP, fitCtx, longest);
                    base = a;
                    wideFit = true;
                    ok = isFullBump(use);
                }
                for (auto k : set) marks[k] = 0;
                if (!ok || !isStrongBump(use)) continue;
                const std::size_t s0 = base + use.offset, s1 = std::min(x.size(), s0 + use.length);
                const double before = rmsOf(s0 > half ? s0 - half : 0, s0), after = rmsOf(s1, std::min(x.size(), s1 + half));
                const double loud = std::max(before, after), quiet = std::min(before, after);
                if (!(loud > 0.0) || std::fabs(use.amplitude) < kLowBarRelLevel * loud || quiet < kLowBarSides * loud) continue;
                if (wideFit) {
                    const std::size_t ext = cfg.padSamples + use.length / 8;
                    q.start = std::max(a, s0 > ext ? s0 - ext : 0);
                    q.length = std::min(b, s0 + use.length + ext) - q.start;
                }
                DetectedEvent ev;
                ev.channel = c;
                ev.start = q.start;
                ev.length = q.length;
                ev.peakScore = q.score;
                ev.confidence = std::clamp(1.0 - kLowBarFitSigma / std::sqrt(use.explained / use.innovationPower), 0.0, 1.0);
                ev.kind = "pulse";
                more[at] = std::move(ev);
              }
            });
            for (auto& ev : more)
                if (ev) { found.push_back(std::move(*ev)); ++secondLook; }
        }
        // Two candidates can be the two kinks of one pulse: after the wider look both sit on the same bump. Keep one
        // event per pulse, and drop a rejected candidate that lies inside a confirmed pulse (it is that pulse).
        std::stable_sort(found.begin(), found.end(), [](const DetectedEvent& l, const DetectedEvent& m) { return l.start < m.start; });
        std::vector<DetectedEvent> keep;
        for (const auto& ev : found)
            if (ev.kind == "pulse" && (keep.empty() || ev.start >= keep.back().start + keep.back().length)) keep.push_back(ev);
        const std::size_t nPulses = keep.size();
        for (const auto& ev : found) {
            if (ev.kind == "pulse") continue;
            bool onPulse = false;
            for (std::size_t k = 0; k < nPulses && !onPulse; ++k)
                onPulse = ev.start < keep[k].start + keep[k].length && keep[k].start < ev.start + ev.length;
            if (!onPulse) keep.push_back(ev);
        }
        std::stable_sort(keep.begin(), keep.end(), [](const DetectedEvent& l, const DetectedEvent& m) { return l.start < m.start; });
        own = std::move(keep);
    });
    std::size_t inaudible = 0, notPulseShaped = 0, secondLook = 0;
    for (auto& ch : channels) {
        inaudible += ch.inaudible;
        notPulseShaped += ch.notPulseShaped;
        secondLook += ch.secondLook;
        r.events.insert(r.events.end(), ch.events.begin(), ch.events.end());
    }
    // Roll protection: real thumps and pops are isolated. Five or more pulse events of one channel within 0.5 s are a
    // musical pattern (a hi-hat or snare roll, a fast picked figure). Found on a real Suno song on 2026-12-12: the
    // producer's clean 7.9-8.4 s roll in "FUCK YOUR INDUSTRY" fired 20 pulse events. Such clusters are reported as
    // "protected-transient" and never repaired. Repair list: the count is over CONFIRMED pulses. Before, every candidate
    // counted, and on a busy mix the music's own events (already protected one by one, as not pulse-shaped) sat close
    // enough to real pops to protect 9-20 of them per 12 s as well. The drum hits of a roll are not half-sine bumps:
    // on the real roll above all 33 candidates are rejected by the shape test itself and no sample is changed; a
    // run of five real bumps (unit test: a roll of 12) is still protected here.
    const auto win = static_cast<std::size_t>(0.5 * in.sampleRate());
    std::size_t protectedCount = 0;
    for (int c = 0; c < in.channels(); ++c) {
        std::vector<std::size_t> idx;
        for (std::size_t i = 0; i < r.events.size(); ++i) if (r.events[i].channel == c && r.events[i].kind == "pulse") idx.push_back(i);
        std::vector<unsigned char> prot(idx.size(), 0);
        std::size_t lo = 0;
        for (std::size_t hi = 0; hi < idx.size(); ++hi) {
            while (r.events[idx[hi]].start > r.events[idx[lo]].start + win) ++lo;
            if (hi - lo + 1 >= 5) for (std::size_t k = lo; k <= hi; ++k) prot[k] = 1;
        }
        for (std::size_t k = 0; k < idx.size(); ++k)
            if (prot[k]) r.events[idx[k]].kind = "protected-transient";
    }
    // 1.3.3: a pulse in one channel only must be in the side signal too (SideCheck.h). If it is not, both channels carry the same there and it is
    // the music: found on a real song, where a sung or played bump passed the tests in one channel and just missed them in the other.
    std::size_t sharedCount = 0;
    if (in.channels() == 2) {
        AudioBuffer tried;
        ProcessReport ignored;
        std::vector<unsigned char> shared;
        repair(in, r.events, 1.0, tried, ignored, shared);
        for (std::size_t k = 0; k < r.events.size(); ++k)
            if (shared[k]) { r.events[k].kind = "protected-transient"; ++sharedCount; }
    }
    r.diagnostics["pulses_in_both_channels"] = static_cast<double>(sharedCount);
    for (const auto& ev : r.events) protectedCount += ev.kind == "protected-transient" ? 1 : 0;
    r.diagnostics["pulse_events"] = static_cast<double>(r.events.size() - protectedCount);
    r.diagnostics["protected_transients"] = static_cast<double>(protectedCount);
    r.diagnostics["not_pulse_shaped"] = static_cast<double>(notPulseShaped);
    r.diagnostics["candidates_below_audibility"] = static_cast<double>(inaudible);
    r.diagnostics["pulses_from_second_look"] = static_cast<double>(secondLook);
    return r;
}

std::expected<ProcessReport, std::string> DethumpEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                 AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    std::vector<unsigned char> shared;
    repair(in, approved.events, w, out, rep, shared);
    return rep;
}

void DethumpEngine::repair(const AudioBuffer& in, const std::vector<DetectedEvent>& approved, double w, AudioBuffer& out, ProcessReport& rep,
                           std::vector<unsigned char>& shared) const {
    out = in;
    // v1.3.1: the AR order is set for 44.1/48 kHz; at higher rates the same musical span (a pitch period) holds
    // proportionally more samples, so the repair model scales with the rate (32 at 48 kHz -> 64 at 96 kHz). With
    // a fixed order, LSAR fills at 88.2/96 kHz made the pulses worse (harness Gate 3).
    const std::size_t p = static_cast<std::size_t>(std::lround(params_.at("ar_order") * std::max(1.0, sampleRate_ / 48000.0)));
    const std::size_t ctx = std::max<std::size_t>(4 * p, toSamples(Milliseconds{params_.at("context_ms")}, Hertz{sampleRate_}));
    constexpr double cfg_templateFitK = kTemplateFitK; // residual power allowed over the context innovation power
    std::uint64_t templateRepairs = 0;
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        std::vector<unsigned char> mask(x.size(), 0);
        for (const auto& e : approved)
            if (e.channel == c && e.kind == "pulse")
                for (std::size_t k = e.start; k < std::min(x.size(), e.start + e.length); ++k) mask[k] = 1;
        auto& y = out.channel(c);
        for (const auto& e : approved) {
            if (e.channel != c || e.kind != "pulse") continue;
            declick::GapRequest req;
            req.start = e.start;
            req.length = e.length;
            req.arOrder = p;
            req.contextSamples = ctx;
            // v1.3.1: first try to explain the pulse as the engine's own model, a half-sine bump added to the music.
            // Fit it by whitened least squares (AR model from the clean context on both sides) and subtract it; that
            // keeps the music under the pulse instead of guessing it. Only when the bump does not explain the pulse
            // (whitened residual well above the context's innovation level) is the span filled by LSAR.
            std::vector<double> fill;
            bool usedTemplate = false;
            const TemplateFit tf = fitPulseTemplate(x, mask, e.start, e.length, p, ctx);
            // (Repair list, item 2: unless the bump as a whole stands far out, which is how a long, smooth pulse
            // found by detect()'s second look shows; its energy per sample never stands out.)
            if (tf.ok && tf.originalPower <= cfg_templateFitK * tf.innovationPower && !(isFullBump(tf) && isStrongBump(tf))) {
                // the span is as predictable as the music around it: there is no pulse here to remove
                ++rep.eventsSkipped;
                rep.notes.push_back("skipped pulse at " + std::to_string(e.start) + ": no energy above the music's own prediction error");
                continue;
            }
            std::vector<double> tmpl;
            if (tf.ok) {
                tmpl.assign(x.begin() + static_cast<std::ptrdiff_t>(e.start), x.begin() + static_cast<std::ptrdiff_t>(e.start + e.length));
                const auto d = halfSine(tf.length);
                for (std::size_t j = 0; j < tf.length; ++j) tmpl[tf.offset + j] -= tf.amplitude * d[j];
            }
            // The subtraction only ever removes the fitted bump, so it is preferred whenever the bump explains most
            // of the pulse (whitened residual at least 3 dB under the span's whitened energy, or down at the music's
            // innovation level). LSAR invents the whole span; it is used only when the pulse is not bump-shaped.
            // (Whitened energy cannot rank LSAR against the subtraction: on very tonal music the AR whitening hides
            // a wrong fill made of the song's own partials, which is how LSAR made some pulses far worse.)
            if (tf.ok && (tf.residualPower <= cfg_templateFitK * tf.innovationPower || tf.residualPower <= 0.5 * tf.originalPower)) {
                fill = std::move(tmpl);
                usedTemplate = true;
            } else if (tf.ok && tf.originalPower < 100.0 * tf.innovationPower) {
                // not bump-shaped AND only weakly above the music's own prediction error (< 20 dB): too little
                // evidence to let LSAR invent the whole span; left alone
                ++rep.eventsSkipped;
                rep.notes.push_back("skipped pulse at " + std::to_string(e.start) + ": weak and not pulse-shaped");
                continue;
            } else {
                auto g = declick::reconstructGap(x, mask, req, declick::Method::Lsar);
                if (!g.ok) { ++rep.eventsSkipped; rep.notes.push_back("skipped pulse at " + std::to_string(e.start) + ": " + g.failureReason); continue; }
                fill = std::move(g.estimate);
            }
            // Plausibility: the estimate must stay within the level of the surrounding music. Long gaps in bright,
            // unpredictable passages can make LSAR overshoot; then the pulse is left alone rather than made worse.
            double around = 0.0, est = 0.0;
            const std::size_t lo = e.start > e.length ? e.start - e.length : 0, hi = std::min(x.size(), e.start + 2 * e.length);
            for (std::size_t k = lo; k < hi; ++k) if (k < e.start || k >= e.start + e.length) around = std::max(around, std::fabs(x[k]));
            for (double v : fill) est = std::max(est, std::fabs(v));
            if (!(est <= 1.5 * around + 1e-6)) { ++rep.eventsSkipped; rep.notes.push_back("skipped pulse at " + std::to_string(e.start) + ": estimate implausible"); continue; }
            for (std::size_t k = 0; k < e.length; ++k) {
                const double v = x[e.start + k] + w * (fill[k] - x[e.start + k]);
                if (v != y[e.start + k]) y[e.start + k] = v;
            }
            if (usedTemplate) ++templateRepairs;
            rep.samplesEstimated += e.length;
            ++rep.eventsRepaired;
        }
    }
    shared = declick::undoShared(in, out, approved, w, p);
    const auto left = static_cast<std::uint64_t>(std::count(shared.begin(), shared.end(), static_cast<unsigned char>(1)));
    rep.eventsRepaired -= left;
    rep.eventsSkipped += left;
    if (left > 0) rep.notes.push_back(std::to_string(left) + " spot(s) left alone: both channels carry the same there, so it is the music");
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) rep.samplesModified += out.channel(c)[i] != in.channel(c)[i] ? 1u : 0u;
    if (rep.eventsRepaired > 0)
        rep.notes.push_back(std::to_string(templateRepairs) + " of " + std::to_string(rep.eventsRepaired) +
                            " pulses removed by subtracting the fitted pulse shape (music underneath kept); the rest filled by LSAR");
}

} // namespace cw::dethump
