#pragma once
// HEM CounterWave Declick engine: AR-residual click/pop detection + model-based
// gap reconstruction, applied as a bounded correction  y = x + w * (s_hat - x).
#include "core/engine/Engine.h"
#include "engines/declick/ArInterpolators.h"
#include "engines/declick/ClickDetector.h"
#include "engines/declick/OneSidedClicks.h"
#include "engines/declick/ZeroCrossTicks.h"

namespace cw::declick {

class DeclickEngine final : public IEngine {
public:
    DeclickEngine();

    EngineCapabilities capabilities() const override;
    std::expected<void, std::string> configure(double sampleRateHz, int channels) override;
    std::expected<void, std::string> setParameter(const std::string& id, double value) override;
    std::expected<double, std::string> parameter(const std::string& id) const override;
    bool bypassed() const override { return bypassed_; }
    void setBypassed(bool b) override { bypassed_ = b; }

    DetectionResult detect(const AudioBuffer& in) const override;
    std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved,
                                                      AudioBuffer& out) const override;

    std::size_t latencySamples() const override { return 0; } // offline engine: no streaming latency
    void reset() override;
    std::string serialize() const override;
    std::expected<void, std::string> deserialize(const std::string& state) override;

    DetectorConfig detectorConfig() const;

private:
    // The repair itself, at strength 0..1. shared: one flag per approved event, 1 = both channels carry the same there, left alone (SideCheck.h).
    void repair(const AudioBuffer& in, const std::vector<DetectedEvent>& approved, double strength, AudioBuffer& out, ProcessReport& rep,
                std::vector<unsigned char>& shared, const std::vector<OneSidedClick>* oneSidedClicks = nullptr) const; // those of 'in', if known already
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::declick
