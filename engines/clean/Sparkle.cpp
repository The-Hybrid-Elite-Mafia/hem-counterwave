// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "engines/clean/Sparkle.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace cw::clean {

namespace {
using Cx = std::complex<double>;
constexpr double kPi = std::numbers::pi;
constexpr double kHalfSec = 0.09;   // stretch of song looked at around a candidate, either side
constexpr double kAroundSec = 0.03; // "before and after"

double db10(double r) { return 10.0 * std::log10(r + 1e-30); }

// Every channel around one moment, turned to 0 Hz at one pitch and brought to a slow rate (about 3 kHz).
struct Near {
    double fs = 0.0, t0 = 0.0;
    std::size_t n = 0;
    std::vector<std::vector<Cx>> z;
    double time(std::size_t i) const { return t0 + static_cast<double>(i) / fs; }
};

Near lookAt(const AudioBuffer& x, double centreSec, double hz) {
    const double fs = x.sampleRate();
    const auto D = std::max<std::ptrdiff_t>(1, static_cast<std::ptrdiff_t>(fs / 3000.0)), H = 3 * D;
    Near L;
    L.fs = fs / static_cast<double>(D);
    L.n = static_cast<std::size_t>(std::lround(2.0 * kHalfSec * L.fs));
    const auto first = static_cast<std::ptrdiff_t>(std::lround((centreSec - kHalfSec) * fs));
    L.t0 = static_cast<double>(first) / fs;
    std::vector<double> w(static_cast<std::size_t>(2 * H + 1));
    double sum = 0.0;
    for (std::ptrdiff_t k = -H; k <= H; ++k) sum += w[static_cast<std::size_t>(k + H)] = 0.5 + 0.5 * std::cos(kPi * static_cast<double>(k) / static_cast<double>(H + 1));
    for (double& v : w) v /= sum;
    const std::ptrdiff_t a = first - H, b = first + static_cast<std::ptrdiff_t>(L.n - 1) * D + H;
    std::vector<double> re(static_cast<std::size_t>(b - a + 1)), im(re.size());
    const Cx step = std::polar(1.0, -2.0 * kPi * hz / fs);
    for (int c = 0; c < x.channels(); ++c) {
        const auto& d = x.channel(c);
        const auto N = static_cast<std::ptrdiff_t>(d.size());
        Cx ph = std::polar(1.0, -2.0 * kPi * std::fmod(hz * static_cast<double>(a) / fs, 1.0));
        for (std::ptrdiff_t i = a; i <= b; ++i) {
            const double v = i >= 0 && i < N ? d[static_cast<std::size_t>(i)] : 0.0;
            re[static_cast<std::size_t>(i - a)] = v * ph.real();
            im[static_cast<std::size_t>(i - a)] = v * ph.imag();
            ph *= step;
        }
        auto& z = L.z.emplace_back(L.n);
        for (std::size_t m = 0; m < L.n; ++m) {
            const double* pr = re.data() + m * static_cast<std::size_t>(D);
            const double* pi = im.data() + m * static_cast<std::size_t>(D);
            double sr = 0.0, si = 0.0;
            for (std::size_t k = 0; k < w.size(); ++k) { sr += w[k] * pr[k]; si += w[k] * pi[k]; }
            z[m] = {sr, si};
        }
    }
    return L;
}

// Energy a shape w(t) catches at offset df (Hz) from the pitch L was turned to; amplitudes re the phase at time 'ref'.
template <class Shape>
double caught(const Near& L, double from, double to, double df, Shape&& shape, std::vector<Cx>* amp = nullptr, double ref = 0.0) {
    const double a0 = std::ceil((from - L.t0) * L.fs), b0 = std::floor((to - L.t0) * L.fs);
    if (b0 < 0.0 || a0 >= static_cast<double>(L.n)) return 0.0;
    const auto a = static_cast<std::size_t>(std::max(0.0, a0)), b = std::min(L.n - 1, static_cast<std::size_t>(b0));
    if (b < a + 6) return 0.0;
    std::array<Cx, 8> s{};
    const std::size_t C = std::min<std::size_t>(L.z.size(), s.size());
    double n = 0.0;
    Cx ph = std::polar(1.0, -2.0 * kPi * df * (L.time(a) - ref));
    const Cx step = std::polar(1.0, -2.0 * kPi * df / L.fs);
    for (std::size_t i = a; i <= b; ++i) {
        const double w = shape(L.time(i));
        n += w * w;
        const Cx p = w * ph;
        for (std::size_t c = 0; c < C; ++c) {
            const Cx v = L.z[c][i];
            s[c] += Cx(v.real() * p.real() - v.imag() * p.imag(), v.real() * p.imag() + v.imag() * p.real());
        }
        ph = Cx(ph.real() * step.real() - ph.imag() * step.imag(), ph.real() * step.imag() + ph.imag() * step.real());
    }
    if (n <= 0.0) return 0.0;
    double e = 0.0;
    for (std::size_t c = 0; c < C; ++c) e += std::norm(s[c]) / n;
    if (amp) {
        amp->clear();
        for (std::size_t c = 0; c < C; ++c) amp->push_back(s[c] / n);
    }
    return e;
}

// half a sine arch: a sparkle
double arch(const Near& L, double start, double len, double df, std::vector<Cx>* amp = nullptr) {
    // the arch by rotation, not by a sine per sample
    const double w = kPi / (len * L.fs), c2 = 2.0 * std::cos(w);
    const double a0 = std::max(0.0, std::ceil((start - L.t0) * L.fs));
    double u = std::sin(kPi * (L.t0 + a0 / L.fs - start) / len), before = std::sin(kPi * (L.t0 + a0 / L.fs - start) / len - w);
    return caught(L, start, start + len, df, [&](double) {
        const double now = u;
        u = c2 * now - before;
        before = now;
        return now;
    }, amp, start);
}
// a sudden start and an exponential fall: something struck
double struck(const Near& L, double start, double tau, double df) {
    const double a0 = std::max(0.0, std::ceil((start - L.t0) * L.fs)), k = std::exp(-1.0 / (tau * L.fs));
    double u = std::exp(-(L.t0 + a0 / L.fs - start) / tau);
    return caught(L, start, start + 5.0 * tau, df, [&](double) { const double now = u; u *= k; return now; });
}

double besideHz(double len) { return std::max(70.0, 2.5 / len); }

// what a shape catches at the tone, over what it catches just beside it (a hit catches as much there)
double over(const Near& L, double start, double len, double df) {
    const double o = besideHz(len);
    double b = 0.0;
    for (double q : {-2.0, -1.0, 1.0, 2.0}) b += arch(L, start, len, df + q * o);
    return arch(L, start, len, df) - 0.75 * b;
}

struct Candidate { double energy, t, hz; };

// Peaks that stand out of their own frame like a tone, in two transforms. only: look at these stretches (in order, apart).
std::vector<Candidate> candidates(const AudioBuffer& x, const SparkleConfig& cfg, const std::vector<std::pair<double, double>>* only) {
    std::vector<Candidate> out;
    const double fs = x.sampleRate(), stand = std::pow(10.0, cfg.peakDb / 10.0);
    std::size_t n0 = 1024;
    while (static_cast<double>(n0) < 1500.0 * fs / 48000.0) n0 *= 2; // 2048 at 44.1 / 48 kHz
    for (const std::size_t n : {n0, n0 / 2}) {
        const std::size_t hop = n / 8, bins = n / 2 + 1;
        const std::size_t beside = n == n0 ? 20 : 14; // bins 5 .. beside on both sides
        const auto k0 = std::max(beside + 1, static_cast<std::size_t>(cfg.loHz / fs * static_cast<double>(n)));
        const auto k1 = std::min(bins - beside - 1, static_cast<std::size_t>(cfg.hiHz / fs * static_cast<double>(n)));
        if (k1 <= k0) continue;
        const std::size_t base = k0 - beside, width = k1 + beside + 1 - base;
        // power of all channels together, frame by frame; two channels share one transform (as its real and imaginary part:
        // |L|^2 + |R|^2 = (|Z(k)|^2 + |Z(-k)|^2) / 2)
        const stft::FftPlan plan(n);
        const auto win = stft::hannPeriodic(n);
        const std::size_t frames = stft::frameCount(x.frames(), n, hop);
        const auto when = [&](std::size_t t) { return (static_cast<double>(t * hop) - 0.5 * static_cast<double>(n) + static_cast<double>(hop)) / fs; };
        std::vector<std::vector<float>> P(frames);
        double total = 0.0;
        std::vector<std::size_t> places; // the frames to look at
        std::size_t stretch = 0;
        for (std::size_t t = 0; t < frames; ++t) {
            if (only) {
                const double at = when(t);
                while (stretch < only->size() && at >= (*only)[stretch].second) ++stretch;
                if (stretch == only->size() || at < (*only)[stretch].first) continue;
            }
            places.push_back(t);
        }
        const std::size_t looked = places.size();
        struct Look { std::vector<Cx> z; std::vector<double> e; }; // the transforms side by side, their energies added up in order
        par::inOrder<Look>(looked,
            [&](std::size_t at, Look& own) {
                const std::size_t t = places[at];
                P[t].assign(width, 0.0f);
                own.z.resize(n);
                own.e.clear();
                auto& z = own.z;
                const auto start = static_cast<std::ptrdiff_t>(t * hop) - static_cast<std::ptrdiff_t>(n - hop);
                for (int c = 0; c < x.channels(); c += 2) {
                    const auto& l = x.channel(c);
                    const auto* r = c + 1 < x.channels() ? &x.channel(c + 1) : nullptr;
                    for (std::size_t i = 0; i < n; ++i) {
                        const std::ptrdiff_t q = start + static_cast<std::ptrdiff_t>(i);
                        const bool in = q >= 0 && q < static_cast<std::ptrdiff_t>(x.frames());
                        z[i] = in ? win[i] * Cx(l[static_cast<std::size_t>(q)], r ? (*r)[static_cast<std::size_t>(q)] : 0.0) : Cx(0.0);
                    }
                    plan.forward(z);
                    for (std::size_t k = 0; k < bins; ++k) {
                        const double e = 0.5 * (std::norm(z[k]) + std::norm(z[(n - k) % n]));
                        own.e.push_back(e);
                        if (k >= base && k < base + width) P[t][k - base] += static_cast<float>(e);
                    }
                }
            },
            [&](std::size_t, const Look& own) { for (double e : own.e) total += e; });
        const std::size_t T = P.size();
        const double least = total / static_cast<double>(std::max<std::size_t>(1, looked)) * std::pow(10.0, cfg.floorDb / 10.0);
        struct Tone { std::size_t k; float e; };
        std::vector<std::vector<Tone>> tones(T);
        par::forEach(T, [&](std::size_t t) {
            const auto& p = P[t];
            if (p.empty()) return;
            for (std::size_t k = k0 - base; k < k1 - base; ++k) {
                const double e = p[k];
                if (e <= 0.0 || e < least || p[k] < p[k - 1] || p[k] < p[k + 1]) continue; // (a silent song: least = 0, every bin 0)
                double side = 0.0;
                for (std::size_t b = 5; b <= beside; ++b) side += static_cast<double>(p[k - b]) + static_cast<double>(p[k + b]);
                if (e >= stand * side / static_cast<double>(2 * (beside - 4))) tones[t].push_back({k, p[k]});
            }
        });
        for (std::size_t t = 0; t < T; ++t)
            for (const Tone& q : tones[t]) {
                bool top = true; // the loudest of its kind close by
                for (std::size_t u = t >= 4 ? t - 4 : 0; u <= std::min(T - 1, t + 4) && top; ++u)
                    if (u != t)
                        for (const Tone& r : tones[u])
                            if ((r.k > q.k ? r.k - q.k : q.k - r.k) <= 3 && r.e > q.e) { top = false; break; }
                if (top)
                    out.push_back({static_cast<double>(q.e) / static_cast<double>(n * n), when(t), static_cast<double>(base + q.k) * fs / static_cast<double>(n)});
            }
    }
    std::sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) { return a.energy > b.energy || (a.energy == b.energy && (a.t < b.t || (a.t == b.t && a.hz < b.hz))); });
    return out;
}

enum class Verdict { No, Struck, Yes };

// Fits one sparkle to a candidate and judges it. Struck: as clear as a sparkle must be, but struck.
Verdict fit(const AudioBuffer& x, const Candidate& p, const SparkleConfig& cfg, double leastDb, Sparkle& s) {
    const Near L = lookAt(x, p.t, p.hz);
    double best = 0.0, mid = p.t, len = 0.04, df = 0.0;
    for (double l : {0.016, 0.024, 0.034, 0.048, 0.068})
        for (int k = -4; k <= 4; ++k) {
            const double m = p.t + 0.005 * k, e = over(L, m - l / 2, l, 0.0);
            if (e > best) { best = e; mid = m; len = l; }
        }
    if (best <= 0.0) return Verdict::No;
    {
        const double o = besideHz(len);
        if (arch(L, mid - len / 2, len, 0.0) < 3.0 * (arch(L, mid - len / 2, len, -o) + arch(L, mid - len / 2, len, o))) return Verdict::No;
    }
    double dm = 0.004, dl = 0.008, dd = 8.0;
    for (int it = 0; it < 14; ++it) {
        bool moved = false;
        const double tries[6][3] = {{dm, 0, 0}, {-dm, 0, 0}, {0, dl, 0}, {0, -dl, 0}, {0, 0, dd}, {0, 0, -dd}};
        for (const auto& q : tries) {
            const double l = len + q[1];
            if (l <= 0.010 || l >= 0.120) continue;
            const double e = over(L, mid + q[0] - l / 2, l, df + q[2]);
            if (e > best) { best = e; mid += q[0]; len = l; df += q[2]; moved = true; }
        }
        if (!moved) { dm /= 2; dl /= 2; dd /= 2; }
    }
    if (len < cfg.minSec || len > cfg.maxSec) return Verdict::No;
    const double start = mid - len / 2;
    std::vector<Cx> amp;
    const double energy = arch(L, start, len, df, &amp);
    if (energy <= 0.0) return Verdict::No;

    // over the level beside it, 40 Hz steps
    double bg = 0.0;
    int m = 0;
    for (int q = 0; q < 10; ++q)
        for (double sd : {-1.0, 1.0}) {
            const double f = df + sd * (std::max(60.0, 2.5 / len) + 40.0 * q);
            if (std::fabs(f) > 900.0) continue;
            bg += arch(L, start, len, f);
            ++m;
        }
    const double standDb = m ? db10(energy / (bg / m + 1e-30)) : 0.0;
    if (standDb < leastDb) return Verdict::No;

    // what the fit leaves at the tone's place, and what goes on before and after, both over the level beside it
    const double bw = std::max(60.0, 1.5 / len), o = std::max(150.0, 3.0 * bw);
    const auto hw = static_cast<std::size_t>(std::max(2L, std::lround(L.fs / bw / 2.0)));
    std::vector<double> win(2 * hw + 1);
    for (std::size_t k = 0; k < win.size(); ++k) win[k] = (0.5 + 0.5 * std::cos(kPi * (static_cast<double>(k) - static_cast<double>(hw)) / static_cast<double>(hw + 1))) / static_cast<double>(hw + 1);
    double in = 0.0, outside = 0.0;
    std::size_t outN = 0;
    std::vector<Cx> r(L.n);
    std::vector<double> besides(L.n);
    const auto low = [&](std::size_t i) {
        Cx q = 0.0;
        for (std::size_t k = 0; k < win.size(); ++k) q += win[k] * r[i - hw + k];
        return std::norm(q);
    };
    for (std::size_t c = 0; c < L.z.size() && c < amp.size(); ++c) {
        std::fill(besides.begin(), besides.end(), 0.0);
        for (double sd : {-2.0, -1.0, 1.0, 2.0}) {
            Cx ph = 1.0;
            const Cx step = std::polar(1.0, -2.0 * kPi * (df + sd * o) / L.fs);
            for (std::size_t i = 0; i < L.n; ++i) { r[i] = L.z[c][i] * ph; ph *= step; }
            for (std::size_t i = hw; i + hw < L.n; ++i) besides[i] += 0.25 * low(i);
        }
        for (std::size_t i = 0; i < L.n; ++i) {
            const double u = (L.time(i) - start) / len;
            r[i] = L.z[c][i] * std::polar(1.0, -2.0 * kPi * df * (L.time(i) - start)) - (u > 0.0 && u < 1.0 ? amp[c] * std::sin(kPi * u) : Cx(0.0));
        }
        for (std::size_t i = hw; i + hw < L.n; ++i) {
            const double t = L.time(i);
            if (t > start && t < start + len) in += std::max(0.0, low(i) - 2.0 * besides[i]);
            else if (t > start - kAroundSec && t < start + len + kAroundSec) {
                outside += std::max(0.0, low(i) - 4.0 * besides[i]);
                if (c == 0) ++outN;
            }
        }
    }
    const double explained = energy / (energy + in);
    const double around = outN ? outside / static_cast<double>(outN) / (energy / (len * L.fs)) : 0.0;
    if (around > 0.35) return Verdict::No;

    // or was it struck?
    const double mine = over(L, start, len, df), ob = besideHz(len);
    double hit = 0.0;
    for (double tau : {0.004, 0.007, 0.012, 0.02, 0.035, 0.06})
        for (double q = -0.010; q <= 0.010 + 0.3 * len; q += 0.002) {
            const double e = struck(L, start + q, tau, df);
            if (e < 0.7 * energy || e <= hit) continue;
            double b = 0.0;
            for (double k : {-2.0, -1.0, 1.0, 2.0}) b += struck(L, start + q, tau, df + k * ob);
            hit = std::max(hit, e - 0.75 * b);
        }
    const double ratio = mine > 0.0 ? hit / mine : 9.0;
    if (ratio > cfg.struckTone) return Verdict::Struck;
    if (ratio > cfg.struck || explained < cfg.explained || around > cfg.around) return Verdict::No;
    s.startSec = start;
    s.lengthSec = len;
    s.hz = p.hz + df;
    s.standDb = standDb;
    return Verdict::Yes;
}

struct Place { std::size_t a, b; };
Place place(const Sparkle& s, double fs, std::size_t N) {
    const double a = std::max(0.0, std::ceil(s.startSec * fs)), b = std::floor((s.startSec + s.lengthSec) * fs) + 1.0;
    return {std::min(N, static_cast<std::size_t>(a)), std::min(N, static_cast<std::size_t>(std::max(0.0, b)))};
}

// level and phase of a fitted sparkle, from the song at its full rate
void solve(const AudioBuffer& x, Sparkle& s) {
    const double fs = x.sampleRate();
    const auto [a, b] = place(s, fs, x.frames());
    s.amp.assign(static_cast<std::size_t>(x.channels()), Cx(0.0));
    for (int c = 0; c < x.channels(); ++c) {
        const auto& d = x.channel(c);
        // exact least squares of the two quadratures
        double cc = 0.0, ss = 0.0, cs = 0.0, yc = 0.0, ys = 0.0;
        for (std::size_t i = a; i < b; ++i) {
            const double t = static_cast<double>(i) / fs - s.startSec, w = std::sin(kPi * t / s.lengthSec), p = 2.0 * kPi * s.hz * t;
            const double u = w * std::cos(p), v = w * std::sin(p);
            cc += u * u; ss += v * v; cs += u * v; yc += d[i] * u; ys += d[i] * v;
        }
        const double det = cc * ss - cs * cs;
        if (det > 1e-12 * cc * ss) s.amp[static_cast<std::size_t>(c)] = Cx((yc * ss - ys * cs) / det, -(ys * cc - yc * cs) / det);
    }
}

double energyOf(const Sparkle& s, double fs) {
    double e = 0.0;
    for (const Cx& a : s.amp) e += std::norm(a) * s.lengthSec * fs / 4.0;
    return e;
}
} // namespace

void removeSparkles(AudioBuffer& x, const std::vector<Sparkle>& sparkles, double share) {
    const double fs = x.sampleRate();
    for (const auto& s : sparkles) {
        const auto [a, b] = place(s, fs, x.frames());
        for (int c = 0; c < x.channels() && static_cast<std::size_t>(c) < s.amp.size(); ++c) {
            auto& d = x.channel(c);
            const Cx A = share * s.amp[static_cast<std::size_t>(c)];
            for (std::size_t i = a; i < b; ++i) {
                const double t = static_cast<double>(i) / fs - s.startSec, p = 2.0 * kPi * s.hz * t;
                d[i] -= std::sin(kPi * t / s.lengthSec) * (A.real() * std::cos(p) - A.imag() * std::sin(p));
            }
        }
    }
}

SparkleResult findSparkles(const AudioBuffer& x, const SparkleConfig& cfg) {
    SparkleResult R;
    const double fs = x.sampleRate(), sec = static_cast<double>(x.frames()) / fs;
    if (x.channels() < 1 || sec < 1.0) return R;

    // 1. the sure ones, and the struck tones as clear as they are
    struct Mark { double t, hz, energy; bool sure; };
    std::vector<Mark> marks;
    {
        SparkleConfig strict = cfg;
        strict.peakDb = std::max(cfg.peakDb, 14.0);
        const auto cand = candidates(x, strict, nullptr);
        R.candidates += cand.size();
        for (const auto& p : cand) {
            if (std::any_of(marks.begin(), marks.end(), [&](const Mark& q) { return std::fabs(q.t - p.t) < 0.02 && std::fabs(q.hz - p.hz) < 40.0; })) continue;
            Sparkle s;
            const Verdict v = fit(x, p, cfg, cfg.sureStandDb, s);
            if (v == Verdict::No) continue;
            if (v == Verdict::Yes) solve(x, s);
            marks.push_back({v == Verdict::Yes ? s.startSec + s.lengthSec / 2 : p.t, v == Verdict::Yes ? s.hz : p.hz, v == Verdict::Yes ? energyOf(s, fs) : 0.0, v == Verdict::Yes});
        }
    }
    for (const auto& q : marks) ++(q.sure ? R.sure : R.struck);

    // 2. the proof, stretch by stretch
    std::vector<std::pair<double, double>> proven;
    double provenSure = 0.0, provenStruck = 0.0;
    const double step = cfg.stretchSec / 4.0;
    for (double a = 0.0;; a += step) {
        const double b = std::min(sec, a + cfg.stretchSec);
        std::vector<const Mark*> sure;
        std::size_t hits = 0;
        double energy = 0.0;
        for (const auto& q : marks)
            if (q.t >= a && q.t < b) {
                if (q.sure) { sure.push_back(&q); energy += q.energy; }
                else ++hits;
            }
        if (static_cast<int>(sure.size()) >= cfg.minSure && sure.size() >= hits) {
            double near = 0.0, far = 0.0;
            for (std::size_t i = 0; i < sure.size(); ++i)
                for (std::size_t j = i + 1; j < sure.size(); ++j) {
                    const double d = std::fabs(sure[i]->hz - sure[j]->hz);
                    if (d < 6.0) near += 1.0;
                    else if (d > 20.0 && d < 200.0) far += 1.0;
                }
            const bool tune = near >= 3.0 && near > cfg.maxRepeats * std::max(1.0, far * 6.0 / 180.0);
            double song = 0.0;
            const auto ia = static_cast<std::size_t>(a * fs), ib = std::min(x.frames(), static_cast<std::size_t>(b * fs));
            for (int c = 0; c < x.channels(); ++c)
                for (std::size_t i = ia; i < ib; ++i) song += x.channel(c)[i] * x.channel(c)[i];
            if (!tune && db10(energy / (song + 1e-30)) <= cfg.maxLevelDb) {
                provenSure += static_cast<double>(sure.size());
                provenStruck += static_cast<double>(hits);
                if (!proven.empty() && a <= proven.back().second) proven.back().second = b;
                else proven.push_back({a, b});
            }
        }
        if (b >= sec) break;
    }
    if (proven.empty()) return R;
    for (const auto& [a, b] : proven) R.provenSec += b - a;

    // 3. take them out, loudest first, and look again where some were taken
    AudioBuffer y = x;
    const double leastDb = provenStruck > cfg.manyStruck * provenSure ? cfg.sureStandDb : cfg.standDb;
    std::vector<std::pair<double, double>> where = proven;
    double taken = 0.0;
    for (int pass = 0; pass < cfg.passes; ++pass) {
        const auto cand = candidates(y, cfg, &where);
        R.candidates += cand.size();
        std::vector<Sparkle> now;
        for (const auto& p : cand) {
            if (std::any_of(now.begin(), now.end(), [&](const Sparkle& q) { return std::fabs(q.startSec + q.lengthSec / 2 - p.t) < 0.02 && std::fabs(q.hz - p.hz) < 40.0; })) continue;
            Sparkle s;
            if (fit(y, p, cfg, leastDb, s) != Verdict::Yes) continue;
            solve(y, s);
            removeSparkles(y, {s});
            taken += energyOf(s, fs);
            now.push_back(std::move(s));
        }
        if (now.empty()) break;
        std::vector<std::pair<double, double>> touched;
        for (const auto& s : now) touched.push_back({s.startSec - 0.06, s.startSec + s.lengthSec + 0.06});
        std::sort(touched.begin(), touched.end());
        where.clear();
        for (const auto& t : touched) {
            if (!where.empty() && t.first <= where.back().second) where.back().second = std::max(where.back().second, t.second);
            else where.push_back(t);
        }
        for (auto& s : now) R.sparkles.push_back(std::move(s));
    }
    double song = 0.0;
    for (int c = 0; c < x.channels(); ++c)
        for (double v : x.channel(c)) song += v * v;
    R.levelDb = db10(taken / (song + 1e-30));
    R.found = !R.sparkles.empty();
    return R;
}

} // namespace cw::clean
