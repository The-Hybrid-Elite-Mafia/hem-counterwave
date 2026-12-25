// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#pragma once
// cw.dropout: DYNAMIC INTEGRITY (rack module 20). Brings short level drop-outs back up: moments where the whole channel falls by 4 to 26 dB with sharp edges and comes back 25 to 300 ms later.
//
// How a drop-out is told from music, and how its gain and its edges are measured: LevelDrop.h. What it needs to act: notes that run on through BOTH edges and name the same gain there. The song is divided by
// that gain; nothing is made up, and nothing outside the drop-out changes.
//
// What it cannot do: bring back a stretch that is completely silent (Gap Recovery), find a drop-out in drums or hats alone (nothing runs on there), or one whose edge falls right on a hit or on a new note
// (in a stereo song: right on one that is not in the middle).
// It leaves alone: anything longer than 0.3 s, slow fades, pumping, dips that keep time (gates, chops, tremolo), and jumps to a LOUDER level (a new note looks the same).
#include "core/engine/Engine.h"
#include "engines/dropout/LevelDrop.h"

namespace cw::dropout {

// One "level-drop" event per drop-out and channel; peakScore = how deep it is, dB.
DetectionResult toDetection(const DropScan& s, const AudioBuffer& x);

class DropoutEngine final : public IEngine {
public:
    DropoutEngine();
    EngineCapabilities capabilities() const override;
    std::expected<void, std::string> configure(double sampleRateHz, int channels) override;
    std::expected<void, std::string> setParameter(const std::string& id, double value) override;
    std::expected<double, std::string> parameter(const std::string& id) const override;
    bool bypassed() const override { return bypassed_; }
    void setBypassed(bool b) override { bypassed_ = b; }
    DetectionResult detect(const AudioBuffer& in) const override;
    std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved, AudioBuffer& out) const override;
    // The same with a scan that is already there (Continuum keeps it from the detection).
    std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved, const DropScan& scan, AudioBuffer& out) const;
    std::size_t latencySamples() const override { return 0; }
    void reset() override;
    std::string serialize() const override;
    std::expected<void, std::string> deserialize(const std::string& state) override;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
};

} // namespace cw::dropout
