#pragma once
// HEM CounterWave Declick engine: AR-residual click/pop detection + model-based
// gap reconstruction, applied as a bounded correction  y = x + w * (s_hat - x).
#include "core/engine/Engine.h"
#include "engines/declick/ArInterpolators.h"
#include "engines/declick/ClickDetector.h"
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
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::declick
