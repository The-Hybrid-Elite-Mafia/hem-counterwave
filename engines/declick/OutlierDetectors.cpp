#include "engines/declick/OutlierDetectors.h"

#include <algorithm>
#include <cmath>

namespace cw::declick {

namespace {

double medianOf(std::vector<double>& v) {
    if (v.empty()) return 0.0;
    auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

// Turns a per-sample outlier score (in units of the threshold scale) into padded, merged events.
std::vector<DetectedEvent> groupScores(const std::vector<double>& x, const std::vector<double>& score, int ch,
                                       const OutlierConfig& cfg) {
    const std::size_t N = x.size();
    std::vector<DetectedEvent> events;
    std::size_t n = 0;
    while (n < N) {
        if (score[n] <= cfg.thresholdK) { ++n; continue; }
        const std::size_t s = n;
        std::size_t lastHit = n;
        double peak = score[n];
        ++n;
        while (n < N && n <= lastHit + cfg.mergeGapSamples + 1) {
            if (score[n] > cfg.thresholdK) { lastHit = n; peak = std::max(peak, score[n]); }
            ++n;
        }
        const std::size_t ps = s >= cfg.padSamples ? s - cfg.padSamples : 0;
        const std::size_t pe = std::min(N - 1, lastHit + cfg.padSamples);
        DetectedEvent ev;
        ev.channel = ch;
        ev.start = ps;
        ev.length = pe - ps + 1;
        ev.peakScore = peak;
        ev.confidence = std::clamp(1.0 - cfg.thresholdK / peak, 0.0, 1.0);
        ev.kind = ev.length <= cfg.maxClickSamples ? "click" : "long-transient";
        double evPeak = 0.0;
        for (std::size_t k = ps; k <= pe; ++k) evPeak = std::max(evPeak, std::fabs(x[k]));
        if (evPeak < cfg.minEventPeak) continue;
        if (!events.empty() && events.back().start + events.back().length + cfg.mergeGapSamples >= ev.start) {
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

} // namespace

std::vector<DetectedEvent> detectHampel(const std::vector<double>& x, int ch, const OutlierConfig& cfg) {
    const std::size_t N = x.size();
    std::vector<double> score(N, 0.0);
    if (N < 3) return {};
    std::vector<double> d(N, 0.0);
    for (std::size_t i = 1; i < N; ++i) d[i] = x[i] - x[i - 1];
    const std::size_t half = std::max<std::size_t>(cfg.windowSamples, 3) / 2;
    std::vector<double> win, dev;
    win.reserve(2 * half + 1);
    dev.reserve(2 * half + 1);
    // Global floor so digital silence with tiny dither steps cannot produce infinite scores.
    std::vector<double> absd;
    absd.reserve(N);
    for (std::size_t i = 1; i < N; ++i) absd.push_back(std::fabs(d[i]));
    const double floorSigma = std::max(1e-12, 0.05 * 1.4826 * medianOf(absd));
    for (std::size_t i = 1; i < N; ++i) {
        const std::size_t a = i > half ? i - half : 1;
        const std::size_t b = std::min(N, i + half + 1);
        win.assign(d.begin() + static_cast<std::ptrdiff_t>(a), d.begin() + static_cast<std::ptrdiff_t>(b));
        const double med = medianOf(win);
        dev.clear();
        for (std::size_t k = a; k < b; ++k) dev.push_back(std::fabs(d[k] - med));
        const double sigma = std::max(floorSigma, 1.4826 * medianOf(dev));
        score[i] = std::fabs(d[i] - med) / sigma;
    }
    return groupScores(x, score, ch, cfg);
}

std::vector<DetectedEvent> detectDerivativeMad(const std::vector<double>& x, int ch, const OutlierConfig& cfg) {
    const std::size_t N = x.size();
    std::vector<double> score(N, 0.0);
    if (N < 3) return {};
    std::vector<double> s(N, 0.0);
    for (std::size_t i = 1; i + 1 < N; ++i) s[i] = x[i + 1] - 2.0 * x[i] + x[i - 1];
    const std::size_t block = std::max<std::size_t>(64 * cfg.windowSamples, 256);
    std::vector<double> mags;
    for (std::size_t b0 = 0; b0 < N; b0 += block) {
        const std::size_t b1 = std::min(N, b0 + block);
        mags.clear();
        for (std::size_t i = b0; i < b1; ++i) mags.push_back(std::fabs(s[i]));
        const double sigma = 1.4826 * medianOf(mags);
        if (!(sigma > 1e-12)) continue;
        for (std::size_t i = b0; i < b1; ++i) score[i] = std::fabs(s[i]) / sigma;
    }
    return groupScores(x, score, ch, cfg);
}

} // namespace cw::declick
