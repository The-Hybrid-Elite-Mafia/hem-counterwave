#include "engines/declick/ZeroCrossTicks.h"

#include "core/numerics/Fft.h"
#include "core/numerics/Parallel.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <optional>
#include <set>

namespace cw::declick {

namespace {

// RBJ-cookbook biquad (Direct Form I). Two sections with Q = 0.5412 and 1.3066 give a 4th-order Butterworth.
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    static Biquad make(bool highPass, double fc, double fs, double q) {
        const double w0 = 2.0 * std::numbers::pi * fc / fs;
        const double c = std::cos(w0), alpha = std::sin(w0) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        Biquad s;
        if (highPass) {
            s.b0 = (1.0 + c) / 2.0 / a0; s.b1 = -(1.0 + c) / a0; s.b2 = (1.0 + c) / 2.0 / a0;
        } else {
            s.b0 = (1.0 - c) / 2.0 / a0; s.b1 = (1.0 - c) / a0; s.b2 = (1.0 - c) / 2.0 / a0;
        }
        s.a1 = -2.0 * c / a0;
        s.a2 = (1.0 - alpha) / a0;
        return s;
    }
    void run(std::vector<double>& y) const {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (double& v : y) {
            const double out = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = v; y2 = y1; y1 = out; v = out;
        }
    }
};

// Zero-phase 4th-order Butterworth (forward + backward pass, so 8th-order magnitude, no phase shift).
std::vector<double> zeroPhase(const std::vector<double>& x, bool highPass, double fc, double fs) {
    const Biquad s1 = Biquad::make(highPass, fc, fs, 0.54119610014619698);
    const Biquad s2 = Biquad::make(highPass, fc, fs, 1.3065629648763766);
    std::vector<double> y = x;
    s1.run(y); s2.run(y);
    std::reverse(y.begin(), y.end());
    s1.run(y); s2.run(y);
    std::reverse(y.begin(), y.end());
    return y;
}

double rms(const std::vector<double>& v, std::size_t a, std::size_t b) {
    double s = 0.0;
    for (std::size_t i = a; i < b; ++i) s += v[i] * v[i];
    return b > a ? std::sqrt(s / static_cast<double>(b - a)) : 0.0;
}

// Instantaneous phase of lp over [a, b) via the FFT analytic signal, computed on a padded span.
std::vector<double> analyticPhase(const std::vector<double>& lp, std::size_t a, std::size_t b, std::size_t margin) {
    const std::size_t s0 = a >= margin ? a - margin : 0;
    const std::size_t s1 = std::min(lp.size(), b + margin);
    std::size_t n = 1;
    while (n < s1 - s0) n <<= 1;
    std::vector<std::complex<double>> z(n, {0.0, 0.0});
    for (std::size_t i = s0; i < s1; ++i) z[i - s0] = {lp[i], 0.0};
    fft::forward(z);
    for (std::size_t k = 1; k < n / 2; ++k) z[k] *= 2.0;
    for (std::size_t k = n / 2 + 1; k < n; ++k) z[k] = {0.0, 0.0};
    fft::inverse(z);
    std::vector<double> ph(b - a);
    for (std::size_t i = a; i < b; ++i) ph[i - a] = std::arg(z[i - s0]);
    return ph;
}

// Fundamental of the low band by biased autocorrelation on a decimated copy. Returns 0 if no clear period.
double lowToneF0(const std::vector<double>& lp, std::size_t a, std::size_t b, double fs, const ZeroCrossTickConfig& cfg) {
    const std::size_t D = std::max<std::size_t>(1, static_cast<std::size_t>(fs / 3000.0));
    const double fsd = fs / static_cast<double>(D);
    std::vector<double> d;
    for (std::size_t i = a; i < b; i += D) d.push_back(lp[i]);
    const std::size_t lo = static_cast<std::size_t>(std::ceil(fsd / cfg.maxF0Hz));
    const std::size_t hi = static_cast<std::size_t>(std::floor(fsd / cfg.minF0Hz));
    if (d.size() < 2 * hi + 1 || lo < 1) return 0.0;
    double r0 = 0.0;
    for (double v : d) r0 += v * v;
    if (!(r0 > 0.0)) return 0.0;
    double best = -1.0;
    std::size_t bestLag = 0;
    for (std::size_t L = lo; L <= hi; ++L) {
        double r = 0.0;
        for (std::size_t i = L; i < d.size(); ++i) r += d[i] * d[i - L];
        if (r > best) { best = r; bestLag = L; }
    }
    if (best < cfg.minAutocorr * r0 || bestLag == 0) return 0.0;
    return fsd / static_cast<double>(bestLag);
}

// Tick peaks in |hp| over [a, b): local maxima above thr, strongest first, at least minDist apart.
std::vector<std::size_t> pickTicks(const std::vector<double>& hp, std::size_t a, std::size_t b, double thr, std::size_t minDist) {
    std::vector<std::size_t> cand;
    for (std::size_t i = std::max<std::size_t>(a, 1); i + 1 < b; ++i) {
        const double v = std::fabs(hp[i]);
        if (v >= thr && v >= std::fabs(hp[i - 1]) && v > std::fabs(hp[i + 1])) cand.push_back(i);
    }
    std::sort(cand.begin(), cand.end(), [&](std::size_t p, std::size_t q) { return std::fabs(hp[p]) > std::fabs(hp[q]); });
    std::vector<std::size_t> kept;
    for (std::size_t c : cand) {
        bool ok = true;
        for (std::size_t k : kept)
            if ((c > k ? c - k : k - c) < minDist) { ok = false; break; }
        if (ok) kept.push_back(c);
    }
    std::sort(kept.begin(), kept.end());
    return kept;
}

} // namespace

ZeroCrossTickResult detectZeroCrossTicks(const std::vector<double>& x, int ch, double fs, const ZeroCrossTickConfig& cfg) {
    ZeroCrossTickResult res;
    const std::size_t N = x.size();
    const std::size_t W = static_cast<std::size_t>(cfg.windowSeconds * fs);
    const std::size_t H = std::max<std::size_t>(1, static_cast<std::size_t>(cfg.hopSeconds * fs));
    if (W < 64 || N < W || !(fs > 2.0 * cfg.highPassHz)) return res;

    std::vector<double> hp, lp;
    par::together({[&] { hp = zeroPhase(x, true, cfg.highPassHz, fs); }, [&] { lp = zeroPhase(x, false, cfg.lowPassHz, fs); }});

    struct Flag { std::size_t a, b; double f0, r1, r2, rate; std::vector<std::size_t> ticks; double floor; };
    const std::size_t windows = (N - W) / H + 1;
    std::vector<std::optional<Flag>> at(windows); // each window is judged on its own
    par::forEach(windows, [&](std::size_t windowIndex) {
        const std::size_t a = windowIndex * H;
        const std::size_t b = a + W;
        const double lpRms = rms(lp, a, b), allRms = rms(x, a, b);
        if (!(allRms > 0.0) || lpRms < 1e-3 || lpRms / allRms < cfg.minBassShare) return;
        const double f0 = lowToneF0(lp, a, b, fs, cfg);
        if (f0 <= 0.0) return;
        std::vector<double> mags(W, 0.0);
        for (std::size_t i = a; i < b; ++i) mags[i - a] = std::fabs(hp[i]);
        auto mid = mags.begin() + static_cast<std::ptrdiff_t>(W / 2);
        std::nth_element(mags.begin(), mid, mags.end());
        const double floor = 1.4826 * *mid + 1e-12;
        const std::size_t period = static_cast<std::size_t>(fs / f0);
        auto ticks = pickTicks(hp, a, b, cfg.tickThreshold * floor, std::max<std::size_t>(1, period / 4));
        if (ticks.size() < cfg.minTicks) return;
        const double rate = static_cast<double>(ticks.size()) / cfg.windowSeconds;
        if (std::fabs(rate / (2.0 * f0) - 1.0) > cfg.rateTolerance) return;
        const auto ph = analyticPhase(lp, a, b, static_cast<std::size_t>(0.1 * fs));
        std::complex<double> s1{0, 0}, s2{0, 0};
        for (std::size_t t : ticks) {
            const double p = ph[t - a];
            s1 += std::polar(1.0, p);
            s2 += std::polar(1.0, 2.0 * p);
        }
        const double n = static_cast<double>(ticks.size());
        const double r1 = std::abs(s1) / n, r2 = std::abs(s2) / n;
        if (r2 < cfg.minR2 || r1 > cfg.maxR1) return;
        at[windowIndex] = Flag{a, b, f0, r1, r2, rate, std::move(ticks), floor};
    });
    std::vector<Flag> flags;
    for (auto& f : at)
        if (f) flags.push_back(std::move(*f));

    // Merge overlapping flagged windows into regions; collect their ticks.
    const std::size_t pre = std::max<std::size_t>(1, static_cast<std::size_t>(cfg.tickPreMs * 1e-3 * fs));
    const std::size_t post = std::max<std::size_t>(1, static_cast<std::size_t>(cfg.tickPostMs * 1e-3 * fs));
    std::size_t i = 0;
    while (i < flags.size()) {
        ZeroCrossTickRegion reg;
        reg.channel = ch;
        reg.start = flags[i].a;
        reg.end = flags[i].b;
        double f0s = 0, r1s = 0, r2s = 0, rates = 0;
        std::size_t cnt = 0;
        std::set<std::size_t> ticks;
        std::vector<std::pair<std::size_t, double>> tickScore;
        std::size_t j = i;
        while (j < flags.size() && flags[j].a <= reg.end) {
            reg.end = std::max(reg.end, flags[j].b);
            f0s += flags[j].f0; r1s += flags[j].r1; r2s += flags[j].r2; rates += flags[j].rate; ++cnt;
            for (std::size_t t : flags[j].ticks)
                if (ticks.insert(t).second) tickScore.push_back({t, std::fabs(hp[t]) / flags[j].floor});
            ++j;
        }
        reg.f0Hz = f0s / static_cast<double>(cnt);
        reg.r1 = r1s / static_cast<double>(cnt);
        reg.r2 = r2s / static_cast<double>(cnt);
        reg.tickRateHz = rates / static_cast<double>(cnt);
        res.regions.push_back(reg);
        std::sort(tickScore.begin(), tickScore.end());
        for (auto [t, score] : tickScore) {
            DetectedEvent e;
            e.channel = ch;
            e.start = t >= pre ? t - pre : 0;
            const std::size_t end = std::min(N, t + post + 1);
            e.length = end - e.start;
            e.kind = "zc-tick";
            e.peakScore = score;
            e.confidence = std::clamp(reg.r2 - reg.r1, 0.0, 1.0);
            if (!res.events.empty() && res.events.back().start + res.events.back().length >= e.start) {
                auto& prev = res.events.back();
                prev.length = std::max(prev.start + prev.length, e.start + e.length) - prev.start;
                prev.peakScore = std::max(prev.peakScore, e.peakScore);
            } else {
                res.events.push_back(e);
            }
        }
        i = j;
    }
    return res;
}

} // namespace cw::declick
