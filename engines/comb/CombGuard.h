#pragma once
// cw.comb: COMB GUARD (rack module 19, CODEC RECOVERY). Finds and removes a FIXED comb filter inside a channel: the
// signal plus a short copy of itself (x[n] + a x[n - D], D = 0.7 .. 12 ms), which notches the spectrum at evenly
// spaced frequencies and sounds hollow / "phasey". Two copies of a part a few ms apart (a doubled vocal, a
// mis-aligned room mic, a phase-shifting codec stage) cause it.
//
// 1. Real cepstrum of every frame (N = 4096 at 48 kHz, hop N/4): c = IFFT(ln |X|). A comb 1 + a z^-D adds a/2 at
//    quefrency D in EVERY frame; notes move their pitch peaks around, so the median over the loud frames (energy
//    above the 30th percentile) keeps only what is fixed. (repair list, item 13: median, was mean. The mean read a comb 17-19% low on
//    a full mix, because frames of a few sparse partials show the ripple only at those partials.)
// 2. The smooth part of that cepstrum (spectral envelope) is removed with a 31-sample running median over
//    0.05 .. 14 ms. Strength a = 2 x the excess at the peak (sign kept), delay refined by a parabola through the peak.
//    z = |excess| / (1.4826 x MAD of the excess over the search range).
// 3. Persistence: share of loud frames whose own excess at D (+-1 sample) is above 3 x that frame's MAD.
// 4. Rahmonic test: log(1 + a z^-D) = a z^-D - (a^2/2) z^-2D + ..., so a real comb shows -a/2 times its peak at
//    2D. A held note whose period is D (e.g. a 110 Hz bass note at 9.07 ms, a plucked string at 6.8 ms) shows a
//    POSITIVE second peak (+0.27 .. +0.47 x) instead. Rule: |ratio + a/2| <= 0.2.
// 5. Decision ("comb-filter", offered): |a| >= 0.12, z >= 15 (20 before v1.3.1), persistence >= 0.6, rahmonic test passed. Calibration (Python prototype and
//    tests/integration/test_comb_guard.cpp): planted combs 0.7 - 8 ms with |a| 0.15 - 0.5 are found within 1 sample
//    and 0.03 in a, persistence 85 - 100 %; Dead Silence, Different Devils, Fingertips (mix and vocal stem) and
//    "We have just begun" peak at |a| <= 0.07 and are not offered. Below 0.7 ms the spectral envelope leaks into
//    the cepstrum (a synthetic mix with no comb reads a = 0.07 at 0.44 ms), so shorter delays are not judged.
// 6. Repair: the exact inverse of the measured comb, y[n] = x[n] - s a y[n - D] (D fractional, linear interpolation),
//    s = strength. Stable for |a| < 1; a is clamped to 0.9. It changes nothing else: no comb, no change.
// It does NOT fix a comb whose delay moves (flanging / swirl); that is reported by nothing here.
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::comb {

struct CombConfig {
    std::size_t fftSize = 4096;
    std::size_t hop = 1024;
    double minDelayMs = 0.7;
    double maxDelayMs = 12.0;
    double minGain = 0.12;
    double minZ = 15.0;          // v1.3.1: was 20; a 0.25 comb on a full mix scored 19.9 (rahmonic + persistence still guard)
    double minPersistence = 0.6;
    double maxRahmonicError = 0.2; // |excess(2D)/excess(D) - (-a/2)|
};
CombConfig configForRate(double sampleRate);

struct CombEstimate {
    double delaySamples = 0.0;  // fractional
    double delayMs = 0.0;
    double gain = 0.0;          // a (signed)
    double z = 0.0;
    double persistence = 0.0;   // 0..1
    double rahmonicRatio = 0.0; // excess at 2D / excess at D (true comb: -a/2; held note: positive, large)
    bool rahmonicOk = false;
    std::size_t framesUsed = 0;
    bool found = false;         // meets every decision rule
};

// Measures one channel.
CombEstimate estimateComb(const std::vector<double>& x, double sampleRate, const CombConfig& cfg);
// Inverse comb: y[n] = x[n] - s * a * y[n - D]. Returns x unchanged when s == 0 or a == 0.
std::vector<double> removeComb(const std::vector<double>& x, double delaySamples, double gain, double strength);

class CombEngine final : public IEngine {
public:
    CombEngine();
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
    CombConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::comb
