#include "engines/declick/ClickDetector.h"

#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Parallel.h"

#include <algorithm>
#include <cmath>

namespace cw::declick {

namespace {
double robustSigma(const std::vector<double>& e, std::size_t from, std::size_t to) {
    std::vector<double> mags;
    mags.reserve(to - from);
    for (std::size_t i = from; i < to; ++i) mags.push_back(std::fabs(e[i]));
    if (mags.empty()) return 0.0;
    auto mid = mags.begin() + static_cast<std::ptrdiff_t>(mags.size() / 2);
    std::nth_element(mags.begin(), mid, mags.end());
    return 1.4826 * *mid;
}
} // namespace

// Local noise scale for each sample: the larger of the mean |e| just before and just after it
// (excluding a guard zone around the sample). A click is loud relative to BOTH sides; the
// onset of a cymbal or pluck is only loud relative to the quiet side, so it is not flagged.
static void localScale(const std::vector<double>& e, std::size_t from, std::size_t to, std::size_t guard,
                       std::size_t width, double floorSigma, std::vector<double>& out) {
    const std::size_t n = e.size();
    std::vector<double> pre(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) pre[i + 1] = pre[i] + std::fabs(e[i]);
    out.assign(n, floorSigma);
    for (std::size_t i = from; i < to; ++i) {
        double left = 0.0, right = 0.0;
        if (i >= guard + 1) {
            const std::size_t hi = i - guard, lo = hi > width ? hi - width : 0;
            if (hi > lo) left = (pre[hi] - pre[lo]) / static_cast<double>(hi - lo);
        }
        if (i + guard + 1 < n) {
            const std::size_t lo = i + guard + 1, hi = std::min(n, lo + width);
            if (hi > lo) right = (pre[hi] - pre[lo]) / static_cast<double>(hi - lo);
        }
        out[i] = std::max(floorSigma, 1.2533 * std::max(left, right)); // mean|e| -> sigma for Gaussian e
    }
}

std::vector<DetectedEvent> detectClicks(const std::vector<double>& x, int ch, const DetectorConfig& cfg,
                                        double* meanSigmaOut, std::vector<double>* scoreOut) {
    const std::size_t N = x.size();
    const std::size_t p = cfg.arOrder;
    std::vector<double> score(N, 0.0); // min(normalised fwd, normalised bwd) error
    double sigmaSum = 0.0;
    std::size_t sigmaCount = 0;
    const std::size_t guard = std::max<std::size_t>(cfg.maxClickSamples / 2, 8) + p / 2;
    const std::size_t width = std::max<std::size_t>(2 * p, 64);

    // Each block is judged on its own (it reads the song and writes its own part of the score), so they run side by side; their noise levels are
    // added up in order afterwards.
    const std::size_t blocks = N ? (N - 1) / cfg.blockSamples + 1 : 0;
    std::vector<double> sigma(blocks, -1.0); // -1: this block has none
    par::forEach(blocks, [&](std::size_t blockIndex) {
        std::vector<double> ef, eb, sfLoc, sbLoc;
        std::vector<unsigned char> suspect;
        const std::size_t b0 = blockIndex * cfg.blockSamples;
        const std::size_t b1 = std::min(N, b0 + cfg.blockSamples);
        const std::size_t margin = p + guard + width;
        const std::size_t w0 = b0 >= margin ? b0 - margin : 0;
        const std::size_t w1 = std::min(N, b1 + margin);
        const std::size_t len = w1 - w0;
        if (len < 4 * p + 1) return;
        std::span<const double> win(x.data() + w0, len);

        // Silent / digitally constant blocks cannot contain detectable clicks against a model.
        double energy = 0.0;
        for (double v : win) energy += v * v;
        if (!(energy > 1e-20 * static_cast<double>(len))) return;

        // Up to four passes: each AR fit excludes the strongest outliers found so far, so loud clicks
        // cannot bias the model they are detected against (iterative scheme, Godsill & Rayner ch. 5).
        // Only the strongest outliers are excluded per pass (z > max(K, 50% of the block maximum)),
        // and if more than 15% of the window would be excluded the exclusion is dropped, which
        // prevents a self-reinforcing loop where legitimate periodic peaks get excluded.
        suspect.assign(len, 0);
        constexpr int kPasses = 4;
        std::vector<double> zbuf(len, 0.0);
        for (int pass = 0; pass < kPasses; ++pass) {
            std::size_t excluded = 0;
            for (auto v : suspect) excluded += v;
            if (static_cast<double>(excluded) > 0.15 * static_cast<double>(len)) std::fill(suspect.begin(), suspect.end(), static_cast<unsigned char>(0));
            std::vector<std::span<const double>> segs;
            std::size_t runStart = 0;
            for (std::size_t i = 0; i <= len; ++i) {
                if (i == len || suspect[i]) {
                    if (i > runStart) segs.emplace_back(win.data() + runStart, i - runStart);
                    runStart = i + 1;
                }
            }
            auto model = ar::burg(segs, p);
            if (!model.ok) break;
            ef.assign(len, 0.0);
            eb.assign(len, 0.0);
            ar::forwardError(win, model.a, ef);
            ar::backwardError(win, model.a, eb);
            const double sf = robustSigma(ef, p, len);
            const double sb = robustSigma(eb, 0, len - p);
            if (!(sf > 0.0) || !(sb > 0.0)) break;
            localScale(ef, p, len, guard, width, 0.25 * sf, sfLoc);
            localScale(eb, 0, len - p, guard, width, 0.25 * sb, sbLoc);
            if (pass == kPasses - 1) sigma[blockIndex] = 0.5 * (sf + sb);

            double zmax = 0.0;
            for (std::size_t i = 0; i < len; ++i) {
                const double zf = (i >= p) ? std::fabs(ef[i]) / std::max(sf, sfLoc[i]) : 0.0;
                const double zb = (i + p < len) ? std::fabs(eb[i]) / std::max(sb, sbLoc[i]) : 0.0;
                double z;
                // File edges: only one prediction direction exists there, and one-sided evidence cannot
                // tell a click from the start (or end) of the music itself. It produced false flags on the
                // first samples of real songs (2026-12-11), so the first/last p samples are not scored.
                if ((i < p && w0 == 0) || (i + p >= len && w1 == N)) z = 0.0;
                else z = std::min(zf, zb);
                zbuf[i] = z;
                zmax = std::max(zmax, z);
            }
            if (pass < kPasses - 1) {
                const double cut = std::max(cfg.thresholdK, 0.5 * zmax);
                for (std::size_t i = 0; i < len; ++i)
                    if (zbuf[i] > cut)
                        for (std::size_t k = (i >= p ? i - p : 0); k < std::min(len, i + p + 1); ++k) suspect[k] = 1;
            } else {
                for (std::size_t n = b0; n < b1; ++n) score[n] = zbuf[n - w0];
            }
        }
    });
    for (double v : sigma)
        if (v >= 0.0) { sigmaSum += v; ++sigmaCount; }
    if (meanSigmaOut) *meanSigmaOut = sigmaCount ? sigmaSum / static_cast<double>(sigmaCount) : 0.0;
    if (scoreOut) *scoreOut = score;

    // Group candidates.
    std::vector<DetectedEvent> events;
    std::size_t n = 0;
    while (n < N) {
        if (score[n] <= cfg.thresholdK) { ++n; continue; }
        std::size_t s = n, e = n; // inclusive range of the event
        double peak = score[n];
        std::size_t lastHit = n;
        ++n;
        while (n < N && n <= lastHit + cfg.mergeGapSamples + 1) {
            if (score[n] > cfg.thresholdK) { lastHit = n; peak = std::max(peak, score[n]); }
            ++n;
        }
        e = lastHit;
        // Hysteresis: grow the region while the statistic stays above half the threshold,
        // so the decaying tail of a click is repaired along with its peak.
        const double low = 0.5 * cfg.thresholdK;
        while (s > 0 && score[s - 1] > low && e - s < 4 * cfg.maxClickSamples) --s;
        while (e + 1 < N && score[e + 1] > low && e - s < 4 * cfg.maxClickSamples) ++e;
        n = std::max(n, e + 1);
        const std::size_t ps = s >= cfg.padSamples ? s - cfg.padSamples : 0;
        const std::size_t pe = std::min(N - 1, e + cfg.padSamples);
        DetectedEvent ev;
        ev.channel = ch;
        ev.start = ps;
        ev.length = pe - ps + 1;
        ev.peakScore = peak;
        ev.confidence = std::clamp(1.0 - cfg.thresholdK / peak, 0.0, 1.0);
        ev.kind = ev.length <= cfg.maxClickSamples ? "click" : "long-transient";
        // Audibility floor: an event whose loudest sample is below cfg.minEventPeak (default -60 dBFS)
        // is not an audible click. This removes flags on the near-silent lead-in of a song.
        double evPeak = 0.0;
        for (std::size_t k = ps; k <= pe; ++k) evPeak = std::max(evPeak, std::fabs(x[k]));
        if (evPeak < cfg.minEventPeak) continue;
        // Merge with previous event if the padding made them touch.
        if (!events.empty() && events.back().channel == ch &&
            events.back().start + events.back().length + cfg.mergeGapSamples >= ev.start) {
            auto& prev = events.back();
            const std::size_t end = std::max(prev.start + prev.length, ev.start + ev.length);
            prev.length = end - prev.start;
            prev.peakScore = std::max(prev.peakScore, ev.peakScore);
            prev.confidence = std::max(prev.confidence, ev.confidence);
            prev.kind = prev.length <= cfg.maxClickSamples ? "click" : "long-transient";
        } else {
            events.push_back(ev);
        }
    }
    return events;
}

} // namespace cw::declick
