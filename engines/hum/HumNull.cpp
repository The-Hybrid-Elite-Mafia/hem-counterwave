#include "engines/hum/HumNull.h"

#include "engines/hum/MainsHum.h"

#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <cmath>
#include <complex>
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
};

Baseband toBaseband(const std::vector<double>& x, double sr, double f) {
    Baseband b;
    const auto L = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sr / 25.0)));
    const auto D = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sr / 100.0)));
    if (x.size() < 2 * L + D) return b;
    b.rate = sr / static_cast<double>(D);
    b.boxHz = sr / static_cast<double>(L);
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

bool steadyCombNeighbour(const std::vector<double>& x, double sr, double f, const HumConfig& cfg, double standDb) {
    // A repeating part (a looped kick, an 808 on every beat, a pasted bar) is periodic, so its energy sits on a comb of
    // teeth every 1/period Hz, and every tooth keeps a steady phase just like hum does. What sets hum apart is that it
    // is one line: it has no evenly spaced steady teeth of about its own level around it. Hum that sits ON a comb
    // (60 Hz hum over a kick on every beat) still stands well above the two teeth either side of it.
    // The neighbourhood +-isolationHz is probed every half resolution bin (on a 100 Hz baseband copy, so the probes
    // are cheap); steady local maxima outside the line's own main lobe are the teeth.
    const double sec = probeSeconds(x.size(), sr, cfg);
    if (!(sec > 0.0)) return false;
    const Baseband b = toBaseband(x, sr, f);
    if (b.z.empty()) return false;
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
    for (const auto& u : upper)
        for (const auto& l : lower)
            if (std::fabs(u.offsetHz + l.offsetHz) <= tol) return true;
    for (const auto* side : {&lower, &upper})
        for (const auto& a : *side)
            for (const auto& c : *side)
                if (std::fabs(c.offsetHz - 2.0 * a.offsetHz) <= tol) return true;
    return false;
}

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
    stft::forEachFrame(x, n, hop, [&](std::size_t f, const std::vector<std::complex<double>>& X) {
        if (!inside[f]) return;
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
    std::vector<unsigned char> mark(bins, 0);
    for (auto f : live) {
        const bool quiet = energy[f] <= quietCut;
        nQuiet += quiet ? 1 : 0;
        for (std::size_t k = 0; k < bins; ++k) db[k] = spec[f][k];
        std::fill(mark.begin(), mark.end(), 0);
        for (std::size_t k = kMin; k <= kMax; ++k) {
            if (db[k] < db[k - 1] || db[k] < db[k + 1]) continue;
            if (db[k] - neighbourMedian(db, k, H, ex, scratch) < cfg.peakDb) continue;
            mark[k - 1] = mark[k] = mark[k + 1] = 1;
        }
        for (std::size_t k = kMin - 1; k <= kMax + 1; ++k)
            if (mark[k]) { near[k] += 1.0; nearQuiet[k] += quiet ? 1.0 : 0.0; }
    }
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
    if (out.familyF0 > 0.0)
        for (auto& t : out.tones)
            if (inFamily(t, out.familyF0)) t.harmonic = static_cast<int>(std::round(t.freqHz / out.familyF0));
    std::sort(out.tones.begin(), out.tones.end(), [](const Tone& a, const Tone& b) { return a.freqHz < b.freqHz; });
    return out;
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

double longestAbsenceSec(const std::vector<double>& x, double sr, double f1, const std::vector<int>& harmonics, const HumConfig& cfg) {
    if (harmonics.empty()) return 0.0;
    std::vector<double> fitted;
    (void)subtractLocked(x, sr, f1, harmonics, cfg, &fitted, harmonics.size() > 1);
    std::vector<double> left; // mean over the members of (power there) / (power the removal would take), each at most 1
    double rate = 0.0;
    std::size_t used = 0;
    for (int h : harmonics) {
        const Baseband have = toBaseband(x, sr, h * f1), take = toBaseband(fitted, sr, h * f1);
        if (have.z.empty() || have.z.size() != take.z.size()) continue;
        rate = have.rate;
        left.resize(have.z.size(), 0.0);
        for (std::size_t i = 0; i < left.size(); ++i) left[i] += std::min(1.0, std::norm(have.z[i]) / std::max(std::norm(take.z[i]), 1e-300));
        ++used;
    }
    if (used == 0) return 0.0;
    std::size_t run = 0, longest = 0;
    for (double v : left) {
        run = v < cfg.absentShare * static_cast<double>(used) ? run + 1 : 0;
        longest = std::max(longest, run);
    }
    return static_cast<double>(longest) / rate;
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
    c.version = "0.2.0";
    c.algorithm = "Long-window peak persistence (incl. the quietest quarter) and frequency stability over the whole song; "
                  "hum family grouping; time-varying sinusoidal subtraction (golden-section frequency, weighted LS fit, "
                  "Hann overlap-add)";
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
    for (int c = 0; c < in.channels(); ++c) {
        const auto a = analyzeHum(in.channel(c), in.sampleRate(), cfg);
        const std::string ch = std::to_string(c);
        r.diagnostics["steady_tones_ch" + ch] = static_cast<double>(a.tones.size());
        // Songs of 10 s and more: the 50 and 60 Hz families are judged by MainsHum.h (mains hum drifts, a bass note rests,
        // restarts or is exact to the sample clock). Only a family proven to be hum is removed; a note, an exact tone and
        // anything it cannot be sure about are reported and left alone.
        const bool longEnough = static_cast<double>(in.frames()) >= kMainsMinSec * in.sampleRate();
        const std::vector<MainsFamily> mains = longEnough ? findMainsHum(in.channel(c), in.sampleRate()) : std::vector<MainsFamily>{};
        double familyF0 = a.familyF0;
        bool mainsHum = false;
        for (const auto& fam : mains) {
            if (fam.verdict == MainsVerdict::None) continue;
            const std::string id = "hum_mains_" + std::to_string(static_cast<int>(fam.nominal));
            r.diagnostics[id + "_verdict_ch" + ch] = static_cast<double>(static_cast<int>(fam.verdict)); // 1 hum, 2 note, 3 exact, 4 unsure
            r.diagnostics[id + "_f0_hz_ch" + ch] = fam.f0;
            r.diagnostics[id + "_drift_rad_ch" + ch] = fam.driftRad;
            r.diagnostics[id + "_noise_rad_ch" + ch] = fam.noiseRad;
            r.diagnostics[id + "_sounding_s_ch" + ch] = fam.onSec;
            const bool hum = fam.verdict == MainsVerdict::Hum;
            if (hum && !mainsHum) familyF0 = fam.f0;
            mainsHum |= hum;
            for (int h : hum ? fam.removed() : fam.lines) {
                DetectedEvent ev;
                ev.channel = c;
                ev.start = 0;
                ev.length = in.channel(c).size();
                ev.kind = hum ? "hum" : fam.verdict == MainsVerdict::Unsure ? "hum-suspected" : "held-note";
                ev.peakScore = fam.f0 * h;
                const auto at = std::find(fam.lines.begin(), fam.lines.end(), h);
                const double snr = at != fam.lines.end() ? fam.lineSnr[static_cast<std::size_t>(at - fam.lines.begin())] : 5.0;
                ev.confidence = snr / (snr + 5.0);
                r.events.push_back(ev);
            }
        }
        r.diagnostics["hum_family_f0_hz_ch" + ch] = familyF0;
        r.diagnostics["hum_steady_ch" + ch] = mainsHum ? 1.0 : 0.0;
        std::vector<int> members;
        for (const auto& t : a.tones)
            if (t.harmonic > 0 && t.levelDbfs >= cfg.minToneDbfs) members.push_back(t.harmonic);
        const double gone = !longEnough && a.familyF0 > 0.0 ? longestAbsenceSec(in.channel(c), in.sampleRate(), a.familyF0, members, cfg) : 0.0;
        const bool familyIsNote = gone >= (members.size() > 1 ? cfg.absentFamilySec : cfg.absentLoneSec);
        if (!longEnough && a.familyF0 > 0.0) r.diagnostics["hum_family_longest_gap_s_ch" + ch] = gone;
        for (const auto& t : a.tones) {
            // A tone on a judged family's grid: already listed with it, or, beside a note or an exact tone, its own
            // harmonic that only the long windows show. Those are never taken one by one.
            bool listed = false;
            const char* familyKind = nullptr;
            for (const auto& fam : mains) {
                if (fam.verdict == MainsVerdict::None) continue;
                const double h = std::round(t.freqHz / fam.f0);
                if (h < 1.0 || std::fabs(t.freqHz - h * fam.f0) >= cfg.harmonicTolHz) continue;
                const auto own = fam.verdict == MainsVerdict::Hum ? fam.removed() : fam.lines;
                if (std::find(own.begin(), own.end(), static_cast<int>(h)) != own.end()) listed = true;
                else if (fam.verdict != MainsVerdict::Hum && h <= 40.0) familyKind = fam.verdict == MainsVerdict::Unsure ? "hum-suspected" : "held-note";
            }
            if (listed) continue;
            DetectedEvent ev;
            ev.channel = c;
            ev.start = 0;
            ev.length = in.channel(c).size();
            ev.kind = t.harmonic > 0 ? "hum" : (t.toneToBandDb < cfg.maskedBelowDb ? "steady-tone-masked" : "steady-tone");
            if (loopP > 0 && !onMainsGrid(t.freqHz)) ev.kind = "loop-line"; // the loop's own partial: reported only
            // a note that starts and stops, not hum: reported only (see the header)
            if (t.harmonic > 0 ? familyIsNote
                               : ev.kind == "steady-tone" && longestAbsenceSec(in.channel(c), in.sampleRate(), t.freqHz, {1}, cfg) >= cfg.absentLoneSec)
                ev.kind = "held-note";
            // a family that no constant tone explains over the whole song: reported only
            if (longEnough && t.harmonic > 0) ev.kind = "hum-suspected";
            // v1.3.1 (QA harness): a 19 + 20 kHz test tone stored as 32-bit float carries perfectly steady rounding
            // lines at every 1 kHz near -150 dBFS. Fitting them under the loud tones added -104 dB of new content.
            // A tone that quiet is inaudible on any playback: reported only.
            if (t.levelDbfs < cfg.minToneDbfs) ev.kind = "steady-tone-masked";
            if (familyKind) ev.kind = familyKind;
            // Songs of 10 s and more: nothing on the mains grid up to 1 kHz is taken one tone at a time. That is where bass
            // notes and their harmonics sit (a ringing 808 lost 3.9 dB of its 120 Hz this way, 2026-12-23). Hum there is
            // removed as a proven family or not at all.
            if (longEnough && t.freqHz <= 1000.0 && onMainsGrid(t.freqHz) && (ev.kind == "steady-tone" || ev.kind == "hum")) ev.kind = "hum-suspected";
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
        const auto st = approved.diagnostics.find("hum_steady_ch" + std::to_string(c));
        const bool mainsPath = st != approved.diagnostics.end() && st->second > 0.0; // a proven mains family (songs of 10 s and more)
        std::vector<int> harmonics;
        std::vector<double> lone, humHz;
        for (const auto& e : approved.events) {
            if (e.channel != c) continue;
            if (e.kind == "hum" && mainsPath) humHz.push_back(e.peakScore);
            else if (e.kind == "hum" && f0 > 0.0) harmonics.push_back(static_cast<int>(std::lround(e.peakScore / f0)));
            else if (e.kind == "steady-tone" || e.kind == "hum") lone.push_back(e.peakScore);
            else ++rep.eventsSkipped; // "steady-tone-masked", "held-note", "hum-suspected", "loop-line": reported only
        }
        if (harmonics.empty() && lone.empty() && humHz.empty()) continue;
        std::vector<double> removed(in.frames(), 0.0), part;
        auto res = in.channel(c);
        std::size_t ntones = lone.size();
        if (!humHz.empty()) {
            for (const auto& fam : findMainsHum(in.channel(c), in.sampleRate())) {
                if (fam.verdict != MainsVerdict::Hum) continue;
                std::vector<int> ok; // the approved ones
                for (int h : fam.removed())
                    if (std::any_of(humHz.begin(), humHz.end(), [&](double hz) { return std::fabs(hz - fam.f0 * h) < cfg.harmonicTolHz; })) ok.push_back(h);
                if (ok.empty()) continue;
                part = renderMainsHum(fam, in.frames(), in.sampleRate(), &ok);
                for (std::size_t i = 0; i < part.size(); ++i) { removed[i] += part[i]; res[i] -= part[i]; }
                ntones += ok.size();
            }
        } else if (!harmonics.empty()) {
            res = subtractLocked(res, in.sampleRate(), f0, harmonics, cfg, &part);
            for (std::size_t i = 0; i < part.size(); ++i) removed[i] += part[i];
            ntones += harmonics.size();
        }
        if (!lone.empty()) {
            (void)subtractTones(res, in.sampleRate(), lone, cfg, &part);
            for (std::size_t i = 0; i < part.size(); ++i) removed[i] += part[i];
        }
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
