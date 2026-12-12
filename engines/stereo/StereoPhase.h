#pragma once
// cw.stereo: stereo / phase forensics with three exact, reversible fixes. Phase J.
//
// Measurement: Welch-averaged cross- and auto-spectra of L and R (16384-point Hann segments, 50% overlap at
// 44.1/48 kHz). From them: normalised cross-correlation for lags within +-5 ms (inverse FFT of the averaged
// cross-spectrum), band correlations at lag 0 (bass < 150 Hz, 150 Hz-2 kHz, > 2 kHz), width (side re mid energy) and
// mono loss (energy of (L+R)/2 re the mean of L and R energies).
//
// Defects offered for repair (all other findings are report-only):
//  "polarity-inverted"  broadband correlation at lag 0 below -0.2 AND bass correlation below -0.5: one channel is
//                       upside down. Fix: negate R (exact).
//  "channel-delay"      the correlation peak sits at a lag of 1..240 samples, reaches 0.5, and beats lag 0 by 0.1:
//                       one whole channel is late. Fix: advance the late channel by that many samples (its last
//                       samples become silence; nothing is resampled).
//  "bass-out-of-phase"  bass correlation below -0.3 while the full band is not inverted: low end cancels in mono.
//                       Fix: R's bins below 150 Hz are rotated by 180 degrees, sweeping back to 0 degrees between
//                       150 and 200 Hz (unit-magnitude rotation: no level change in R, only phase).
// Intentionally wide or decorrelated mixes (correlation near 0) raise nothing.
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::stereo {

struct StereoConfig {
    std::size_t segment = 16384;
    double maxLagMs = 5.0;
    double bassHz = 150.0;
    double bassFixTopHz = 200.0;
};
StereoConfig configForRate(double sampleRate);

struct StereoAnalysis {
    double corr0 = 0.0;            // broadband normalised correlation at lag 0
    double bestCorr = 0.0;         // largest correlation within +-maxLag
    long bestLag = 0;              // samples; > 0: R lags behind L
    double bassCorr = 0.0, midCorr = 0.0, highCorr = 0.0;
    double widthDb = -300.0;       // side energy re mid energy
    double monoLossDb = 0.0;       // mono sum energy re mean channel energy (0 dB = no loss for identical channels: -0 dB)
    bool valid = false;
};
StereoAnalysis analyzeStereo(const std::vector<double>& l, const std::vector<double>& r, double sampleRate, const StereoConfig& cfg);

// Exact repairs (return new R, or new L and R for the delay)
std::vector<double> invertPolarity(const std::vector<double>& x);
void alignChannels(std::vector<double>& l, std::vector<double>& r, long lag); // lag > 0: R is advanced by lag
std::vector<double> flipBassPhase(const std::vector<double>& x, double sampleRate, const StereoConfig& cfg);

class StereoEngine final : public IEngine {
public:
    StereoEngine();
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
    StereoConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::stereo
