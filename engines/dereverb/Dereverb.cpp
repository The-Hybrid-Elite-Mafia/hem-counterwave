#include "engines/dereverb/Dereverb.h"

#include "core/numerics/Stft.h"
#include "engines/dereverb/RoomSplit.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numeric>

namespace cw::dereverb {

namespace {

constexpr double kEps = 1e-20;
constexpr double kCohFloor = 0.15;  // measured coherence of two independent noises with this estimator (+-2 bins, alpha 0.6)
constexpr double kFallbackT60 = 1.0; // assumed when the song never lets the room decay freely enough to measure

double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double pos = q * static_cast<double>(v.size() - 1);
    const std::size_t i = static_cast<std::size_t>(std::floor(pos));
    const std::size_t j = std::min(v.size() - 1, i + 1);
    const double f = pos - static_cast<double>(i);
    return v[i] * (1.0 - f) + v[j] * f;
}

// Everything the analysis and the processor share: per-channel spectra, linked power, coherence.
struct Field {
    std::size_t frames = 0, bins = 0;
    std::vector<stft::Spectrogram> spec;
    std::vector<double> P;      // frames x bins, channel-mean power
    std::vector<double> Ps;     // P smoothed over 3 frames (for the fall measurement)
    std::vector<float> coh;     // frames x bins, magnitude-squared coherence (stereo only; empty for mono)
};

Field buildField(const AudioBuffer& in, const ReverbConfig& cfg) {
    Field F;
    for (int c = 0; c < in.channels(); ++c) F.spec.push_back(stft::analyze(in.channel(c), in.sampleRate(), cfg.fftSize, cfg.hop));
    if (F.spec.empty()) return F;
    F.frames = F.spec[0].frames;
    F.bins = F.spec[0].bins;
    const std::size_t n = F.frames * F.bins;
    F.P.assign(n, 0.0);
    for (const auto& s : F.spec)
        for (std::size_t i = 0; i < n; ++i) F.P[i] += std::norm(s.X[i]) / static_cast<double>(F.spec.size());
    F.Ps.assign(n, 0.0);
    for (std::size_t f = 0; f < F.frames; ++f) {
        const std::size_t a = f > 0 ? f - 1 : 0, b = std::min(F.frames - 1, f + 1);
        for (std::size_t k = 0; k < F.bins; ++k)
            F.Ps[f * F.bins + k] = (F.P[a * F.bins + k] + F.P[f * F.bins + k] + F.P[b * F.bins + k]) / 3.0;
    }
    if (in.channels() >= 2) {
        // Recursive cross-spectra over time (alpha 0.9, ~100 ms at hop 512 / 48 kHz) after +-4-bin pooling: a
        // steady, low-variance estimate. It lags at onsets, so attacks are protected separately (see subtraction()).
        F.coh.assign(n, 1.0f);
        const auto& L = F.spec[0];
        const auto& R = F.spec[1];
        struct Track {
            double al;
            std::vector<double> xx, yy;
            std::vector<std::complex<double>> xy;
        };
        Track tr[1] = {{0.9, std::vector<double>(F.bins, 0.0), std::vector<double>(F.bins, 0.0), std::vector<std::complex<double>>(F.bins)}};
        for (std::size_t f = 0; f < F.frames; ++f) {
            for (std::size_t k = 0; k < F.bins; ++k) {
                double xx = 0.0, yy = 0.0;
                std::complex<double> xy{0.0, 0.0};
                const std::size_t a = k >= 4 ? k - 4 : 0, b = std::min(F.bins - 1, k + 4);
                for (std::size_t j = a; j <= b; ++j) {
                    const auto l = L.at(f, j), r = R.at(f, j);
                    xx += std::norm(l);
                    yy += std::norm(r);
                    xy += l * std::conj(r);
                }
                double best = 0.0;
                for (auto& t : tr) {
                    t.xx[k] = t.al * t.xx[k] + (1.0 - t.al) * xx;
                    t.yy[k] = t.al * t.yy[k] + (1.0 - t.al) * yy;
                    t.xy[k] = t.al * t.xy[k] + (1.0 - t.al) * xy;
                    const double den = t.xx[k] * t.yy[k];
                    best = std::max(best, den > kEps ? std::min(1.0, std::norm(t.xy[k]) / den) : 1.0);
                }
                F.coh[f * F.bins + k] = static_cast<float>(best);
            }
        }
    }
    return F;
}

const double kBandHz[] = {250.0, 500.0, 1000.0, 2000.0, 4000.0};

// Per-bin T60: band values interpolated in log frequency; bins outside the measured range take the nearest band;
// unmeasured bands take the song T60.
std::vector<double> binT60(const ReverbProfile& p) {
    std::vector<double> t(p.bins, p.t60);
    std::vector<double> hz, tv;
    for (std::size_t b = 0; b < p.bandHz.size(); ++b) {
        hz.push_back(std::log2(p.bandHz[b]));
        tv.push_back(p.bandT60[b] > 0.0 ? p.bandT60[b] : p.t60);
    }
    for (std::size_t k = 0; k < p.bins; ++k) {
        const double f = static_cast<double>(std::max<std::size_t>(k, 1)) * p.sampleRate / static_cast<double>(p.fftSize);
        const double lf = std::log2(f);
        if (hz.empty()) break;
        if (lf <= hz.front()) { t[k] = tv.front(); continue; }
        if (lf >= hz.back()) { t[k] = tv.back(); continue; }
        for (std::size_t b = 0; b + 1 < hz.size(); ++b)
            if (lf >= hz[b] && lf <= hz[b + 1]) {
                const double w = (lf - hz[b]) / (hz[b + 1] - hz[b]);
                t[k] = tv[b] * (1.0 - w) + tv[b + 1] * w;
                break;
            }
    }
    return t;
}

double lowTaper(double hz, const ReverbConfig& cfg) {
    const double a = cfg.lowCutHz * (80.0 / 120.0), b = cfg.lowCutHz * (150.0 / 120.0);
    if (hz <= a) return 0.0;
    if (hz >= b) return 1.0;
    return 0.5 - 0.5 * std::cos(3.14159265358979323846 * (hz - a) / (b - a));
}

// The subtraction field sub(t,k) in [0, 1] (share of the cell's power that is treated as late reverb).
std::vector<float> subtraction(const Field& F, const ReverbProfile& p, const ReverbConfig& cfg) {
    std::vector<float> sub(F.frames * F.bins, 0.0f);
    if (!(p.t60 > 0.0) || F.frames == 0) return sub;
    const double hopSec = static_cast<double>(cfg.hop) / p.sampleRate;
    const std::size_t Nd = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(cfg.lateBoundaryMs / 1000.0 / hopSec)));
    const std::size_t G = std::max<std::size_t>(2, static_cast<std::size_t>(std::lround(cfg.gateWindowMs / 1000.0 / hopSec)));
    const auto t60 = binT60(p);
    const bool stereo = !F.coh.empty();
    for (std::size_t k = 0; k < F.bins; ++k) {
        const double hz = static_cast<double>(k) * p.sampleRate / static_cast<double>(cfg.fftSize);
        const double taper = lowTaper(hz, cfg);
        if (taper <= 0.0) continue;
        const double T = std::max(0.05, t60[k]);
        const double delta = 3.0 * std::log(10.0) / T;
        const double decay = std::exp(-2.0 * delta * static_cast<double>(Nd) * hopSec);
        const double expectedDb = 60.0 * static_cast<double>(G) * hopSec / T;
        for (std::size_t f = Nd; f < F.frames; ++f) {
            const std::size_t i = f * F.bins + k;
            const double P = F.P[i];
            if (P <= kEps) continue;
            // Attacks are never cut: no cut while the cell has risen by 6 dB or more within the last ~20 ms, or for
            // ~30 ms after that (the coherence estimate needs that long to catch up).
            bool onset = false;
            for (std::size_t q = 0; q < 4 && q + 2 <= f && !onset; ++q) {
                const std::size_t ff = f - q;
                onset = F.P[ff * F.bins + k] > 3.98 * F.P[(ff - 2) * F.bins + k];
            }
            if (onset) continue;
            if (stereo) {
                // Diffuse share of the cell from its coherence (first corrected for the estimator's floor on pure
                // diffuse sound, kCohFloor). Theory for a coherent part D plus a diffuse part R gives
                // 1 - sqrt(coherence); the plain 1 - coherence measured 0.6 dB better on the lab room and is used.
                // This reaches reverb under a held note too; a coherent held note is not touched.
                const double gc = clamp01((static_cast<double>(F.coh[i]) - kCohFloor) / (1.0 - kCohFloor));
                sub[i] = static_cast<float>(taper * (1.0 - gc));
            } else {
                // Mono: no diffuseness cue. Only cells that are clearly FALLING (by at least 40% of what the room
                // would do over ~150 ms, fully from 80%) count, and only by the late reverb the room model predicts
                // from 48 ms earlier (Lebart et al.).
                const double lam = decay * F.P[(f - Nd) * F.bins + k];
                const std::size_t g0 = f >= G ? f - G : 0;
                const double dropDb = 10.0 * std::log10((F.Ps[g0 * F.bins + k] + kEps) / (F.Ps[i] + kEps));
                const double wd = clamp01((dropDb / expectedDb - 0.4) / 0.4);
                sub[i] = static_cast<float>(taper * wd * std::min(1.0, lam / P));
            }
        }
    }
    return sub;
}

} // namespace

ReverbConfig configForRate(double sampleRate) {
    ReverbConfig c;
    std::size_t n = 512;
    const double target = 2048.0 * sampleRate / 48000.0;
    while (static_cast<double>(n) * 1.5 < target) n *= 2;
    c.fftSize = n;
    c.hop = n / 4;
    return c;
}

ReverbProfile analyzeReverb(const AudioBuffer& in, const ReverbConfig& cfg, double t60OverrideSec) {
    ReverbProfile p;
    p.sampleRate = in.sampleRate();
    p.fftSize = cfg.fftSize;
    p.hop = cfg.hop;
    p.stereo = in.channels() >= 2;
    if (in.channels() < 1 || in.frames() < cfg.fftSize * 4) return p;
    const Field F = buildField(in, cfg);
    p.frames = F.frames;
    p.bins = F.bins;
    const double hopSec = static_cast<double>(cfg.hop) / p.sampleRate;

    // 1. Blind T60 per octave band.
    for (double c : kBandHz) {
        if (c * std::sqrt(2.0) >= 0.5 * p.sampleRate) break;
        p.bandHz.push_back(c);
        const std::size_t k0 = static_cast<std::size_t>(std::ceil(c / std::sqrt(2.0) * static_cast<double>(cfg.fftSize) / p.sampleRate));
        const std::size_t k1 = std::min(F.bins, static_cast<std::size_t>(std::floor(c * std::sqrt(2.0) * static_cast<double>(cfg.fftSize) / p.sampleRate)) + 1);
        // Free decays of the band's DIFFUSE level: power weighted by (1 - coherence), summed over the band. That is
        // mostly room sound; new (coherent) notes interrupt it far less than they interrupt the full band level.
        // Mono: the full band level.
        std::vector<double> L(F.frames, -300.0);
        double mx = -300.0;
        for (std::size_t f = 0; f < F.frames; ++f) {
            double e = 0.0;
            for (std::size_t k = k0; k < k1; ++k) {
                const std::size_t i = f * F.bins + k;
                e += F.P[i] * (F.coh.empty() ? 1.0 : 1.0 - static_cast<double>(F.coh[i]));
            }
            L[f] = 10.0 * std::log10(e + kEps);
        }
        {
            std::vector<double> sm(L);
            for (std::size_t f = 0; f < F.frames; ++f) {
                const std::size_t a = f > 0 ? f - 1 : 0, b = std::min(F.frames - 1, f + 1);
                sm[f] = (L[a] + L[f] + L[b]) / 3.0;
                mx = std::max(mx, sm[f]);
            }
            L.swap(sm);
        }
        std::vector<double> t60s;
        const std::size_t maxLen = static_cast<std::size_t>(std::lround(3.0 / hopSec));
        const std::size_t minLen = static_cast<std::size_t>(std::lround(0.12 / hopSec));
        for (std::size_t t = 1; t + 1 < F.frames;) {
            if (!(L[t] >= L[t - 1] && L[t] > L[t + 1] && L[t] > mx - 50.0)) { ++t; continue; }
            double runMin = L[t];
            std::size_t e = t;
            for (std::size_t j = t + 1; j < F.frames && j - t <= maxLen; ++j) {
                if (L[j] > runMin + 1.0) break;
                if (L[j] < runMin) { runMin = L[j]; e = j; }
            }
            if (L[t] - L[e] >= 8.0 && e - t >= minLen) {
                double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
                std::size_t np = 0;
                for (std::size_t q = t + 3; q <= e; ++q) {
                    if (L[q] < L[t] - 30.0) continue;
                    const double x = static_cast<double>(q - t) * hopSec;
                    sx += x; sy += L[q]; sxx += x * x; sxy += x * L[q];
                    ++np;
                }
                if (np >= 4) {
                    const double den = static_cast<double>(np) * sxx - sx * sx;
                    const double slope = den > 0.0 ? (static_cast<double>(np) * sxy - sx * sy) / den : 0.0;
                    if (slope < -1.0) {
                        const double T = -60.0 / slope;
                        if (T >= 0.05 && T <= 10.0) t60s.push_back(T);
                    }
                }
            }
            t = std::max(t + 1, e);
        }
        p.bandDecays.push_back(t60s.size());
        p.bandT60.push_back(t60s.size() >= 5 ? percentile(t60s, 0.5) : 0.0);
    }
    std::vector<double> known;
    for (double v : p.bandT60)
        if (v > 0.0) known.push_back(v);
    p.t60Measured = !known.empty();
    p.t60 = t60OverrideSec > 0.0 ? t60OverrideSec : known.empty() ? kFallbackT60 : percentile(known, 0.5);
    if (t60OverrideSec > 0.0)
        for (auto& v : p.bandT60) v = t60OverrideSec;

    // 2. Coherence in tails vs onsets, and 3. the late-tail energy the processor would address.
    if (!(p.t60 > 0.0)) return p;
    const auto sub = subtraction(F, p, cfg);
    const std::size_t G = std::max<std::size_t>(2, static_cast<std::size_t>(std::lround(cfg.gateWindowMs / 1000.0 / hopSec)));
    const std::size_t ka = static_cast<std::size_t>(std::ceil(150.0 * static_cast<double>(cfg.fftSize) / p.sampleRate));
    const std::size_t kb = std::min(F.bins, static_cast<std::size_t>(8000.0 * static_cast<double>(cfg.fftSize) / p.sampleRate));
    double pmax = 0.0;
    for (double v : F.P) pmax = std::max(pmax, v);
    double total = 0.0, late = 0.0, tailC = 0.0, onC = 0.0;
    std::size_t nt = 0, no = 0;
    for (std::size_t f = G; f < F.frames; ++f)
        for (std::size_t k = 0; k < F.bins; ++k) {
            const std::size_t i = f * F.bins + k;
            total += F.P[i];
            late += F.P[i] * static_cast<double>(sub[i]);
            if (F.coh.empty() || k < ka || k >= kb || (k & 1u) || F.P[i] < 1e-7 * pmax) continue;
            const double dropDb = 10.0 * std::log10((F.Ps[(f - G) * F.bins + k] + kEps) / (F.Ps[i] + kEps));
            const double expectedDb = 60.0 * static_cast<double>(G) * hopSec / p.t60;
            if (dropDb > 0.6 * expectedDb) { tailC += F.coh[i]; ++nt; }
            else if (dropDb < -6.0) { onC += F.coh[i]; ++no; }
        }
    p.lateEnergyDbReSong = 10.0 * std::log10(std::max(late, 1e-300) / std::max(total, 1e-300));
    p.tailCoherence = nt ? tailC / static_cast<double>(nt) : 1.0;
    p.onsetCoherence = no ? onC / static_cast<double>(no) : 1.0;
    return p;
}

AudioBuffer suppressTails(const AudioBuffer& in, const ReverbProfile& p, const ReverbConfig& cfg, double strength,
                          DereverbStats* stats) {
    AudioBuffer out = in;
    const double w = clamp01(strength);
    if (w <= 0.0 || !(p.t60 > 0.0) || in.channels() < 1) return out;
    const Field F = buildField(in, cfg);
    if (F.frames == 0) return out;
    const auto sub = subtraction(F, p, cfg);
    const double floorLin = std::pow(10.0, -std::max(0.0, cfg.reductionDb) / 20.0);
    const double hopSec = static_cast<double>(cfg.hop) / in.sampleRate();
    const double attack = std::exp(-hopSec / 0.03); // a cut fades in over ~30 ms; a recovering gain follows at once
    std::vector<double> g(F.frames * F.bins, 1.0), row(F.bins);
    for (std::size_t f = 0; f < F.frames; ++f)
        for (std::size_t k = 0; k < F.bins; ++k)
            g[f * F.bins + k] = std::max(std::sqrt(std::max(0.0, 1.0 - static_cast<double>(sub[f * F.bins + k]))), floorLin);
    // 3-bin smoothing across frequency.
    for (std::size_t f = 0; f < F.frames; ++f) {
        for (std::size_t k = 0; k < F.bins; ++k) {
            const std::size_t a = k > 0 ? k - 1 : 0, b = std::min(F.bins - 1, k + 1);
            row[k] = (g[f * F.bins + a] + g[f * F.bins + k] + g[f * F.bins + b]) / 3.0;
        }
        std::copy(row.begin(), row.end(), g.begin() + static_cast<std::ptrdiff_t>(f * F.bins));
    }
    // Time: slow attack, instant release (an onset after a tail is never cut).
    for (std::size_t k = 0; k < F.bins; ++k) {
        double prev = 1.0;
        for (std::size_t f = 0; f < F.frames; ++f) {
            double& v = g[f * F.bins + k];
            if (v < prev) v = prev + (v - prev) * (1.0 - attack);
            prev = v;
        }
    }
    const std::size_t ka = static_cast<std::size_t>(std::ceil(cfg.lowCutHz * (80.0 / 120.0) * static_cast<double>(cfg.fftSize) / in.sampleRate()));
    double sumDb = 0.0;
    std::size_t cells = 0, cut = 0;
    for (std::size_t f = 0; f < F.frames; ++f)
        for (std::size_t k = 0; k < F.bins; ++k) {
            double& v = g[f * F.bins + k];
            v = std::pow(v, w);
            if (k >= ka) {
                const double db = 20.0 * std::log10(v);
                sumDb += db;
                ++cells;
                cut += db < -1.0 ? 1 : 0;
            }
        }
    for (int c = 0; c < in.channels(); ++c) {
        stft::Spectrogram s = F.spec[static_cast<std::size_t>(c)];
        for (std::size_t i = 0; i < s.X.size(); ++i) s.X[i] *= g[i];
        auto y = stft::synthesize(s);
        auto& o = out.channel(c);
        for (std::size_t i = 0; i < o.size() && i < y.size(); ++i) o[i] = y[i];
    }
    if (stats) {
        stats->meanCutDb = cells ? sumDb / static_cast<double>(cells) : 0.0;
        stats->cellsCutFraction = cells ? static_cast<double>(cut) / static_cast<double>(cells) : 0.0;
    }
    return out;
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "How much of the estimated late reverb tail is removed"},
        {"reduction_db", "Maximum reduction", Unit::Decibels, 3.0, 24.0, 24.0, "Deepest cut on the room sound (a mono song: at most 9 dB)"},
        {"t60_ms", "Room decay (T60)", Unit::Milliseconds, 0.0, 5000.0, 0.0,
         "0 = measured from the song (default); otherwise the decay time to assume"},
        {"force", "Offer repair even if the reverb looks intended", Unit::Count, 0.0, 1.0, 0.0,
         "0 = only excess, diffuse reverb on a stereo song is offered (default); 1 = always offer it"},
    };
}
} // namespace

DereverbEngine::DereverbEngine() : params_(makeSpecs()) {}

EngineCapabilities DereverbEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.dereverb";
    c.name = "CounterWave Space Reclaim";
    c.version = "0.2.0";
    c.algorithm = "Stereo: every time-frequency cell is split into sound at a fixed left/right balance (dry; the song's own "
                  "balances are learned) and sound across it (room), then the late tail is predicted from the song's past "
                  "(weighted prediction error, Nakatani et al. 2010) and taken out. Mono, only when forced: late-reverberation "
                  "power estimate (Lebart, Boucher & Denbigh 2001) in decaying cells";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DereverbEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> DereverbEngine::setParameter(const std::string& id, double v) {
    if (id == "force" && v != std::floor(v)) return std::unexpected("parameter 'force' must be 0 or 1");
    if (id == "t60_ms" && v > 0.0 && v < 100.0) return std::unexpected("parameter 't60_ms' must be 0 (measure) or 100-5000");
    return params_.set(id, v);
}
std::expected<double, std::string> DereverbEngine::parameter(const std::string& id) const { return params_.get(id); }
void DereverbEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string DereverbEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> DereverbEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

ReverbConfig DereverbEngine::config() const {
    auto c = configForRate(sampleRate_);
    c.reductionDb = std::min(params_.at("reduction_db"), channels_ == 2 ? 24.0 : 9.0);
    return c;
}

DetectionResult DereverbEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.dereverb";
    const auto cfg = config();
    const auto p = analyzeReverb(in, cfg, params_.at("t60_ms") / 1000.0);
    r.diagnostics["t60_s"] = p.t60;
    r.diagnostics["t60_measured"] = p.t60Measured ? 1.0 : 0.0;
    for (std::size_t b = 0; b < p.bandHz.size(); ++b) {
        char key[48];
        std::snprintf(key, sizeof key, "t60_s_%.0fhz", p.bandHz[b]);
        r.diagnostics[key] = p.bandT60[b];
        std::snprintf(key, sizeof key, "decays_%.0fhz", p.bandHz[b]);
        r.diagnostics[key] = static_cast<double>(p.bandDecays[b]);
    }
    r.diagnostics["stereo"] = p.stereo ? 1.0 : 0.0;
    r.diagnostics["tail_coherence"] = p.tailCoherence;
    r.diagnostics["onset_coherence"] = p.onsetCoherence;
    r.diagnostics["late_energy_db_re_song"] = p.lateEnergyDbReSong;
    if (!(p.t60 > 0.0) || in.frames() == 0) return r;
    const bool force = params_.at("force") >= 0.5;
    const auto ev = roomEvidence(in);
    r.diagnostics["room_share"] = ev.roomShare;
    r.diagnostics["room_follows_music"] = ev.follows;
    r.diagnostics["room_comes_late"] = ev.late;
    r.diagnostics["room_one_filter"] = ev.filtered;
    const bool wide = ev.roomShare >= kRoomShare;
    const bool excess = wide && ev.follows >= kRoomFollows && ev.late >= kRoomLate && ev.follows * ev.late * ev.filtered >= kRoomSure;
    for (int c = 0; c < in.channels(); ++c) {
        DetectedEvent e;
        e.channel = c;
        e.start = 0;
        e.length = in.frames();
        e.kind = (excess || force) ? "excess-reverb" : wide ? "reverb-suspected" : "room-reverb";
        e.confidence = in.channels() == 2 ? clamp01(std::min(ev.follows, ev.late)) : clamp01(p.onsetCoherence - p.tailCoherence);
        e.peakScore = p.t60;
        r.events.push_back(e);
    }
    return r;
}

std::expected<ProcessReport, std::string> DereverbEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                  AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    bool ok = false;
    for (const auto& e : approved.events) ok |= e.kind == "excess-reverb";
    for (const auto& e : approved.events) rep.eventsSkipped += e.kind == "excess-reverb" ? 0 : 1;
    if (!ok) { rep.notes.push_back("no approved excess reverb: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    const auto p = analyzeReverb(in, cfg, params_.at("t60_ms") / 1000.0);
    if (!(p.t60 > 0.0)) { rep.notes.push_back("room decay could not be measured: nothing changed"); return rep; }
    DereverbStats st;
    RoomStats room;
    if (in.channels() == 2) {
        const AudioBuffer dry = splitRoom(in, &room);
        const double take = w * (1.0 - std::pow(10.0, -cfg.reductionDb / 20.0));
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < in.frames(); ++i) out.channel(c)[i] += take * (dry.channel(c)[i] - in.channel(c)[i]);
    } else {
        out = suppressTails(in, p, cfg, w, &st);
    }
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) rep.samplesModified += out.channel(c)[i] != in.channel(c)[i] ? 1 : 0;
    rep.eventsRepaired = static_cast<std::uint64_t>(in.channels());
    char buf[200];
    if (in.channels() == 2)
        std::snprintf(buf, sizeof buf, "room sound %.1f dB re the dry sound; tail predicted from the past %d time(s)",
                      10.0 * std::log10(std::max(room.roomShare, 1e-12)), room.tailPasses);
    else std::snprintf(buf, sizeof buf, "T60 %.2f s, tails %.2f vs onsets %.2f coherence, mean cut %.2f dB, %.1f%% of cells cut by > 1 dB",
                  p.t60, p.tailCoherence, p.onsetCoherence, st.meanCutDb, 100.0 * st.cellsCutFraction);
    rep.notes.emplace_back(buf);
    return rep;
}

} // namespace cw::dereverb
