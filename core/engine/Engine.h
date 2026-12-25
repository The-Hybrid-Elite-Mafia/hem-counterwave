#pragma once
// Standardised restoration-engine contract (spec Section 26).
//
// Every engine declares its capabilities honestly (e.g. realtimeCapable=false for
// offline-only algorithms, generative=false for non-generative ones). Parameters are
// validated against their declared range before they can reach DSP code.
#include "core/audio/AudioBuffer.h"
#include "core/engine/Units.h"

#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace cw {

struct ParameterSpec {
    std::string id;
    std::string label;
    Unit unit = Unit::Ratio;
    double min = 0.0;
    double max = 1.0;
    double neutral = 0.0; // value on first launch / new project (zero-state rule, Section 30)
    std::string description;
};

struct EngineCapabilities {
    std::string id;
    std::string name;
    std::string version;
    std::string algorithm;       // plain description of the actual algorithm used
    bool modifiesAudio = false;  // false => analysis-only service
    bool realtimeCapable = false;
    bool generative = false;     // true only for engines that synthesise new content via learned models
    bool estimatesMissingData = false; // true if output contains statistically estimated samples
    std::vector<ParameterSpec> parameters;
};

// One suspected defect located by an engine.
struct DetectedEvent {
    int channel = 0;
    std::size_t start = 0;  // first affected sample (inclusive)
    std::size_t length = 0; // number of samples
    double confidence = 0.0; // heuristic 0..1, NOT a calibrated probability
    double peakScore = 0.0;  // detector statistic at its peak (engine-specific, documented)
    std::string kind;        // "click" (repairable); "zc-tick" (report-only by default), "long-transient", "protected-transient" (left alone)
    std::string genomeId;    // HEM Artifact Genome fingerprint id when the event matches one (e.g. "HEM-AG-0001")
    std::vector<double> pitchHz = {}; // cw.warble: the pitch line of the note the event is about; empty for all others
    double loHz = 0.0, hiHz = 0.0;    // cw.surgeon: the band of the box; 0 for all others
};

// Event kinds repaired by default. Everything else is reported only. "zc-tick" (Artifact Genome HEM-AG-0001) is
// report-only since 2026-12-11: the producer later judged the original audio fine, so the defect is unconfirmed.
// It can still be repaired explicitly with the declick parameter repair_zc_ticks = 1.
inline bool isRepairable(const DetectedEvent& e) { return e.kind == "click"; }

struct DetectionResult {
    std::string engineId;
    std::vector<DetectedEvent> events;
    std::map<std::string, double> diagnostics; // measured numbers only
};

struct ProcessReport {
    std::uint64_t samplesModified = 0;
    std::uint64_t samplesEstimated = 0; // samples replaced by model-based estimates
    std::uint64_t eventsRepaired = 0;
    std::uint64_t eventsSkipped = 0;    // events the engine declined (abstained) to repair
    std::map<std::string, std::uint64_t> methodWins; // competing engines: how many events each method repaired
    std::vector<std::string> notes;
};

class IEngine {
public:
    virtual ~IEngine() = default;

    virtual EngineCapabilities capabilities() const = 0;
    virtual std::expected<void, std::string> configure(double sampleRateHz, int channels) = 0;
    virtual std::expected<void, std::string> setParameter(const std::string& id, double value) = 0;
    virtual std::expected<double, std::string> parameter(const std::string& id) const = 0;
    virtual bool bypassed() const = 0;
    virtual void setBypassed(bool b) = 0;

    // Analysis: never modifies audio.
    virtual DetectionResult detect(const AudioBuffer& in) const = 0;
    // Offline processing of approved events. When bypassed (or strength 0) out == in exactly.
    virtual std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved,
                                                              AudioBuffer& out) const = 0;

    virtual std::size_t latencySamples() const = 0;
    virtual void reset() = 0;
    virtual std::string serialize() const = 0;
    virtual std::expected<void, std::string> deserialize(const std::string& state) = 0;
};

// Non-finite samples (NaN, +-Inf) never reach an engine's DSP: they read as silence (0.0). The constructor scans the
// buffer once and makes a cleaned copy only when it finds one, so every finite buffer passes through untouched (no
// copy, bypass and 0 % stay bit-identical). The file loaders already replace non-finite samples on import; this keeps
// the engine API itself safe (one bad sample used to spread through whole songs in some engines).
class FiniteInput {
public:
    explicit FiniteInput(const AudioBuffer& in);
    const AudioBuffer& get() const noexcept { return copy_ ? *copy_ : in_; }
    std::size_t replaced() const noexcept { return replaced_; }

private:
    const AudioBuffer& in_;
    std::optional<AudioBuffer> copy_;
    std::size_t replaced_ = 0;
};

// Shared helper: validated parameter store.
class ParameterSet {
public:
    explicit ParameterSet(std::vector<ParameterSpec> specs);
    std::expected<void, std::string> set(const std::string& id, double v);
    std::expected<double, std::string> get(const std::string& id) const;
    double at(const std::string& id) const; // id must exist (internal use)
    const std::vector<ParameterSpec>& specs() const noexcept { return specs_; }
    void resetToNeutral();
    std::string serialize() const;
    std::expected<void, std::string> deserialize(const std::string& text);

private:
    std::vector<ParameterSpec> specs_;
    std::map<std::string, double> values_;
};

} // namespace cw
