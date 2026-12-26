#pragma once
// HEM CounterWave Pulse / Thump engine: smooth pops and thumps that the click engine misses.
//
// Why: a smooth pulse (for example a half-sine 0.1-1.5 ms long) is predictable by an AR model, so its prediction
// error per sample stays small and the click detector (engines/declick) does not see it. Measured in the Phase H
// lab: most half-sine thumps were missed (reports/phase_FGH_report.md).
//
// Method: generalised likelihood-ratio test (matched filter) in the AR-whitened domain.
//  1. Per block, fit Burg AR(p) excluding samples already flagged; forward prediction error e = A(z) x.
//  2. A pulse d of known shape added at position t appears in e as h = A(z) d. For each candidate shape
//     (half-sines of L = 3 .. 64 samples at 44.1 kHz, scaled with the sample rate) and each start t,
//     z(t, L) = |sum_k e[t+k] h[k]| / (sigma_local * ||h||). This is the optimal detector for a known pulse
//     shape in Gaussian AR noise and collects the WHOLE pulse's evidence instead of one sample's.
//  3. sigma_local is the larger of the mean |e| just before and just after the pulse (as in the click detector),
//     so the onset of a pluck, a kick or a hi-hat is judged against its own loud side and is not flagged.
//  4. Local maxima above K become events [t-2, t+L+2]. Up to two passes, the second refits excluding the first
//     pass's events.
//  4b. Repair list (item 2): every candidate is then checked against the pulse model itself (the repair's own fit). A candidate whose
//     fitted bump is under 1% of the level around it is dropped (not audible, not a pop). A candidate is a "pulse" only
//     if the bump explains it AND explains it clearly better than a level step (the edge of a square or saw wave, a
//     hard note-off); otherwise it is a "protected-transient" and is never repaired. A candidate that marks only one
//     end of a long pulse gets a second, wider fit and is moved onto the whole pulse.
//  5. Roll protection: 5 or more confirmed pulses of one channel within 0.5 s are a musical pattern (roll, fast
//     figure) and are reported as "protected-transient", never repaired.
//  6. Repair: least-squares AR interpolation (LSAR) of each event region, other events masked from its context.
//     Every sample outside the events is returned bit-identical.
// Not handled: long low-frequency vinyl thumps (10-100 ms decaying oscillations). They look like 808s and kicks,
// and need their own protected engine.
#include "core/audio/AudioBuffer.h"
#include "core/engine/Engine.h"

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

namespace cw::dethump {

struct PulseConfig {
    double thresholdK = 12.0;           // matched-filter statistic threshold
    std::size_t arOrder = 32;
    std::size_t blockSamples = 2048;
    // half-sine template lengths (samples at 44.1 kHz). Repair list: every length up to 14 and every fourth up to 64 (was
    // 4, 8, 16, 32, 64). A smooth pulse shows in the whitened signal as two kinks, its start and its end; a template
    // 10% too long or short lines up with only one of them and loses half the evidence. Measured on the QA held
    // voice: 41 of 48 pulses found with five lengths, 46 of 48 with these.
    std::vector<std::size_t> lengths = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60, 64};
    std::size_t padSamples = 2;
    double minEventPeak = 0.001;        // -60 dBFS
    int passes = 2;
    double sideWeight = 1.0;            // weight of the two-sided onset protection in the local scale (0 = off)
};

PulseConfig configForRate(double sampleRate);

struct PulseEvent {
    std::size_t start = 0, length = 0;
    std::size_t templateLength = 0;
    double score = 0.0;
    double amplitude = 0.0;             // fitted pulse amplitude (signed)
};

std::vector<PulseEvent> detectPulses(const std::vector<double>& x, const PulseConfig& cfg);

class DethumpEngine final : public IEngine {
public:
    DethumpEngine();
    EngineCapabilities capabilities() const override;
    std::expected<void, std::string> configure(double sampleRateHz, int channels) override;
    std::expected<void, std::string> setParameter(const std::string& id, double value) override;
    std::expected<double, std::string> parameter(const std::string& id) const override;
    bool bypassed() const override { return bypassed_; }
    void setBypassed(bool b) override { bypassed_ = b; }
    DetectionResult detect(const AudioBuffer& in) const override;
    std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved,
                                                      AudioBuffer& out) const override;
    std::size_t latencySamples() const override { return 0; }
    void reset() override;
    std::string serialize() const override;
    std::expected<void, std::string> deserialize(const std::string& state) override;
    PulseConfig config() const;

private:
    // The repair itself, at strength 0..1. shared: one flag per approved event, 1 = both channels carry the same there, left alone (SideCheck.h).
    void repair(const AudioBuffer& in, const std::vector<DetectedEvent>& approved, double strength, AudioBuffer& out, ProcessReport& rep,
                std::vector<unsigned char>& shared) const;
    ParameterSet params_;
    bool bypassed_ = true;
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::dethump
