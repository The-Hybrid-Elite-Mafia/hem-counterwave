#include "engines/stereo/StereoPhase.h"

#include "core/numerics/Stft.h"
#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>

namespace cw::stereo {

StereoConfig configForRate(double sr) {
    StereoConfig c;
    c.segment = sr <= 64000.0 ? 16384 : (sr <= 128000.0 ? 32768 : 65536);
    return c;
}

StereoAnalysis analyzeStereo(const std::vector<double>& l, const std::vector<double>& r, double sr, const StereoConfig& cfg) {
    StereoAnalysis a;
    const std::size_t n = cfg.segment, half = n / 2, len = std::min(l.size(), r.size());
    if (len == 0) return a;
    const stft::FftPlan plan(n);
    const auto w = stft::hannPeriodic(n);
    std::vector<std::complex<double>> C(half + 1, 0.0), X(n), Y(n);
    std::vector<double> sxx(half + 1, 0.0), syy(half + 1, 0.0);
    for (std::size_t s = 0;; s += n / 2) {
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t j = s + i;
            X[i] = j < len ? l[j] * w[i] : 0.0;
            Y[i] = j < len ? r[j] * w[i] : 0.0;
        }
        plan.forward(X);
        plan.forward(Y);
        for (std::size_t k = 0; k <= half; ++k) {
            C[k] += std::conj(X[k]) * Y[k];
            sxx[k] += std::norm(X[k]);
            syy[k] += std::norm(Y[k]);
        }
        if (s + n >= len) break;
    }
    auto weight = [&](std::size_t k) { return (k == 0 || k == half) ? 1.0 : 2.0; };
    double ex = 0.0, ey = 0.0, ec = 0.0;
    for (std::size_t k = 0; k <= half; ++k) { ex += weight(k) * sxx[k]; ey += weight(k) * syy[k]; ec += weight(k) * C[k].real(); }
    if (!(ex > 0.0) || !(ey > 0.0)) return a;
    a.valid = true;
    const double norm = std::sqrt(ex * ey);

    // correlation against lag
    std::vector<std::complex<double>> full(n);
    for (std::size_t k = 0; k <= half; ++k) full[k] = C[k];
    for (std::size_t k = 1; k < half; ++k) full[n - k] = std::conj(C[k]);
    plan.inverse(full); // includes 1/n; sum over k of C e^{+i..}/n = (1/n) * n * r[lag] / ... (scaled below)
    // Parseval: sum_k C[k] over all n bins equals n * sum_t x[t] y[t]; ex likewise equals n * sum x^2. The inverse
    // transform divides by n, so full[lag] * n / norm is the normalised correlation at that lag.
    const auto maxLag = static_cast<long>(std::round(cfg.maxLagMs * 1e-3 * sr));
    a.corr0 = full[0].real() * static_cast<double>(n) / norm;
    a.bestCorr = a.corr0;
    a.bestLag = 0;
    for (long lag = -maxLag; lag <= maxLag; ++lag) {
        const std::size_t idx = lag >= 0 ? static_cast<std::size_t>(lag) : n - static_cast<std::size_t>(-lag);
        const double c = full[idx].real() * static_cast<double>(n) / norm;
        if (c > a.bestCorr) { a.bestCorr = c; a.bestLag = lag; }
    }

    const double binHz = sr / static_cast<double>(n);
    auto band = [&](double lo, double hi) {
        double c = 0.0, px = 0.0, py = 0.0;
        for (std::size_t k = 0; k <= half; ++k) {
            const double f = static_cast<double>(k) * binHz;
            if (f < lo || f >= hi) continue;
            c += C[k].real(); px += sxx[k]; py += syy[k];
        }
        return px > 0.0 && py > 0.0 ? c / std::sqrt(px * py) : 0.0;
    };
    a.bassCorr = band(20.0, cfg.bassHz);
    a.midCorr = band(cfg.bassHz, 2000.0);
    a.highCorr = band(2000.0, sr / 2.0);
    const double mid = (ex + ey + 2.0 * ec) / 4.0, side = (ex + ey - 2.0 * ec) / 4.0;
    a.widthDb = mid > 0.0 && side > 0.0 ? 10.0 * std::log10(side / mid) : (side > 0.0 ? 300.0 : -300.0);
    a.monoLossDb = mid > 0.0 ? 10.0 * std::log10(mid / ((ex + ey) / 2.0)) : -300.0;
    return a;
}

std::vector<double> invertPolarity(const std::vector<double>& x) {
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) y[i] = -x[i];
    return y;
}

void alignChannels(std::vector<double>& l, std::vector<double>& r, long lag) {
    auto advance = [](std::vector<double>& v, std::size_t d) {
        if (d >= v.size()) { std::fill(v.begin(), v.end(), 0.0); return; }
        std::copy(v.begin() + static_cast<std::ptrdiff_t>(d), v.end(), v.begin());
        std::fill(v.end() - static_cast<std::ptrdiff_t>(d), v.end(), 0.0);
    };
    if (lag > 0) advance(r, static_cast<std::size_t>(lag));
    else if (lag < 0) advance(l, static_cast<std::size_t>(-lag));
}

std::vector<double> flipBassPhase(const std::vector<double>& x, double sr, const StereoConfig& cfg) {
    const std::size_t n = sr <= 64000.0 ? 8192 : (sr <= 128000.0 ? 16384 : 32768);
    const double binHz = sr / static_cast<double>(n);
    std::vector<std::complex<double>> rot(n / 2 + 1, 1.0);
    for (std::size_t k = 0; k <= n / 2; ++k) {
        const double f = static_cast<double>(k) * binHz;
        if (f <= cfg.bassHz) rot[k] = -1.0;
        else if (f < cfg.bassFixTopHz) rot[k] = std::polar(1.0, std::numbers::pi * (1.0 - (f - cfg.bassHz) / (cfg.bassFixTopHz - cfg.bassHz)));
    }
    return stft::transform(x, n, n / 4, [&](std::size_t, std::vector<std::complex<double>>& X) {
        for (std::size_t k = 0; k <= n / 2; ++k) X[k] *= rot[k];
    });
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"apply_fixes", "Apply approved fixes", Unit::Count, 0.0, 1.0, 0.0,
         "0 = report only; 1 = apply the approved exact fixes (polarity, alignment, bass phase). These fixes are "
         "all-or-nothing by nature, so there is no partial strength"},
    };
}
} // namespace

StereoEngine::StereoEngine() : params_(makeSpecs()) {}

EngineCapabilities StereoEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.stereo";
    c.name = "CounterWave Stereo & Phase";
    c.version = "0.1.0";
    c.algorithm = "Welch-averaged cross-spectra: lag correlation within +-5 ms, band correlations, width, mono loss; "
                  "exact fixes: channel polarity, integer-sample alignment, bass (< 150 Hz) phase rotation";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> StereoEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> StereoEngine::setParameter(const std::string& id, double v) {
    if (id == "apply_fixes" && v != std::floor(v)) return std::unexpected("parameter 'apply_fixes' must be 0 or 1");
    return params_.set(id, v);
}
std::expected<double, std::string> StereoEngine::parameter(const std::string& id) const { return params_.get(id); }
void StereoEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string StereoEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> StereoEngine::deserialize(const std::string& s) { return params_.deserialize(s); }
StereoConfig StereoEngine::config() const { return configForRate(sampleRate_); }

DetectionResult StereoEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.stereo";
    if (in.channels() != 2) { r.diagnostics["stereo"] = 0.0; return r; }
    const auto cfg = config();
    const auto a = analyzeStereo(in.channel(0), in.channel(1), in.sampleRate(), cfg);
    r.diagnostics["stereo"] = 1.0;
    r.diagnostics["correlation"] = a.corr0;
    r.diagnostics["best_correlation"] = a.bestCorr;
    r.diagnostics["best_lag_samples"] = static_cast<double>(a.bestLag);
    r.diagnostics["bass_correlation"] = a.bassCorr;
    r.diagnostics["mid_correlation"] = a.midCorr;
    r.diagnostics["high_correlation"] = a.highCorr;
    r.diagnostics["width_db"] = a.widthDb;
    r.diagnostics["mono_loss_db"] = a.monoLossDb;
    if (!a.valid) return r;
    auto add = [&](const char* kind, double score, double conf) {
        DetectedEvent ev;
        ev.channel = 1;
        ev.start = 0;
        ev.length = in.frames();
        ev.kind = kind;
        ev.peakScore = score;
        ev.confidence = conf;
        r.events.push_back(ev);
    };
    const bool inverted = a.corr0 < -0.2 && a.bassCorr < -0.5;
    if (inverted) add("polarity-inverted", a.corr0, std::clamp(-a.bassCorr, 0.0, 1.0));
    if (!inverted && a.bestLag != 0 && a.bestCorr >= 0.5 && a.bestCorr - a.corr0 >= 0.1)
        add("channel-delay", static_cast<double>(a.bestLag), std::clamp(a.bestCorr, 0.0, 1.0));
    if (!inverted && a.bassCorr < -0.3) add("bass-out-of-phase", a.bassCorr, std::clamp(-a.bassCorr, 0.0, 1.0));
    return r;
}

std::expected<ProcessReport, std::string> StereoEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    if (bypassed_ || params_.at("apply_fixes") < 0.5) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    if (in.channels() != 2) return rep;
    const auto cfg = config();
    auto& L = out.channel(0);
    auto& R = out.channel(1);
    for (const auto& e : approved.events) {
        if (e.kind == "polarity-inverted") {
            R = invertPolarity(R);
            rep.notes.emplace_back("right channel polarity inverted back");
        } else if (e.kind == "channel-delay") {
            const auto lag = static_cast<long>(std::llround(e.peakScore));
            alignChannels(L, R, lag);
            char buf[120];
            std::snprintf(buf, sizeof buf, "%s channel advanced by %ld samples (its last %ld samples are now silence)",
                          lag > 0 ? "right" : "left", std::labs(lag), std::labs(lag));
            rep.notes.emplace_back(buf);
        } else if (e.kind == "bass-out-of-phase") {
            R = flipBassPhase(R, in.sampleRate(), cfg);
            rep.notes.emplace_back("right channel below 150 Hz rotated 180 degrees (sweeping back to 0 by 200 Hz)");
        } else {
            ++rep.eventsSkipped;
            continue;
        }
        ++rep.eventsRepaired;
    }
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) rep.samplesModified += out.channel(c)[i] != in.channel(c)[i] ? 1 : 0;
    return rep;
}

} // namespace cw::stereo
