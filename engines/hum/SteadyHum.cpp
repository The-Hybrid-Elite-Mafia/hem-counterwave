#include "engines/hum/SteadyHum.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace cw::hum {
namespace {
using cplx = std::complex<double>;
constexpr double kTwoPi = 2.0 * std::numbers::pi;
// Measured 2026-12-23 over 120 lab basses that restart at a random phase and 72 hums (mains wander 0.015 Hz): notes that got
// this far stepped by 0.71 to 1.89 of the level, hum by 0.16 to 0.54.
constexpr double kNewNoteStep = 0.6;

double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const auto m = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), m, v.end());
    return *m;
}
// The point the values gather around: per-axis median, then a few steps towards the geometric median.
cplx centre(const cplx* z, std::size_t n) {
    std::vector<double> re(n), im(n);
    for (std::size_t i = 0; i < n; ++i) { re[i] = z[i].real(); im[i] = z[i].imag(); }
    cplx m{median(std::move(re)), median(std::move(im))};
    for (int it = 0; it < 8; ++it) {
        const double lo = 1e-12 + 0.05 * std::abs(m);
        cplx s = 0.0;
        double w = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const double q = 1.0 / std::max(std::abs(z[i] - m), lo);
            s += q * z[i];
            w += q;
        }
        m = s / w;
    }
    return m;
}
cplx centre(const std::vector<cplx>& z) { return centre(z.data(), z.size()); }

// x at f as a slowly moving level and phase (peak level), 100 values a second, about +-12 Hz wide. The three running means
// (40, 40 and 36 ms) leave nothing of the neighbouring harmonics.
std::vector<cplx> shiftDown(const std::vector<double>& x, double sr, double f, std::size_t D, double& startSec) {
    std::vector<cplx> a(x.size());
    const cplx rot = std::polar(1.0, -kTwoPi * f / sr);
    cplx ph = 1.0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        a[i] = 2.0 * x[i] * ph;
        ph *= rot;
        if ((i & 1023) == 1023) ph /= std::abs(ph);
    }
    std::size_t used = 0;
    for (double ms : {40.0, 40.0, 36.0}) {
        const auto L = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(ms * 1e-3 * sr)));
        if (a.size() <= L) return {};
        std::vector<cplx> m(a.size() - L + 1);
        cplx acc = 0.0;
        for (std::size_t i = 0; i < L; ++i) acc += a[i];
        m[0] = acc / static_cast<double>(L);
        for (std::size_t i = L; i < a.size(); ++i) {
            acc += a[i] - a[i - L];
            m[i - L + 1] = acc / static_cast<double>(L);
        }
        a.swap(m);
        used += L - 1;
    }
    startSec = 0.5 * static_cast<double>(used) / sr;
    std::vector<cplx> z;
    z.reserve(a.size() / D + 1);
    for (std::size_t i = 0; i < a.size(); i += D) z.push_back(a[i]);
    return z;
}

double at(const std::vector<double>& v, double pos) { // linear, the ends held
    if (v.empty()) return 0.0;
    if (pos <= 0.0) return v.front();
    const auto i = static_cast<std::size_t>(pos);
    if (i + 1 >= v.size()) return v.back();
    const double u = pos - static_cast<double>(i);
    return (1.0 - u) * v[i] + u * v[i + 1];
}

// The cheapest slow phase curve through the blocks (at most maxStep per block), by dynamic programming over 64 phases.
std::vector<double> phaseCurve(const std::vector<std::vector<cplx>>& m, const std::vector<cplx>& M, const std::vector<double>& w,
                               const std::vector<unsigned char>& counts) {
    constexpr std::size_t G = 64;
    constexpr double maxStep = 0.55, soft = 0.3;
    const std::size_t H = m.size(), B = m[0].size();
    std::vector<std::array<double, G>> E(B);
    std::vector<double> least(B);
    for (std::size_t b = 0; b < B; ++b) {
        for (std::size_t g = 0; g < G; ++g) {
            double e = 0.0;
            for (std::size_t h = 0; counts[b] && h < H; ++h)
                e += w[h] * std::norm(m[h][b] - M[h] * std::polar(1.0, static_cast<double>(h + 1) * kTwoPi * static_cast<double>(g) / static_cast<double>(G)));
            E[b][g] = e;
        }
        least[b] = *std::min_element(E[b].begin(), E[b].end());
    }
    const double unit = 1.0 / (median(least) + 1e-9);
    std::array<double, G> cost{};
    for (std::size_t g = 0; g < G; ++g) cost[g] = E[0][g] * unit;
    std::vector<std::array<int, G>> from(B);
    const int reach = static_cast<int>(maxStep / kTwoPi * static_cast<double>(G));
    for (std::size_t b = 1; b < B; ++b) {
        std::array<double, G> next{};
        for (int g = 0; g < static_cast<int>(G); ++g) {
            double best = 1e300;
            for (int d = -reach; d <= reach; ++d) {
                const int p = (g - d + static_cast<int>(G)) % static_cast<int>(G);
                const double step = kTwoPi * d / static_cast<double>(G) / soft;
                const double c = cost[static_cast<std::size_t>(p)] + step * step;
                if (c < best) { best = c; from[b][static_cast<std::size_t>(g)] = d; }
            }
            next[static_cast<std::size_t>(g)] = best + E[b][static_cast<std::size_t>(g)] * unit;
        }
        cost = next;
    }
    int g = static_cast<int>(std::min_element(cost.begin(), cost.end()) - cost.begin());
    std::vector<double> th(B);
    double v = kTwoPi * g / static_cast<double>(G);
    for (std::size_t b = B; b-- > 0;) {
        th[b] = v; // unwrapped: neighbouring blocks differ by the step taken
        if (b == 0) break;
        const int d = from[b][static_cast<std::size_t>(g)];
        v -= kTwoPi * d / static_cast<double>(G);
        g = (g - d + static_cast<int>(G)) % static_cast<int>(G);
    }
    return th;
}
} // namespace

SteadyHum findSteadyHum(const std::vector<double>& x, double sr, double f0, int maxHarmonic) {
    SteadyHum r;
    r.f0 = f0;
    const auto D = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sr / 100.0)));
    r.rate = sr / static_cast<double>(D);
    if (static_cast<double>(x.size()) < kSteadyMinSec * sr || !(f0 > 0.0)) return r;
    std::vector<std::vector<cplx>> Z;
    for (int h = 1; h <= maxHarmonic && h * f0 < 0.45 * sr; ++h) Z.push_back(shiftDown(x, sr, h * f0, D, r.startSec));
    if (Z.empty() || Z[0].empty()) return r;
    const std::size_t H = Z.size(), T = Z[0].size();
    const auto want = std::clamp(static_cast<double>(T) / 7.0, 2.0 * r.rate, 4.0 * r.rate);
    const auto B = static_cast<std::size_t>(static_cast<double>(T) / want);
    if (B < 4) return r;
    const std::size_t L = T / B;
    // blocks where the whole song is silent or faded out say nothing about the hum
    std::vector<unsigned char> counts(B, 1);
    {
        std::vector<double> e(B, 0.0);
        for (std::size_t b = 0; b < B; ++b) {
            const auto p = static_cast<std::size_t>(r.startSec * sr) + b * L * D, q = std::min(x.size(), p + L * D);
            for (std::size_t i = p; i < q; ++i) e[b] += x[i] * x[i];
        }
        const double typical = median(e);
        for (std::size_t b = 0; b < B; ++b) counts[b] = e[b] > 0.05 * typical;
    }
    const auto live = static_cast<std::size_t>(std::count(counts.begin(), counts.end(), 1));
    if (live < 4) return r;
    auto blockPos = [&](std::size_t t) { return static_cast<double>(t) / static_cast<double>(L) - 0.5; };

    // Two rounds: the second takes the block medians again with the phase curve of the first already undone, so a wandering
    // mains does not smear them.
    std::vector<double> theta(B, 0.0);
    std::vector<std::vector<cplx>> m(H, std::vector<cplx>(B));
    std::vector<cplx> M(H);
    std::vector<double> spread(H), w(H);
    for (int round = 0; round < 2; ++round) {
        for (std::size_t h = 0; h < H; ++h) {
            std::vector<cplx> z(L);
            std::vector<double> sp(B);
            for (std::size_t b = 0; b < B; ++b) {
                for (std::size_t i = 0; i < L; ++i) z[i] = Z[h][b * L + i] * std::polar(1.0, -static_cast<double>(h + 1) * at(theta, blockPos(b * L + i)));
                m[h][b] = centre(z);
                std::vector<double> d(L);
                for (std::size_t i = 0; i < L; ++i) d[i] = std::abs(z[i] - m[h][b]);
                sp[b] = median(std::move(d));
            }
            spread[h] = median(std::move(sp));
            w[h] = 1.0 / (spread[h] * spread[h] + 1e-24);
        }
        std::vector<double> turn(B, 0.0), last;
        for (int it = 0; it < 12; ++it) {
            for (std::size_t h = 0; h < H; ++h) {
                std::vector<cplx> q;
                for (std::size_t b = 0; b < B; ++b)
                    if (counts[b]) q.push_back(m[h][b] * std::polar(1.0, -static_cast<double>(h + 1) * turn[b]));
                M[h] = centre(q);
            }
            last = turn;
            turn = phaseCurve(m, M, w, counts);
            if (turn == last) break;
        }
        for (std::size_t h = 0; h < H; ++h) {
            std::vector<cplx> q;
            for (std::size_t b = 0; b < B; ++b) {
                m[h][b] *= std::polar(1.0, -static_cast<double>(h + 1) * turn[b]);
                if (counts[b]) q.push_back(m[h][b]);
            }
            M[h] = centre(q);
        }
        for (std::size_t b = 0; b < B; ++b) theta[b] += turn[b];
    }

    std::vector<std::size_t> use;
    for (std::size_t h = 0; h < H; ++h) {
        const double level = std::abs(M[h]);
        if (!(level > 1.4e-6)) continue; // under -120 dBFS: rounding lines, not hum
        double e = 0.0;
        std::size_t good = 0;
        for (std::size_t b = 0; b < B; ++b) {
            if (!counts[b]) continue;
            const double d = std::abs(m[h][b] - M[h]);
            good += d < 0.5 * level;
            e += std::min(d, 3.0 * level) * std::min(d, 3.0 * level);
        }
        const double agree = static_cast<double>(good) / static_cast<double>(live);
        const double snr = level / std::max(std::sqrt(e) / static_cast<double>(live), 1e-6 * level);
        if (agree >= 0.9 && snr >= 10.0) {
            ++r.proven;
            r.low |= static_cast<double>(h + 1) * f0 <= 400.0;
        }
        if (agree >= 0.7 && snr >= 6.0) {
            use.push_back(h);
            r.harmonics.push_back(static_cast<int>(h) + 1);
            r.tone.push_back(M[h]);
            r.snr.push_back(snr);
        }
    }
    r.phase.resize(T);
    for (std::size_t t = 0; t < T; ++t) r.phase[t] = at(theta, blockPos(t));
    r.on.assign(T, 1.0f);
    if (!r.isSteady()) return r;

    // Is the tone there all the time? Quarter-second means against "the tone is there" and against "it is not".
    const std::size_t W = std::max<std::size_t>(3, static_cast<std::size_t>(std::lround(0.25 * r.rate)) | 1), half = W / 2;
    // Short means (90 ms) as well, for the gaps between repeated notes; they need stronger evidence.
    const std::size_t shortHalf = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.045 * r.rate)));
    std::vector<double> vote(T, 0.0), quick(T, 0.0);
    double inStep = 0.0, across = 0.0;
    int voters = 0;
    for (std::size_t h : use) {
        std::vector<cplx> pre(T + 1, 0.0);
        for (std::size_t t = 0; t < T; ++t) pre[t + 1] = pre[t] + Z[h][t] * std::polar(1.0, -static_cast<double>(h + 1) * r.phase[t]) / M[h];
        std::vector<double> there(T), gone(T), a(T), b(T);
        for (std::size_t t = 0; t < T; ++t) {
            const std::size_t p = t >= half ? t - half : 0, q = std::min(T, t + half + 1);
            const cplx g = (pre[q] - pre[p]) / static_cast<double>(q - p); // 1 = exactly the tone, 0 = nothing
            there[t] = std::norm(g - 1.0);
            gone[t] = std::norm(g);
            a[t] = std::fabs(g.real() - 1.0);
            b[t] = std::fabs(g.imag());
        }
        const double noise = median(there) + 0.0025;
        // every harmonic has one voice (at most 8), so music that cancels a single one for a moment is no gap; one with
        // music on it most of the time can't tell and does not vote
        if (noise < 0.25) {
            ++voters;
            for (std::size_t t = 0; t < T; ++t) {
                const std::size_t p = t >= shortHalf ? t - shortHalf : 0, q = std::min(T, t + shortHalf + 1);
                const cplx g = (pre[q] - pre[p]) / static_cast<double>(q - p);
                quick[t] += std::clamp((std::norm(g - 1.0) - std::norm(g)) / (noise + std::min(std::norm(g - 1.0), std::norm(g))), -8.0, 8.0);
            }
            for (std::size_t t = 0; t < T; ++t) vote[t] += std::clamp((there[t] - gone[t]) / (noise + std::min(there[t], gone[t])), -8.0, 8.0);
        }
        const double k = 1.0 / noise;
        inStep += k * median(std::move(a));
        across += k * (median(std::move(b)) + 0.02);
    }
    r.swing = across > 0.0 ? inStep / across : 0.0;

    // Where the whole song is silent or faded away, a missing hum says nothing, as long as the song is more than this tone.
    double humPower = 0.0, songPower = 0.0;
    for (const auto& c : r.tone) humPower += 0.5 * std::norm(c);
    for (double v : x) songPower += v * v / static_cast<double>(x.size());
    const bool otherMusic = songPower > 2.0 * humPower;
    std::vector<unsigned char> silent(T, 0);
    if (otherMusic) {
        std::vector<double> pre(x.size() + 1, 0.0);
        for (std::size_t i = 0; i < x.size(); ++i) pre[i + 1] = pre[i] + x[i] * x[i];
        for (std::size_t t = 0; t < T; ++t) {
            const double mid = r.startSec * sr + static_cast<double>(t * D), len = 0.125 * sr;
            const auto p = static_cast<std::size_t>(std::max(0.0, mid - len)), q = std::min(x.size(), static_cast<std::size_t>(mid + len));
            silent[t] = q > p && (pre[q] - pre[p]) / static_cast<double>(q - p) < 0.25 * humPower;
        }
    }
    const double limit = std::max(4.0 * voters, 1.0); // clearly closer to nothing than to the tone
    struct Gap { std::size_t a, b; };
    std::vector<Gap> gaps;
    const auto join = static_cast<std::size_t>(0.3 * r.rate), shortest = static_cast<std::size_t>(0.2 * r.rate);
    for (std::size_t t = 0; t < T; ++t) {
        if (!(vote[t] > limit)) continue;
        if (!gaps.empty() && t - gaps.back().b <= join) gaps.back().b = t + 1;
        else gaps.push_back({t, t + 1});
    }
    int breaks = 0;
    for (const auto& g : gaps) {
        std::size_t hits = 0, quiet = 0;
        for (std::size_t t = g.a; t < g.b; ++t) { hits += vote[t] > limit; quiet += silent[t]; }
        const bool wholeSong = 2 * quiet >= g.b - g.a;
        if (hits < shortest && !wholeSong) continue; // music passing over the tone for a moment
        for (std::size_t t = g.a; t < g.b; ++t) r.on[t] = 0.0f;
        if (wholeSong) continue;
        const double sec = static_cast<double>(g.b - g.a) / r.rate;
        r.missingSec = std::max(r.missingSec, sec);
        ++breaks;
        if (g.a <= shortest || g.b + shortest >= T || sec > 1.0) r.isNote = true;
    }
    // A new note starts at a new phase. Just before and just after every moment (1.2 to 4 s each, dropouts left out, robust
    // means, the slow phase curve undone) the tone must be the same; the step is measured in units of its own level and
    // averaged over the harmonics that are clear enough to tell.
    std::vector<std::size_t> sounding;
    for (std::size_t t = 0; t < T; ++t)
        if (r.on[t] > 0.0f) sounding.push_back(t);
    for (double sec : {1.2, 2.4, 4.0}) { // weak hum needs the longer look
        const auto len = static_cast<std::size_t>(sec * r.rate), away = static_cast<std::size_t>(0.06 * r.rate), hopT = static_cast<std::size_t>(0.1 * r.rate);
        std::vector<std::vector<cplx>> side; // centre of [t, t + len) every hopT, per clear harmonic, in units of the level
        for (std::size_t h : use) {
            if (3.0 * spread[h] / std::sqrt(static_cast<double>(len) / 8.0) > 0.7 * std::abs(M[h])) continue;
            std::vector<cplx> q(sounding.size()), c;
            for (std::size_t i = 0; i < q.size(); ++i) {
                const std::size_t t = sounding[i];
                q[i] = Z[h][t] * std::polar(1.0, -static_cast<double>(h + 1) * r.phase[t]) / M[h];
            }
            for (std::size_t t = 0; t + len <= q.size(); t += hopT) c.push_back(centre(q.data() + t, len));
            side.push_back(std::move(c));
        }
        const std::size_t off = (len + 2 * away + hopT / 2) / hopT;
        for (std::size_t i = 0; !side.empty() && i + off < side[0].size(); ++i) {
            double s = 0.0;
            for (const auto& c : side) s += std::min(2.0, std::abs(c[i + off] - c[i]));
            r.step = std::max(r.step, s / static_cast<double>(side.size()));
        }
        r.stepVoices = static_cast<int>(side.size());
        if (r.stepVoices >= 2) break;
        if (r.stepVoices == 1 && sec > 2.0) break;
        if (sec < 3.0) r.step = 0.0;
    }

    int shortBreaks = 0;
    std::size_t run = 0;
    for (std::size_t t = 0; t < T; ++t) {
        run = voters > 0 && quick[t] > 5.0 * voters && !silent[t] ? run + 1 : 0;
        shortBreaks += run == std::max<std::size_t>(2, static_cast<std::size_t>(0.07 * r.rate));
    }
    r.shortBreaks = shortBreaks;
    if (breaks > (otherMusic ? 1 : 0) || shortBreaks > 3 || r.swing > 2.0 || r.step > kNewNoteStep) r.isNote = true;
    return r;
}

std::vector<double> renderSteadyHum(const SteadyHum& s, std::size_t frames, double sr) {
    std::vector<double> y(frames, 0.0);
    if (s.harmonics.empty() || s.phase.empty()) return y;
    std::vector<double> on(s.on.begin(), s.on.end());
    const double om = kTwoPi * s.f0 / sr;
    for (std::size_t i = 0; i < frames; ++i) {
        const double pos = (static_cast<double>(i) / sr - s.startSec) * s.rate;
        const double g = at(on, pos);
        if (g <= 0.0) continue;
        // all harmonics from one turning point: e^{i h a} = (e^{i a})^h
        const cplx one = std::polar(1.0, std::fmod(om * static_cast<double>(i), kTwoPi) + at(s.phase, pos));
        cplx p = 1.0;
        double v = 0.0;
        int h = 0;
        for (std::size_t k = 0; k < s.harmonics.size(); ++k) {
            while (h < s.harmonics[k]) { p *= one; ++h; }
            v += (s.tone[k] * p).real();
        }
        y[i] = g * v;
    }
    return y;
}

} // namespace cw::hum
