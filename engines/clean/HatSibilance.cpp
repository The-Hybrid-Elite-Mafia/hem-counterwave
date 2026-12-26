// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "engines/clean/HatSibilance.h"

#include "core/numerics/Stft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <numeric>

#ifndef CW_HS_TRACE
#define CW_HS_TRACE(...) ((void)0)
#endif

namespace cw::clean {
namespace {
constexpr double kEps = 1e-12;
double dB(double p) { return 10.0 * std::log10(p + kEps); }
double fromDb(double d) { return std::pow(10.0, d / 10.0); }

// x[i] at share q (0..1) of the total weight, i sorted by x.
double weightedPercentile(const std::vector<double>& x, const std::vector<double>& weight, double q) {
    std::vector<std::size_t> o(x.size());
    std::iota(o.begin(), o.end(), std::size_t{0});
    std::sort(o.begin(), o.end(), [&](std::size_t a, std::size_t b) { return x[a] < x[b]; });
    double total = 0.0, sum = 0.0;
    for (double w : weight) total += w;
    for (std::size_t i : o) {
        sum += weight[i];
        if (sum >= q * total) return x[i];
    }
    return o.empty() ? 0.0 : x[o.back()];
}
} // namespace

CloseLook closeLook(const AudioBuffer& in, std::size_t n) {
    CloseLook c;
    const std::size_t m = std::max<std::size_t>(64, n / 4), N = in.frames();
    c.hop = m / 4;
    const double fs = in.sampleRate(), hz = fs / static_cast<double>(m);
    if (0.5 * fs < 16000.0 || N < 4 * m || in.channels() == 0) return c;
    // Power summed over bins of a noise grows with the square of the window length (more bins, more samples each).
    c.scale = std::pow(static_cast<double>(n) / static_cast<double>(m), 2.0);
    auto bin = [&](double x) { return std::min(m / 2, static_cast<std::size_t>(std::lround(x / hz))); };
    const std::size_t s0 = bin(4500.0), s1 = bin(12000.0), t0 = bin(13000.0), t1 = bin(16000.0), T = N / c.hop + 1;
    std::vector<double> w(m), band(T, 0.0), top(T, 0.0), sum(m / 2 + 1);
    const bool stereo = in.channels() == 2;
    std::vector<double> mm(stereo ? T : 0, 0.0), ss(stereo ? T : 0, 0.0), ms(stereo ? T : 0, 0.0);
    for (std::size_t i = 0; i < m; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(m));
    const stft::FftPlan plan(m);
    std::vector<std::complex<double>> x(m);
    // Two channels go through one transform; more are taken two at a time. As in the long windows, the channels'
    // magnitudes are averaged.
    for (std::size_t i = 0; i < T; ++i) {
        std::fill(sum.begin(), sum.end(), 0.0);
        const std::ptrdiff_t begin = static_cast<std::ptrdiff_t>(i * c.hop) - static_cast<std::ptrdiff_t>(m / 2);
        for (int ch = 0; ch < in.channels(); ch += 2) {
            const bool two = ch + 1 < in.channels();
            for (std::size_t j = 0; j < m; ++j) {
                const std::ptrdiff_t q = begin + static_cast<std::ptrdiff_t>(j);
                const bool inside = q >= 0 && q < static_cast<std::ptrdiff_t>(N);
                const auto u = static_cast<std::size_t>(q);
                x[j] = inside ? std::complex<double>(w[j] * in.channel(ch)[u], two ? w[j] * in.channel(ch + 1)[u] : 0.0) : std::complex<double>(0.0, 0.0);
            }
            plan.forward(x);
            for (std::size_t k = s0; k < t1; ++k) {
                const auto p = x[k], q = std::conj(x[m - k]);
                sum[k] += (std::abs(p + q) + (two ? std::abs(p - q) : 0.0)) * 0.5 / static_cast<double>(in.channels());
                if (stereo && k < s1) {
                    const auto l = 0.5 * (p + q), r = std::complex<double>(0.0, -0.5) * (p - q);
                    const auto mid = 0.5 * (l + r), side = 0.5 * (l - r);
                    mm[i] += std::norm(mid);
                    ss[i] += std::norm(side);
                    ms[i] += (side * std::conj(mid)).real();
                }
            }
        }
        for (std::size_t k = s0; k < s1; ++k) band[i] += sum[k] * sum[k];
        for (std::size_t k = t0; k < t1; ++k) top[i] += sum[k] * sum[k];
    }
    // over three windows
    auto smooth = [&](const std::vector<double>& raw) {
        std::vector<double> y(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) y[i] = (raw[i ? i - 1 : 0] + raw[i] + raw[std::min(raw.size() - 1, i + 1)]) / 3.0;
        return y;
    };
    c.fullMix = soundsLikeAFullMix(in);
    c.band = smooth(band);
    c.top = smooth(top);
    c.middle = smooth(mm);
    c.side = smooth(ss);
    c.common = smooth(ms);
    return c;
}

std::vector<double> apartFrom(const CloseLook& c, double voice, double other) {
    std::vector<double> p(c.middle.size());
    const double d = (voice - other) * (voice - other);
    for (std::size_t i = 0; i < p.size(); ++i) p[i] = std::max(0.0, c.side[i] - 2.0 * other * c.common[i] + other * other * c.middle[i]) / d;
    return p;
}

bool shapedLikeAnS(const std::vector<double>& p, double tick, double from, double till) {
    const std::size_t T = p.size();
    auto at = [&](double s) { return std::min(T, static_cast<std::size_t>(std::lround(std::max(0.0, s) / tick))); };
    const std::size_t first = at(from), end = std::min(T, std::max(at(till), first + 1)), longest = at(0.4), around = at(2.0);
    if (first >= end) return false;
    // its level: the middle of what is within 6 dB of its peak
    std::size_t top = first;
    for (std::size_t i = first; i < end; ++i)
        if (p[i] > p[top]) top = i;
    std::vector<double> loud;
    for (std::size_t i = first; i < end; ++i)
        if (p[i] > 0.25 * p[top]) loud.push_back(p[i]);
    if (loud.empty() || !(p[top] > 0.0)) return false;
    std::nth_element(loud.begin(), loud.begin() + static_cast<std::ptrdiff_t>(loud.size() / 2), loud.end());
    const double level = loud[loud.size() / 2];
    std::size_t lo = top, hi = top + 1;
    while (lo > 0 && hi - lo <= longest && p[lo - 1] > 0.05 * level) --lo;
    while (hi < T && hi - lo <= longest && p[hi] > 0.05 * level) ++hi;
    if (hi - lo > longest) return false;
    std::size_t a = lo, b = hi;
    while (a < b && !(p[a] > 0.25 * level)) ++a;
    while (b > a && !(p[b - 1] > 0.25 * level)) --b;
    if (static_cast<double>(b - a) * tick < 0.055) return false;
    const std::size_t half = (a + b) / 2;
    double h1 = 0.0, h2 = 0.0;
    for (std::size_t i = a; i < b; ++i) (i < half ? h1 : h2) += p[i];
    if (std::fabs(dB(h1 / static_cast<double>(half - a)) - dB(h2 / static_cast<double>(b - half))) > 1.6) return false;
    // how many like it in the two seconds before and after
    const std::size_t s0 = lo > around ? lo - around : 0, s1 = std::min(T, lo + around);
    std::size_t alike = 0;
    for (std::size_t i = s0; i < s1;) {
        if (!(p[i] > 0.25 * level)) { ++i; continue; }
        const std::size_t start = i;
        double peak = 0.0;
        for (; i < s1 && p[i] > 0.25 * level; ++i) peak = std::max(peak, p[i]);
        alike += i - start >= at(0.015) && peak < 8.0 * level;
    }
    return static_cast<double>(alike) < 11.0 * static_cast<double>(s1 - s0) / static_cast<double>(2 * around);
}

bool soundsLikeAFullMix(const AudioBuffer& in) {
    const double fs = in.sampleRate();
    std::size_t n = 1024;
    while (fs / static_cast<double>(n) > 8.0) n *= 2; // 4 to 8 Hz a bin
    const std::size_t N = in.frames(), T = N / n;
    if (T < 8 || in.channels() == 0) return false;
    auto bin = [&](double hz) { return static_cast<std::size_t>(std::lround(hz * static_cast<double>(n) / fs)); };
    const std::size_t l0 = bin(30.0), l1 = bin(70.0), m0 = bin(150.0), m1 = std::min(n / 2, bin(4000.0));
    std::vector<double> w(n), body(T, 0.0);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    const stft::FftPlan plan(n);
    std::vector<std::complex<double>> x(n);
    double deep = 0.0, all = 0.0;
    for (std::size_t t = 0; t < T; ++t)
        for (int ch = 0; ch < in.channels(); ++ch) {
            for (std::size_t i = 0; i < n; ++i) x[i] = w[i] * in.channel(ch)[t * n + i];
            plan.forward(x);
            for (std::size_t k = l0; k < l1; ++k) deep += std::norm(x[k]);
            for (std::size_t k = m0; k < m1; ++k) body[t] += std::norm(x[k]);
        }
    std::vector<double> sorted = body;
    std::sort(sorted.begin(), sorted.end());
    const double loud = sorted[static_cast<std::size_t>(0.95 * static_cast<double>(T - 1))];
    std::size_t playing = 0;
    for (double b : body) {
        all += b;
        playing += b > 0.001 * loud;
    }
    return deep > 0.1 * all && static_cast<double>(playing) >= 0.85 * static_cast<double>(T);
}

bool strikesLikeADrum(const std::vector<double>& p, double tick, double from, double till) {
    const std::size_t T = p.size();
    auto at = [&](double s) { return std::min(T, static_cast<std::size_t>(std::max(0.0, s) / tick)); };
    const std::size_t first = at(from), end = std::min(T, std::max(at(till), first + 1));
    if (first >= end) return false;
    std::size_t top = first;
    for (std::size_t i = first; i < end; ++i)
        if (p[i] > p[top]) top = i;
    if (!(p[top] > 0.0)) return false;
    std::size_t a = top, b = top + 1;
    while (a > 0 && p[a - 1] > 0.25 * p[top]) --a;
    while (b < T && p[b] > 0.25 * p[top]) ++b;
    const double held = static_cast<double>(b - a) * tick;
    if (b - a < 2 || !(held < 0.055)) return false;
    const std::size_t half = (a + b) / 2;
    double h1 = 0.0, h2 = 0.0;
    for (std::size_t i = a; i < b; ++i) (i < half ? h1 : h2) += p[i];
    return dB(h1 / static_cast<double>(half - a)) - dB(h2 / static_cast<double>(b - half)) >= (held < 0.043 ? 1.5 : 2.5);
}

HatSibilance hatSibilance(const Field& mag, const Hpss& hp, const CloseLook& close, double fs, std::size_t n, double share, double maxCutDb, double lineDb) {
    HatSibilance r;
    const std::size_t F = mag.frames;
    if (F < 16 || close.band.empty() || share <= 0.0 || maxCutDb <= 0.0) return r;
    auto bin = [&](double hz) { return std::min(mag.bins, static_cast<std::size_t>(std::lround(hz * static_cast<double>(n) / fs))); };
    const double hopSec = static_cast<double>(n / 4) / fs;
    const std::size_t a = bin(4000.0), b = bin(13000.0), s0 = bin(4500.0), s1 = bin(12000.0);
    if (b <= a + 32) return r;
    // Power per bin in the ranges the tests need.
    std::vector<double> core(F), top(F), low(F), mid(F), voiced(F), vlev(F), harm(F);
    std::vector<double> cells;
    double fileAll = 0.0, topAll = 0.0;
    auto mean = [&](std::size_t f, double lo, double hi) {
        const std::size_t k0 = bin(lo), k1 = std::max(k0 + 1, bin(hi));
        double e = 0.0;
        for (std::size_t k = k0; k < k1; ++k) e += mag.at(f, k) * mag.at(f, k);
        return e / static_cast<double>(k1 - k0);
    };
    const std::size_t m0 = bin(500.0), m1 = bin(4000.0), v0 = bin(150.0), v1 = bin(1000.0);
    auto steady = [&](std::size_t f, std::size_t k) {
        return std::clamp(std::log2((hp.H.at(f, k) + kEps) / (hp.P.at(f, k) + kEps)), 0.0, 1.0);
    };
    for (std::size_t f = 0; f < F; ++f) {
        core[f] = mean(f, 5000.0, 10000.0);
        top[f] = mean(f, 13000.0, 16000.0);
        {
            // between the notes: the 2-4 kHz range by its middle bin, so partials do not count
            cells.clear();
            for (std::size_t k = bin(2000.0); k < bin(4000.0); ++k) cells.push_back(mag.at(f, k) * mag.at(f, k));
            std::nth_element(cells.begin(), cells.begin() + static_cast<std::ptrdiff_t>(cells.size() / 2), cells.end());
            low[f] = cells[cells.size() / 2];
        }
        for (std::size_t k = m0; k < m1; ++k) mid[f] += mag.at(f, k) * mag.at(f, k);
        double et = 0.0, ev = 0.0, es = 0.0, eh = 0.0;
        for (std::size_t k = v0; k < v1; ++k) {
            const double p = mag.at(f, k) * mag.at(f, k);
            et += p;
            ev += p * steady(f, k);
        }
        for (std::size_t k = s0; k < s1; ++k) {
            const double p = mag.at(f, k) * mag.at(f, k);
            es += p;
            eh += p * steady(f, k);
        }
        voiced[f] = ev / (et + kEps);
        vlev[f] = dB(et);
        harm[f] = eh / (es + kEps);
        topAll += top[f] * static_cast<double>(bin(16000.0) - bin(13000.0));
        for (std::size_t k = 0; k < mag.bins; ++k) fileAll += mag.at(f, k) * mag.at(f, k);
    }
    if (topAll <= 1e-8 * fileAll) return r; // nothing above 13 kHz

    // The hats: the frames that hold the top end. Their body (5-10 kHz over 13-16 kHz) must be that of a cymbal.
    std::vector<double> ratio(F);
    for (std::size_t f = 0; f < F; ++f) ratio[f] = core[f] / (top[f] + kEps);
    const double typical = weightedPercentile(ratio, top, 0.5);
    if (typical > fromDb(6.0)) return r;
    std::vector<double> sorted = top;
    std::sort(sorted.begin(), sorted.end());
    const double loudTop = sorted[static_cast<std::size_t>(0.98 * static_cast<double>(F - 1))];
    std::vector<double> body(mag.bins, 0.0); // per bin: hats' power there over their 13-16 kHz power
    double learned = 0.0;
    bool inside = false;
    for (std::size_t f = 0; f < F; ++f) {
        const bool hat = top[f] > 0.02 * loudTop && ratio[f] < 2.0 * typical;
        if (hat && !inside) ++r.hits;
        inside = hat;
        if (!hat) continue;
        learned += top[f];
        for (std::size_t k = a; k < b; ++k) body[k] += mag.at(f, k) * mag.at(f, k);
    }
    if (r.hits < 8 || learned <= 0.0) return r;
    r.hats = true;
    r.hatBodyDb = dB(typical);
    // Smooth over +-7 bins, the hats' body and each frame alike.
    const std::size_t half = 7;
    auto smooth = [&](const std::vector<double>& x) {
        std::vector<double> pre(x.size() + 1, 0.0), y(x.size(), 0.0);
        for (std::size_t k = 0; k < x.size(); ++k) pre[k + 1] = pre[k] + x[k];
        for (std::size_t k = 0; k < x.size(); ++k) {
            const std::size_t lo = k >= half ? k - half : 0, hi = std::min(x.size(), k + half + 1);
            y[k] = (pre[hi] - pre[lo]) / static_cast<double>(hi - lo);
        }
        return y;
    };
    std::vector<double> hatBody(b - a);
    for (std::size_t k = a; k < b; ++k) hatBody[k - a] = body[k] / learned;
    hatBody = smooth(hatBody);

    // The line.
    std::vector<double> m = mid;
    std::sort(m.begin(), m.end());
    const double loudMid = m[static_cast<std::size_t>(0.95 * static_cast<double>(F - 1))];
    double sum = 0.0;
    std::size_t playing = 0;
    for (double p : mid)
        if (p > 0.01 * loudMid) { sum += p; ++playing; }
    r.levelDb = dB(sum / static_cast<double>(std::max<std::size_t>(1, playing)));
    const double line = r.levelDb - lineDb;

    // What is left of 4.5-12 kHz after the hats, and what the hats hold there.
    Field rest(F, b - a, 0.0);
    std::vector<double> restSum(F, 0.0), hatSum(F, 0.0), row(b - a);
    for (std::size_t f = 0; f < F; ++f) {
        for (std::size_t k = a; k < b; ++k) row[k - a] = mag.at(f, k) * mag.at(f, k);
        row = smooth(row);
        for (std::size_t k = a; k < b; ++k) {
            const double h = hatBody[k - a] * top[f], s = std::max(0.0, row[k - a] - h);
            rest.at(f, k - a) = s;
            if (k >= s0 && k < s1) { restSum[f] += s; hatSum[f] += h; }
        }
    }
    const double vMax = *std::max_element(vlev.begin(), vlev.end());

    // ---- the search, in short windows: a closed hat is over in 40 ms, a long window smears it over an S beside it ----
    const std::size_t T = close.band.size();
    const double tick = static_cast<double>(close.hop) / fs;
    // the hats' level in 4.5-12 kHz per unit of 13-16 kHz, on this scale
    std::vector<double> shortRatio(T);
    for (std::size_t i = 0; i < T; ++i) shortRatio[i] = close.band[i] / (close.top[i] + kEps);
    const double hatShare = weightedPercentile(shortRatio, close.top, 0.5);
    std::vector<double> left(T), hats(T);
    for (std::size_t i = 0; i < T; ++i) {
        hats[i] = hatShare * close.top[i];
        left[i] = std::max(0.0, close.band[i] - hats[i]);
    }
    const double quiet = fromDb(line - 6.0) / close.scale; // 6 dB under the line, on this scale
    auto clear = [&](std::size_t i) { return left[i] > hats[i] && left[i] > quiet; };
    auto ticks = [&](double seconds) { return static_cast<std::size_t>(std::lround(seconds / tick)); };
    const std::size_t longest = ticks(0.4), reach = ticks(0.25), covered = ticks(0.05), around = ticks(2.0);
    struct Burst { std::size_t first, end; double peak; };
    std::vector<Burst> bursts;
    for (std::size_t i = 0; i < T;) {
        if (!clear(i)) { ++i; continue; }
        std::size_t e = i + 1;
        for (;;) {
            while (e < T && clear(e)) ++e;
            // a hat in the middle of it, or a ripple of the noise: carry on when it is heard again behind that
            std::size_t g = e;
            while (g < T && !clear(g) && g < e + (hats[g] > 0.25 * left[g] ? covered : ticks(0.006))) ++g;
            if (g >= T || !clear(g)) break;
            e = g;
        }
        // its level: the middle of what is in the open
        cells.clear();
        for (std::size_t j = i; j < e; ++j)
            if (hats[j] < 0.25 * left[j]) cells.push_back(left[j]);
        if (cells.size() >= ticks(0.015)) {
            std::nth_element(cells.begin(), cells.begin() + static_cast<std::ptrdiff_t>(cells.size() / 2), cells.end());
            bursts.push_back({i, e, cells[cells.size() / 2]});
        }
        i = e;
    }
    struct Found {
        std::size_t f0, f1;            // frames of the gain field
        double levelDb, over;          // its level, and how far that stands over the line
        bool voice;                    // somebody sings within a quarter of a second of it
        std::array<double, 8> shape{}; // dB: what is left of it after the hats in eight equal slices of 4.5-12 kHz, about their mean
    };
    std::vector<Found> sounds, strokes; // strokes: heard in the open, and struck or swept, not held
    for (const Burst& burst : bursts) {
        const double level = burst.peak;
        auto open = [&](std::size_t i) { return hats[i] < 0.25 * left[i]; };
        std::size_t lo = burst.first, hi = burst.end;
        while (lo > 0 && hi - lo <= longest && left[lo - 1] > 0.05 * level && left[lo - 1] > 0.25 * hats[lo - 1]) --lo;
        while (hi < T && hi - lo <= longest && left[hi] > 0.05 * level && left[hi] > 0.25 * hats[hi]) ++hi;
        const double at = static_cast<double>(lo) * tick, till = static_cast<double>(hi) * tick;
        CW_HS_TRACE("burst %.3f-%.3f level %.1f", at, till, dB(level * close.scale) - line);
        if (hi - lo > longest) continue;
        // Nobody sings eleven S sounds in four seconds: that many bursts of about this level are a shaker or a dull hat.
        // (Near the start or the end of the song the four seconds are shorter, and so is the number.)
        std::size_t alike = 0;
        for (const Burst& other : bursts)
            alike += other.first + around >= lo && other.first <= lo + around && other.peak > 0.25 * level && other.peak < 4.0 * level;
        const std::size_t seen = std::min(T, lo + around) - (lo >= around ? lo - around : 0);
        CW_HS_TRACE("  alike %zu", alike);
        if (static_cast<double>(alike) >= 11.0 * static_cast<double>(seen) / static_cast<double>(2 * around)) continue;
        // It really starts and ends: at the nearest moment on each side where the hats let one see, it is gone. A
        // crash or a wash cut into pieces by the hats is still there.
        auto gone = [&](bool back) {
            for (std::size_t j = ticks(0.01); j <= reach; ++j) {
                if (back ? lo < j : hi + j > T) return true;
                const std::size_t i = back ? lo - j : hi + j - 1;
                if (hats[i] < 0.25 * level) return left[i] < 0.2 * level;
            }
            return false;
        };
        if (!gone(true) || !gone(false)) { CW_HS_TRACE("  not gone"); continue; }
        // Its shape over the stretch within 6 dB of its level that the hats leave open. An S holds: its first half is as
        // loud as its second. A struck sound dies away: whatever its length, the first half of the way from its peak
        // to 6 dB under it is about 3 dB louder than the second. A riser is the other way round.
        std::size_t from = T, to = 0;
        for (std::size_t i = lo; i < hi; ++i)
            if (open(i) && left[i] > 0.25 * level) { from = std::min(from, i); to = i + 1; }
        if (to < from + 4) continue;
        const std::size_t half1 = (from + to) / 2;
        double h1 = 0.0, h2 = 0.0;
        std::size_t c1 = 0, c2 = 0;
        for (std::size_t i = from; i < to; ++i)
            if (open(i)) { if (i < half1) { h1 += left[i]; ++c1; } else { h2 += left[i]; ++c2; } }
        const double falls = c1 && c2 ? dB(h1 / static_cast<double>(c1)) - dB(h2 / static_cast<double>(c2)) : 99.0;
        // A hat right before or after it may hide a part of it.
        auto hidden = [&](std::size_t i) { return i < T && hats[i] > 0.25 * left[i] && hats[i] > 0.05 * level; };
        const bool cutShort = (from > 0 && hidden(from - 1)) || hidden(to);
        const double held = static_cast<double>(to - from) * tick;
        CW_HS_TRACE("  held %.3f falls %.1f hidden %d", held, falls, static_cast<int>(cutShort));
        const bool struck = held < (cutShort ? 0.03 : 0.045) || falls > 1.6 || (falls < -1.6 && (held > 0.2 || !cutShort));
        if (struck && cutShort) continue;

        // The rest is asked of the long windows (frames of the gain field).
        auto frame = [&](double seconds) { return std::min(F, static_cast<std::size_t>(std::max(0.0, seconds / hopSec))); };
        const std::size_t f0 = frame(at + 0.25 * static_cast<double>(n) / fs), f1 = std::max(f0 + 1, std::min(F, frame(till + 0.75 * static_cast<double>(n) / fs) + 1));
        double tones = 0.0, all = 0.0, before = 0.0, after = 0.0, during = 0.0, hiss = 0.0;
        for (std::size_t f = f0; f < f1; ++f) { tones += harm[f] * restSum[f]; all += restSum[f]; }
        if (tones > 0.4 * all) { CW_HS_TRACE("  notes"); continue; } // notes, not hiss
        // A snare or a clap: the noise between the notes in 2-4 kHz comes up with it and goes with it, by more than
        // a fifth of what it holds per Hz in 5-10 kHz. (A vowel that starts after an S stays.)
        const std::size_t lead = std::min<std::size_t>(4, f0), tail = std::min<std::size_t>(4, F - f1);
        for (std::size_t f = f0 - lead; f < f0; ++f) before += low[f] / static_cast<double>(std::max<std::size_t>(1, lead));
        for (std::size_t f = f1; f < f1 + tail; ++f) after += low[f] / static_cast<double>(std::max<std::size_t>(1, tail));
        for (std::size_t f = f0; f < f1; ++f) {
            during += low[f] / static_cast<double>(f1 - f0);
            hiss += std::max(0.0, core[f] - typical * top[f]) / static_cast<double>(f1 - f0);
        }
        CW_HS_TRACE("  low rise %.2f", (during - std::max(before, after)) / hiss);
        if (during - std::max(before, after) > 0.22 * hiss) continue;
        bool voice = false;
        const std::size_t near = static_cast<std::size_t>(0.25 / hopSec);
        for (std::size_t f = f0 >= near ? f0 - near : 0; f < std::min(F, f1 + near) && !voice; ++f) voice = voiced[f] > 0.7 && vlev[f] >= vMax - 40.0;
        double loud = 0.0;
        std::size_t count = 0;
        for (std::size_t i = from; i < to; ++i)
            if (open(i) && left[i] > 0.5 * level) { loud += left[i]; ++count; }
        Found one{f0, f1, dB(close.scale * loud / static_cast<double>(std::max<std::size_t>(1, count))), 0.0, voice, {}};
        one.over = one.levelDb - line;
        CW_HS_TRACE("  S%s, over %.2f", voice ? "" : " with no voice at it", one.over);
        double middle = 0.0;
        for (std::size_t q = 0; q < one.shape.size(); ++q) {
            const std::size_t k0 = s0 + (s1 - s0) * q / one.shape.size(), k1 = s0 + (s1 - s0) * (q + 1) / one.shape.size();
            double e = kEps;
            for (std::size_t f = f0; f < f1; ++f)
                for (std::size_t k = k0; k < k1; ++k) e += rest.at(f, k - a);
            one.shape[q] = dB(e / static_cast<double>(std::max<std::size_t>(1, k1 - k0)));
            middle += one.shape[q] / static_cast<double>(one.shape.size());
        }
        for (double& v : one.shape) v -= middle;
        (struck ? strokes : sounds).push_back(one);
    }
    // An S can stand alone: after a stopped note, before an entry, under a break in the voice. It counts when the song
    // has the same sound at a voice again and again: three times at least, and twice as often as away from one (a
    // shaker or a noise shot falls where it likes).
    auto same = [](const Found& x, const Found& y) {
        double d = 0.0;
        for (std::size_t q = 0; q < x.shape.size(); ++q) d += (x.shape[q] - y.shape[q]) * (x.shape[q] - y.shape[q]);
        return std::fabs(x.levelDb - y.levelDb) <= 4.0 && d <= 9.0 * static_cast<double>(x.shape.size());
    };
    std::vector<double> power(F, 1.0); // per frame: what an S here is multiplied by, in power
    for (const Found& one : sounds) {
        // One stroke of a shaker can look held by chance. The company it keeps gives it away: most of its kind do not hold.
        std::size_t held = 0, hit = 0;
        for (const Found& other : sounds) held += same(one, other);
        for (const Found& other : strokes) hit += same(one, other);
        CW_HS_TRACE("kind at frame %zu: %zu held, %zu struck", one.f0, held, hit);
        if (hit > held) continue;
        if (!one.voice) {
            std::size_t with = 0, without = 0;
            for (const Found& other : sounds)
                if (same(one, other)) ++(other.voice ? with : without);
            CW_HS_TRACE("alone at frame %zu: the same %zu times at a voice, %zu times not", one.f0, with, without);
            if (with < 3 || with < 2 * without) continue;
        }
        ++r.found;
        if (one.over < 0.2) continue; // at the line, as near as this can be measured
        const double cut = std::min(1.0, share) * std::min(maxCutDb, one.over);
        for (std::size_t f = one.f0; f < one.f1; ++f) power[f] = std::min(power[f], fromDb(-cut));
        r.events.push_back({one.f0, one.f1, one.over, cut});
    }
    if (r.events.empty()) return r;
    r.gains = Field(F, mag.bins, 1.0);
    auto ramp = [](double x, double x0, double x1) {
        return x <= x0 ? 0.0 : x >= x1 ? 1.0 : 0.5 - 0.5 * std::cos(std::numbers::pi * (x - x0) / (x1 - x0));
    };
    for (std::size_t f = 0; f < F; ++f) {
        if (power[f] >= 1.0) continue;
        for (std::size_t k = a; k < b; ++k) {
            const double hz = static_cast<double>(k) * fs / static_cast<double>(n);
            const double c = std::pow(power[f], ramp(hz, 4000.0, 4500.0) * (1.0 - ramp(hz, 12000.0, 13000.0)));
            const double h = hatBody[k - a] * top[f], s = rest.at(f, k - a);
            if (s > 0.0) r.gains.at(f, k) = std::sqrt((h + c * s) / (h + s));
        }
    }
    return r;
}

} // namespace cw::clean
