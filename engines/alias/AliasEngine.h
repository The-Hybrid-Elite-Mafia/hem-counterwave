// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#pragma once
// cw.alias: ALIAS GUARD (rack module 18). Removes the mirrored and shifted copies a bad sample-rate change leaves in a song (metallic, gritty top end that does not follow the key).
//
// How the copies are found, fitted and subtracted: MirrorFit.h. What it needs to act: a sharp mirror line in the pair map at one of the usual sample rates, copies whose size and phase, fitted on one half
// of the loudest minute, predict the other half, five times more of them than any unrelated rate explains, and at least -80 dB of them. Music, single tones, chip sounds and properly converted songs do not have that and come back bit-identical.
//
// What it cannot do: bring back sound that was folded down on top of itself when a song was made at a LOWER rate without a filter (the original is gone, there is nothing to compare with), or take the
// copies off one instrument inside a finished mix (use it on the stem). It does not brighten the top end a bad converter also dulls. Some lo-fi samplers do this on purpose: then leave it off.
#include "core/engine/Engine.h"
#include "engines/alias/MirrorFit.h"

namespace cw::alias {

// One whole-song finding ("mirror-images") with its numbers in the diagnostics, or none.
DetectionResult toDetection(const MirrorModel& m, const AudioBuffer& x);

class AliasEngine final : public IEngine {
public:
    AliasEngine();
    EngineCapabilities capabilities() const override;
    std::expected<void, std::string> configure(double sampleRateHz, int channels) override;
    std::expected<void, std::string> setParameter(const std::string& id, double value) override;
    std::expected<double, std::string> parameter(const std::string& id) const override;
    bool bypassed() const override { return bypassed_; }
    void setBypassed(bool b) override { bypassed_ = b; }
    DetectionResult detect(const AudioBuffer& in) const override;
    std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved, AudioBuffer& out) const override;
    // The same with a fit that is already there (Continuum keeps it from the detection).
    std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved, const MirrorModel& m, AudioBuffer& out) const;
    std::size_t latencySamples() const override { return 0; }
    void reset() override;
    std::string serialize() const override;
    std::expected<void, std::string> deserialize(const std::string& state) override;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
};

} // namespace cw::alias
