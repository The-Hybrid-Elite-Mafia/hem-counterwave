// HEM CounterWave: steady harmonics, see SteadyHarmonics.h.
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
#include "engines/defizz/SteadyHarmonics.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace cw::defizz {
namespace {
using cd = std::complex<double>;
constexpr double kPi = std::numbers::pi, kTwoPi = 2.0 * std::numbers::pi;
constexpr double kDb = 8.685889638065035; // dB per neper

double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const auto m = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), m, v.end());
    return *m;
}

// A moving straight line (Hann-weighted, 'half' points either side, shorter at the ends).
std::vector<double> smoothLine(const std::vector<double>& v, std::size_t half) {
    if (half == 0) return v;
    std::vector<double> w(half + 1), o(v.size());
    for (std::size_t i = 0; i <= half; ++i) w[i] = 0.5 + 0.5 * std::cos(kPi * static_cast<double>(i) / static_cast<double>(half + 1));
    for (std::size_t t = 0; t < v.size(); ++t) {
        double s0 = 1.0, s1 = 0.0, s2 = 0.0, y0 = v[t], y1 = 0.0;
        for (std::size_t i = 1; i <= half; ++i) {
            const double u = static_cast<double>(i);
            if (t >= i) { s0 += w[i]; s1 -= w[i] * u; s2 += w[i] * u * u; y0 += w[i] * v[t - i]; y1 -= w[i] * u * v[t - i]; }
            if (t + i < v.size()) { s0 += w[i]; s1 += w[i] * u; s2 += w[i] * u * u; y0 += w[i] * v[t + i]; y1 += w[i] * u * v[t + i]; }
        }
        const double det = s0 * s2 - s1 * s1;
        o[t] = det > 1e-9 * s0 * s2 ? (y0 * s2 - y1 * s1) / det : y0 / s0;
    }
    return o;
}

// The same, where every point counts by its own weight (a point under a drum hit says little about the note).
std::vector<double> smoothLine(const std::vector<double>& v, std::size_t half, const std::vector<double>& weight) {
    std::vector<double> w(half + 1), o(v.size());
    for (std::size_t i = 0; i <= half; ++i) w[i] = 0.5 + 0.5 * std::cos(kPi * static_cast<double>(i) / static_cast<double>(half + 1));
    for (std::size_t t = 0; t < v.size(); ++t) {
        double s0 = 1e-9, s1 = 0.0, s2 = 0.0, y0 = 1e-9 * v[t], y1 = 0.0;
        for (std::size_t j = t > half ? t - half : 0; j <= std::min(v.size() - 1, t + half); ++j) {
            const double u = static_cast<double>(j) - static_cast<double>(t), g = w[j > t ? j - t : t - j] * weight[j];
            s0 += g;
            s1 += g * u;
            s2 += g * u * u;
            y0 += g * v[j];
            y1 += g * u * v[j];
        }
        const double det = s0 * s2 - s1 * s1;
        o[t] = det > 1e-6 * s0 * s2 ? (y0 * s2 - y1 * s1) / det : y0 / s0;
    }
    return o;
}

// The note's pitch line at the song's own rate: phase and pitch per sample, from its first sample on.
struct Line {
    std::vector<double> phase, hz, period; // radians, Hz, samples
};
// Samples from one point of a note's pitch line to the next: 2 ms, counted in samples of the lower-rate copy the finder
// reads (HarmonicLock.cpp).
std::size_t lineHop(double fs) {
    const std::size_t D = std::max<std::size_t>(1, static_cast<std::size_t>(fs / 20000.0));
    return std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(warble::LockConfig{}.hopSec * fs / static_cast<double>(D)))) * D;
}
Line lineOf(const warble::LockedNote& n, double fs) {
    Line l;
    l.phase.resize(n.length);
    l.hz.resize(n.length);
    l.period.resize(n.length);
    const double T = static_cast<double>(n.f0.size() - 1), per = 1.0 / static_cast<double>(lineHop(fs));
    double p = 0.0;
    for (std::size_t i = 0; i < n.length; ++i) {
        const double u = std::min(T, static_cast<double>(i) * per);
        const std::size_t a = static_cast<std::size_t>(u), b = std::min(n.f0.size() - 1, a + 1);
        l.hz[i] = std::max(20.0, n.f0[a] + (n.f0[b] - n.f0[a]) * (u - static_cast<double>(a)));
        l.period[i] = fs / l.hz[i];
        l.phase[i] = p;
        p += kTwoPi * l.hz[i] / fs;
    }
    return l;
}

// Harmonics turned to 0 Hz along the pitch line and seen through a Hann window that is drawn along the line as well:
// +-'half' whole periods of the note around every point. One period either side puts a null on every neighbouring harmonic;
// two, one on every harmonic from half way between.
// A Hann window along the phase p is 1/2 + cos((p - p0) / (2 half)) / 2, so it is three plain sums over the same stretch, of
// the song turned by m and by m -+ 1/(2 half) harmonics. Plain sums are read from a running total: the cost does not
// depend on the window.
class Turner {
public:
    Turner(const double* x, std::size_t length, const Line& line, std::size_t hop) : x_(x), n_(length), line_(line), hop_(hop), T_((length + hop - 1) / hop) {
        for (int half = 1; half <= 2; ++half) { // the stretch of every point, and the window's own sum in it
            auto& r = reach_[half - 1];
            r.from.resize(T_);
            r.to.resize(T_);
            std::size_t a = 0, b = 0;
            for (std::size_t t = 0; t < T_; ++t) {
                const double p = line.phase[t * hop], span = kTwoPi * static_cast<double>(half);
                while (a < n_ && line.phase[a] < p - span) ++a;
                while (b < n_ && line.phase[b] <= p + span) ++b;
                r.from[t] = a;
                r.to[t] = b;
            }
        }
        quarter_.resize(n_);
        for (std::size_t i = 0; i < n_; ++i) quarter_[i] = std::polar(1.0, -0.25 * line.phase[i]);
    }
    std::size_t points() const { return T_; }

    // Harmonics first .. first + count - 1 into 'at', and the places half way before each and after the last into 'between'
    // (count + 1 of them), if asked for.
    void run(std::size_t first, std::size_t count, std::vector<std::vector<cd>>* at, std::vector<std::vector<cd>>* between) const {
        if (at) at->assign(count, std::vector<cd>(T_));
        if (between) between->assign(count + 1, std::vector<cd>(T_));
        // everything needed lies on whole quarters of a harmonic: q / 4, from first - 3/4 to first + count - 1/4
        const std::size_t q0 = 4 * first - 3, q1 = 4 * (first + count) - 1;
        std::vector<cd> turn(n_), total(n_ + 1);
        for (std::size_t i = 0; i < n_; ++i) turn[i] = std::polar(x_[i], -0.25 * static_cast<double>(q0) * line_.phase[i]);
        for (std::size_t q = q0; q <= q1; ++q) {
            const std::size_t rest = q % 4; // 0: on a harmonic, 2: half way
            const bool forAt = at && rest % 2 == 0, forBetween = between != nullptr;
            if (forAt || forBetween) {
                double re = 0.0, im = 0.0;
                for (std::size_t i = 0; i < n_; ++i) {
                    re += turn[i].real();
                    im += turn[i].imag();
                    total[i + 1] = cd(re, im);
                }
            }
            if (forAt) {
                if (rest == 0) add(total, 0, 0, 0.5, q / 4 - first, *at);
                else { // half a harmonic above the one below, half under the one above
                    if (q / 4 >= first) add(total, 0, 1, 0.25, q / 4 - first, *at);
                    if (q / 4 + 1 < first + count) add(total, 0, -1, 0.25, q / 4 + 1 - first, *at);
                }
            }
            if (forBetween) { // place k lies at (first + k) - 1/2, quarter 4 (first + k) - 2
                if (rest == 2) add(total, 1, 0, 0.5, (q + 2) / 4 - first, *between);
                if (rest == 3) add(total, 1, 1, 0.25, (q + 1) / 4 - first, *between);
                if (rest == 1 && (q + 3) / 4 >= first) add(total, 1, -1, 0.25, (q + 3) / 4 - first, *between);
            }
            for (std::size_t i = 0; i < n_; ++i) {
                const double a = turn[i].real(), b = turn[i].imag(), c = quarter_[i].real(), d = quarter_[i].imag();
                turn[i] = cd(a * c - b * d, a * d + b * c);
            }
        }
    }

private:
    struct Reach { std::vector<std::size_t> from, to; };
    // out[k] += weight x the sum over the stretch, brought back to the phase at its middle (side: which of the three sums)
    void add(const std::vector<cd>& total, int which, int side, double weight, std::size_t k, std::vector<std::vector<cd>>& out) const {
        if (k >= out.size()) return;
        const auto& r = reach_[which];
        const double off = side == 0 ? 0.0 : static_cast<double>(side) * (which == 0 ? 0.5 : 0.25);
        auto& o = out[k];
        for (std::size_t t = 0; t < T_; ++t) {
            // twice the mean of the window: an amplitude; a window that runs over the end of the note counts as if it were whole
            const double g = weight * 4.0 / (static_cast<double>(which + 1) * 2.0 * line_.period[t * hop_]);
            const cd v = (total[r.to[t]] - total[r.from[t]]) * g;
            o[t] += side == 0 ? v : v * std::polar(1.0, off * line_.phase[t * hop_]);
        }
    }
    const double* x_;
    std::size_t n_;
    const Line& line_;
    std::size_t hop_, T_;
    Reach reach_[2];
    std::vector<cd> quarter_;
};

std::size_t fadeOf(double fs) { return std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.02 * fs))); }

std::vector<double> level(const std::vector<cd>& z) {
    std::vector<double> l(z.size());
    for (std::size_t t = 0; t < z.size(); ++t) l[t] = 0.5 * std::log(std::norm(z[t]) + 1e-30);
    return l;
}
std::vector<double> minus(std::vector<double> a, const std::vector<double>& b) {
    for (std::size_t t = 0; t < a.size(); ++t) a[t] -= b[t];
    return a;
}

// Numbers of the harmonics between 1 and 3 kHz, at most six, spread over the range.
std::vector<double> lowSet(double f0) {
    std::vector<double> v;
    const auto a = static_cast<int>(std::ceil(1000.0 / f0)), b = static_cast<int>(3000.0 / f0);
    const int step = std::max(1, (b - a + 1) / 6);
    for (int h = std::max(1, a); h <= b && v.size() < 6; h += step) v.push_back(h);
    return v;
}
// What the note's level does as a whole within the smoothing time: the middle one of its low harmonics.
std::vector<double> shared(const std::vector<std::vector<double>>& low, std::size_t T) {
    std::vector<double> s(T, 0.0), v;
    for (std::size_t t = 0; t < T && !low.empty(); ++t) {
        v.clear();
        for (const auto& l : low) v.push_back(l[t]);
        s[t] = median(v);
    }
    return s;
}
struct Pair {
    double ab = 0.0, aa = 0.0, bb = 0.0;
    double r() const { return aa > 0.0 && bb > 0.0 ? ab / std::sqrt(aa * bb) : 0.0; }
};
Pair pairOf(const std::vector<double>& a, const std::vector<double>& b, const std::vector<unsigned char>& use) {
    Pair p;
    for (std::size_t t = 0; t < a.size(); ++t)
        if (use[t]) { p.ab += a[t] * b[t]; p.aa += a[t] * a[t]; p.bb += b[t] * b[t]; }
    return p;
}
bool fits(const std::vector<double>& x, const warble::LockedNote& n) { return n.length > 0 && !n.f0.empty() && n.start + n.length <= x.size(); }
} // namespace

FizzNote measureNote(const std::vector<double>& x, double fs, const warble::LockedNote& n, const SteadyConfig& cfg) {
    FizzNote r;
    r.note = n;
    if (!fits(x, n)) return r;
    const auto line = lineOf(n, fs);
    const auto hop = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(cfg.hopSec * fs)));
    const std::size_t T = (n.length + hop - 1) / hop, half = static_cast<std::size_t>(cfg.smoothSec / cfg.hopSec);
    const std::size_t edge = static_cast<std::size_t>(0.04 / cfg.hopSec); // the first and last 40 ms are attack and release
    if (T < 2 * edge + 60) return r;
    const double f0 = median(line.hz), top = std::min(cfg.hiHz, 0.45 * fs);
    const auto low = lowSet(f0);
    if (low.size() < 3) return r;
    std::vector<double> centre;
    for (double c = 5000.0; c < top; c *= std::pow(2.0, 1.0 / 3.0)) {
        const double h = std::floor(c / f0);
        if ((h + 2.5) * f0 >= top) break;
        centre.push_back(c);
    }
    // the low harmonics, then three in a row at every place in the top end; between each three, the two places half way
    const Turner turner(x.data() + n.start, n.length, line, hop);
    std::vector<std::vector<cd>> z, gap, three, halves;
    for (double h : low) {
        turner.run(static_cast<std::size_t>(h), 1, &three, nullptr);
        z.push_back(std::move(three[0]));
    }
    for (double c : centre) {
        turner.run(static_cast<std::size_t>(c / f0), 3, &three, &halves);
        for (auto& q : three) z.push_back(std::move(q));
        gap.push_back(std::move(halves[1]));
        gap.push_back(std::move(halves[2]));
    }
    std::vector<std::vector<double>> shake;
    for (const auto& q : z) {
        const auto l = level(q);
        shake.push_back(minus(l, smoothLine(l, half)));
    }
    const std::vector<std::vector<double>> lows(shake.begin(), shake.begin() + static_cast<std::ptrdiff_t>(low.size()));
    const auto common = shared(lows, T);
    std::vector<unsigned char> inner(T, 0);
    for (std::size_t t = edge; t + edge < T; ++t) inner[t] = 1;
    std::vector<double> v; // the low harmonics: what is left when the common part is out, shared with the next one again
    for (std::size_t i = 0; i + 1 < lows.size(); ++i) {
        const auto p = pairOf(minus(lows[i], common), minus(lows[i + 1], common), inner);
        v.push_back(kDb * std::sqrt(std::max(std::fabs(p.ab), 0.25 * std::sqrt(p.aa * p.bb)) / static_cast<double>(T - 2 * edge)));
    }
    r.lowShakeDb = median(v);
    // Each place in the top end where the harmonics stand 8 dB or more out of what is between them, most of the time.
    std::vector<double> tops, near, quick, repeats, turns, drum;
    const auto brief = static_cast<std::size_t>(0.016 / cfg.hopSec);
    struct Place { double hz; std::vector<double> l; std::vector<unsigned char> use; };
    std::vector<Place> places;
    for (std::size_t c = 0; c < centre.size(); ++c) {
        const std::size_t a = low.size() + 3 * c;
        Place p{centre[c], minus(shake[a + 1], common), std::vector<unsigned char>(T, 0)};
        std::size_t good = 0;
        for (std::size_t t = 0; t < T; ++t) {
            const double g = 2.0 * std::min(std::norm(gap[2 * c][t]), std::norm(gap[2 * c + 1][t]));
            p.use[t] = inner[t] && std::norm(z[a + 1][t]) > 6.3 * g;
            good += p.use[t];
        }
        if (2 * good < T - 2 * edge) continue;
        const auto one = minus(shake[a], common), two = minus(shake[a + 2], common);
        const auto p1 = pairOf(p.l, one, p.use), p2 = pairOf(p.l, two, p.use), p3 = pairOf(one, two, p.use);
        // What the three have in common: how they move together. One harmonic's own drift, breath and drums are not in it.
        const double both = std::max(0.0, (p1.ab + p2.ab + p3.ab) / 3.0), all = (p1.aa + p1.bb + p2.bb) / 3.0;
        tops.push_back(kDb * std::sqrt(both / static_cast<double>(good)));
        near.push_back(all > 0.0 ? both / all : 0.0);
        for (std::size_t t = 0; t < T; ++t) p.l[t] = (p.l[t] + one[t] + two[t]) / 3.0;
        const double mean = pairOf(p.l, p.l, p.use).aa;
        {
            std::vector<double> rest(T);
            for (std::size_t t = 0; t < T; ++t) rest[t] = 0.5 * std::log(std::norm(gap[2 * c][t]) + std::norm(gap[2 * c + 1][t]) + 1e-30);
            drum.push_back(pairOf(p.l, minus(rest, smoothLine(rest, half)), p.use).r());
        }
        {
            std::vector<double> ph(T, 0.0);
            double at = 0.0;
            for (std::size_t t = 1; t < T; ++t) ph[t] = at += std::arg(z[a + 1][t] * std::conj(z[a + 1][t - 1]));
            const auto turn = minus(ph, smoothLine(ph, half));
            turns.push_back(std::sqrt(pairOf(turn, turn, p.use).aa / static_cast<double>(good)));
        }
        const auto fast = minus(p.l, smoothLine(p.l, brief));
        quick.push_back(std::sqrt(pairOf(fast, fast, p.use).aa / (mean + 1e-30)));
        double most = 0.0;
        for (auto lag = static_cast<std::size_t>(0.04 / cfg.hopSec); lag < std::min(static_cast<std::size_t>(0.7 / cfg.hopSec), T / 2); lag += 2) {
            double ab = 0.0, aa = 0.0, bb = 0.0;
            for (std::size_t t = 0; t + lag < T; ++t)
                if (p.use[t] && p.use[t + lag]) { ab += p.l[t] * p.l[t + lag]; aa += p.l[t] * p.l[t]; bb += p.l[t + lag] * p.l[t + lag]; }
            if (aa > 0.2 * mean && bb > 0.2 * mean) most = std::max(most, ab / std::sqrt(aa * bb));
        }
        repeats.push_back(most);
        places.push_back(std::move(p));
    }
    r.bands = places.size();
    r.topShakeDb = median(tops);
    r.together = median(near);
    r.quick = median(quick);
    r.turn = median(turns);
    r.withRest = median(drum);
    r.repeats = median(repeats);
    v.clear();
    for (std::size_t i = 0; i < places.size(); ++i)
        for (std::size_t j = i + 1; j < places.size(); ++j) {
            if (places[j].hz < 1.9 * places[i].hz) continue;
            std::vector<unsigned char> both(T);
            for (std::size_t t = 0; t < T; ++t) both[t] = places[i].use[t] && places[j].use[t];
            v.push_back(pairOf(places[i].l, places[j].l, both).r());
        }
    r.across = v.empty() ? 1.0 : median(v); // nothing an octave apart to compare: not proven
    return r;
}

bool hasFizz(const FizzNote& n, const SteadyConfig& cfg) {
    return n.bands >= 4 && n.topShakeDb >= cfg.minShakeDb && n.topShakeDb >= cfg.overLow * n.lowShakeDb && n.together >= cfg.minTogether &&
           n.across <= cfg.maxAcross && n.quick >= cfg.minQuick && n.quick <= cfg.maxQuick && n.repeats <= cfg.maxRepeats && n.topShakeDb <= cfg.maxShakeDb &&
           n.turn <= cfg.maxTurn;
}

namespace {
std::vector<double> steadyPiece(const std::vector<double>& x, double fs, const warble::LockedNote& n, const SteadyConfig& cfg, double strength) {
    std::vector<double> y(n.length, 0.0);
    const auto line = lineOf(n, fs);
    const auto hop = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(cfg.hopSec * fs)));
    const std::size_t T = (n.length + hop - 1) / hop, half = static_cast<std::size_t>(cfg.smoothSec / cfg.hopSec);
    const double f0 = median(line.hz), most = *std::max_element(line.hz.begin(), line.hz.end()), top = std::min(cfg.hiHz, 0.45 * fs);
    const auto h0 = static_cast<std::size_t>(std::ceil(cfg.loHz / f0));
    const auto h1 = static_cast<std::size_t>(top / most);
    if (h1 <= h0 + 1) return y;
    const std::size_t H = h1 - h0;
    std::vector<std::vector<double>> lows;
    const Turner turner(x.data() + n.start, n.length, line, hop);
    std::vector<std::vector<cd>> z;
    for (double h : lowSet(f0)) {
        turner.run(static_cast<std::size_t>(h), 1, &z, nullptr);
        const auto l = level(z[0]);
        lows.push_back(minus(l, smoothLine(l, half)));
    }
    const auto common = shared(lows, T);
    turner.run(h0, H, &z, nullptr);
    std::vector<std::vector<double>> dl(H), dp(H), lev(H), pha(H);
    for (std::size_t h = 0; h < H; ++h) {
        lev[h] = level(z[h]);
        pha[h].assign(T, 0.0);
        double a = std::arg(z[h][0]);
        pha[h][0] = a;
        for (std::size_t t = 1; t < T; ++t) {
            a += std::arg(z[h][t] * std::conj(z[h][t - 1]));
            pha[h][t] = a;
        }
        dl[h] = minus(minus(lev[h], smoothLine(lev[h], half)), common);
        dp[h] = minus(pha[h], smoothLine(pha[h], half));
    }
    // What to add to every harmonic when 'share' (0..1, per harmonic and point) of what it does together with its
    // neighbours is taken out.
    const auto moves = [&](const std::vector<std::vector<double>>& share, double by) {
        std::vector<std::vector<cd>> q(H, std::vector<cd>(T));
        for (std::size_t h = 0; h < H; ++h) {
            const std::size_t a = h > 0 ? h - 1 : h, b = h + 1 < H ? h + 1 : h;
            for (std::size_t t = 0; t < T; ++t) {
                const cd move(0.25 * (dl[a][t] + dl[b][t]) + 0.5 * dl[h][t], 0.25 * (dp[a][t] + dp[b][t]) + 0.5 * dp[h][t]);
                q[h][t] = z[h][t] * (std::exp(-move * (by * share[h][t])) - 1.0);
            }
        }
        return q;
    };
    const auto brief = std::max<std::size_t>(1, static_cast<std::size_t>(0.005 / cfg.hopSec));
    // Power of every harmonic, and of what lies half way to its neighbours, over +-5 ms.
    const auto standsOut = [&](const std::vector<double>& s, std::vector<std::vector<double>>& own, std::vector<std::vector<double>>& side) {
        std::vector<std::vector<cd>> mine, gap;
        Turner(s.data(), s.size(), line, hop).run(h0, H, &mine, &gap);
        own.assign(H, std::vector<double>(T));
        side.assign(H, std::vector<double>(T));
        for (std::size_t h = 0; h < H; ++h)
            for (std::size_t t = 0; t < T; ++t) {
                double a = 1e-30, b = 1e-30, c = 1e-30; // the two gaps beside it and the two after those
                for (std::size_t j = t > brief ? t - brief : 0; j <= std::min(T - 1, t + brief); ++j) {
                    a += std::norm(mine[h][j]);
                    b += std::norm(gap[h][j]) + std::norm(gap[h > 0 ? h - 1 : h][j]);
                    c += std::norm(gap[h + 1][j]) + std::norm(gap[h + 2 <= H ? h + 2 : h + 1][j]);
                }
                own[h][t] = a;
                side[h][t] = 0.5 * (b + c); // their mean, twice: a window twice as long has half the noise bandwidth
            }
    };
    const double ramp = static_cast<double>(fadeOf(fs)) + 1.0; // two neighbouring pieces add up to one in their overlap
    const auto sound = [&](const std::vector<std::vector<cd>>& q) {
        std::vector<double> o(n.length);
        for (std::size_t i = 0; i < n.length; ++i) {
            const std::size_t a = i / hop, b = std::min(T - 1, a + 1);
            const double w = static_cast<double>(i - a * hop) / static_cast<double>(hop);
            const double edge = std::min({1.0, static_cast<double>(i + 1) / ramp, static_cast<double>(n.length - i) / ramp});
            const double er = std::cos(line.phase[i]), ei = std::sin(line.phase[i]);
            const double at = static_cast<double>(h0) * line.phase[i];
            double kr = std::cos(at), ki = std::sin(at), add = 0.0;
            for (std::size_t h = 0; h < H; ++h) {
                const cd v = q[h][a] + (q[h][b] - q[h][a]) * w;
                add += v.real() * kr - v.imag() * ki;
                const double r = kr * er - ki * ei;
                ki = kr * ei + ki * er;
                kr = r;
            }
            o[i] = add * edge;
        }
        return o;
    };
    // Strong fizz fills the gaps between the harmonics just as a drum does. So the note is steadied once as if nothing else
    // were there and looked at again: then the fizz has left the gaps, and what is still in them is other sound.
    std::vector<double> tried(x.begin() + static_cast<std::ptrdiff_t>(n.start), x.begin() + static_cast<std::ptrdiff_t>(n.start + n.length));
    const auto first = sound(moves(std::vector<std::vector<double>>(H, std::vector<double>(T, 1.0)), 1.0));
    for (std::size_t i = 0; i < n.length; ++i) tried[i] += first[i];
    std::vector<std::vector<double>> own, side;
    standsOut(tried, own, side);
    // How much fizz there is: what neighbours do together, where they stand well out of the rest (nepers squared).
    std::vector<double> v;
    for (std::size_t h = 0; h + 1 < H; ++h) {
        double ab = 0.0;
        std::size_t good = 0;
        for (std::size_t t = 0; t < T; ++t)
            if (own[h][t] > 10.0 * side[h][t] && own[h + 1][t] > 10.0 * side[h + 1][t]) { ab += dl[h][t] * dl[h + 1][t]; ++good; }
        if (2 * good > T) v.push_back(std::max(0.0, ab / static_cast<double>(good)));
    }
    const double fizz = median(v);
    if (!(fizz > 0.0)) return y;
    // The best guess of a shake that is seen through other sound is its own part of what is seen (Wiener): half the power of
    // the other sound over that of the harmonic shakes the level, and three neighbours together see 3/8 of it.
    std::vector<std::vector<double>> share(H, std::vector<double>(T));
    for (std::size_t h = 0; h < H; ++h) {
        for (std::size_t t = 0; t < T; ++t) share[h][t] = fizz / (fizz + cfg.caution * side[h][t] / own[h][t]);
        // the harmonic's own steady level and phase, once more: read mostly where it stands clear
        dl[h] = minus(minus(lev[h], smoothLine(lev[h], half, share[h])), common);
        dp[h] = minus(pha[h], smoothLine(pha[h], half, share[h]));
    }
    return sound(moves(share, strength));
}
} // namespace

std::vector<double> steadyChange(const std::vector<double>& x, double fs, const warble::LockedNote& n, const SteadyConfig& cfg, double strength) {
    std::vector<double> y(n.length, 0.0);
    strength = std::clamp(strength, 0.0, 1.0);
    if (!fits(x, n) || strength == 0.0) return y;
    // A long note goes piece by piece, about 10 s each (memory). A piece fades in over 20 ms while the one before it fades out.
    const std::size_t step = lineHop(fs), piece = static_cast<std::size_t>(10.0 * fs) / step * step;
    const std::size_t over = fadeOf(fs);
    for (std::size_t from = 0;;) {
        const bool last = n.length - from <= piece + piece / 2;
        auto part = n;
        part.start = n.start + from;
        part.length = last ? n.length - from : piece + over;
        const std::size_t f = std::min(n.f0.size() - 1, from / step);
        part.f0.assign(n.f0.begin() + static_cast<std::ptrdiff_t>(f), n.f0.begin() + static_cast<std::ptrdiff_t>(std::min(n.f0.size(), f + part.length / step + 2)));
        const auto change = steadyPiece(x, fs, part, cfg, strength);
        for (std::size_t i = 0; i < change.size(); ++i) y[from + i] += change[i];
        if (last) return y;
        from += piece;
    }
}

} // namespace cw::defizz
