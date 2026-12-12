#pragma once
// cw.air: "lost air" (a hard treble cutoff) measurement and optional, clearly labelled high-band rebuild. Phase I.
//
// Measurement (always safe, analysis only): long-term power spectrum (4096-point STFT at 44.1/48 kHz). For every
// candidate frequency between 4 kHz and 0.98 x Nyquist, drop = median level in the 1/6 octave below minus median
// level in the 1/6 octave above. The largest drop is a band limit (an encoder low-pass, e.g. MP3 at 16-19 kHz) when it
// exceeds 25 dB: natural treble roll-off of instruments and rooms is far gentler. Also reported: air ratio
// (10 kHz .. min(20 kHz, cutoff) energy re 1-4 kHz) and the long-term slope of the octave below the cutoff.
// A limit at or above 19 kHz is reported as "band-limit-above-hearing" (report only); below that as "band-limit".
//
// Rebuild (estimates missing data, OFF by default, only on an approved "band-limit" event): spectral band
// replication. Per STFT frame (2048, hop 512), the octave just below the cutoff is copied upward in one or more
// patches until max_hz, each bin tilted by the measured slope over the distance it moved and set level_db below that
// extrapolation. Phases advance by the exact per-frame correction for a shift of d bins (pi/2 x d per hop at
// 75% overlap), so each patch stays coherent across frames. A raised-cosine fade over the first 1/12 octave avoids an
// edge, and a frame that already carries energy above the cutoff gets only what is missing up to the extrapolated
// level. The rebuild is returned as a separate "added" signal and mixed in as x + strength x added: below the cutoff
// the audio is unchanged apart from window leakage. The added content is NOT recovered original information: it is
// synthesised from the band below, and is labelled so in every report.
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::air {

struct AirConfig {
    std::size_t analysisFft = 4096;
    std::size_t fftSize = 2048;
    std::size_t hop = 512;
    double minCutoffHz = 4000.0;
    double minDropDb = 25.0;
    double levelDb = -6.0;  // rebuild level re the extrapolated envelope
    double maxHz = 20000.0; // rebuild top
};
AirConfig configForRate(double sampleRate);

struct AirAnalysis {
    double cutoffHz = 0.0;   // 0 = no band limit found
    double dropDb = 0.0;     // largest 1/6-octave drop found (also when below the threshold)
    double dropAtHz = 0.0;
    double slopeDbPerOct = 0.0; // long-term slope of the octave below the cutoff (or below 0.98 Nyquist)
    double airRatioDb = -300.0; // 10 kHz .. min(20 kHz, cutoff or Nyquist) energy re 1-4 kHz
    bool bandLimited() const { return cutoffHz > 0.0; }
};
AirAnalysis analyzeAir(const std::vector<double>& x, double sampleRate, const AirConfig& cfg);

// The synthesised high band only (same length as x). Empty content when no rebuild is possible.
std::vector<double> rebuildHighBand(const std::vector<double>& x, double sampleRate, const AirAnalysis& a, const AirConfig& cfg);

class AirEngine final : public IEngine {
public:
    AirEngine();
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
    AirConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::air
