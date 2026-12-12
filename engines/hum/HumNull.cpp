#include "engines/hum/HumNull.h"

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

double phaseSteadiness(const std::vector<double>& x, double sr, double f, const HumConfig& cfg) {
    // at most steadySec, and short enough for at least 12 phase steps
    const double sec = std::min(cfg.steadySec, static_cast<double>(x.size()) / sr / 6.5);
    const auto W = static_cast<std::size_t>(std::max(256.0, std::round(sec * sr / 2.0) * 2.0));
    if (x.size() < 3 * W) return 0.0;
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
    const std::size_t G = std::min<std::size_t>(cfg.steadyGroup, d.size());
    if (G < 2) return 0.0;
    double sum = 0.0;
    std::size_t cnt = 0;
    for (std::size_t i = 0; i + G <= d.size(); ++i) {
        std::complex<double> g = 0.0;
        for (std::size_t j = i; j < i + G; ++j) g += d[j];
        sum += std::abs(g) / static_cast<double>(G);
        ++cnt;
    }
    return cnt ? sum / static_cast<double>(cnt) : 0.0;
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
        if (t.wanderHz >= cfg.maxWanderHz || spread >= cfg.maxLevelSpreadDb) continue;
        t.neighbourLines = neighbourLines(k);
        if (t.neighbourLines > cfg.maxNeighbourLines) continue;
        t.steadiness = phaseSteadiness(x, sr, t.freqHz, cfg);
        if (t.steadiness < cfg.minSteadiness) continue;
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
    if (best >= 2) {
        // refine f0 from the members (least squares through the origin)
        double num = 0.0, den = 0.0;
        for (const auto& t : out.tones) {
            const double m = std::round(t.freqHz / bestF0);
            if (m >= 1.0 && m <= cfg.maxHarmonic && std::fabs(t.freqHz - m * bestF0) < cfg.harmonicTolHz) { num += m * t.freqHz; den += m * m; }
        }
        out.familyF0 = num / den;
        double familyTopDb = -300.0;
        for (const auto& t : out.tones) {
            const double m = std::round(t.freqHz / out.familyF0);
            if (m >= 1.0 && m <= cfg.maxHarmonic && std::fabs(t.freqHz - m * out.familyF0) < cfg.harmonicTolHz)
                familyTopDb = std::max(familyTopDb, t.levelDbfs);
        }
        // every other harmonic of the family is tested for phase steadiness at exactly h x f0 (no line needed: a
        // harmonic the music covers in most windows can still keep its steady phase step)
        for (int h = 1; h <= cfg.maxHarmonic; ++h) {
            const double fh = h * out.familyF0;
            if (fh > std::min(cfg.maxHz, 0.95 * sr / 2.0)) break;
            bool have = false;
            for (const auto& t : out.tones) have |= std::fabs(t.freqHz - fh) < cfg.harmonicTolHz;
            if (have) continue;
            const auto k = static_cast<std::size_t>(std::llround(fh / binHz));
            if (k < kMin || k > kMax) continue;
            const double nbl = neighbourLines(k);
            if (nbl > cfg.maxNeighbourLines) continue;
            const double st = phaseSteadiness(x, sr, fh, cfg);
            if (st < cfg.memberSteadiness) continue;
            Tone t;
            double spread = 0.0;
            // where it does show as a line, it must hold its frequency like hum (a harmonic drifts h times as far, up
            // to 3 x the tone limit), and it may not be much louder than the family's own strongest line
            if (measure(k, t, spread)) {
                if (std::fabs(t.freqHz - fh) >= cfg.memberFreqTolHz) continue;
                if (t.wanderHz >= std::min(cfg.maxWanderHz * h, 3.0 * cfg.maxWanderHz)) continue;
                if (spread >= cfg.maxLevelSpreadDb) continue;
                if (t.levelDbfs > familyTopDb + cfg.memberMaxAboveDb) continue;
            }
            t.freqHz = fh;
            t.steadiness = st;
            t.neighbourLines = nbl;
            t.presence = (k >= 1 && k < bins) ? near[k] / nl : 0.0;
            t.quietPresence = (k >= 1 && k < bins) ? nearQuiet[k] / nq : 0.0;
            out.tones.push_back(t);
        }
        for (auto& t : out.tones) {
            const double m = std::round(t.freqHz / out.familyF0);
            if (m >= 1.0 && m <= cfg.maxHarmonic && std::fabs(t.freqHz - m * out.familyF0) < cfg.harmonicTolHz) t.harmonic = static_cast<int>(m);
        }
    }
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

DetectionResult HumEngine::detect(const AudioBuffer& in) const {
    DetectionResult r;
    r.engineId = "cw.hum";
    const auto cfg = config();
    for (int c = 0; c < in.channels(); ++c) {
        const auto a = analyzeHum(in.channel(c), in.sampleRate(), cfg);
        const std::string ch = std::to_string(c);
        r.diagnostics["steady_tones_ch" + ch] = static_cast<double>(a.tones.size());
        r.diagnostics["hum_family_f0_hz_ch" + ch] = a.familyF0;
        for (const auto& t : a.tones) {
            DetectedEvent ev;
            ev.channel = c;
            ev.start = 0;
            ev.length = in.channel(c).size();
            ev.kind = t.harmonic > 0 ? "hum" : (t.toneToBandDb < cfg.maskedBelowDb ? "steady-tone-masked" : "steady-tone");
            ev.peakScore = t.freqHz;
            ev.confidence = std::min(t.presence, t.quietPresence);
            r.events.push_back(ev);
        }
    }
    return r;
}

std::expected<ProcessReport, std::string> HumEngine::process(const AudioBuffer& in, const DetectionResult& approved,
                                                             AudioBuffer& out) const {
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    for (int c = 0; c < in.channels(); ++c) {
        // hum family members are removed phase-locked to their fundamental; other steady tones one by one
        const auto it = approved.diagnostics.find("hum_family_f0_hz_ch" + std::to_string(c));
        const double f0 = it != approved.diagnostics.end() ? it->second : 0.0;
        std::vector<int> harmonics;
        std::vector<double> lone;
        for (const auto& e : approved.events) {
            if (e.channel != c) continue;
            if (e.kind == "hum" && f0 > 0.0) harmonics.push_back(static_cast<int>(std::lround(e.peakScore / f0)));
            else if (e.kind == "steady-tone" || e.kind == "hum") lone.push_back(e.peakScore);
            else ++rep.eventsSkipped; // "steady-tone-masked": reported only
        }
        if (harmonics.empty() && lone.empty()) continue;
        std::vector<double> removed(in.frames(), 0.0), part;
        auto res = in.channel(c);
        if (!harmonics.empty()) {
            res = subtractLocked(res, in.sampleRate(), f0, harmonics, cfg, &part);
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
