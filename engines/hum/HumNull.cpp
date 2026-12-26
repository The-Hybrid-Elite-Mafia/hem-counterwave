#include "engines/hum/HumNull.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>

namespace cw::hum {

HumConfig configForRate(double sr) {
    HumConfig c;
    c.fftSize = sr <= 64000.0 ? 524288 : (sr <= 128000.0 ? 1048576 : 2097152);
    return c;
}

namespace {
double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    const auto k = static_cast<std::size_t>(std::clamp(q, 0.0, 1.0) * static_cast<double>(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}
// median of db[lo..hi] excluding the +-2 bins around k
double neighbourMedian(const std::vector<double>& db, std::size_t k, std::size_t H, std::size_t ex, std::vector<double>& scratch) {
    scratch.clear();
    const std::size_t lo = k > H ? k - H : 0, hi = std::min(db.size() - 1, k + H);
    for (std::size_t j = lo; j <= hi; ++j)
        if (j + ex < k || j > k + ex) scratch.push_back(db[j]);
    if (scratch.empty()) return db[k];
    std::nth_element(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(scratch.size() / 2), scratch.end());
    return scratch[scratch.size() / 2];
}
} // namespace

namespace {
// The fixed-frequency probe behind the steadiness test: Hann-windowed phasors at exactly f over windows of at most
// steadySec (hop 1/2). steadiness: how constant the phase step between neighbouring windows is (1 = a steady tone);
// levelDb: median phasor magnitude (relative, for comparing probes on the same signal).
struct Probe {
    double steadiness = 0.0;
    double levelDb = -300.0;
};

// the probe window: at most steadySec, and short enough for at least 12 phase steps
double probeSeconds(std::size_t frames, double sr, const HumConfig& cfg) {
    return std::min(cfg.steadySec, static_cast<double>(frames) / sr / 6.5);
}

Probe probe(const std::vector<double>& x, double sr, double f, const HumConfig& cfg) {
    Probe p;
    const double sec = probeSeconds(x.size(), sr, cfg);
    const auto W = static_cast<std::size_t>(std::max(256.0, std::round(sec * sr / 2.0) * 2.0));
    if (x.size() < 3 * W) return p;
    const auto w = stft::hannPeriodic(W);
    const double om = 2.0 * std::numbers::pi * f / sr;
    std::vector<std::complex<double>> c;
    for (std::size_t s = 0; s + W <= x.size(); s += W / 2) {
        std::complex<double> acc = 0.0;
        const std::complex<double> rot = std::polar(1.0, -om);
        std::complex<double> ph = std::polar(1.0, -om * static_cast<double>(s));
        for (std::size_t i = 0; i < W; ++i) {
            acc += w[i] * x[s + i] * ph;
            ph *= rot;
            if ((i & 1023) == 1023) ph /= std::abs(ph);
        }
        c.push_back(acc);
    }
    // unit phase steps between neighbouring windows; a steady tone steps by a nearly constant angle
    std::vector<std::complex<double>> d;
    for (std::size_t i = 0; i + 1 < c.size(); ++i) {
        const auto v = c[i + 1] * std::conj(c[i]);
        d.push_back(std::abs(v) > 0.0 ? v / std::abs(v) : std::complex<double>(0.0));
    }
    std::vector<double> mags;
    for (const auto& v : c) mags.push_back(std::abs(v));
    p.levelDb = 20.0 * std::log10(std::max(percentile(mags, 0.5), 1e-300));
    const std::size_t G = std::min<std::size_t>(cfg.steadyGroup, d.size());
    if (G < 2) return p;
    double sum = 0.0;
    std::size_t cnt = 0;
    for (std::size_t i = 0; i + G <= d.size(); ++i) {
        std::complex<double> g = 0.0;
        for (std::size_t j = i; j < i + G; ++j) g += d[j];
        sum += std::abs(g) / static_cast<double>(G);
        ++cnt;
    }
    p.steadiness = cnt ? sum / static_cast<double>(cnt) : 0.0;
    return p;
}
} // namespace

double phaseSteadiness(const std::vector<double>& x, double sr, double f, const HumConfig& cfg) { return probe(x, sr, f, cfg).steadiness; }

namespace {
// x shifted down by f to complex baseband, low-passed (two 40 ms boxcars: nulls every 25 Hz, so nothing aliases into
// the +-isolationHz neighbourhood) and decimated to about 100 Hz. Probing offset d on it equals probing f + d on x.
struct Baseband {
    std::vector<std::complex<double>> z;
    double rate = 0.0;
    double boxHz = 0.0;
    std::size_t L = 0, D = 0; // boxcar length and decimation: z[m] is centred on input sample m * D + (L - 1)
};

Baseband toBaseband(const std::vector<double>& x, double sr, double f) {
    Baseband b;
    const auto L = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sr / 25.0)));
    const auto D = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sr / 100.0)));
    if (x.size() < 2 * L + D) return b;
    b.rate = sr / static_cast<double>(D);
    b.boxHz = sr / static_cast<double>(L);
    b.L = L;
    b.D = D;
    const double om = 2.0 * std::numbers::pi * f / sr;
    const std::complex<double> rot = std::polar(1.0, -om);
    std::complex<double> ph = 1.0;
    std::vector<std::complex<double>> a(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) {
        a[i] = x[i] * ph;
        ph *= rot;
        if ((i & 1023) == 1023) ph /= std::abs(ph);
    }
    // two running means of length L (valid part only), then every D-th sample
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<std::complex<double>> m(a.size() - L + 1);
        std::complex<double> acc = 0.0;
        for (std::size_t i = 0; i < L; ++i) acc += a[i];
        m[0] = acc / static_cast<double>(L);
        for (std::size_t i = L; i < a.size(); ++i) {
            acc += a[i] - a[i - L];
            m[i - L + 1] = acc / static_cast<double>(L);
        }
        a.swap(m);
    }
    for (std::size_t i = 0; i < a.size(); i += D) b.z.push_back(a[i]);
    return b;
}

// the fixed-frequency probe on baseband at offset d (Hz); the level is corrected for the boxcars' small droop
Probe probeBaseband(const Baseband& b, double d, double sec, const HumConfig& cfg) {
    Probe p;
    const auto W = static_cast<std::size_t>(std::max(16.0, std::round(sec * b.rate / 2.0) * 2.0));
    if (b.z.size() < 3 * W) return p;
    const auto w = stft::hannPeriodic(W);
    const double om = 2.0 * std::numbers::pi * d / b.rate;
    std::vector<std::complex<double>> c;
    for (std::size_t s = 0; s + W <= b.z.size(); s += W / 2) {
        std::complex<double> acc = 0.0;
        for (std::size_t i = 0; i < W; ++i) acc += w[i] * b.z[s + i] * std::polar(1.0, -om * static_cast<double>(s + i));
        c.push_back(acc);
    }
    std::vector<double> mags;
    for (const auto& v : c) mags.push_back(std::abs(v));
    const double u = std::numbers::pi * d / b.boxHz;
    const double droop = std::fabs(u) > 1e-12 ? std::pow(std::sin(u) / u, 2.0) : 1.0;
    p.levelDb = 20.0 * std::log10(std::max(percentile(mags, 0.5) / std::max(droop, 1e-6), 1e-300));
    std::vector<std::complex<double>> st;
    for (std::size_t i = 0; i + 1 < c.size(); ++i) {
        const auto v = c[i + 1] * std::conj(c[i]);
        st.push_back(std::abs(v) > 0.0 ? v / std::abs(v) : std::complex<double>(0.0));
    }
    const std::size_t G = std::min<std::size_t>(cfg.steadyGroup, st.size());
    if (G < 2) return p;
    double sum = 0.0;
    std::size_t cnt = 0;
    for (std::size_t i = 0; i + G <= st.size(); ++i) {
        std::complex<double> g = 0.0;
        for (std::size_t j = i; j < i + G; ++j) g += st[j];
        sum += std::abs(g) / static_cast<double>(G);
        ++cnt;
    }
    p.steadiness = cnt ? sum / static_cast<double>(cnt) : 0.0;
    return p;
}

struct Tooth {
    double offsetHz = 0.0;
    double levelDb = -300.0;
};
} // namespace

namespace {
std::vector<double> combSpacings(const std::vector<double>& x, double sr, double f, const HumConfig& cfg, double standDb, double* tolHz = nullptr);
}

bool steadyCombNeighbour(const std::vector<double>& x, double sr, double f, const HumConfig& cfg, double standDb) {
    return !combSpacings(x, sr, f, cfg, standDb).empty();
}

namespace {
// The spacings (Hz) of the evenly spaced steady teeth found around f; empty when f is not on a comb.
std::vector<double> combSpacings(const std::vector<double>& x, double sr, double f, const HumConfig& cfg, double standDb, double* tolHz) {
    std::vector<double> out;
    if (tolHz) *tolHz = 0.0;
    // A repeating part (a looped kick, an 808 on every beat, a pasted bar) is periodic, so its energy sits on a comb of
    // teeth every 1/period Hz, and every tooth keeps a steady phase just like hum does. What sets hum apart is that it
    // is one line: it has no evenly spaced steady teeth of about its own level around it. Hum that sits ON a comb
    // (60 Hz hum over a kick on every beat) still stands well above the two teeth either side of it.
    // The neighbourhood +-isolationHz is probed every half resolution bin (on a 100 Hz baseband copy, so the probes
    // are cheap); steady local maxima outside the line's own main lobe are the teeth.
    const double sec = probeSeconds(x.size(), sr, cfg);
    if (!(sec > 0.0)) return out;
    const Baseband b = toBaseband(x, sr, f);
    if (b.z.empty()) return out;
    const Probe self = probeBaseband(b, 0.0, sec, cfg);
    const double step = 0.5 / sec, lobe = 2.5 / sec;
    const auto K = static_cast<int>(std::floor(cfg.isolationHz / step));
    std::vector<Probe> pr(static_cast<std::size_t>(2 * K + 1));
    for (int k = -K; k <= K; ++k) {
        const double d = k * step;
        if (std::fabs(d) < lobe - step || f + d < cfg.minHz) continue;
        pr[static_cast<std::size_t>(k + K)] = probeBaseband(b, d, sec, cfg);
    }
    std::vector<Tooth> lower, upper;
    for (int k = -K + 1; k <= K - 1; ++k) {
        const double d = k * step;
        if (std::fabs(d) < lobe) continue;
        const auto& m = pr[static_cast<std::size_t>(k + K)];
        const auto& l = pr[static_cast<std::size_t>(k + K - 1)];
        const auto& r = pr[static_cast<std::size_t>(k + K + 1)];
        if (m.steadiness < cfg.minSteadiness || m.levelDb < l.levelDb || m.levelDb < r.levelDb) continue;
        // parabolic peak (in dB) between the half-bin probes
        const double den = l.levelDb - 2.0 * m.levelDb + r.levelDb;
        const double dd = den < 0.0 ? std::clamp(0.5 * (l.levelDb - r.levelDb) / den, -0.5, 0.5) : 0.0;
        const Tooth t{(k + dd) * step, m.levelDb - 0.25 * (l.levelDb - r.levelDb) * dd};
        if (t.levelDb <= self.levelDb - standDb) continue;
        (d < 0.0 ? lower : upper).push_back(t);
    }
    // a comb: teeth at -s and +s (f inside the comb), or at s and 2s on one side (f the comb's first or last tooth)
    const double tol = 1.5 * step;
    if (tolHz) *tolHz = tol;
    for (const auto& u : upper)
        for (const auto& l : lower)
            if (std::fabs(u.offsetHz + l.offsetHz) <= tol) out.push_back(0.5 * (u.offsetHz - l.offsetHz));
    for (const auto* side : {&lower, &upper})
        for (const auto& a : *side)
            for (const auto& c : *side)
                if (std::fabs(c.offsetHz - 2.0 * a.offsetHz) <= tol) out.push_back(std::fabs(a.offsetHz));
    return out;
}
} // namespace


// ---------------------------------------------------------------- repair list, item 8: coherent, noise-weighted mains-hum model
//
// Method (harmonic sinusoidal model, as in the power-line interference and audio restoration literature): mains hum is
// a set of lines at exact multiples of one fundamental that hold their amplitude and phase for many seconds; music near
// those frequencies comes and goes with the notes. So each line is taken to complex baseband and averaged COHERENTLY
// over a long time, with every moment weighted by the inverse of the music power around the line at that moment (the
// gaps between bass notes count most, the note attacks least: weighted least squares). Detection asks whether the line
// stands clear of the floor right around it (a fraction of a hertz either side, not the bass note two hertz away) in
// that weighted long-term spectrum, and whether at least two such lines share one fundamental near 50 or 60 Hz without
// being teeth of one drum-loop comb. Removal fits the complex amplitude of all the family's lines over time together:
// one value where the hum is steady, a slowly moving one where it drifts (kernel width chosen by cross-validation), one
// shared phase wander where the mains frequency creeps, separate pieces where the hum steps (drops out, comes back; the
// same moments for every line), and nothing where it is not significant. Each fitted value is shrunk by its own
// uncertainty before it is subtracted.
namespace {

// 1 / (music power around the line), from a 0.25 s running mean of |z - a|^2. Capped at 10x the typical weight so a
// short very quiet stretch cannot outvote the rest; digital silence (-70 dB under the typical power) carries no
// information about the hum and gets weight 0.
std::vector<double> lineWeights(const std::vector<std::complex<double>>& z, const std::vector<std::complex<double>>* a) {
    const std::size_t n = z.size(), H = 12;
    std::vector<double> cs(n + 1, 0.0), p(n), w(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) cs[i + 1] = cs[i] + std::norm(a ? z[i] - (*a)[i] : z[i]);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t lo = i > H ? i - H : 0, hi = std::min(n, i + H + 1);
        p[i] = (cs[hi] - cs[lo]) / static_cast<double>(hi - lo);
    }
    const double med = percentile(p, 0.5);
    if (!(med > 0.0)) return w;
    for (std::size_t i = 0; i < n; ++i) w[i] = p[i] < 1e-7 * med ? 0.0 : med / (p[i] + 0.1 * med);
    return w;
}

struct LineStat {
    double offsetHz = 0.0;      // of the strongest cell inside the search range
    double prominenceDb = -300.0; // that cell over the mean level of the cells just outside its main lobe
    double amplitude = 0.0;     // of the line (peak, in input units)
};

// The weighted long-term spectrum of the baseband around offset `centre` (+-searchHz). Segments of at most 24 s (so a
// mains frequency that creeps by a few hundredths of a hertz over a song still adds up), Hann x weights, 4x zero
// padding, segment powers averaged with each segment weighted by the inverse of its own neighbourhood level.
LineStat lineStat(const Baseband& b, const std::vector<double>& w, double centre, double searchHz) {
    LineStat st;
    const std::size_t n = b.z.size();
    const auto maxSeg = static_cast<std::size_t>(24.0 * b.rate);
    const std::size_t Ns = std::min(n, maxSeg);
    if (Ns < static_cast<std::size_t>(4.0 * b.rate)) return st;
    std::size_t nfft = 4;
    while (nfft < 4 * Ns) nfft *= 2;
    const double cellHz = b.rate / static_cast<double>(nfft);
    const auto hann = stft::hannPeriodic(Ns);
    const stft::FftPlan plan(nfft);
    const auto span = static_cast<std::ptrdiff_t>(std::ceil((searchHz + 3.0) / cellHz));
    const auto c0 = static_cast<std::ptrdiff_t>(std::llround(centre / cellHz));
    const std::size_t M = static_cast<std::size_t>(2 * span + 1);
    std::vector<double> acc(M, 0.0), seg(M), tmp;
    double csum = 0.0;
    std::vector<std::complex<double>> buf(nfft);
    const std::size_t hop = std::max<std::size_t>(1, Ns / 2);
    for (std::size_t s = 0;; s += hop) {
        if (s + Ns > n) s = n - Ns;
        double norm = 0.0;
        for (std::size_t i = 0; i < Ns; ++i) {
            const double g = hann[i] * w[s + i];
            buf[i] = g * b.z[s + i];
            norm += g;
        }
        std::fill(buf.begin() + static_cast<std::ptrdiff_t>(Ns), buf.end(), std::complex<double>(0.0));
        if (norm > 0.0) {
            plan.forward(buf);
            for (std::size_t j = 0; j < M; ++j) {
                const auto k = ((c0 - span + static_cast<std::ptrdiff_t>(j)) % static_cast<std::ptrdiff_t>(nfft) + static_cast<std::ptrdiff_t>(nfft)) % static_cast<std::ptrdiff_t>(nfft);
                seg[j] = std::norm(buf[static_cast<std::size_t>(k)]) / (norm * norm);
            }
            tmp = seg;
            const double level = percentile(tmp, 0.5);
            if (level > 0.0) {
                for (std::size_t j = 0; j < M; ++j) acc[j] += seg[j] / level;
                csum += 1.0 / level;
            }
        }
        if (s + Ns >= n) break;
    }
    if (!(csum > 0.0)) return st;
    for (auto& v : acc) v /= csum;
    const auto sr = static_cast<std::ptrdiff_t>(std::floor(searchHz / cellHz));
    std::ptrdiff_t best = span;
    for (std::ptrdiff_t j = span - sr; j <= span + sr; ++j)
        if (acc[static_cast<std::size_t>(j)] > acc[static_cast<std::size_t>(best)]) best = j;
    // the floor right around the line: the cells just outside its own main lobe (0.15 - 0.75 Hz away for a 24 s
    // segment). A bass note two hertz away is not part of it; what that note's starts and stops throw onto the line is.
    const double T = static_cast<double>(Ns) / b.rate, loHz = 3.6 / T, hiHz = loHz + std::max(0.6, 8.0 / T);
    const auto g0 = static_cast<std::ptrdiff_t>(std::ceil(loHz / cellHz)), g1 = static_cast<std::ptrdiff_t>(std::floor(hiHz / cellHz));
    std::vector<double> ctrl;
    for (std::ptrdiff_t j = 0; j < static_cast<std::ptrdiff_t>(M); ++j) {
        const std::ptrdiff_t d = std::abs(j - best);
        if (d >= g0 && d <= g1) ctrl.push_back(acc[static_cast<std::size_t>(j)]);
    }
    if (ctrl.size() < 16) return st;
    const double ref = percentile(ctrl, 0.5) / std::numbers::ln2; // the mean of an exponential, from its median
    // parabolic peak on the log power
    double dd = 0.0;
    if (best > 0 && best + 1 < static_cast<std::ptrdiff_t>(M)) {
        const double a = std::log(acc[static_cast<std::size_t>(best - 1)] + 1e-300), c = std::log(acc[static_cast<std::size_t>(best)] + 1e-300),
                     e = std::log(acc[static_cast<std::size_t>(best + 1)] + 1e-300);
        const double den = a - 2.0 * c + e;
        if (den < 0.0) dd = std::clamp(0.5 * (a - e) / den, -0.5, 0.5);
    }
    st.offsetHz = (static_cast<double>(c0 - span + best) + dd) * cellHz;
    st.prominenceDb = 10.0 * std::log10(std::max(acc[static_cast<std::size_t>(best)], 1e-300) / std::max(ref, 1e-300));
    const double u = std::numbers::pi * st.offsetHz / b.boxHz;
    const double droop = std::fabs(u) > 1e-12 ? std::pow(std::sin(u) / u, 2.0) : 1.0;
    st.amplitude = 2.0 * std::sqrt(acc[static_cast<std::size_t>(best)]) / std::max(droop, 1e-6);
    return st;
}

// The noise that decides how well a long average knows a line is the noise right AT the line (within a fraction of a
// hertz), not the bass note two hertz away. Measured on 2 s Hann-weighted means (1 s apart) of z - fitted: differences
// of means 2 s apart (no overlap; robust to steps and slow drift), as the variance one input sample of weight 1 would
// need to have: var(weighted mean over a set) = kappa / sum(weights). 0 when the piece is too short to tell.
double narrowbandKappa(const std::vector<std::complex<double>>& z, const std::vector<std::complex<double>>* fitted, const std::vector<double>& w,
                       double rate) {
    const auto Wn = static_cast<std::size_t>(std::lround(2.0 * rate)), H = Wn / 2;
    if (Wn < 8 || z.size() < 6 * H) return 0.0;
    const auto hann = stft::hannPeriodic(Wn);
    std::vector<std::complex<double>> U;
    std::vector<double> R;
    for (std::size_t s = 0; s + Wn <= z.size(); s += H) {
        std::complex<double> num = 0.0;
        double S = 0.0, S2 = 0.0;
        for (std::size_t i = 0; i < Wn; ++i) {
            const double g = hann[i] * w[s + i];
            num += g * (fitted ? z[s + i] - (*fitted)[s + i] : z[s + i]);
            S += g;
            S2 += hann[i] * g;
        }
        U.push_back(S > 0.0 ? num / S : std::complex<double>(0.0));
        R.push_back(S > 0.0 ? S2 / (S * S) : 0.0);
    }
    std::vector<double> ratio;
    for (std::size_t j = 0; j + 2 < U.size(); ++j)
        if (R[j] > 0.0 && R[j + 2] > 0.0) ratio.push_back(std::norm(U[j + 2] - U[j]) / (R[j] + R[j + 2]));
    if (ratio.size() < 4) return 0.0;
    return percentile(ratio, 0.5) / std::numbers::ln2;
}

// The complex half-amplitude over time (per baseband sample) of each line of a set that changes TOGETHER (the
// harmonics of one hum: when it drops out or comes back, all of them do), 0 where a line is not there. One line on its
// own is a set of one. keptShare (optional): per line, the share of the song where a significant line was fitted.
std::vector<std::vector<std::complex<double>>> trackLines(const std::vector<const Baseband*>& bs, const std::vector<double>& zMin,
                                                          std::vector<double>* keptShare = nullptr, std::vector<double>* bestZ2 = nullptr) {
    const std::size_t nl = bs.size(), n = nl ? bs[0]->z.size() : 0;
    std::vector<std::vector<std::complex<double>>> a(nl, std::vector<std::complex<double>>(n, 0.0));
    if (keptShare) keptShare->assign(nl, 0.0);
    if (bestZ2) bestZ2->assign(nl, 0.0);
    constexpr std::size_t B = 25; // 0.25 s blocks
    const std::size_t nb = n / B;
    if (nb < 8 || zMin.size() != nl) return a;
    for (const auto* b : bs)
        if (b->z.size() != n) return a;
    const std::size_t Lw = 16; // 4 s either side
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<std::vector<double>> w(nl), W(nl, std::vector<double>(nb, 0.0));
        std::vector<std::vector<std::complex<double>>> Z(nl, std::vector<std::complex<double>>(nb, 0.0));
        std::vector<double> kappa(nl, 0.0), joint(nb + 1, 0.0);
        std::vector<unsigned char> live(nl, 0);
        for (std::size_t l = 0; l < nl; ++l) {
            const auto& z = bs[l]->z;
            w[l] = lineWeights(z, pass ? &a[l] : nullptr);
            for (std::size_t k = 0; k < nb; ++k) {
                std::complex<double> s = 0.0;
                for (std::size_t i = k * B; i < (k + 1) * B; ++i) { s += w[l][i] * z[i]; W[l][k] += w[l][i]; }
                Z[l][k] = W[l][k] > 0.0 ? s / W[l][k] : std::complex<double>(0.0);
            }
            kappa[l] = narrowbandKappa(z, pass ? &a[l] : nullptr, w[l], bs[l]->rate);
            if (!(kappa[l] > 0.0)) { // a short piece: the plain block-to-block scatter
                std::vector<double> ratio;
                for (std::size_t k = 0; k + 2 < nb; ++k)
                    if (W[l][k] > 0.0 && W[l][k + 2] > 0.0) ratio.push_back(std::norm(Z[l][k + 2] - Z[l][k]) / (1.0 / W[l][k] + 1.0 / W[l][k + 2]));
                if (ratio.size() < 4) continue;
                kappa[l] = percentile(ratio, 0.5) / std::numbers::ln2;
            }
            if (!(kappa[l] > 0.0)) continue;
            live[l] = 1;
            // step statistic: the means of the 4 s before and after t differ by more than their noise
            auto side = [&](std::size_t lo, std::size_t hi, std::complex<double>& m, double& S, std::size_t& cnt) {
                m = 0.0;
                S = 0.0;
                cnt = 0;
                for (std::size_t k = lo; k < hi; ++k)
                    if (W[l][k] > 0.0) { m += W[l][k] * Z[l][k]; S += W[l][k]; ++cnt; }
                if (S > 0.0) m /= S;
            };
            for (std::size_t t = 6; t + 6 <= nb; ++t) {
                std::complex<double> mL, mR;
                double SL, SR;
                std::size_t cL, cR;
                side(t > Lw ? t - Lw : 0, t, mL, SL, cL);
                side(t, std::min(nb, t + Lw), mR, SR, cR);
                if (cL >= 6 && cR >= 6) joint[t] += std::norm(mL - mR) / (kappa[l] * (1.0 / SL + 1.0 / SR));
            }
        }
        const auto nLive = static_cast<std::size_t>(std::count(live.begin(), live.end(), static_cast<unsigned char>(1)));
        if (nLive == 0) return std::vector<std::vector<std::complex<double>>>(nl, std::vector<std::complex<double>>(n, 0.0));
        // pieces: gaps (digital silence) and steps split the song, for every line of the set at the same moments
        const double stepMin = 30.0 + 3.0 * static_cast<double>(nLive - 1); // each further line adds 1 on average when nothing steps
        std::vector<std::size_t> cuts{0};
        for (std::size_t t = 6; t + 6 <= nb; ++t) {
            if (joint[t] < stepMin) continue;
            bool top = true;
            for (std::size_t u = t > Lw ? t - Lw : 0; u <= std::min(nb, t + Lw) && top; ++u) top = joint[u] <= joint[t];
            // a step peaks sharply; a steady drift (a small frequency offset) gives the same value everywhere
            const double far = std::max(t >= Lw + 6 ? joint[t - Lw] : 0.0, t + Lw + 6 <= nb ? joint[t + Lw] : 0.0);
            if (top && joint[t] >= 3.0 * far && t > cuts.back() + 4) cuts.push_back(t);
        }
        for (std::size_t k = 1; k < nb; ++k) { // a gap edge is a boundary too
            bool gapEdge = false;
            for (std::size_t l = 0; l < nl && !gapEdge; ++l) gapEdge = live[l] && (W[l][k] > 0.0) != (W[l][k - 1] > 0.0);
            if (gapEdge && std::find(cuts.begin(), cuts.end(), k) == cuts.end()) cuts.push_back(k);
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.push_back(nb);
        std::vector<std::vector<std::complex<double>>> est(nl, std::vector<std::complex<double>>(nb, 0.0));
        std::vector<std::vector<unsigned char>> keep(nl, std::vector<unsigned char>(nb, 0));
        for (std::size_t l = 0; l < nl; ++l) {
            if (!live[l]) continue;
            for (std::size_t c = 0; c + 1 < cuts.size(); ++c) {
                const std::size_t b0 = cuts[c], b1 = cuts[c + 1], len = b1 - b0;
                if (len == 0) continue;
                // kernel estimate at block k with the blocks within +-excl left out (for the cross-validation) or not
                auto kernel = [&](std::size_t k, double sigma, std::size_t excl, bool leaveOut, double& var) {
                    std::complex<double> s = 0.0;
                    double S = 0.0, S2 = 0.0;
                    for (std::size_t j = b0; j < b1; ++j) {
                        if (leaveOut && (j > k ? j - k : k - j) <= excl) continue;
                        const double d = static_cast<double>(j) - static_cast<double>(k);
                        const double g = (sigma > 0.0 ? std::exp(-0.5 * d * d / (sigma * sigma)) : 1.0) * W[l][j];
                        s += g * Z[l][j];
                        S += g;
                        S2 += g * g / std::max(W[l][j], 1e-300);
                    }
                    var = S > 0.0 ? kappa[l] * S2 / (S * S) : 0.0;
                    return S > 0.0 ? s / S : std::complex<double>(0.0);
                };
                double sigma = 0.0; // 0 = one value for the whole piece
                if (len >= 24) {
                    const double cand[] = {0.0, 48.0, 20.0, 8.0};
                    double cv[4], bestCv = 1e300;
                    for (int q = 0; q < 4; ++q) {
                        cv[q] = 0.0;
                        for (std::size_t k = b0; k < b1; ++k) {
                            if (!(W[l][k] > 0.0)) continue;
                            double var;
                            cv[q] += W[l][k] * std::norm(Z[l][k] - kernel(k, cand[q], 4, true, var));
                        }
                        bestCv = std::min(bestCv, cv[q]);
                    }
                    for (int q = 0; q < 4; ++q)
                        if (cv[q] <= 1.02 * bestCv) { sigma = cand[q]; break; }
                }
                std::vector<double> z2;
                for (std::size_t k = b0; k < b1; ++k) {
                    double var = 0.0;
                    est[l][k] = kernel(k, sigma, 0, false, var);
                    if (!(var > 0.0)) continue;
                    const double zz = std::norm(est[l][k]) / var;
                    z2.push_back(zz);
                    // the fitted value is the line plus what the music left in the average: shrink it by the share of
                    // its power that is expected to be the line (the Wiener / James-Stein gain 1 - 1/z2, never negative)
                    est[l][k] *= zz > 1.0 ? 1.0 - 1.0 / zz : 0.0;
                }
                const double pieceZ2 = z2.empty() ? 0.0 : percentile(z2, 0.5);
                const bool there = pieceZ2 >= zMin[l] && pieceZ2 > 0.0;
                if (bestZ2 && pass == 1 && len >= 8) (*bestZ2)[l] = std::max((*bestZ2)[l], pieceZ2);
                for (std::size_t k = b0; k < b1; ++k) keep[l][k] = there ? 1 : 0;
            }
            if (keptShare) (*keptShare)[l] = static_cast<double>(std::count(keep[l].begin(), keep[l].end(), static_cast<unsigned char>(1))) / static_cast<double>(nb);
        }
        // piece boundaries are moved to the baseband sample where the two sides fit best (all lines together, each
        // in units of its own noise)
        std::vector<std::size_t> edge; // boundary in baseband samples for cuts[1..]
        for (std::size_t c = 1; c + 1 < cuts.size(); ++c) {
            const std::size_t t = cuts[c];
            const std::size_t lo = (t > 4 ? t - 4 : 0) * B, hi = std::min(n, (t + 4) * B);
            std::vector<double> cost(hi - lo + 1, 0.0); // cost[q]: boundary at lo + q
            for (std::size_t l = 0; l < nl; ++l) {
                if (!live[l]) continue;
                const std::complex<double> aL = keep[l][t - 1] ? est[l][t - 1] : 0.0, aR = keep[l][t] ? est[l][t] : 0.0;
                const auto& z = bs[l]->z;
                double right = 0.0, left = 0.0;
                for (std::size_t i = lo; i < hi; ++i) right += w[l][i] * std::norm(z[i] - aR);
                cost[0] += right / kappa[l];
                for (std::size_t i = lo; i < hi; ++i) {
                    left += w[l][i] * std::norm(z[i] - aL);
                    right -= w[l][i] * std::norm(z[i] - aR);
                    cost[i - lo + 1] += (left + right) / kappa[l];
                }
            }
            edge.push_back(lo + static_cast<std::size_t>(std::min_element(cost.begin(), cost.end()) - cost.begin()));
        }
        // per-sample amplitude: linear between block centres inside a piece, held at its ends
        for (std::size_t l = 0; l < nl; ++l) {
            std::size_t c = 0;
            for (std::size_t i = 0; i < n; ++i) {
                while (c < edge.size() && i >= edge[c]) ++c;
                const std::size_t b0 = cuts[c], b1 = cuts[c + 1];
                if (b1 == b0 || !keep[l][b0]) { a[l][i] = 0.0; continue; }
                const double v = (static_cast<double>(i) - 0.5 * static_cast<double>(B - 1)) / static_cast<double>(B);
                const double vc = std::clamp(v, static_cast<double>(b0), static_cast<double>(b1 - 1));
                const auto k0 = static_cast<std::size_t>(vc);
                const std::size_t k1 = std::min(b1 - 1, k0 + 1);
                const double fr = vc - static_cast<double>(k0);
                a[l][i] = (1.0 - fr) * est[l][k0] + fr * est[l][k1];
            }
        }
    }
    return a;
}

std::vector<std::complex<double>> trackLine(const Baseband& b, double zMin, double* keptShare = nullptr) {
    std::vector<double> share;
    auto a = trackLines({&b}, {zMin}, &share);
    if (keptShare) *keptShare = share.empty() ? 0.0 : share[0];
    return std::move(a[0]);
}

struct MainsMember {
    int harmonic = 0;
    double freqHz = 0.0;
    double prominenceDb = 0.0;
    double amplitude = 0.0;
};
struct MainsFamily {
    double f0 = 0.0;
    std::vector<MainsMember> members;
};

MainsFamily findMainsFamily(const std::vector<double>& x, double sr, const HumConfig& cfg) {
    MainsFamily bestFam;
    double bestScore = 0.0;
    if (static_cast<double>(x.size()) < 6.0 * sr) return bestFam;
    struct Seed {
        double f0, prom;
    };
    std::vector<Seed> seeds;
    for (const double mains : {50.0, 60.0})
        for (int h = 1; h <= 3; ++h) {
            if (h * mains > 0.45 * sr) continue;
            const Baseband b = toBaseband(x, sr, h * mains);
            if (b.z.empty()) continue;
            const auto w = lineWeights(b.z, nullptr);
            const LineStat st = lineStat(b, w, 0.0, cfg.mainsSearchHz * h);
            if (st.prominenceDb >= cfg.mainsSeedDb) seeds.push_back({(h * mains + st.offsetHz) / h, st.prominenceDb});
        }
    std::sort(seeds.begin(), seeds.end(), [](const Seed& a, const Seed& c) { return a.prom > c.prom; });
    std::vector<double> tried;
    for (const auto& sd : seeds) {
        bool dup = false;
        for (double f : tried) dup |= std::fabs(f - sd.f0) < 0.01;
        if (dup || tried.size() >= 3) continue;
        tried.push_back(sd.f0);
        MainsFamily fam;
        double score = 0.0, num = 0.0, den = 0.0;
        std::vector<int> weak;
        struct Cand {
            int h;
            LineStat st;
            std::vector<double> comb; // spacings of evenly spaced steady teeth of about its own level around it
            double tol;
        };
        std::vector<Cand> cands;
        for (int h = 1; h <= cfg.maxHarmonic; ++h) {
            const double fh = h * sd.f0;
            if (fh > std::min(cfg.maxHz, 0.45 * sr)) break;
            const Baseband b = toBaseband(x, sr, fh);
            if (b.z.empty()) continue;
            const auto w = lineWeights(b.z, nullptr);
            const LineStat st = lineStat(b, w, 0.0, std::max(0.03, 0.01 * h));
            if (st.prominenceDb < cfg.mainsMemberDb) { weak.push_back(h); continue; }
            Cand c{h, st, {}, 0.0};
            c.comb = combSpacings(x, sr, fh + st.offsetHz, cfg, cfg.memberCombStandDb, &c.tol);
            cands.push_back(std::move(c));
        }
        // A repeating part (a kick on every beat at 120 BPM) puts a comb of steady teeth on 60 / 120 / 180 Hz: every one
        // of those lines then has teeth of about its own level at the SAME spacing either side of it. That is a loop,
        // not hum. Two lines with teeth at different spacings (the notes A#1 and B1 sit either side of 60 Hz, their
        // octaves twice as far either side of 120 Hz) are not on one comb.
        std::size_t clear = 0;
        for (std::size_t i = 0; i < cands.size(); ++i) {
            bool lattice = false;
            for (std::size_t j = 0; j < cands.size() && !lattice; ++j) {
                if (j == i) continue;
                for (double di : cands[i].comb)
                    for (double dj : cands[j].comb) lattice |= std::fabs(di - dj) <= std::max(cands[i].tol, cands[j].tol);
            }
            if (lattice) continue;
            const auto& c = cands[i];
            const double fh = c.h * sd.f0;
            fam.members.push_back({c.h, fh + c.st.offsetHz, c.st.prominenceDb, c.st.amplitude});
            clear += c.comb.empty() ? 1 : 0;
            score += c.st.prominenceDb;
            const double snr = std::pow(10.0, c.st.prominenceDb / 10.0); // a line's frequency error falls with its SNR
            num += c.h * (fh + c.st.offsetHz) * snr;
            den += static_cast<double>(c.h) * c.h * snr;
        }
        bool low = false; // mains hum always shows its fundamental or its 2nd / 3rd harmonic
        for (const auto& m : fam.members) low |= m.harmonic <= 3;
        // proof: two lines that stand clear of the floor right around them on one fundamental, at least one of them with
        // no comb around it at all
        if (fam.members.size() < 2 || clear < 1 || !low || score <= bestScore) continue;
        fam.f0 = num / den;
        for (auto& m : fam.members) m.freqHz = m.harmonic * fam.f0; // mains harmonics are locked to their fundamental
        // The family is proven. A further harmonic that does not stand clear on its own (the fundamental under an 808)
        // still joins when the fit at exactly h x f0 finds a line there over at least a quarter of the song: at the 95%
        // level for the fundamental, 2nd and 3rd harmonic (every mains hum has them; a wrong call costs next to nothing,
        // the fit is shrunk by its own uncertainty, see trackLines), at 2.8x its standard error for the higher ones
        // (music partials are not Gaussian noise: at the 95% level one in a few of them passed).
        for (int h : weak) {
            const double fh = h * fam.f0;
            const Baseband b = toBaseband(x, sr, fh);
            if (b.z.empty()) continue;
            double share = 0.0;
            const auto a = trackLine(b, h <= 3 ? cfg.trackMemberZ2 : cfg.trackHighMemberZ2, &share);
            if (share < 0.25) continue;
            std::vector<double> mags;
            for (const auto& v : a)
                if (v != std::complex<double>(0.0)) mags.push_back(std::abs(v));
            fam.members.push_back({h, fh, 0.0, 2.0 * percentile(mags, 0.5)});
        }
        std::sort(fam.members.begin(), fam.members.end(), [](const MainsMember& a, const MainsMember& c) { return a.harmonic < c.harmonic; });
        bestScore = score;
        bestFam = std::move(fam);
    }
    return bestFam;
}


// The family's common phase wander psi (radians at the fundamental, one value per 0.25 s block). Mains frequency creeps
// by a few hundredths of a hertz over a song, and every harmonic h then turns by exactly h x psi: measured on the lines
// that are clear enough to follow (short 2 s fits), averaged over them (weighted by their SNR and h), then smoothed.
// How much smoothing (or no correction at all, for a hum that holds its frequency) is chosen by cross-validation: the
// setting whose correction, built WITHOUT a block and its neighbours, best predicts that block on every line.
std::vector<double> familyPhase(const std::vector<Baseband>& bb, const std::vector<int>& hs) {
    constexpr std::size_t B = 25;
    std::size_t nb = static_cast<std::size_t>(-1);
    for (const auto& b : bb) nb = std::min(nb, b.z.size() / B);
    std::vector<double> psi(nb == static_cast<std::size_t>(-1) ? 0 : nb, 0.0);
    if (psi.size() < 24) return psi;
    const std::size_t nl = bb.size();
    std::vector<std::vector<std::complex<double>>> Z(nl, std::vector<std::complex<double>>(nb, 0.0));
    std::vector<std::vector<double>> W(nl, std::vector<double>(nb, 0.0));
    std::vector<double> kappa(nl, 0.0), num(nb, 0.0), den(nb, 0.0);
    for (std::size_t l = 0; l < nl; ++l) {
        const auto w = lineWeights(bb[l].z, nullptr);
        for (std::size_t k = 0; k < nb; ++k) {
            std::complex<double> sum = 0.0;
            for (std::size_t i = k * B; i < (k + 1) * B; ++i) { sum += w[i] * bb[l].z[i]; W[l][k] += w[i]; }
            Z[l][k] = W[l][k] > 0.0 ? sum / W[l][k] : std::complex<double>(0.0);
        }
        std::vector<double> ratio;
        for (std::size_t k = 0; k + 2 < nb; ++k)
            if (W[l][k] > 0.0 && W[l][k + 2] > 0.0) ratio.push_back(std::norm(Z[l][k + 2] - Z[l][k]) / (1.0 / W[l][k] + 1.0 / W[l][k + 2]));
        if (ratio.size() < 4) continue;
        kappa[l] = std::max(percentile(ratio, 0.5) / std::numbers::ln2, 1e-300);
        // short fit (Gaussian, sigma 2 s) and its SNR per block
        std::vector<std::complex<double>> e(nb, 0.0);
        std::vector<double> z2(nb, 0.0);
        for (std::size_t k = 0; k < nb; ++k) {
            std::complex<double> sum = 0.0;
            double S = 0.0, S2 = 0.0;
            for (std::size_t j = k > 24 ? k - 24 : 0; j < std::min(nb, k + 25); ++j) {
                const double d = static_cast<double>(j) - static_cast<double>(k);
                const double g = std::exp(-0.5 * d * d / 64.0) * W[l][j];
                sum += g * Z[l][j];
                S += g;
                S2 += g * g / std::max(W[l][j], 1e-300);
            }
            if (S > 0.0) { e[k] = sum / S; z2[k] = std::norm(e[k]) / (kappa[l] * S2 / (S * S)); }
        }
        if (percentile(z2, 0.5) < 9.0) continue; // too faint to follow its phase
        std::vector<double> th(nb, 0.0);
        double prev = std::arg(e[0]), acc = 0.0, qsum = 0.0;
        for (std::size_t k = 0; k < nb; ++k) {
            double a = std::arg(e[k]);
            while (a - prev > std::numbers::pi) a -= 2.0 * std::numbers::pi;
            while (a - prev < -std::numbers::pi) a += 2.0 * std::numbers::pi;
            th[k] = prev = a;
            const double q = std::min(z2[k], 100.0);
            acc += q * a;
            qsum += q;
        }
        const double mean = qsum > 0.0 ? acc / qsum : 0.0;
        const double h = hs[l];
        for (std::size_t k = 0; k < nb; ++k) {
            const double q = std::min(z2[k], 100.0);
            num[k] += q * h * (th[k] - mean);
            den[k] += q * h * h;
        }
    }
    std::vector<double> raw(nb, 0.0);
    bool any = false;
    for (std::size_t k = 0; k < nb; ++k)
        if (den[k] > 0.0) { raw[k] = num[k] / den[k]; any = true; }
    if (!any) return psi;
    auto smooth = [&](double sigma, std::size_t k, bool leaveOut) {
        double sum = 0.0, S = 0.0;
        const auto R = static_cast<std::size_t>(3.0 * sigma) + 1;
        for (std::size_t j = k > R ? k - R : 0; j < std::min(nb, k + R + 1); ++j) {
            if (leaveOut && (j > k ? j - k : k - j) <= 4) continue;
            const double d = static_cast<double>(j) - static_cast<double>(k);
            const double g = std::exp(-0.5 * d * d / (sigma * sigma)) * den[j];
            sum += g * raw[j];
            S += g;
        }
        return S > 0.0 ? sum / S : 0.0;
    };
    // out-of-sample score of one smoothing width (0 = no correction)
    auto score = [&](double sigma) {
        std::vector<double> ps(nb, 0.0);
        if (sigma > 0.0)
            for (std::size_t k = 0; k < nb; ++k) ps[k] = smooth(sigma, k, true);
        double total = 0.0;
        for (std::size_t l = 0; l < nl; ++l) {
            if (!(kappa[l] > 0.0)) continue;
            std::vector<std::complex<double>> Zw(nb);
            for (std::size_t k = 0; k < nb; ++k) Zw[k] = Z[l][k] * std::polar(1.0, -hs[l] * ps[k]);
            double best = 1e300;
            for (double sa : {0.0, 48.0}) { // the line's own fit: one value, or a 12 s kernel
                double cv = 0.0;
                for (std::size_t k = 0; k < nb; ++k) {
                    if (!(W[l][k] > 0.0)) continue;
                    std::complex<double> sum = 0.0;
                    double S = 0.0;
                    for (std::size_t j = 0; j < nb; ++j) {
                        if ((j > k ? j - k : k - j) <= 4) continue;
                        const double d = static_cast<double>(j) - static_cast<double>(k);
                        if (sa > 0.0 && std::fabs(d) > 3.0 * sa) continue;
                        const double g = (sa > 0.0 ? std::exp(-0.5 * d * d / (sa * sa)) : 1.0) * W[l][j];
                        sum += g * Zw[j];
                        S += g;
                    }
                    cv += W[l][k] * std::norm(Zw[k] - (S > 0.0 ? sum / S : std::complex<double>(0.0)));
                }
                best = std::min(best, cv);
            }
            total += best / kappa[l];
        }
        return total;
    };
    const double cand[] = {0.0, 48.0, 20.0, 8.0};
    double sc[4], bestSc = 1e300;
    for (int q = 0; q < 4; ++q) { sc[q] = score(cand[q]); bestSc = std::min(bestSc, sc[q]); }
    double chosen = 0.0;
    for (int q = 0; q < 4; ++q)
        if (sc[q] <= 1.01 * bestSc) { chosen = cand[q]; break; }
    if (chosen > 0.0)
        for (std::size_t k = 0; k < nb; ++k) psi[k] = smooth(chosen, k, false);
    return psi;
}
} // namespace

HumAnalysis analyzeHum(const std::vector<double>& x, double sr, const HumConfig& cfg) {
    HumAnalysis out;
    // the longest window (up to fftSize) that still gives at least 4 of them: a steady tone is a sharp line there,
    // while music, which changes note, spreads
    std::size_t n = cfg.fftSize;
    while (n > cfg.minFftSize && x.size() < 6 * n) n /= 2;
    const std::size_t hop = n / 2, bins = n / 2 + 1;
    if (x.size() < 2 * n) return out;
    const double binHz = sr / static_cast<double>(n);
    out.fftSize = n;
    const auto w = stft::hannPeriodic(n);
    double wsum = 0.0;
    for (double v : w) wsum += v;
    const std::size_t F = stft::frameCount(x.size(), n, hop);
    // only frames that lie entirely inside the signal (edge frames see the zero padding)
    std::vector<unsigned char> inside(F, 0);
    for (std::size_t f = 0; f < F; ++f) {
        const auto start = static_cast<std::ptrdiff_t>(f * hop) - static_cast<std::ptrdiff_t>(n - hop);
        inside[f] = (start >= 0 && start + static_cast<std::ptrdiff_t>(n) <= static_cast<std::ptrdiff_t>(x.size())) ? 1 : 0;
    }
    const auto kMin = std::max<std::size_t>(3, static_cast<std::size_t>(std::ceil(cfg.minHz / binHz)));
    const auto kMax = std::min(bins - 3, static_cast<std::size_t>(std::min(cfg.maxHz, 0.95 * (sr / 2.0)) / binHz));
    const auto H = std::max<std::size_t>(8, static_cast<std::size_t>(std::lround(cfg.floorHalfWidthHz / binHz)));
    const auto ex = std::max<std::size_t>(2, static_cast<std::size_t>(std::lround(cfg.peakHalfWidthHz / binHz)));

    // pass 1: frame energies, and the per-bin dB of every inside frame (float, for the median spectrum)
    std::vector<double> energy(F, 0.0);
    std::vector<std::vector<float>> spec(F);
    const stft::FrameSource source(x, n, hop);
    par::forEach(source.frames(), [&](std::size_t f) { // every frame on its own
        if (!inside[f]) return;
        std::vector<std::complex<double>> X;
        source.load(f, X);
        double e = 0.0;
        spec[f].resize(bins);
        for (std::size_t k = 0; k < bins; ++k) {
            const double p = std::norm(X[k]);
            e += p;
            spec[f][k] = static_cast<float>(10.0 * std::log10(p + 1e-300));
        }
        energy[f] = e;
    });
    double emax = 0.0;
    for (std::size_t f = 0; f < F; ++f) emax = std::max(emax, energy[f]);
    if (!(emax > 0.0)) return out;
    std::vector<std::size_t> live;
    for (std::size_t f = 0; f < F; ++f)
        if (inside[f] && energy[f] > 1e-8 * emax) live.push_back(f);
    if (live.size() < 6) return out;
    std::vector<double> le;
    for (auto f : live) le.push_back(energy[f]);
    const double quietCut = percentile(le, 0.25);

    // per-frame peak list: presence counts and interpolated frequencies
    std::vector<double> near(bins, 0.0), nearQuiet(bins, 0.0);
    std::size_t nQuiet = 0;
    std::vector<double> db(bins), scratch;
    struct Marks { std::vector<double> db, scratch; std::vector<unsigned char> mark; };
    par::inOrder<Marks>(live.size(), [&](std::size_t at, Marks& o) {
        const auto& d = spec[live[at]];
        o.db.assign(d.begin(), d.end());
        o.mark.assign(bins, 0);
        for (std::size_t k = kMin; k <= kMax; ++k) {
            if (o.db[k] < o.db[k - 1] || o.db[k] < o.db[k + 1]) continue;
            if (o.db[k] - neighbourMedian(o.db, k, H, ex, o.scratch) < cfg.peakDb) continue;
            o.mark[k - 1] = o.mark[k] = o.mark[k + 1] = 1;
        }
    }, [&](std::size_t at, const Marks& o) {
        const bool quiet = energy[live[at]] <= quietCut;
        nQuiet += quiet ? 1 : 0;
        for (std::size_t k = kMin - 1; k <= kMax + 1; ++k)
            if (o.mark[k]) { near[k] += 1.0; nearQuiet[k] += quiet ? 1.0 : 0.0; }
    });
    const double nl = static_cast<double>(live.size()), nq = static_cast<double>(std::max<std::size_t>(nQuiet, 1));

    // per-candidate statistics: frequency wander and level spread over the frames where it is a peak / all frames
    auto measure = [&](std::size_t k, Tone& t, double& levelSpreadDb) {
        std::vector<double> fr, lv, mask;
        double asum = 0.0;
        // the music around the tone: 1/3 octave centred on it, without the tone's own bins
        const double fk = static_cast<double>(k) * binHz;
        const auto b0 = std::max<std::size_t>(1, static_cast<std::size_t>(fk * std::pow(2.0, -1.0 / 6.0) / binHz));
        const auto b1 = std::min(bins - 1, static_cast<std::size_t>(fk * std::pow(2.0, 1.0 / 6.0) / binHz) + 1);
        for (auto f : live) {
            const auto& d = spec[f];
            std::size_t m = k;
            for (std::size_t j = k - 1; j <= k + 1; ++j) if (d[j] > d[m]) m = j;
            lv.push_back(d[m]);
            double band = 0.0;
            for (std::size_t j = b0; j <= b1; ++j)
                if (j + ex < k || j > k + ex) band += std::pow(10.0, d[j] / 10.0);
            mask.push_back(d[m] + 10.0 * std::log10(1.5) - 10.0 * std::log10(band + 1e-300));
            if (d[m] < d[m - 1] || d[m] < d[m + 1]) continue;
            const double a = d[m - 1], b = d[m], c = d[m + 1];
            const double den = a - 2.0 * b + c;
            const double dd = den != 0.0 ? std::clamp(0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
            fr.push_back((static_cast<double>(m) + dd) * binHz);
            asum += std::pow(10.0, b / 20.0);
        }
        if (fr.size() < 3) return false;
        const double med = percentile(fr, 0.5);
        t.freqHz = med;
        t.wanderHz = (percentile(fr, 0.75) - percentile(fr, 0.25)) / 1.349; // robust standard deviation
        const double amp = 2.0 * (asum / static_cast<double>(fr.size())) / wsum;
        t.levelDbfs = 20.0 * std::log10(std::max(amp / std::sqrt(2.0), 1e-15));
        levelSpreadDb = percentile(lv, 0.5) - percentile(lv, 0.10);
        t.toneToBandDb = percentile(mask, 0.75); // in the quieter windows, where it is easiest to hear
        return true;
    };

    // isolation: a hum line stands alone; a repeating loop or a re-struck note pattern makes a comb of lines.
    // Median over windows of the number of other lines within +-isolationHz of bin k.
    const auto iso = std::max<std::size_t>(ex + 2, static_cast<std::size_t>(std::lround(cfg.isolationHz / binHz)));
    auto neighbourLines = [&](std::size_t k) {
        std::vector<double> counts;
        for (auto f : live) {
            const auto& d = spec[f];
            const std::size_t lo = k > iso + 1 ? k - iso : 1, hi = std::min(bins - 2, k + iso);
            for (std::size_t j = (lo > H ? lo - H : 0); j <= std::min(bins - 1, hi + H); ++j) db[j] = d[j];
            std::size_t c = 0;
            for (std::size_t j = lo; j <= hi; ++j) {
                if (j + ex >= k && j <= k + ex) continue;
                if (db[j] < db[j - 1] || db[j] < db[j + 1]) continue;
                if (db[j] - neighbourMedian(db, j, H, ex, scratch) >= cfg.neighbourLineDb) ++c;
            }
            counts.push_back(static_cast<double>(c));
        }
        return percentile(counts, 0.5);
    };

    // strict tones: present nearly always, also in the quietest quarter, fixed frequency, steady level
    for (std::size_t k = kMin; k <= kMax; ++k) {
        if (near[k] < near[k - 1] || near[k] < near[k + 1] || near[k] == near[k - 1]) continue;
        const double pres = near[k] / nl, qp = nearQuiet[k] / nq;
        if (pres < cfg.presence || qp < cfg.quietPresence) continue;
        Tone t;
        double spread = 0.0;
        if (!measure(k, t, spread)) continue;
        t.presence = pres;
        t.quietPresence = qp;
        // the per-window peak frequency is pulled about by music in the neighbouring bins (a bass note 2 Hz away), so a
        // line that wanders up to twice the limit still counts when its phase step (the precise test) is very steady
        if (t.wanderHz >= 2.0 * cfg.maxWanderHz || spread >= cfg.maxLevelSpreadDb) continue;
        t.neighbourLines = neighbourLines(k);
        if (t.neighbourLines > cfg.maxNeighbourLines) continue;
        t.steadiness = phaseSteadiness(x, sr, t.freqHz, cfg);
        if (t.steadiness < (t.wanderHz < cfg.maxWanderHz ? cfg.minSteadiness : cfg.memberSteadiness)) continue;
        if (steadyCombNeighbour(x, sr, t.freqHz, cfg, cfg.combStandDb)) continue;
        bool dup = false;
        for (const auto& u : out.tones) dup |= std::fabs(u.freqHz - t.freqHz) < 2.5 * binHz;
        if (!dup) out.tones.push_back(t);
    }

    // hum family: a 40-70 Hz fundamental explaining at least two strict tones
    int best = 0;
    double bestF0 = 0.0;
    for (const auto& t : out.tones)
        for (int k = 1; k <= 12; ++k) {
            const double f0 = t.freqHz / k;
            if (f0 < 40.0 || f0 > 70.0) continue;
            int hits = 0;
            for (const auto& u : out.tones) {
                const double m = std::round(u.freqHz / f0);
                hits += (m >= 1.0 && m <= cfg.maxHarmonic && std::fabs(u.freqHz - m * f0) < cfg.harmonicTolHz) ? 1 : 0;
            }
            if (hits > best || (hits == best && f0 > bestF0)) { best = hits; bestF0 = f0; }
        }
    // every other harmonic of a family is tested for phase steadiness at exactly h x f0 (no line needed: a harmonic
    // the music covers in most windows can still keep its steady phase step). Returns how many were added.
    auto addMembers = [&](double f0, double familyTopDb, double maxAboveDb, double minSteady) {
        int added = 0;
        for (int h = 1; h <= cfg.maxHarmonic; ++h) {
            const double fh = h * f0;
            if (fh > std::min(cfg.maxHz, 0.95 * sr / 2.0)) break;
            bool have = false;
            for (const auto& t : out.tones) have |= std::fabs(t.freqHz - fh) < cfg.harmonicTolHz;
            if (have) continue;
            const auto k = static_cast<std::size_t>(std::llround(fh / binHz));
            if (k < kMin || k > kMax) continue;
            const double nbl = neighbourLines(k);
            if (nbl > cfg.maxNeighbourLines) continue;
            const double st = phaseSteadiness(x, sr, fh, cfg);
            if (st < minSteady) continue;
            // a member may sit on a repeating part's comb (60 Hz hum over a kick on every beat), but it must still
            // stand clear of the teeth either side of it
            if (steadyCombNeighbour(x, sr, fh, cfg, cfg.memberCombStandDb)) continue;
            Tone t;
            double spread = 0.0;
            // where it does show as a line, it must hold its frequency like hum (a harmonic drifts h times as far, up
            // to 3 x the tone limit), and it may not be much louder than the family's own strongest line
            if (measure(k, t, spread)) {
                if (std::fabs(t.freqHz - fh) >= cfg.memberFreqTolHz) continue;
                // (music in the neighbouring bins pulls the peak about: twice the limit when the phase is very steady)
                const double wanderLimit = std::min(cfg.maxWanderHz * h, 3.0 * cfg.maxWanderHz) * (st >= minSteady ? 2.0 : 1.0);
                if (t.wanderHz >= wanderLimit) continue;
                if (spread >= cfg.maxLevelSpreadDb) continue;
                if (t.levelDbfs > familyTopDb + maxAboveDb) continue;
            }
            t.freqHz = fh;
            t.steadiness = st;
            t.neighbourLines = nbl;
            t.presence = (k >= 1 && k < bins) ? near[k] / nl : 0.0;
            t.quietPresence = (k >= 1 && k < bins) ? nearQuiet[k] / nq : 0.0;
            out.tones.push_back(t);
            ++added;
        }
        return added;
    };
    auto inFamily = [&](const Tone& t, double f0) {
        const double m = std::round(t.freqHz / f0);
        return m >= 1.0 && m <= cfg.maxHarmonic && std::fabs(t.freqHz - m * f0) < cfg.harmonicTolHz;
    };
    if (best >= 2) {
        // refine f0 from the members (least squares through the origin)
        double num = 0.0, den = 0.0;
        for (const auto& t : out.tones)
            if (inFamily(t, bestF0)) {
                const double m = std::round(t.freqHz / bestF0);
                num += m * t.freqHz;
                den += m * m;
            }
        out.familyF0 = num / den;
        double familyTopDb = -300.0;
        for (const auto& t : out.tones)
            if (inFamily(t, out.familyF0)) familyTopDb = std::max(familyTopDb, t.levelDbfs);
        // two or more strict lines on exact mains harmonics prove the family: a remaining member under loud music (the
        // fundamental under a bass line) keeps a disturbed but still clearly steady phase
        const bool mainsFamily = std::fabs(out.familyF0 - 50.0) < cfg.mainsSeedTolHz || std::fabs(out.familyF0 - 60.0) < cfg.mainsSeedTolHz;
        addMembers(out.familyF0, familyTopDb, mainsFamily ? cfg.mainsMemberMaxAboveDb : cfg.memberMaxAboveDb, mainsFamily ? cfg.provenMemberSteadiness : cfg.memberSteadiness);
    } else {
        // Mains seed: one strict tone exactly on a harmonic of 50 or 60 Hz (mains holds its frequency to a few
        // hundredths of a hertz) is enough to test that mains family, which then needs at least one more member that
        // passes the member tests. Under a loud bass or kick the other hum lines are often only visible that way.
        for (const auto& seed : std::vector<Tone>(out.tones)) {
            double f0 = 0.0;
            for (const double mains : {50.0, 60.0}) {
                const double m = std::round(seed.freqHz / mains);
                if (m >= 1.0 && m <= cfg.maxHarmonic && std::fabs(seed.freqHz - m * mains) < cfg.mainsSeedTolHz) f0 = seed.freqHz / m;
            }
            if (f0 <= 0.0) continue;
            const std::size_t before = out.tones.size();
            if (addMembers(f0, seed.levelDbfs, cfg.mainsMemberMaxAboveDb, cfg.memberSteadiness) >= 1) {
                // the family is now proven: give the rest of its members the proven-family test
                const double top = std::max(seed.levelDbfs, out.tones.back().levelDbfs);
                addMembers(f0, top, cfg.mainsMemberMaxAboveDb, cfg.provenMemberSteadiness);
                out.familyF0 = f0;
                break;
            }
            out.tones.resize(before);
        }
    }
    // Repair list: the coherent, noise-weighted mains test finds members the window-by-window line test cannot see (the
    // fundamental under a bass line, light hum under a full mix). When it proves a 50 / 60 Hz family, that family is
    // the hum family; its members join the list.
    if (const MainsFamily fam = findMainsFamily(x, sr, cfg); fam.f0 > 0.0) {
        out.familyF0 = fam.f0;
        out.familyLocked = true;
        for (auto& t : out.tones) t.harmonic = 0;
        for (const auto& m : fam.members) {
            Tone* have = nullptr;
            for (auto& t : out.tones)
                if (std::fabs(t.freqHz - m.freqHz) < cfg.harmonicTolHz) have = &t;
            if (!have) {
                Tone t;
                t.presence = t.quietPresence = 1.0;
                t.steadiness = 1.0;
                out.tones.push_back(t);
                have = &out.tones.back();
            }
            have->freqHz = m.freqHz;
            have->levelDbfs = 20.0 * std::log10(std::max(m.amplitude / std::sqrt(2.0), 1e-15));
            have->harmonic = m.harmonic;
        }
    }
    if (out.familyF0 > 0.0)
        for (auto& t : out.tones)
            if (inFamily(t, out.familyF0)) t.harmonic = static_cast<int>(std::round(t.freqHz / out.familyF0));
    std::sort(out.tones.begin(), out.tones.end(), [](const Tone& a, const Tone& b) { return a.freqHz < b.freqHz; });
    return out;
}

namespace {
// adds 2 Re(a(t) e^{i (om t + h psi(t))}) to `removed`: a per baseband sample, psi per 0.25 s block (both linearly
// interpolated to the sample)
void addLine(std::vector<double>& removed, const Baseband& b, const std::vector<std::complex<double>>& a, double f, double sr, double h,
             const std::vector<double>* psi) {
    if (a.empty()) return;
    const double om = 2.0 * std::numbers::pi * f / sr;
    const std::complex<double> rot = std::polar(1.0, om);
    std::complex<double> ph = 1.0;
    const double off = static_cast<double>(b.L - 1), inv = 1.0 / static_cast<double>(b.D);
    const std::size_t last = a.size() - 1;
    for (std::size_t i = 0; i < removed.size(); ++i) {
        const double u = std::clamp((static_cast<double>(i) - off) * inv, 0.0, static_cast<double>(last));
        const auto m0 = static_cast<std::size_t>(u);
        const std::size_t m1 = std::min(last, m0 + 1);
        const double fr = u - static_cast<double>(m0);
        std::complex<double> amp = (1.0 - fr) * a[m0] + fr * a[m1];
        if (psi && !psi->empty() && amp != std::complex<double>(0.0)) {
            const double v = std::clamp((u - 12.0) / 25.0, 0.0, static_cast<double>(psi->size() - 1));
            const auto k0 = static_cast<std::size_t>(v);
            const std::size_t k1 = std::min(psi->size() - 1, k0 + 1);
            amp *= std::polar(1.0, h * ((1.0 - (v - static_cast<double>(k0))) * (*psi)[k0] + (v - static_cast<double>(k0)) * (*psi)[k1]));
        }
        removed[i] += 2.0 * (amp * ph).real();
        ph *= rot;
        if ((i & 1023) == 1023) ph /= std::abs(ph);
    }
}
} // namespace

std::vector<double> subtractTracked(const std::vector<double>& x, double sr, const std::vector<double>& freqsIn, const HumConfig& cfg,
                                    std::vector<double>* removedOut, bool refine) {
    std::vector<double> removed(x.size(), 0.0);
    for (double f : freqsIn) {
        if (!(f > 0.0) || f >= 0.5 * sr) continue;
        // the line's own frequency, to a few thousandths of a hertz, from the weighted long-term spectrum
        if (refine) {
            const Baseband b0 = toBaseband(x, sr, f);
            if (b0.z.empty()) continue;
            const LineStat st = lineStat(b0, lineWeights(b0.z, nullptr), 0.0, cfg.searchHz);
            if (st.prominenceDb >= cfg.mainsMemberDb) f += st.offsetHz;
        }
        const Baseband b = toBaseband(x, sr, f);
        if (b.z.empty()) continue;
        addLine(removed, b, trackLine(b, cfg.trackMinZ2), f, sr, 1.0, nullptr);
    }
    std::vector<double> res(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) res[i] = x[i] - removed[i];
    if (removedOut) *removedOut = std::move(removed);
    return res;
}

std::vector<double> subtractFamily(const std::vector<double>& x, double sr, double f0, const std::vector<int>& harmonicsIn, const HumConfig& cfg,
                                   std::vector<double>* removedOut) {
    std::vector<double> removed(x.size(), 0.0);
    std::vector<int> hs;
    std::vector<Baseband> bb;
    for (int h : harmonicsIn) {
        if (h < 1 || !(f0 > 0.0) || h * f0 >= 0.5 * sr || std::find(hs.begin(), hs.end(), h) != hs.end()) continue;
        Baseband b = toBaseband(x, sr, h * f0);
        if (b.z.empty()) continue;
        hs.push_back(h);
        bb.push_back(std::move(b));
    }
    if (!hs.empty()) {
        const std::vector<double> psi = familyPhase(bb, hs);
        // take the common phase wander out, fit all the lines together (one set of drop-out points), put it back
        for (std::size_t l = 0; l < hs.size(); ++l)
            for (std::size_t m = 0; m < bb[l].z.size() && !psi.empty(); ++m) {
                const double v = std::clamp((static_cast<double>(m) - 12.0) / 25.0, 0.0, static_cast<double>(psi.size() - 1));
                const auto k0 = static_cast<std::size_t>(v);
                const std::size_t k1 = std::min(psi.size() - 1, k0 + 1);
                bb[l].z[m] *= std::polar(1.0, -hs[l] * ((1.0 - (v - static_cast<double>(k0))) * psi[k0] + (v - static_cast<double>(k0)) * psi[k1]));
            }
        std::vector<const Baseband*> ptrs;
        for (const auto& b : bb) ptrs.push_back(&b);
        std::vector<double> zMin;
        for (int h : hs) zMin.push_back(h <= 3 ? cfg.trackMemberZ2 : cfg.trackMinZ2);
        const auto amp = trackLines(ptrs, zMin);
        for (std::size_t l = 0; l < hs.size(); ++l) addLine(removed, bb[l], amp[l], hs[l] * f0, sr, hs[l], &psi);
    }
    std::vector<double> res(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) res[i] = x[i] - removed[i];
    if (removedOut) *removedOut = std::move(removed);
    return res;
}

namespace {
// Hann-weighted DTFT of x over [s, s+W) at angular frequency om (absolute sample index as the phase reference).
std::complex<double> dtft(const std::vector<double>& x, const std::vector<double>& w, std::ptrdiff_t s, double om) {
    std::complex<double> acc = 0.0;
    const std::complex<double> rot = std::polar(1.0, -om);
    std::complex<double> ph = std::polar(1.0, -om * static_cast<double>(s));
    const auto len = static_cast<std::ptrdiff_t>(x.size());
    for (std::size_t i = 0; i < w.size(); ++i) {
        const std::ptrdiff_t j = s + static_cast<std::ptrdiff_t>(i);
        if (j >= 0 && j < len) acc += w[i] * x[static_cast<std::size_t>(j)] * ph;
        ph *= rot;
        if ((i & 1023) == 1023) ph /= std::abs(ph);
    }
    return acc;
}
} // namespace

std::vector<double> subtractLocked(const std::vector<double>& x, double sr, double f1, const std::vector<int>& harmonicsIn,
                                   const HumConfig& cfg, std::vector<double>* removedOut, bool search) {
    std::vector<double> removed(x.size(), 0.0);
    std::vector<int> harmonics;
    for (int h : harmonicsIn)
        if (h >= 1 && h * f1 < 0.5 * sr && std::find(harmonics.begin(), harmonics.end(), h) == harmonics.end()) harmonics.push_back(h);
    std::sort(harmonics.begin(), harmonics.end());
    if (!x.empty() && !harmonics.empty() && f1 > 0.0) {
        const auto W = static_cast<std::size_t>(std::max(256.0, std::round(cfg.fitSec * sr / 2.0) * 2.0));
        const std::size_t hop = W / 2;
        const auto w = stft::hannPeriodic(W);
        const auto len = static_cast<std::ptrdiff_t>(x.size());
        const double twoPi = 2.0 * std::numbers::pi;
        const std::size_t nRef = std::min<std::size_t>(3, harmonics.size()); // lowest members steer the frequency
        std::vector<double> wc(W);
        for (std::ptrdiff_t s = -static_cast<std::ptrdiff_t>(hop); s < len; s += static_cast<std::ptrdiff_t>(hop)) {
            double fw = f1;
            if (search && cfg.searchHz > 0.0) {
                // this window's fundamental: golden-section maximum of the summed member magnitudes within +-searchHz
                auto score = [&](double f) {
                    double v = 0.0;
                    for (std::size_t r = 0; r < nRef; ++r) v += std::abs(dtft(x, w, s, twoPi * harmonics[r] * f / sr));
                    return v;
                };
                double lo = f1 - cfg.searchHz, hi = f1 + cfg.searchHz;
                const double g = 0.5 * (std::sqrt(5.0) - 1.0);
                double a = hi - g * (hi - lo), b = lo + g * (hi - lo);
                double fa = score(a), fb = score(b);
                for (int it = 0; it < 12; ++it) {
                    if (fa > fb) { hi = b; b = a; fb = fa; a = hi - g * (hi - lo); fa = score(a); }
                    else { lo = a; a = b; fa = fb; b = lo + g * (hi - lo); fb = score(b); }
                }
                fw = 0.5 * (lo + hi);
            }
            // the window's weights, clipped to the signal
            double S = 0.0;
            for (std::size_t i = 0; i < W; ++i) {
                const std::ptrdiff_t j = s + static_cast<std::ptrdiff_t>(i);
                wc[i] = (j >= 0 && j < len) ? w[i] : 0.0;
                S += wc[i];
            }
            if (S <= 0.0) continue;
            for (int h : harmonics) {
                // weighted least squares x ~ Re(C e^{i om n}): with A = sum w x e^{-i om n}, B = sum w e^{-2 i om n},
                // S = sum w:  C = 2 (A S - B conj(A)) / (S^2 - |B|^2)
                const double om = twoPi * h * fw / sr;
                const std::complex<double> A = dtft(x, wc, s, om);
                std::complex<double> B = 0.0;
                {
                    const std::complex<double> rot = std::polar(1.0, -2.0 * om);
                    std::complex<double> ph = std::polar(1.0, -2.0 * om * static_cast<double>(s));
                    for (std::size_t i = 0; i < W; ++i) {
                        B += wc[i] * ph;
                        ph *= rot;
                        if ((i & 1023) == 1023) ph /= std::abs(ph);
                    }
                }
                const double den = S * S - std::norm(B);
                if (den <= 1e-12 * S * S) continue;
                const std::complex<double> C = 2.0 * (A * S - B * std::conj(A)) / den;
                const std::complex<double> rot = std::polar(1.0, om);
                std::complex<double> ph = std::polar(1.0, om * static_cast<double>(s));
                for (std::size_t i = 0; i < W; ++i) {
                    const std::ptrdiff_t j = s + static_cast<std::ptrdiff_t>(i);
                    if (j >= 0 && j < len) removed[static_cast<std::size_t>(j)] += wc[i] * (C * ph).real();
                    ph *= rot;
                    if ((i & 1023) == 1023) ph /= std::abs(ph);
                }
            }
        }
    }
    std::vector<double> res(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) res[i] = x[i] - removed[i];
    if (removedOut) *removedOut = std::move(removed);
    return res;
}

std::vector<double> subtractTones(const std::vector<double>& x, double sr, const std::vector<double>& freqs, const HumConfig& cfg,
                                  std::vector<double>* removedOut) {
    std::vector<double> res = x, removed(x.size(), 0.0);
    for (double f : freqs) {
        std::vector<double> part;
        res = subtractLocked(res, sr, f, {1}, cfg, &part, false);
        for (std::size_t i = 0; i < x.size(); ++i) removed[i] += part[i];
    }
    if (removedOut) *removedOut = std::move(removed);
    return res;
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "Share of the fitted tones that is subtracted"},
    };
}
} // namespace

HumEngine::HumEngine() : params_(makeSpecs()) {}

EngineCapabilities HumEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.hum";
    c.name = "CounterWave Hum Null";
    c.version = "0.1.0";
    c.algorithm = "Long-window peak persistence and frequency stability for lone steady tones; mains hum by a coherent, "
                  "noise-weighted harmonic line test (50 / 60 Hz families) and a tracked weighted least-squares fit of every "
                  "line's amplitude and phase (steady, drifting or stepping), subtracted; no notch filters";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> HumEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> HumEngine::setParameter(const std::string& id, double v) { return params_.set(id, v); }
std::expected<double, std::string> HumEngine::parameter(const std::string& id) const { return params_.get(id); }
void HumEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string HumEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> HumEngine::deserialize(const std::string& s) { return params_.deserialize(s); }
HumConfig HumEngine::config() const { return configForRate(sampleRate_); }

namespace {
// v1.3.1: length in samples of a sample-exact repetition of the whole song (a DAW loop copied bar for bar), or 0.
// Such a song holds every partial of the loop as a perfectly steady line on a grid of 1/period Hz, which no
// steadiness test can tell from hum; only lines on the mains grid may then be called hum.
std::size_t exactLoopPeriod(const AudioBuffer& in) {
    const std::size_t N = in.frames();
    const double fs = in.sampleRate();
    if (N < static_cast<std::size_t>(2.0 * fs) || in.channels() < 1) return 0;
    std::vector<double> m(N, 0.0);
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = 0; i < N; ++i) m[i] += in.channel(c)[i] / static_cast<double>(in.channels());
    constexpr std::size_t D = 8;
    const std::size_t M = N / D;
    std::size_t n = 4;
    while (n < 2 * M) n *= 2;
    std::vector<std::complex<double>> y(n, 0.0);
    for (std::size_t i = 0; i < M; ++i) {
        double a = 0.0;
        for (std::size_t k = 0; k < D; ++k) a += m[i * D + k];
        y[i] = a / static_cast<double>(D);
    }
    const stft::FftPlan plan(n);
    plan.forward(y);
    for (auto& v : y) v = std::norm(v);
    plan.inverse(y);
    const double r0 = y[0].real();
    if (!(r0 > 0.0)) return 0;
    const auto lmin = static_cast<std::size_t>(0.25 * fs / static_cast<double>(D));
    const std::size_t lmax = M / 2;
    if (lmax <= lmin + 2) return 0;
    // up to three strongest local peaks of the (overlap-normalised) autocorrelation
    std::vector<std::pair<double, std::size_t>> pk;
    for (std::size_t L = lmin + 1; L < lmax; ++L) {
        const double a = y[L].real() / static_cast<double>(M - L), b = y[L - 1].real() / static_cast<double>(M - L + 1),
                     c2 = y[L + 1].real() / static_cast<double>(M - L - 1);
        if (a > b && a >= c2 && a > 0.5 * r0 / static_cast<double>(M)) pk.push_back({a, L});
    }
    std::sort(pk.begin(), pk.end(), [](const auto& u, const auto& v) { return u.first > v.first; });
    if (pk.size() > 3) pk.resize(3);
    double e0 = 0.0;
    for (double v : m) e0 += v * v;
    for (const auto& [score, L] : pk) {
        const std::size_t centre = L * D;
        for (std::size_t P = centre > D ? centre - D : 1; P <= centre + D && P < N / 2; ++P) {
            double e = 0.0, ex = 0.0;
            for (std::size_t i = 0; i + P < N; ++i) {
                const double d = m[i + P] - m[i];
                e += d * d;
                ex += m[i] * m[i];
            }
            if (ex > 1e-3 * e0 && e <= 1e-4 * ex) return P;
        }
    }
    return 0;
}

bool onMainsGrid(double f) {
    for (double mains : {50.0, 60.0}) {
        const double k = std::round(f / mains);
        if (k >= 1.0 && std::fabs(f - k * mains) <= 0.5) return true;
    }
    return false;
}
} // namespace

DetectionResult HumEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.hum";
    const auto cfg = config();
    const std::size_t loopP = exactLoopPeriod(in);
    r.diagnostics["exact_loop_period_s"] = static_cast<double>(loopP) / in.sampleRate();
    std::vector<HumAnalysis> found(static_cast<std::size_t>(in.channels()));
    par::forEach(found.size(), [&](std::size_t c) { found[c] = analyzeHum(in.channel(static_cast<int>(c)), in.sampleRate(), cfg); });
    for (int c = 0; c < in.channels(); ++c) {
        const auto& a = found[static_cast<std::size_t>(c)];
        const std::string ch = std::to_string(c);
        r.diagnostics["steady_tones_ch" + ch] = static_cast<double>(a.tones.size());
        r.diagnostics["hum_family_f0_hz_ch" + ch] = a.familyF0;
        r.diagnostics["hum_family_locked_ch" + ch] = a.familyLocked ? 1.0 : 0.0;
        for (const auto& t : a.tones) {
            DetectedEvent ev;
            ev.channel = c;
            ev.start = 0;
            ev.length = in.channel(c).size();
            ev.kind = t.harmonic > 0 ? "hum" : (t.toneToBandDb < cfg.maskedBelowDb ? "steady-tone-masked" : "steady-tone");
            if (loopP > 0 && !onMainsGrid(t.freqHz)) ev.kind = "loop-line"; // the loop's own partial: reported only
            // v1.3.1 (QA harness): a 19 + 20 kHz test tone stored as 32-bit float carries perfectly steady rounding
            // lines at every 1 kHz near -150 dBFS. Fitting them under the loud tones added -104 dB of new content.
            // A tone that quiet is inaudible on any playback: reported only.
            if (t.levelDbfs < cfg.minToneDbfs) ev.kind = "steady-tone-masked";
            ev.peakScore = t.freqHz;
            ev.confidence = std::min(t.presence, t.quietPresence);
            r.events.push_back(ev);
        }
    }
    return r;
}

std::expected<ProcessReport, std::string> HumEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                             AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    for (int c = 0; c < in.channels(); ++c) {
        // hum family members are removed phase-locked to their fundamental; other steady tones one by one
        const auto it = approved.diagnostics.find("hum_family_f0_hz_ch" + std::to_string(c));
        const double f0 = it != approved.diagnostics.end() ? it->second : 0.0;
        // a family proven by the coherent mains test has its fundamental to a few ten-thousandths of a hertz: its lines
        // are fitted together at exactly h x f0 (sharing one phase wander). A family from the line-by-line test is less
        // exact: each of its lines is re-measured and fitted on its own.
        const auto il = approved.diagnostics.find("hum_family_locked_ch" + std::to_string(c));
        const bool locked = il != approved.diagnostics.end() && il->second > 0.5;
        std::vector<double> harmonics; // the family's lines
        std::vector<double> lone;
        for (const auto& e : approved.events) {
            if (e.channel != c) continue;
            if (e.kind == "hum" && f0 > 0.0) harmonics.push_back(e.peakScore);
            else if (e.kind == "steady-tone" || e.kind == "hum") lone.push_back(e.peakScore);
            else ++rep.eventsSkipped; // "steady-tone-masked": reported only
        }
        if (harmonics.empty() && lone.empty()) continue;
        std::vector<double> removed(in.frames(), 0.0), part;
        auto res = in.channel(c);
        if (!harmonics.empty()) {
            if (locked) {
                std::vector<int> hn;
                for (double f : harmonics) hn.push_back(static_cast<int>(std::lround(f / f0)));
                res = subtractFamily(res, in.sampleRate(), f0, hn, cfg, &part);
            } else {
                res = subtractTracked(res, in.sampleRate(), harmonics, cfg, &part, true);
            }
            for (std::size_t i = 0; i < part.size(); ++i) removed[i] += part[i];
        }
        if (!lone.empty()) {
            (void)subtractTones(res, in.sampleRate(), lone, cfg, &part);
            for (std::size_t i = 0; i < part.size(); ++i) removed[i] += part[i];
        }
        const std::size_t ntones = harmonics.size() + lone.size();
        auto& o = out.channel(c);
        double e = 0.0;
        for (std::size_t i = 0; i < o.size(); ++i) {
            const double v = in.channel(c)[i] - w * removed[i];
            if (v != o[i]) { o[i] = v; ++rep.samplesModified; }
            e += w * w * removed[i] * removed[i];
        }
        rep.eventsRepaired += ntones;
        char buf[160];
        std::snprintf(buf, sizeof buf, "channel %d: %zu tones subtracted, removed RMS %.1f dBFS", c, ntones,
                      o.empty() || e <= 0.0 ? -300.0 : 10.0 * std::log10(e / static_cast<double>(o.size())));
        rep.notes.emplace_back(buf);
    }
    return rep;
}

} // namespace cw::hum
