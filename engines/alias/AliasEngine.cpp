// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "engines/alias/AliasEngine.h"

#include <algorithm>
#include <cstdio>

namespace cw::alias {
namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {{"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "How much of the fitted copies is subtracted"}};
}
bool asked(const DetectionResult& d) {
    return std::any_of(d.events.begin(), d.events.end(), [](const DetectedEvent& e) { return e.kind == "mirror-images"; });
}
} // namespace

DetectionResult toDetection(const MirrorModel& m, const AudioBuffer& x) {
    DetectionResult r;
    r.engineId = "cw.alias";
    r.diagnostics["mirror_images_found"] = m.found ? 1.0 : 0.0;
    if (m.oldRate > 0.0) {
        r.diagnostics["old_rate_hz"] = m.oldRate;
        r.diagnostics["explained_share"] = m.explained;
        r.diagnostics["images_db_re_song"] = m.imageDb;
        r.diagnostics["known_converter"] = m.known.empty() ? 0.0 : 1.0;
    }
    if (!m.found) return r;
    DetectedEvent e;
    e.channel = 0;
    e.start = 0;
    e.length = x.frames();
    e.kind = "mirror-images";
    e.confidence = std::clamp(m.explained / 0.1, 0.0, 1.0);
    e.peakScore = m.oldRate;
    r.events.push_back(std::move(e));
    return r;
}

AliasEngine::AliasEngine() : params_(makeSpecs()) {}

EngineCapabilities AliasEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.alias";
    c.name = "CounterWave Alias Guard";
    c.version = "0.1.0";
    c.algorithm = "Coherent mirror-pair map (old sample rate), least-squares gains of the shifted copies with a held-out check or the known response of a common converter, subtraction";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> AliasEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    return {};
}
std::expected<void, std::string> AliasEngine::setParameter(const std::string& id, double v) { return params_.set(id, v); }
std::expected<double, std::string> AliasEngine::parameter(const std::string& id) const { return params_.get(id); }
void AliasEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string AliasEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> AliasEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

DetectionResult AliasEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    return toDetection(fitMirrors(finite.get()), finite.get());
}

std::expected<ProcessReport, std::string> AliasEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved, AudioBuffer& out) const {
    if (bypassed_ || params_.at("strength") == 0.0 || !asked(approved)) return process(inRaw, approved, MirrorModel{}, out);
    const FiniteInput finite(inRaw);
    return process(finite.get(), approved, fitMirrors(finite.get()), out);
}

std::expected<ProcessReport, std::string> AliasEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved, const MirrorModel& m, AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    if (!asked(approved)) return rep;
    if (!m.found) { rep.eventsSkipped = approved.events.size(); return rep; }
    const AudioBuffer y = removeMirrors(in, m);
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) {
            const double a = in.channel(c)[i], b = y.channel(c)[i];
            if (a == b) continue;
            out.channel(c)[i] = w == 1.0 ? b : a + w * (b - a);
            ++rep.samplesModified;
        }
    rep.eventsRepaired = 1;
    char buf[220];
    std::snprintf(buf, sizeof buf, "copies of a bad change from %.0f Hz (%s), %.1f dB under the song, subtracted at %.0f%%", m.oldRate, m.known.empty() ? "fitted" : m.converter, -m.imageDb, 100.0 * w);
    rep.notes.emplace_back(buf);
    return rep;
}

} // namespace cw::alias
