#include "engines/air/Air.h"

#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>

namespace cw::air {

AirConfig configForRate(double sr) {
    AirConfig c;
    const std::size_t scale = sr <= 64000.0 ? 1 : (sr <= 128000.0 ? 2 : 4);
    c.analysisFft = 4096 * scale;
    c.fftSize = 2048 * scale;
    c.hop = c.fftSize / 4;
    c.maxHz = std::min(20000.0, 0.98 * sr / 2.0);
    return c;
}

namespace {
double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const std::size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(m), v.end());
    return v[m];
}

// least-squares slope of level (dB) against log2(frequency) over bins [k0, k1)
double slopeDbPerOct(const std::vector<double>& pdb, std::size_t k0, std::size_t k1) {
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    std::size_t n = 0;
    for (std::size_t k = std::max<std::size_t>(k0, 1); k < k1 && k < pdb.size(); ++k) {
        const double lx = std::log2(static_cast<double>(k)), ly = pdb[k];
        sx += lx; sy += ly; sxx += lx * lx; sxy += lx * ly; ++n;
    }
    if (n < 4) return 0.0;
    const double den = static_cast<double>(n) * sxx - sx * sx;
    return den != 0.0 ? (static_cast<double>(n) * sxy - sx * sy) / den : 0.0;
}
} // namespace

AirAnalysis analyzeAir(const std::vector<double>& x, double sr, const AirConfig& cfg) {
    AirAnalysis a;
    const std::size_t n = cfg.analysisFft, bins = n / 2 + 1;
    std::vector<double> p(bins, 0.0);
    std::size_t frames = 0;
    stft::forEachFrame(x, n, n / 4, [&](std::size_t, const std::vector<std::complex<double>>& X) {
        for (std::size_t k = 0; k < bins; ++k) p[k] += std::norm(X[k]);
        ++frames;
    });
    if (frames == 0) return a;
    double pmax = 0.0;
    for (auto& v : p) { v /= static_cast<double>(frames); pmax = std::max(pmax, v); }
    if (!(pmax > 0.0)) return a;
    std::vector<double> pdb(bins);
    for (std::size_t k = 0; k < bins; ++k) pdb[k] = 10.0 * std::log10(p[k] + 1e-30 * pmax + 1e-300);

    const double binHz = sr / static_cast<double>(n);
    const double r = std::pow(2.0, 1.0 / 6.0);
    const auto kTop = static_cast<std::size_t>(0.98 * (sr / 2.0) / binHz);
    const auto kMin = static_cast<std::size_t>(std::ceil(cfg.minCutoffHz / binHz));
    std::vector<double> below, above;
    for (std::size_t k = kMin; k + 4 <= kTop; ++k) {
        const auto lo = static_cast<std::size_t>(std::floor(static_cast<double>(k) / r));
        const auto hi = std::min(kTop, static_cast<std::size_t>(std::ceil(static_cast<double>(k) * r)));
        below.assign(pdb.begin() + static_cast<std::ptrdiff_t>(lo), pdb.begin() + static_cast<std::ptrdiff_t>(k));
        above.assign(pdb.begin() + static_cast<std::ptrdiff_t>(k), pdb.begin() + static_cast<std::ptrdiff_t>(hi) + 1);
        if (above.size() < 4 || below.size() < 4) continue;
        const double drop = median(below) - median(above);
        if (drop > a.dropDb) { a.dropDb = drop; a.dropAtHz = static_cast<double>(k) * binHz; }
    }
    if (a.dropDb >= cfg.minDropDb) {
        // locate the edge: the lowest bin, from 1/6 octave below the best split upward, from which the level stays
        // under the midpoint between the levels below and above for at least 4 bins
        const auto kb = static_cast<std::size_t>(std::round(a.dropAtHz / binHz));
        const auto lo = static_cast<std::size_t>(std::floor(static_cast<double>(kb) / r));
        const auto hi = std::min(kTop, static_cast<std::size_t>(std::ceil(static_cast<double>(kb) * r)));
        below.assign(pdb.begin() + static_cast<std::ptrdiff_t>(lo), pdb.begin() + static_cast<std::ptrdiff_t>(kb));
        above.assign(pdb.begin() + static_cast<std::ptrdiff_t>(kb), pdb.begin() + static_cast<std::ptrdiff_t>(hi) + 1);
        const double mid = 0.5 * (median(below) + median(above));
        std::size_t edge = kb;
        for (std::size_t k = lo; k + 4 <= hi; ++k) {
            bool under = true;
            for (std::size_t j = k; j < k + 4; ++j) under &= pdb[j] < mid;
            if (under) { edge = k; break; }
        }
        a.dropAtHz = static_cast<double>(edge) * binHz;
        a.cutoffHz = a.dropAtHz;
    }

    const double top = a.bandLimited() ? a.cutoffHz : 0.98 * sr / 2.0;
    const auto ks0 = static_cast<std::size_t>(0.5 * top / binHz), ks1 = static_cast<std::size_t>(0.95 * top / binHz);
    a.slopeDbPerOct = slopeDbPerOct(pdb, ks0, ks1);
    double eAir = 0.0, eRef = 0.0;
    const double airTop = std::min(20000.0, top);
    for (std::size_t k = 0; k < bins; ++k) {
        const double f = static_cast<double>(k) * binHz;
        if (f >= 1000.0 && f < 4000.0) eRef += p[k];
        if (f >= 10000.0 && f < airTop) eAir += p[k];
    }
    a.airRatioDb = eRef > 0.0 && eAir > 0.0 ? 10.0 * std::log10(eAir / eRef) : -300.0;
    return a;
}

std::vector<double> rebuildHighBand(const std::vector<double>& x, double sr, const AirAnalysis& a, const AirConfig& cfg) {
    std::vector<double> none(x.size(), 0.0);
    if (!a.bandLimited()) return none;
    const std::size_t n = cfg.fftSize, half = n / 2;
    const double binHz = sr / static_cast<double>(n);
    const auto kc = static_cast<std::size_t>(std::ceil(a.cutoffHz / binHz));
    const auto kt = std::min(half - 1, static_cast<std::size_t>(std::floor(std::min(cfg.maxHz, 0.98 * sr / 2.0) / binHz)));
    if (kc < 8 || kt <= kc) return none;
    const std::size_t S = std::max<std::size_t>(4, kc - static_cast<std::size_t>(std::ceil(static_cast<double>(kc) / 2.0)));
    const std::size_t ks0 = kc - S;
    const double slope = std::clamp(a.slopeDbPerOct, -30.0, 0.0);
    const double level = std::pow(10.0, cfg.levelDb / 20.0);
    const double fadeTop = a.cutoffHz * std::pow(2.0, 1.0 / 12.0);
    const double topHz = static_cast<double>(kt) * binHz, fadeOutFrom = 0.95 * topHz;

    const std::size_t J = kt - kc + 1;
    std::vector<std::size_t> src(J);
    std::vector<double> amp(J), rotStep(J);
    for (std::size_t j = 0; j < J; ++j) {
        const std::size_t k = kc + j;
        src[j] = ks0 + j % S;
        const double f = static_cast<double>(k) * binHz;
        double fade = 1.0;
        if (f < fadeTop) fade *= 0.5 - 0.5 * std::cos(std::numbers::pi * (f - a.cutoffHz) / (fadeTop - a.cutoffHz));
        if (f > fadeOutFrom) fade *= 0.5 + 0.5 * std::cos(std::numbers::pi * (f - fadeOutFrom) / (topHz - fadeOutFrom));
        amp[j] = level * fade * std::pow(10.0, slope * std::log2(static_cast<double>(k) / static_cast<double>(src[j])) / 20.0);
        rotStep[j] = 2.0 * std::numbers::pi * static_cast<double>(k - src[j]) * static_cast<double>(cfg.hop) / static_cast<double>(n);
    }
    std::vector<std::complex<double>> Y(J);
    return stft::transform(x, n, cfg.hop, [&](std::size_t t, std::vector<std::complex<double>>& X) {
        double eExist = 0.0, ePred = 0.0;
        for (std::size_t j = 0; j < J; ++j) {
            const double ph = std::fmod(rotStep[j] * static_cast<double>(t), 2.0 * std::numbers::pi);
            Y[j] = X[src[j]] * amp[j] * std::polar(1.0, ph);
            ePred += std::norm(Y[j]);
            eExist += std::norm(X[kc + j]);
        }
        const double g = ePred > 0.0 ? std::sqrt(std::max(0.0, 1.0 - eExist / ePred)) : 0.0;
        for (std::size_t k = 0; k <= half; ++k) X[k] = 0.0;
        for (std::size_t j = 0; j < J; ++j) X[kc + j] = g * Y[j];
    });
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "Share of the synthesised high band that is mixed in"},
        {"level_db", "Rebuild level", Unit::Decibels, -24.0, 0.0, -6.0, "Level of the rebuild re the extrapolated treble slope"},
        {"max_hz", "Rebuild top", Unit::Hertz, 8000.0, 24000.0, 20000.0, "Highest rebuilt frequency (limited to 0.98 x Nyquist)"},
    };
}
} // namespace

AirEngine::AirEngine() : params_(makeSpecs()) {}

EngineCapabilities AirEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.air";
    c.name = "CounterWave Air";
    c.version = "0.1.0";
    c.algorithm = "Long-term spectrum 1/6-octave drop test for an encoder low-pass (analysis); optional spectral band "
                  "replication of the octave below the cutoff with slope extrapolation and phase-coherent shifting "
                  "(SYNTHESISED content, labelled as such; no learned model)";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;            // no learned model is used
    c.estimatesMissingData = true;   // the rebuilt band is synthesised, not recovered
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> AirEngine::configure(double sr, int ch) {
    if (!(sr >= 16000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> AirEngine::setParameter(const std::string& id, double v) { return params_.set(id, v); }
std::expected<double, std::string> AirEngine::parameter(const std::string& id) const { return params_.get(id); }
void AirEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string AirEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> AirEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

AirConfig AirEngine::config() const {
    auto c = configForRate(sampleRate_);
    c.levelDb = params_.at("level_db");
    c.maxHz = std::min(params_.at("max_hz"), 0.98 * sampleRate_ / 2.0);
    return c;
}

DetectionResult AirEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.air";
    const auto cfg = config();
    for (int c = 0; c < in.channels(); ++c) {
        const auto a = analyzeAir(in.channel(c), in.sampleRate(), cfg);
        const std::string ch = std::to_string(c);
        r.diagnostics["cutoff_hz_ch" + ch] = a.cutoffHz;
        r.diagnostics["largest_drop_db_ch" + ch] = a.dropDb;
        r.diagnostics["largest_drop_at_hz_ch" + ch] = a.dropAtHz;
        r.diagnostics["air_ratio_db_ch" + ch] = a.airRatioDb;
        r.diagnostics["treble_slope_db_per_oct_ch" + ch] = a.slopeDbPerOct;
        if (!a.bandLimited()) continue;
        DetectedEvent ev;
        ev.channel = c;
        ev.start = 0;
        ev.length = in.channel(c).size();
        // a limit at or above 19 kHz is reported but not offered for a rebuild: there is almost nothing audible to add
        ev.kind = a.cutoffHz >= 19000.0 ? "band-limit-above-hearing" : "band-limit";
        ev.confidence = std::clamp((a.dropDb - cfg.minDropDb) / 20.0 + 0.5, 0.0, 1.0);
        ev.peakScore = a.cutoffHz;
        r.events.push_back(ev);
    }
    return r;
}

std::expected<ProcessReport, std::string> AirEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                             AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    for (int c = 0; c < in.channels(); ++c) {
        bool ok = false;
        for (const auto& e : approved.events) ok |= (e.channel == c && e.kind == "band-limit");
        if (!ok) continue;
        const auto& x = in.channel(c);
        const auto a = analyzeAir(x, in.sampleRate(), cfg);
        const auto add = rebuildHighBand(x, in.sampleRate(), a, cfg);
        auto& o = out.channel(c);
        double e = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            if (add[i] == 0.0) continue;
            o[i] = x[i] + w * add[i];
            e += w * w * add[i] * add[i];
            ++rep.samplesModified;
            ++rep.samplesEstimated;
        }
        ++rep.eventsRepaired;
        char buf[200];
        std::snprintf(buf, sizeof buf, "channel %d: SYNTHESISED high band %.0f-%.0f Hz added (not original information), "
                      "added RMS %.1f dBFS", c, a.cutoffHz, cfg.maxHz,
                      x.empty() || e <= 0.0 ? -300.0 : 10.0 * std::log10(e / static_cast<double>(x.size())));
        rep.notes.emplace_back(buf);
    }
    for (const auto& e : approved.events) rep.eventsSkipped += e.kind == "band-limit" ? 0 : 1;
    return rep;
}

} // namespace cw::air
