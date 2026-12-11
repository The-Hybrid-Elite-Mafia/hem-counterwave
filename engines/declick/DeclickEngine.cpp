#include "engines/declick/DeclickEngine.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace cw::declick {

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Correction strength", Unit::Percent, 0.0, 100.0, 0.0,
         "Weight w of the correction y = x + w(s_hat - x). 0% leaves audio bit-identical."},
        {"sensitivity_k", "Detection threshold", Unit::Ratio, 3.0, 40.0, 8.0,
         "Robust-sigma multiple the AR prediction error must exceed (higher = fewer detections)."},
        {"ar_order", "AR model order", Unit::Count, 8.0, 96.0, 32.0, "Order p of the autoregressive model."},
        {"max_click_ms", "Maximum click length", Unit::Milliseconds, 0.1, 10.0, 2.0,
         "Longer suspect regions are treated as musical transients and left alone."},
        {"method", "Reconstruction method", Unit::Count, 0.0, 1.0, 0.0, "0 = LSAR (Janssen), 1 = forward/backward AR."},
        {"context_ms", "AR context per side", Unit::Milliseconds, 2.0, 100.0, 12.0,
         "Clean audio used on each side of a gap to estimate the AR model."},
    };
}
} // namespace

DeclickEngine::DeclickEngine() : params_(makeSpecs()) {}

EngineCapabilities DeclickEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.declick";
    c.name = "CounterWave Declick";
    c.version = "0.1.0";
    c.algorithm = "Burg AR(p) forward+backward prediction-error detection with robust MAD scaling; "
                  "LSAR (Janssen 1986) or forward/backward AR extrapolation for reconstruction";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = true;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DeclickEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> DeclickEngine::setParameter(const std::string& id, double v) {
    if ((id == "ar_order" || id == "method") && v != std::floor(v))
        return std::unexpected("parameter '" + id + "' must be a whole number");
    return params_.set(id, v);
}

std::expected<double, std::string> DeclickEngine::parameter(const std::string& id) const { return params_.get(id); }

void DeclickEngine::reset() {
    params_.resetToNeutral();
    bypassed_ = true;
}

DetectorConfig DeclickEngine::detectorConfig() const {
    DetectorConfig d;
    d.thresholdK = params_.at("sensitivity_k");
    d.arOrder = static_cast<std::size_t>(params_.at("ar_order"));
    // ~46 ms analysis blocks, scaled with sample rate, at least 8p.
    d.blockSamples = std::max<std::size_t>(8 * d.arOrder, toSamples(Milliseconds{46.0}, Hertz{sampleRate_}));
    d.maxClickSamples = std::max<std::size_t>(1, toSamples(Milliseconds{params_.at("max_click_ms")}, Hertz{sampleRate_}));
    d.padSamples = 2;
    d.mergeGapSamples = std::max<std::size_t>(4, d.arOrder / 4);
    return d;
}

DetectionResult DeclickEngine::detect(const AudioBuffer& in) const {
    DetectionResult r;
    r.engineId = "cw.declick";
    const auto cfg = [&] {
        DeclickEngine tmp = *this;
        tmp.sampleRate_ = in.sampleRate() > 0 ? in.sampleRate() : sampleRate_;
        return tmp.detectorConfig();
    }();
    std::size_t clicks = 0, longT = 0;
    for (int c = 0; c < in.channels(); ++c) {
        double sigma = 0.0;
        auto ev = detectClicks(in.channel(c), c, cfg, &sigma);
        for (auto& e : ev) (e.kind == "click" ? clicks : longT)++;
        r.events.insert(r.events.end(), ev.begin(), ev.end());
        r.diagnostics["ch" + std::to_string(c) + "_mean_residual_sigma"] = sigma;
    }
    r.diagnostics["clicks"] = static_cast<double>(clicks);
    r.diagnostics["long_transients_ignored"] = static_cast<double>(longT);
    return r;
}

std::expected<ProcessReport, std::string> DeclickEngine::process(const AudioBuffer& in, const DetectionResult& approved,
                                                                 AudioBuffer& out) const {
    ProcessReport rep;
    out = in; // exact copy: every sample not explicitly repaired stays bit-identical
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) {
        rep.notes.push_back(bypassed_ ? "engine bypassed: output identical to input" : "strength 0%: output identical to input");
        return rep;
    }
    const double sr = in.sampleRate();
    const std::size_t maxLen = std::max<std::size_t>(1, toSamples(Milliseconds{params_.at("max_click_ms")}, Hertz{sr}));
    const Method method = params_.at("method") == 0.0 ? Method::Lsar : Method::ForwardBackwardAr;
    const std::size_t order = static_cast<std::size_t>(params_.at("ar_order"));
    const std::size_t ctx = toSamples(Milliseconds{params_.at("context_ms")}, Hertz{sr});

    for (int c = 0; c < in.channels(); ++c) {
        std::vector<DetectedEvent> evs;
        for (const auto& e : approved.events)
            if (e.channel == c) evs.push_back(e);
        std::sort(evs.begin(), evs.end(), [](auto& a, auto& b) { return a.start < b.start; });
        auto& y = out.channel(c);
        const auto& x = in.channel(c);
        // Every suspect sample is excluded from AR estimation. Estimates are always computed from
        // the ORIGINAL input, so each repair is independent of strength and of processing order.
        std::vector<unsigned char> mask(x.size(), 0);
        for (const auto& e : evs)
            for (std::size_t i = e.start; i < std::min(x.size(), e.start + e.length); ++i) mask[i] = 1;

        for (const auto& e : evs) {
            if (e.kind != "click" || e.length > maxLen || e.start + e.length > x.size()) {
                ++rep.eventsSkipped;
                continue;
            }
            GapRequest req{e.start, e.length, order, ctx};
            auto g = reconstructGap(x, mask, req, method);
            if (!g.ok) {
                ++rep.eventsSkipped;
                rep.notes.push_back("skipped event at sample " + std::to_string(e.start) + ": " + g.failureReason);
                continue;
            }
            // Safety: abstain if the estimate is far louder than the surrounding clean audio (unstable model).
            double ctxPeak = 0.0;
            const std::size_t a0 = e.start >= ctx ? e.start - ctx : 0;
            const std::size_t a1 = std::min(x.size(), e.start + e.length + ctx);
            for (std::size_t i = a0; i < a1; ++i)
                if (!mask[i]) ctxPeak = std::max(ctxPeak, std::fabs(x[i]));
            double estPeak = 0.0;
            for (double v : g.estimate) estPeak = std::max(estPeak, std::fabs(v));
            if (estPeak > 2.0 * ctxPeak + 1e-9) {
                ++rep.eventsSkipped;
                rep.notes.push_back("abstained at sample " + std::to_string(e.start) + ": estimate exceeded 2x context peak");
                continue;
            }
            for (std::size_t i = 0; i < e.length; ++i) {
                const std::size_t n = e.start + i;
                const double corrected = x[n] + w * (g.estimate[i] - x[n]);
                if (corrected != y[n]) ++rep.samplesModified;
                y[n] = corrected;
            }
            rep.samplesEstimated += e.length;
            ++rep.eventsRepaired;
        }
    }
    return rep;
}

std::string DeclickEngine::serialize() const {
    std::ostringstream os;
    os << "# cw.declick 0.1.0\n";
    os << "bypassed=" << (bypassed_ ? 1 : 0) << '\n';
    os << params_.serialize();
    return os.str();
}

std::expected<void, std::string> DeclickEngine::deserialize(const std::string& state) {
    if (auto r = params_.deserialize(state); !r) return r;
    const auto pos = state.find("bypassed=");
    if (pos != std::string::npos) bypassed_ = state.compare(pos + 9, 1, "1") == 0;
    return {};
}

} // namespace cw::declick
