// HEM CounterWave: harmonic lock, see HarmonicLock.h.
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
#include "engines/warble/HarmonicLock.h"

#include "core/numerics/Stft.h"
#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <deque>
#include <mutex>
#include <numbers>
#include <utility>

namespace cw::warble {
namespace {
using cd = std::complex<double>;
constexpr double kPi = std::numbers::pi, kTwoPi = 2.0 * std::numbers::pi;
constexpr double kStepCents = 10.0;

double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const auto m = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), m, v.end());
    return *m;
}

// Hann-weighted moving mean, 'half' points either side, shorter at the ends.
std::vector<double> smooth(const std::vector<double>& v, std::size_t half) {
    if (half == 0) return v;
    std::vector<double> w(half + 1), o(v.size());
    for (std::size_t i = 0; i <= half; ++i) w[i] = 0.5 + 0.5 * std::cos(kPi * static_cast<double>(i) / static_cast<double>(half + 1));
    for (std::size_t t = 0; t < v.size(); ++t) {
        double s = v[t], q = 1.0;
        for (std::size_t i = 1; i <= half; ++i) {
            if (t >= i) { s += w[i] * v[t - i]; q += w[i]; }
            if (t + i < v.size()) { s += w[i] * v[t + i]; q += w[i]; }
        }
        o[t] = s / q;
    }
    return o;
}

// The same with a straight line instead of a level in each window, so a steady drift (a partial that is a little sharp,
// like a piano string's) is followed exactly, at the ends too.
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

// Everything is read below 7 kHz, so it is read from a copy at 20 to 40 kHz (every D-th sample behind a zero-phase
// low-pass that is flat to a third of the new rate). Only the change itself is made at the song's own rate.
struct Copy {
    std::vector<double> x;
    double fs = 0.0;
    std::size_t D = 1;
};
Copy decimated(const std::vector<double>& x, double fs) {
    Copy c;
    c.D = std::max<std::size_t>(1, static_cast<std::size_t>(fs / 20000.0));
    c.fs = fs / static_cast<double>(c.D);
    if (c.D == 1) {
        c.x = x;
        return c;
    }
    const std::size_t half = 16 * c.D;
    std::vector<double> h(half + 1);
    const double fc = 0.42 / static_cast<double>(c.D);
    double sum = 0.0;
    for (std::size_t i = 0; i <= half; ++i) {
        const double u = static_cast<double>(i), r = u / static_cast<double>(half + 1);
        h[i] = (i ? std::sin(kTwoPi * fc * u) / (kPi * u) : 2.0 * fc) * (0.42 + 0.5 * std::cos(kPi * r) + 0.08 * std::cos(kTwoPi * r));
        sum += (i ? 2.0 : 1.0) * h[i];
    }
    for (double& v : h) v /= sum;
    c.x.resize((x.size() + c.D - 1) / c.D);
    for (std::size_t k = 0; k < c.x.size(); ++k) {
        const std::size_t at = k * c.D;
        double v = h[0] * x[at];
        for (std::size_t i = 1; i <= half; ++i) v += h[i] * ((at >= i ? x[at - i] : 0.0) + (at + i < x.size() ? x[at + i] : 0.0));
        c.x[k] = v;
    }
    return c;
}

std::size_t hopOf(const Copy& c, const LockConfig& cfg) { return std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(cfg.hopSec * c.fs))); }

struct PitchFrame { std::size_t cand = 0; bool voiced = false; };

// One pitch candidate per 10 ms (index into the 10-cent grid from cfg.minHz up).
std::vector<PitchFrame> pitchTrack(const std::vector<double>& x, double fs, const LockConfig& cfg, std::size_t hop) {
    std::size_t n = 1024;
    while (static_cast<double>(n) < 0.08 * fs) n *= 2;
    const auto w = stft::hannPeriodic(n);
    const stft::FftPlan plan(n);
    const double binHz = fs / static_cast<double>(n);
    const std::size_t bins = std::min(n / 2, static_cast<std::size_t>(5300.0 / binHz));
    const std::size_t C = static_cast<std::size_t>(1200.0 * std::log2(cfg.maxHz / cfg.minHz) / kStepCents) + 1;
    const std::size_t T = x.size() / hop + 1;
    const std::size_t medHalf = std::max<std::size_t>(4, static_cast<std::size_t>(250.0 / binHz));
    std::vector<double> hz(C);
    for (std::size_t c = 0; c < C; ++c) hz[c] = cfg.minHz * std::pow(2.0, static_cast<double>(c) * kStepCents / 1200.0);
    std::vector<cd> buf(n);
    std::vector<double> db(bins), lev(bins), nb;
    std::vector<float> score(T * C, 0.0f);
    for (std::size_t t = 0; t < T; ++t) {
        double e = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const std::ptrdiff_t j = static_cast<std::ptrdiff_t>(t * hop + i) - static_cast<std::ptrdiff_t>(n / 2);
            const double v = j >= 0 && j < static_cast<std::ptrdiff_t>(x.size()) ? x[static_cast<std::size_t>(j)] * w[i] : 0.0;
            e += v * v;
            buf[i] = v;
        }
        if (!(e > 0.0)) continue;
        plan.forward(buf);
        for (std::size_t k = 0; k < bins; ++k) db[k] = 20.0 * std::log10(std::abs(buf[k]) + 1e-9);
        // level over the neighbourhood (median of +-250 Hz, sampled), kept between 0 and 30 dB
        for (std::size_t k = 0; k < bins; k += 8) {
            nb.clear();
            for (std::size_t j = k >= medHalf ? k - medHalf : 0; j <= std::min(bins - 1, k + medHalf); j += 2) nb.push_back(db[j]);
            const double m = median(nb);
            for (std::size_t j = k; j < std::min(bins, k + 8); ++j) lev[j] = std::clamp(db[j] - m, 0.0, 30.0);
        }
        auto at = [&](double f) {
            const double u = f / binHz;
            const auto k = static_cast<std::size_t>(u);
            return k + 1 < bins ? lev[k] + (u - static_cast<double>(k)) * (lev[k + 1] - lev[k]) : 0.0;
        };
        for (std::size_t c = 0; c < C; ++c) {
            double s = 0.0, q = 0.0;
            for (int h = 1; h <= 10; ++h) {
                const double a = 1.0 / std::sqrt(static_cast<double>(h));
                q += a; // always over ten: a high harmonic of the note has few of its own below 5 kHz and must not win on them
                if (h * hz[c] < 5000.0) s += a * (at(h * hz[c]) - at((h - 0.5) * hz[c]));
            }
            score[t * C + c] = static_cast<float>(s / q);
        }
    }
    // Viterbi: up to 30 cents per 10 ms free, 0.5 dB per further 10 cents, any jump for 12 dB.
    constexpr std::size_t kFree = 3, kReach = 12;
    constexpr double kJump = 12.0, kPerStep = 0.5;
    std::vector<double> D(C), P(C);
    std::vector<std::uint32_t> from(T * C, 0);
    for (std::size_t c = 0; c < C; ++c) P[c] = score[c];
    for (std::size_t t = 1; t < T; ++t) {
        const std::size_t top = static_cast<std::size_t>(std::max_element(P.begin(), P.end()) - P.begin());
        for (std::size_t c = 0; c < C; ++c) {
            double best = P[top] - kJump;
            std::size_t b = top;
            for (std::size_t j = c >= kReach ? c - kReach : 0; j <= std::min(C - 1, c + kReach); ++j) {
                const std::size_t d = j > c ? j - c : c - j;
                const double v = P[j] - (d > kFree ? kPerStep * static_cast<double>(d - kFree) : 0.0);
                if (v > best) { best = v; b = j; }
            }
            D[c] = best + score[t * C + c];
            from[t * C + c] = static_cast<std::uint32_t>(b);
        }
        std::swap(D, P);
    }
    std::vector<PitchFrame> out(T);
    std::size_t c = static_cast<std::size_t>(std::max_element(P.begin(), P.end()) - P.begin());
    for (std::size_t t = T; t-- > 0;) {
        out[t] = {c, score[t * C + c] >= cfg.minScoreDb};
        c = from[t * C + c];
    }
    return out;
}

// The note's harmonics turned to 0 Hz with its own pitch line.
struct Demod {
    std::size_t T = 0, H = 0;
    std::vector<cd> z;              // H x T, harmonic h+1
    std::vector<double> noise;      // H x T, noise power beside it, in the same units (empty unless asked for)
    cd at(std::size_t h, std::size_t t) const { return z[h * T + t]; }
};

struct Line {
    std::vector<double> phi;        // radians, one per sample of the span
    std::size_t base = 0;           // first sample of the span
};

constexpr double kMargin = 0.05; // seconds of signal either side of the note that the windows may reach into

Line phaseOf(const LockedNote& n, double fs, std::size_t hop, std::size_t total) {
    Line l;
    const auto m = static_cast<std::size_t>(kMargin * fs);
    l.base = n.start > m ? n.start - m : 0;
    const std::size_t end = std::min(total, n.start + n.length + m);
    l.phi.resize(end - l.base);
    double p = 0.0;
    const std::size_t T = n.f0.size();
    for (std::size_t i = 0; i < l.phi.size(); ++i) {
        const double u = (static_cast<double>(l.base + i) - static_cast<double>(n.start)) / static_cast<double>(hop);
        double f;
        if (u <= 0.0) f = n.f0.front();
        else if (u >= static_cast<double>(T - 1)) f = n.f0.back();
        else {
            const auto a = static_cast<std::size_t>(u);
            f = n.f0[a] + (n.f0[a + 1] - n.f0[a]) * (u - static_cast<double>(a));
        }
        l.phi[i] = p;
        p += kTwoPi * f / fs;
    }
    return l;
}

Demod demodulate(const std::vector<double>& x, double fs, const LockedNote& n, std::size_t hop, const Line& line, double topHz, bool withNoise) {
    Demod d;
    d.T = n.f0.size();
    d.H = std::max<std::size_t>(1, static_cast<std::size_t>(std::min(topHz, 0.45 * fs) / *std::max_element(n.f0.begin(), n.f0.end())));
    d.z.assign(d.H * d.T, 0.0);
    if (withNoise) d.noise.assign(d.H * d.T, 0.0);
    std::vector<cd> acc(d.H), half(d.H + 1), turn(line.phi.size()), halfTurn(withNoise ? line.phi.size() : 0);
    for (std::size_t i = 0; i < turn.size(); ++i) turn[i] = std::polar(1.0, -line.phi[i]);
    for (std::size_t i = 0; i < halfTurn.size(); ++i) halfTurn[i] = std::polar(1.0, -0.5 * line.phi[i]);
    for (std::size_t t = 0; t < d.T; ++t) {
        const auto centre = static_cast<std::ptrdiff_t>(n.start + t * hop) - static_cast<std::ptrdiff_t>(line.base);
        const auto run = [&](std::vector<cd>& a, double periods, const std::vector<cd>& first) {
            const auto R = std::max<std::ptrdiff_t>(2, static_cast<std::ptrdiff_t>(std::lround(0.5 * periods * fs / n.f0[t])));
            std::fill(a.begin(), a.end(), 0.0);
            double ws = 0.0;
            for (std::ptrdiff_t i = -R + 1; i < R; ++i) {
                const double w = 0.5 + 0.5 * std::cos(kPi * static_cast<double>(i) / static_cast<double>(R));
                ws += w;
                const std::ptrdiff_t j = centre + i;
                if (j < 0 || j >= static_cast<std::ptrdiff_t>(line.phi.size())) continue;
                const cd e = turn[static_cast<std::size_t>(j)];
                cd r = first[static_cast<std::size_t>(j)];
                const double v = w * x[line.base + static_cast<std::size_t>(j)];
                for (auto& q : a) { q += v * r; r *= e; }
            }
            for (auto& q : a) q *= 2.0 / ws;
        };
        run(acc, 2.0, turn);
        for (std::size_t h = 0; h < d.H; ++h) d.z[h * d.T + t] = acc[h];
        if (withNoise) {
            run(half, 4.0, halfTurn); // half way between harmonics; four periods: a null on every harmonic
            // twice the window has half the noise bandwidth; the quieter side, since a wobbling harmonic spills to both
            for (std::size_t h = 0; h < d.H; ++h) d.noise[h * d.T + t] = 2.0 * std::min(std::norm(half[h]), std::norm(half[h + 1]));
        }
    }
    return d;
}

void refine(const std::vector<double>& x, double fs, LockedNote& n, std::size_t hop) {
    for (int pass = 0; pass < 5; ++pass) {
        const auto line = phaseOf(n, fs, hop, x.size());
        const auto d = demodulate(x, fs, n, hop, line, 3500.0, false);
        std::vector<double> move(d.T, 0.0);
        std::vector<std::pair<double, double>> v;
        for (std::size_t t = 1; t + 1 < d.T; ++t) {
            v.clear();
            double tot = 0.0;
            for (std::size_t h = 0; h < d.H; ++h) {
                const cd q = d.at(h, t + 1) * std::conj(d.at(h, t - 1));
                const double w = std::pow(std::abs(q), 0.25);
                v.push_back({std::arg(q) / (kTwoPi * 2.0 * static_cast<double>(hop) / fs) / static_cast<double>(h + 1), w});
                tot += w;
            }
            std::sort(v.begin(), v.end());
            double c = 0.0;
            for (const auto& [hz, w] : v)
                if ((c += w) >= 0.5 * tot) { move[t] = hz; break; }
        }
        // coarse to fine: at the end the line follows everything the harmonics share, natural jitter included
        move = smooth(move, static_cast<std::size_t>((pass < 3 ? 0.02 : 0.004) * fs / static_cast<double>(hop)));
        for (std::size_t t = 0; t < d.T; ++t) n.f0[t] = std::max(20.0, n.f0[t] + move[t]);
    }
}

// What each harmonic does on its own: phase, unwrapped along time.
std::vector<double> ownPhase(const Demod& d, std::size_t h) {
    std::vector<double> p(d.T, 0.0);
    double a = std::arg(d.at(h, 0));
    p[0] = a;
    for (std::size_t t = 1; t < d.T; ++t) {
        a += std::arg(d.at(h, t) * std::conj(d.at(h, t - 1)));
        p[t] = a;
    }
    return p;
}

void measure(const std::vector<double>& x, double fs, LockedNote& n, std::size_t hop) {
    const auto line = phaseOf(n, fs, hop, x.size());
    const auto d = demodulate(x, fs, n, hop, line, 5000.0, true);
    const auto m = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.004 * fs / static_cast<double>(hop))));
    const double span = 2.0 * static_cast<double>(m * hop) / fs;
    const auto slow = static_cast<std::size_t>(0.15 * fs / static_cast<double>(hop));
    // Another sound under a harmonic (a second singer, a chord note, breath, a drum) shakes its level as much as its
    // phase: the sum of a line and something small has both at the same size. Warble turns the phase alone, more the
    // higher the harmonic. So what the level does is taken off what the phase does; the difference may be negative.
    struct Moves { std::vector<double> turn, level; std::vector<unsigned char> good; }; // over 'span', per point
    const std::size_t H = std::min<std::size_t>(d.H, 24);
    std::vector<Moves> mv(H);
    for (std::size_t h = 0; h < H; ++h) {
        const auto p = ownPhase(d, h);
        const auto s = smoothLine(p, slow);
        std::vector<double> l(d.T);
        for (std::size_t t = 0; t < d.T; ++t) l[t] = 0.5 * std::log(std::norm(d.at(h, t)) + 1e-30);
        const auto ls = smoothLine(l, slow);
        mv[h].turn.assign(d.T, 0.0);
        mv[h].level.assign(d.T, 0.0);
        mv[h].good.assign(d.T, 0);
        for (std::size_t t = m; t + m < d.T; ++t) {
            mv[h].turn[t] = (p[t + m] - s[t + m]) - (p[t - m] - s[t - m]);
            mv[h].level[t] = (l[t + m] - ls[t + m]) - (l[t - m] - ls[t - m]);
            mv[h].good[t] = std::norm(d.at(h, t)) > 10.0 * d.noise[h * d.T + t]; // 10 dB over the noise beside it
        }
    }
    // What all harmonics still do together at an instant is the note's own motion that the line did not catch, not warble.
    std::vector<double> shared(d.T, 0.0), each;
    for (std::size_t t = m; t + m < d.T; ++t) {
        each.clear();
        for (std::size_t h = 0; h < H; ++h)
            if (mv[h].good[t]) each.push_back(mv[h].turn[t] / static_cast<double>(h + 1));
        shared[t] = median(each);
    }
    std::vector<double> scores, shake, turn, over;
    for (std::size_t h = 1; h < H; ++h) {
        double own = 0.0, level = 0.0, f = 0.0;
        std::size_t good = 0;
        for (std::size_t t = m; t + m < d.T; ++t) {
            if (!mv[h].good[t]) continue;
            const double q = mv[h].turn[t] - static_cast<double>(h + 1) * shared[t];
            own += q * q;
            level += mv[h].level[t] * mv[h].level[t];
            f += n.f0[t];
            ++good;
        }
        if (static_cast<double>(good) < 0.3 * static_cast<double>(d.T) || good < 50) continue;
        const double v = (own - level) / static_cast<double>(good), hz = std::sqrt(std::fabs(v)) / (kTwoPi * span);
        const double fh = static_cast<double>(h + 1) * f / static_cast<double>(good);
        scores.push_back(std::copysign(1200.0 * std::log2(1.0 + hz / fh), v));
        shake.push_back(std::sqrt(level / static_cast<double>(good)));
        turn.push_back(std::sqrt(own / static_cast<double>(good)));
        over.push_back(own / (level + 1e-12));
    }
    n.harmonicsMeasured = scores.size();
    n.wobbleCents = median(scores);
    n.levelShake = median(shake);
    n.pitchShake = median(turn);
    n.pitchOverLevel = median(over);
    for (double& c : scores) c = std::fabs(c - n.wobbleCents);
    n.spread = n.wobbleCents > 0.0 ? median(scores) / n.wobbleCents : 1.0;
}
} // namespace

namespace {
std::vector<LockedNote> searchNotes(const std::vector<double>& song, double songFs, const LockConfig& cfg) {
    std::vector<LockedNote> out;
    if (static_cast<double>(song.size()) < cfg.minNoteSec * songFs) return out;
    const auto copy = decimated(song, songFs);
    const auto& x = copy.x;
    const double fs = copy.fs;
    const auto coarse = static_cast<std::size_t>(std::lround(0.01 * fs)), hop = hopOf(copy, cfg);
    const auto track = pitchTrack(x, fs, cfg, coarse);
    const auto step = [&](std::size_t t) { return track[t].cand > track[t - 1].cand ? track[t].cand - track[t - 1].cand : track[t - 1].cand - track[t].cand; };
    for (std::size_t t = 0; t < track.size();) {
        if (!track[t].voiced) { ++t; continue; }
        std::size_t e = t + 1;
        while (e < track.size() && track[e].voiced && step(e) <= 8) ++e;
        LockedNote n;
        n.start = t * coarse;
        const std::size_t end = std::min(x.size(), (e - 1) * coarse + 1);
        if (end > n.start && static_cast<double>(end - n.start) >= cfg.minNoteSec * fs) {
            n.length = end - n.start;
            const std::size_t T = n.length / hop + 1;
            for (std::size_t i = 0; i < T; ++i) {
                const double u = static_cast<double>(i * hop) / static_cast<double>(coarse);
                const auto a = std::min(e - 1 - t, static_cast<std::size_t>(u)), b = std::min(e - 1 - t, a + 1);
                const double ca = static_cast<double>(track[t + a].cand), cb = static_cast<double>(track[t + b].cand);
                n.f0.push_back(cfg.minHz * std::pow(2.0, (ca + (cb - ca) * (u - static_cast<double>(a))) * kStepCents / 1200.0));
            }
            n.f0 = smooth(n.f0, static_cast<std::size_t>(0.03 * fs / static_cast<double>(hop))); // the grid's steps
            refine(x, fs, n, hop);
            measure(x, fs, n, hop);
            n.start *= copy.D; // back to the song's own samples
            n.length = std::min(song.size() - n.start, n.length * copy.D);
            out.push_back(std::move(n));
        }
        t = e;
    }
    return out;
}

} // namespace

// Harmonic Integrity and Fizz Eraser look for the same notes in the same song, one after the other. The last few answers are
// kept, each under a 128-bit fingerprint of the samples and of every setting the search uses, so the second one is free.
std::vector<LockedNote> findNotes(const std::vector<double>& song, double songFs, const LockConfig& cfg) {
    using Key = std::array<std::uint64_t, 2>;
    static std::mutex mu;
    static std::deque<std::pair<Key, std::vector<LockedNote>>> known;
    Key key{0xCBF29CE484222325ULL, 0x9E3779B97F4A7C15ULL};
    const auto mix = [&](double v) {
        const auto b = std::bit_cast<std::uint64_t>(v);
        key[0] = (key[0] ^ b) * 0x100000001B3ULL;
        key[0] ^= key[0] >> 29;
        key[1] = (key[1] + b) * 0xBF58476D1CE4E5B9ULL;
        key[1] ^= key[1] >> 31;
    };
    for (double v : {songFs, static_cast<double>(song.size()), cfg.minHz, cfg.maxHz, cfg.topHz, cfg.minScoreDb, cfg.minNoteSec, cfg.hopSec, cfg.smoothSec}) mix(v);
    for (double v : song) mix(v);
    {
        const std::lock_guard<std::mutex> hold(mu);
        for (const auto& [k, notes] : known)
            if (k == key) return notes;
    }
    auto notes = searchNotes(song, songFs, cfg);
    const std::lock_guard<std::mutex> hold(mu);
    known.emplace_front(key, notes);
    if (known.size() > 4) known.pop_back();
    return notes;
}

bool isWarbled(const LockedNote& n, const LockConfig& cfg) {
    return n.harmonicsMeasured >= cfg.minHarmonics && n.wobbleCents >= cfg.thresholdCents && n.levelShake <= cfg.maxLevelShake + cfg.levelPerPitch * n.pitchShake &&
           n.pitchOverLevel >= cfg.minPitchOverLevel && n.spread <= cfg.maxSpread;
}

namespace {
// The part of the song a note needs, as a copy at the lower rate; it starts on a sample the copy keeps.
struct Cut {
    Copy copy;
    LockedNote note; // in the copy's own samples
};
Cut cutOut(const std::vector<double>& song, double songFs, const LockedNote& n) {
    const std::size_t D = std::max<std::size_t>(1, static_cast<std::size_t>(songFs / 20000.0));
    const auto room = static_cast<std::size_t>(2.0 * kMargin * songFs) / D * D;
    const std::size_t from = n.start > room ? (n.start - room) / D * D : 0, to = std::min(song.size(), n.start + n.length + room);
    Cut c;
    c.copy = decimated(std::vector<double>(song.begin() + static_cast<std::ptrdiff_t>(from), song.begin() + static_cast<std::ptrdiff_t>(to)), songFs);
    c.note = n;
    c.note.start = (n.start - from) / D;
    c.note.length = (n.length + D - 1) / D;
    return c;
}
bool fits(const std::vector<double>& song, const LockedNote& n) { return n.length > 0 && !n.f0.empty() && n.start + n.length <= song.size(); }
} // namespace

LockedNote measured(const std::vector<double>& song, double songFs, const LockedNote& n, const LockConfig& cfg) {
    LockedNote r = n;
    r.harmonicsMeasured = 0;
    if (!fits(song, n)) return r;
    auto c = cutOut(song, songFs, n);
    measure(c.copy.x, c.copy.fs, c.note, hopOf(c.copy, cfg));
    c.note.start = n.start;
    c.note.length = n.length;
    return c.note;
}

namespace {
// Complex low-pass along time (windowed sinc, even, flat to a little under cutHz): what lies further from the harmonic
// than its own wobble reaches - the bass under a low harmonic, a drum - is not the harmonic and is not turned with it.
std::vector<cd> narrow(const cd* z, std::size_t T, double rate, double cutHz) {
    const auto half = static_cast<std::size_t>(std::ceil(1.5 * rate / cutHz));
    const double fc = cutHz / rate;
    if (fc >= 0.45) return {z, z + T};
    std::vector<double> w(half + 1);
    double sum = 0.0;
    for (std::size_t i = 0; i <= half; ++i) {
        const double u = static_cast<double>(i);
        w[i] = (i ? std::sin(kTwoPi * fc * u) / (kPi * u) : 2.0 * fc) * (0.5 + 0.5 * std::cos(kPi * u / static_cast<double>(half + 1)));
        sum += (i ? 2.0 : 1.0) * w[i];
    }
    std::vector<cd> o(T);
    for (std::size_t t = 0; t < T; ++t) {
        cd v = w[0] * z[t];
        for (std::size_t i = 1; i <= half; ++i) v += w[i] * (z[t >= i ? t - i : 0] + z[std::min(T - 1, t + i)]); // the ends are held
        o[t] = v / sum;
    }
    return o;
}
} // namespace

std::vector<std::vector<double>> lockChannels(const std::vector<const std::vector<double>*>& song, double songFs, const LockedNote& n, const LockConfig& cfg,
                                            double strength) {
    const std::size_t C = song.size();
    std::vector<std::vector<double>> y(C, std::vector<double>(n.length, 0.0));
    strength = std::clamp(strength, 0.0, 1.0);
    if (C == 0 || strength == 0.0) return y;
    for (const auto* x : song)
        if (!fits(*x, n)) return y;
    std::vector<Cut> cut;
    for (const auto* x : song) cut.push_back(cutOut(*x, songFs, n));
    const auto& m = cut[0].note;
    const double fs = cut[0].copy.fs;
    const std::size_t D = cut[0].copy.D, hop = hopOf(cut[0].copy, cfg);
    const auto line = phaseOf(m, fs, hop, cut[0].copy.x.size());
    std::vector<Demod> d;
    for (const auto& c : cut) d.push_back(demodulate(c.copy.x, fs, m, hop, line, cfg.topHz, true));
    const std::size_t T = d[0].T, H = d[0].H;
    const double rate = fs / static_cast<double>(hop), f0 = median(m.f0);
    const auto half = static_cast<std::size_t>(cfg.smoothSec * rate);
    const auto brief = std::max<std::size_t>(1, static_cast<std::size_t>(0.01 * rate));
    std::vector<std::vector<cd>> dz(C, std::vector<cd>(H * T)); // per point: what to add to each harmonic, turned to 0 Hz
    // Each harmonic is heard in every channel with its own steady level and phase, share (re the channel that holds most
    // of the note). A voice has one place in the stereo picture: when most harmonics agree on it, all get it (one that
    // reads differently has another instrument on top of it). When they do not agree (a widened voice), each keeps its own.
    std::vector<std::vector<cd>> share(C, std::vector<cd>(H, 1.0));
    if (C > 1) {
        std::size_t ref = 0;
        std::vector<double> top(C, 0.0);
        for (std::size_t c = 0; c < C; ++c)
            for (const auto& q : d[c].z) top[c] += std::norm(q);
        for (std::size_t c = 1; c < C; ++c)
            if (top[c] > top[ref]) ref = c;
        for (std::size_t c = 0; c < C; ++c) {
            if (c == ref) continue;
            std::vector<double> re, im;
            for (std::size_t h = 0; h < H; ++h) {
                cd q = 0.0;
                double e = 0.0;
                for (std::size_t t = 0; t < T; ++t) {
                    q += d[c].at(h, t) * std::conj(d[ref].at(h, t));
                    e += std::norm(d[ref].at(h, t));
                }
                share[c][h] = e > 0.0 ? q / e : 0.0;
                re.push_back(share[c][h].real());
                im.push_back(share[c][h].imag());
            }
            const cd middle(median(re), median(im));
            std::vector<double> off;
            for (const auto& q : share[c]) off.push_back(std::abs(q - middle));
            if (median(off) < 0.2 * std::max(0.1, std::abs(middle))) std::fill(share[c].begin(), share[c].end(), middle);
        }
    }
    std::vector<cd> sum(T);
    for (std::size_t h = 0; h < H; ++h) {
        // The channels are added up so that the harmonic adds and everything else does not; the one sum decides how the
        // harmonic is turned in all of them.
        std::vector<double> noise(T, 0.0);
        double all = 0.0;
        for (std::size_t c = 0; c < C; ++c) all += std::norm(share[c][h]);
        for (std::size_t t = 0; t < T; ++t) {
            sum[t] = 0.0;
            for (std::size_t c = 0; c < C; ++c) {
                sum[t] += std::conj(share[c][h]) * d[c].at(h, t) / all;
                noise[t] += std::norm(share[c][h]) * d[c].noise[h * T + t] / (all * all);
            }
        }
        // as wide as the wobble needs: its rate (about 20 Hz) plus twice how far it swings at this harmonic
        const double swing = static_cast<double>(h + 1) * f0 * (std::pow(2.0, std::max(0.0, n.wobbleCents) / 1200.0) - 1.0);
        const auto z = narrow(sum.data(), T, rate, std::min(0.5 * f0, 30.0 + 2.0 * swing));
        Demod one;
        one.T = T;
        one.H = 1;
        one.z = z;
        const auto p = ownPhase(one, 0);
        const auto s = smoothLine(p, half);
        std::vector<double> trust(T);
        for (std::size_t t = 0; t < T; ++t) trust[t] = std::clamp((10.0 * std::log10((std::norm(z[t]) + 1e-30) / (noise[t] + 1e-30)) - 6.0) / 9.0, 0.0, 1.0);
        trust = smooth(trust, brief);
        for (std::size_t t = 0; t < T; ++t) {
            const cd q = z[t] * (std::polar(1.0, strength * trust[t] * (s[t] - p[t])) - 1.0);
            for (std::size_t c = 0; c < C; ++c) dz[c][t * H + h] = share[c][h] * q;
        }
    }
    const double ramp = std::max(1.0, 0.02 * songFs), point = static_cast<double>(hop * D);
    const std::size_t base = m.start - line.base;
    for (std::size_t i = 0; i < n.length; ++i) {
        const double u = static_cast<double>(i) / point, v = static_cast<double>(i) / static_cast<double>(D);
        const std::size_t a = std::min(T - 1, static_cast<std::size_t>(u)), b = std::min(T - 1, a + 1);
        const std::size_t q = std::min(line.phi.size() - 1, base + static_cast<std::size_t>(v)), r = std::min(line.phi.size() - 1, q + 1);
        const double w = u - static_cast<double>(a), ph = line.phi[q] + (line.phi[r] - line.phi[q]) * (v - std::floor(v));
        const double edge = std::min({1.0, static_cast<double>(i + 1) / ramp, static_cast<double>(n.length - i) / ramp});
        const cd e = std::polar(1.0, ph);
        for (std::size_t c = 0; c < C; ++c) {
            const cd* at = &dz[c][a * H];
            const cd* to = &dz[c][b * H];
            cd k = e;
            double add = 0.0;
            for (std::size_t h = 0; h < H; ++h) {
                add += ((at[h] + (to[h] - at[h]) * w) * k).real();
                k *= e;
            }
            y[c][i] = add * edge;
        }
    }
    return y;
}

std::vector<double> lockChange(const std::vector<double>& song, double songFs, const LockedNote& n, const LockConfig& cfg, double strength) {
    return lockChannels({&song}, songFs, n, cfg, strength)[0];
}

} // namespace cw::warble
