// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "engines/dropout/DropoutEngine.h"

#include <algorithm>
#include <cstdio>

namespace cw::dropout {
namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {{"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "How far each drop-out is brought back up"}};
}
} // namespace

DetectionResult toDetection(const DropScan& s, const AudioBuffer& x) {
    DetectionResult r;
    r.engineId = "cw.dropout";
    r.diagnostics["drop_outs"] = static_cast<double>(s.drops.size());
    r.diagnostics["dips_in_time_left_alone"] = static_cast<double>(s.rhythmic);
    double deepest = 0.0;
    for (const Drop& d : s.drops) {
        std::size_t a = 0, b = 0;
        reach(d, x.frames(), a, b);
        if (b <= a) continue;
        DetectedEvent e;
        e.channel = d.channel;
        e.start = a;
        e.length = b - a;
        e.kind = "level-drop";
        e.confidence = std::clamp(1.0 - d.errorDb, 0.0, 1.0);
        e.peakScore = -d.gainDb;
        deepest = std::max(deepest, -d.gainDb);
        r.events.push_back(std::move(e));
    }
    if (!r.events.empty()) r.diagnostics["deepest_db"] = deepest;
    return r;
}

DropoutEngine::DropoutEngine() : params_(makeSpecs()) {}

EngineCapabilities DropoutEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.dropout";
    c.name = "CounterWave Dynamic Integrity";
    c.version = "0.1.0";
    c.algorithm = "Two-sided autoregressive gain test per 750 Hz band across each edge, both edges must name the same gain, edge times from the notes running through, division by the gain";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DropoutEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    return {};
}
std::expected<void, std::string> DropoutEngine::setParameter(const std::string& id, double v) { return params_.set(id, v); }
std::expected<double, std::string> DropoutEngine::parameter(const std::string& id) const { return params_.get(id); }
void DropoutEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string DropoutEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> DropoutEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

DetectionResult DropoutEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    return toDetection(findDrops(finite.get()), finite.get());
}

std::expected<ProcessReport, std::string> DropoutEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved, AudioBuffer& out) const {
    if (bypassed_ || params_.at("strength") == 0.0 || approved.events.empty()) return process(inRaw, approved, DropScan{}, out);
    const FiniteInput finite(inRaw);
    return process(finite.get(), approved, findDrops(finite.get()), out);
}

std::expected<ProcessReport, std::string> DropoutEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved, const DropScan& scan, AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    double deepest = 0.0;
    for (const auto& e : approved.events) {
        if (e.kind != "level-drop") continue;
        const auto d = std::find_if(scan.drops.begin(), scan.drops.end(), [&](const Drop& q) {
            return q.channel == e.channel && q.start < static_cast<double>(e.start + e.length) && q.end > static_cast<double>(e.start);
        });
        std::size_t a = 0, b = 0;
        if (d != scan.drops.end() && d->channel >= 0 && d->channel < in.channels()) reach(*d, in.frames(), a, b);
        if (b <= a) { ++rep.eventsSkipped; continue; }
        const auto& x = in.channel(d->channel);
        auto& y = out.channel(d->channel);
        for (std::size_t i = a; i < b; ++i) {
            const double fixed = x[i] / gainAt(*d, static_cast<double>(i)), v = w == 1.0 ? fixed : x[i] + w * (fixed - x[i]);
            if (v == x[i]) continue;
            y[i] = v;
            ++rep.samplesModified;
        }
        deepest = std::max(deepest, -d->gainDb);
        ++rep.eventsRepaired;
    }
    if (rep.eventsRepaired > 0) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "%zu level drop-out(s) of up to %.1f dB brought back up at %.0f%%", static_cast<std::size_t>(rep.eventsRepaired), deepest, 100.0 * w);
        rep.notes.emplace_back(buf);
    }
    return rep;
}

} // namespace cw::dropout
