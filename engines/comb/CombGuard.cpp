#include "engines/comb/CombGuard.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/Fft.h"
#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>

namespace cw::comb {

namespace {

double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    double m = *mid;
    if (v.size() % 2 == 0) m = 0.5 * (m + *std::max_element(v.begin(), mid));
    return m;
}

// Running median of odd width w (edges use the available samples).
std::vector<double> runningMedian(const std::vector<double>& v, std::size_t w) {
    std::vector<double> out(v.size());
    const std::size_t h = w / 2;
    std::vector<double> buf;
    buf.reserve(w);
    for (std::size_t i = 0; i < v.size(); ++i) {
        const std::size_t a = i >= h ? i - h : 0, b = std::min(v.size() - 1, i + h);
        buf.assign(v.begin() + static_cast<std::ptrdiff_t>(a), v.begin() + static_cast<std::ptrdiff_t>(b + 1));
        const auto mid = buf.begin() + static_cast<std::ptrdiff_t>(buf.size() / 2);
        std::nth_element(buf.begin(), mid, buf.end());
        out[i] = *mid;
    }
    return out;
}

double madOf(const std::vector<double>& v) {
    const double m = median(v);
    std::vector<double> d(v.size());
    for (std::size_t i = 0; i < v.size(); ++i) d[i] = std::fabs(v[i] - m);
    return 1.4826 * median(std::move(d));
}

constexpr std::size_t kMedianWidth = 31;

} // namespace

CombConfig configForRate(double sr) {
    CombConfig c;
    c.fftSize = sr <= 64000.0 ? 4096 : (sr <= 128000.0 ? 8192 : 16384);
    c.hop = c.fftSize / 4;
    return c;
}

CombEstimate estimateComb(const std::vector<double>& x, double sr, const CombConfig& cfg) {
    CombEstimate est;
    const std::size_t n = cfg.fftSize;
    const std::size_t half = n / 2;
    // quefrency window kept per frame: 0.05 .. 14 ms (wide, for the median baseline), searched in min..max delay
    const auto qLo = static_cast<std::size_t>(std::max(1.0, std::round(0.05e-3 * sr)));
    // (up to 2 x the longest delay + 1 ms, so the second rahmonic of every candidate is inside the window)
    const auto qHi = std::min(half - 1, static_cast<std::size_t>(std::round(std::max(14.0, 2.0 * cfg.maxDelayMs + 1.0) * 1e-3 * sr)));
    const auto sLo = static_cast<std::size_t>(std::ceil(cfg.minDelayMs * 1e-3 * sr));
    const auto sHi = std::min(qHi - kMedianWidth / 2, static_cast<std::size_t>(std::floor(cfg.maxDelayMs * 1e-3 * sr)));
    if (x.size() < n * 2 || qHi <= qLo + kMedianWidth || sHi <= sLo + 2) return est;
    const std::size_t width = qHi - qLo + 1;

    const stft::FrameSource source(x, n, cfg.hop);
    std::vector<float> ceps(source.frames() * width); // frames x width
    std::vector<double> energy(source.frames());
    par::forEach(source.frames(), [&](std::size_t f) { // every frame on its own
        std::vector<std::complex<double>> X, buf(n);
        source.load(f, X);
        double e = 0.0, pmax = 0.0;
        for (std::size_t k = 0; k <= half; ++k) {
            const double p = std::norm(X[k]);
            e += p;
            pmax = std::max(pmax, p);
        }
        const double floor = pmax * 1e-12 + 1e-30;
        for (std::size_t k = 0; k <= half; ++k) buf[k] = 0.5 * std::log(std::norm(X[k]) + floor);
        for (std::size_t k = half + 1; k < n; ++k) buf[k] = buf[n - k];
        fft::inverse(buf);
        energy[f] = e;
        for (std::size_t q = qLo; q <= qHi; ++q) ceps[f * width + q - qLo] = static_cast<float>(buf[q].real());
    });
    const std::size_t frames = energy.size();
    if (frames < 8) return est;
    std::vector<double> es = energy;
    std::sort(es.begin(), es.end());
    const double eGate = es[static_cast<std::size_t>(0.3 * static_cast<double>(frames - 1))];
    std::vector<std::size_t> active;
    for (std::size_t f = 0; f < frames; ++f)
        if (energy[f] > eGate && energy[f] > 0.0) active.push_back(f);
    if (active.size() < 8) return est;

    // Repair list, item 13: the MEDIAN over the loud frames, not the mean. A comb shows its full a/2 only in
    // frames whose spectrum is dense (drums, noise, chords); in a frame of a few sparse partials the ripple is only
    // sampled at those partials and reads low, and a pitched note adds a large value of its own at its period. The
    // mean is dragged by both. Measured on the QA mix (3 seeds): a 0.15 / 0.3 / 0.6 comb read 0.12-0.13 / 0.25 /
    // 0.49 with the mean (z 13-14 for the light one, under the limit of 15) and 0.13-0.14 / 0.28-0.29 / 0.59-0.60
    // with the median (z 16.6-17.7). No decision limit was changed.
    std::vector<double> mean(width, 0.0);
    {
        par::forEach(width, [&](std::size_t i) {
            std::vector<double> col(active.size());
            for (std::size_t a = 0; a < active.size(); ++a) col[a] = ceps[active[a] * width + i];
            mean[i] = median(col);
        });
    }
    const auto base = runningMedian(mean, kMedianWidth);
    std::vector<double> excess(width);
    for (std::size_t i = 0; i < width; ++i) excess[i] = mean[i] - base[i];

    const std::size_t i0 = sLo - qLo, i1 = sHi - qLo;
    std::vector<double> search(excess.begin() + static_cast<std::ptrdiff_t>(i0), excess.begin() + static_cast<std::ptrdiff_t>(i1 + 1));
    const double mad = madOf(search);
    std::size_t best = i0;
    for (std::size_t i = i0; i <= i1; ++i)
        if (std::fabs(excess[i]) > std::fabs(excess[best])) best = i;
    const double peak = excess[best];
    // parabolic refinement of the delay (on |excess|)
    double frac = 0.0;
    if (best > 0 && best + 1 < width) {
        const double ym = std::fabs(excess[best - 1]), y0 = std::fabs(peak), yp = std::fabs(excess[best + 1]);
        const double den = ym - 2.0 * y0 + yp;
        if (den < 0.0) frac = std::clamp(0.5 * (ym - yp) / den, -0.5, 0.5);
    }
    est.delaySamples = static_cast<double>(best + qLo) + frac;
    est.delayMs = 1000.0 * est.delaySamples / sr;
    est.gain = 2.0 * peak;
    est.z = mad > 0.0 ? std::fabs(peak) / mad : 0.0;
    est.framesUsed = active.size();
    // rahmonic: log(1 + a z^-D) = a z^-D - a^2/2 z^-2D + ..., so a true comb puts -a^2/4 at 2D (ratio -a/2 to the
    // peak). A held note with period D puts a POSITIVE peak of similar size at 2D (its next harmonic spacing).
    {
        const double d2 = 2.0 * est.delaySamples - static_cast<double>(qLo);
        const auto c2 = static_cast<std::size_t>(std::llround(d2));
        double r = 0.0;
        if (c2 >= 1 && c2 + 1 < width)
            for (std::size_t j = c2 - 1; j <= c2 + 1; ++j)
                if (std::fabs(excess[j]) > std::fabs(r)) r = excess[j];
        est.rahmonicRatio = peak != 0.0 ? r / peak : 0.0;
    }

    // persistence: per loud frame, its own excess at the delay (+-1 sample, same sign) vs 3 x its MAD
    std::size_t hits = 0;
    const double sgn = peak >= 0.0 ? 1.0 : -1.0;
    std::vector<unsigned char> hit(active.size(), 0);
    par::forEach(active.size(), [&](std::size_t a) {
        const std::size_t f = active[a];
        std::vector<double> fr(width);
        for (std::size_t i = 0; i < width; ++i) fr[i] = ceps[f * width + i];
        const auto b = runningMedian(fr, kMedianWidth);
        std::vector<double> ex(i1 - i0 + 1);
        for (std::size_t i = i0; i <= i1; ++i) ex[i - i0] = fr[i] - b[i];
        std::vector<double> absEx(ex.size());
        for (std::size_t i = 0; i < ex.size(); ++i) absEx[i] = std::fabs(ex[i]);
        const double fmad = 1.4826 * median(absEx);
        double v = -1e300;
        for (std::size_t j = best > i0 ? best - 1 : best; j <= std::min(best + 1, i1); ++j) v = std::max(v, sgn * (fr[j] - b[j]));
        hit[a] = v > 3.0 * fmad ? 1 : 0;
    });
    for (auto h : hit) hits += h;
    est.persistence = static_cast<double>(hits) / static_cast<double>(active.size());
    est.rahmonicOk = std::fabs(est.rahmonicRatio + 0.5 * est.gain) <= cfg.maxRahmonicError;
    est.found = std::fabs(est.gain) >= cfg.minGain && est.z >= cfg.minZ && est.persistence >= cfg.minPersistence &&
                est.rahmonicOk;
    return est;
}

std::vector<double> removeComb(const std::vector<double>& x, double D, double a, double s) {
    const double g = std::clamp(a, -0.9, 0.9) * std::clamp(s, 0.0, 1.0);
    if (g == 0.0 || !(D >= 1.0)) return x;
    std::vector<double> y(x.size());
    const auto di = static_cast<std::size_t>(std::floor(D));
    const double fr = D - static_cast<double>(di);
    for (std::size_t i = 0; i < x.size(); ++i) {
        double d = 0.0;
        if (i >= di + 1) d = (1.0 - fr) * y[i - di] + fr * y[i - di - 1];
        else if (i >= di) d = (1.0 - fr) * y[i - di];
        y[i] = x[i] - g * d;
    }
    return y;
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "How much of the measured comb is undone"},
        {"min_gain", "Smallest comb offered", Unit::Ratio, 0.05, 0.9, 0.12,
         "Echo strength a (x + a x(t - D)) below which a comb is only reported"},
        {"force", "Offer repair even if the comb is not confirmed", Unit::Count, 0.0, 1.0, 0.0,
         "0 = only a confirmed fixed comb is offered (default); 1 = always offer the strongest one"},
    };
}
} // namespace

CombEngine::CombEngine() : params_(makeSpecs()) {}

EngineCapabilities CombEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.comb";
    c.name = "CounterWave Comb Guard";
    c.version = "0.1.0";
    c.algorithm = "Median real cepstrum of loud frames, running-median envelope removal, persistence test; exact inverse "
                  "(feedback) comb filter with fractional delay";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> CombEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> CombEngine::setParameter(const std::string& id, double v) {
    if (id == "force" && v != std::floor(v)) return std::unexpected("parameter 'force' must be 0 or 1");
    return params_.set(id, v);
}
std::expected<double, std::string> CombEngine::parameter(const std::string& id) const { return params_.get(id); }
void CombEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string CombEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> CombEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

CombConfig CombEngine::config() const {
    auto c = configForRate(sampleRate_);
    c.minGain = params_.at("min_gain");
    return c;
}

DetectionResult CombEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.comb";
    const auto cfg = configForRate(in.sampleRate());
    auto c2 = cfg;
    c2.minGain = params_.at("min_gain");
    const bool force = params_.at("force") >= 0.5;
    std::vector<CombEstimate> found(static_cast<std::size_t>(in.channels()));
    par::forEach(found.size(), [&](std::size_t c) { found[c] = estimateComb(in.channel(static_cast<int>(c)), in.sampleRate(), c2); });
    for (int c = 0; c < in.channels(); ++c) {
        const auto& e = found[static_cast<std::size_t>(c)];
        const std::string ch = std::to_string(c);
        r.diagnostics["comb_delay_ms_ch" + ch] = e.delayMs;
        r.diagnostics["comb_gain_ch" + ch] = e.gain;
        r.diagnostics["comb_z_ch" + ch] = e.z;
        r.diagnostics["comb_persistence_ch" + ch] = e.persistence;
        r.diagnostics["comb_rahmonic_ch" + ch] = e.rahmonicRatio;
        if (e.framesUsed == 0) continue;
        if (!e.found && !force && std::fabs(e.gain) < 0.75 * c2.minGain) continue; // nothing worth listing
        DetectedEvent ev;
        ev.channel = c;
        ev.start = 0;
        ev.length = in.frames();
        ev.kind = (e.found || force) ? "comb-filter" : "comb-unconfirmed";
        ev.confidence = std::clamp(e.persistence, 0.0, 1.0);
        ev.peakScore = e.delayMs;
        r.events.push_back(ev);
    }
    return r;
}

std::expected<ProcessReport, std::string> CombEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                              AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    auto cfg = configForRate(in.sampleRate());
    cfg.minGain = params_.at("min_gain");
    for (int c = 0; c < in.channels(); ++c) {
        bool ok = false;
        for (const auto& e : approved.events) ok |= e.channel == c && e.kind == "comb-filter";
        if (!ok) continue;
        const auto est = estimateComb(in.channel(c), in.sampleRate(), cfg);
        if (!(est.delaySamples >= 1.0) || est.gain == 0.0) continue;
        out.channel(c) = removeComb(in.channel(c), est.delaySamples, est.gain, w);
        for (std::size_t i = 0; i < in.frames(); ++i) rep.samplesModified += out.channel(c)[i] != in.channel(c)[i] ? 1 : 0;
        ++rep.eventsRepaired;
        char buf[200];
        std::snprintf(buf, sizeof buf, "channel %d: comb %.3f ms, a = %+.3f (z %.1f, persistence %.0f%%) undone at %.0f%%", c,
                      est.delayMs, est.gain, est.z, 100.0 * est.persistence, 100.0 * w);
        rep.notes.emplace_back(buf);
    }
    for (const auto& e : approved.events) rep.eventsSkipped += e.kind == "comb-filter" ? 0 : 1;
    return rep;
}

} // namespace cw::comb
