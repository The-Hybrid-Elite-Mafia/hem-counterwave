#pragma once
// cw.denoise: broadband noise floor (hiss, static) removal. Phase I.
//
// Model: x = s + n, with n a noise floor that is stationary or drifts slowly (seconds), and spectrally smooth.
//
// 1. Noise power per bin is tracked by minimum statistics (Martin 2001): power smoothed over ~40 ms, minimum over a
//    centred ~1.5 s window. The minimum is biased low; the bias factor is not guessed, it is measured once by running
//    the identical estimator on deterministic white Gaussian noise (calibratedBias()).
// 2. Music guards: a tracked level may not exceed 2x its own file median (a held note is not a floor), nor 2x the
//    25th percentile of the neighbouring bins within +-1/6 octave (noise is smooth across frequency, harmonics stand
//    out of their neighbourhood).
// 3. Decision: the floor is reported only when it is stationary: in at least half of the 1 kHz .. 0.9 x Nyquist bins
//    its 90th/10th percentile ratio over the song is under 6 dB. Music minima jump around; a real hiss floor does not.
//    No event, no processing: on clean material the engine does nothing.
// 4. Repair: MMSE log-spectral amplitude estimator (Ephraim & Malah 1985) with decision-directed a-priori SNR
//    (alpha 0.98, xi >= -25 dB) and a gain floor of -reduction_db. The output is a real-valued gain per (frame, bin)
//    in [floor, 1]: nothing is ever added.
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::denoise {

struct NoiseConfig {
    std::size_t fftSize = 2048;
    std::size_t hop = 512;
    double smoothAlpha = 0.85;    // per-frame recursive power smoothing
    double minWindowSec = 1.5;    // centred minimum-search window
    std::size_t blockFrames = 8;  // minimum is searched on blocks of this many frames
    double ddAlpha = 0.98;        // decision-directed smoothing
    double xiMinDb = -25.0;
    double reductionDb = 12.0;    // gain floor
    double medianCap = 2.0;       // guard 2a
    double neighbourCap = 2.0;    // guard 2b
    double stationaryRatioDb = 6.0;
    double minExposure = 0.5;     // a bin's floor counts only if the signal sits on it this often
    double steadyRatioDb = 4.5;   // ... and its 75th/25th level ratio (4-bin pooled) is noise-like (3 dB for pure noise)
    double stationaryFraction = 0.4;  // share of considered bins that must be confirmed to report a floor
    // Band limits (AIR BED mode). Bins below lowHz or above highHz are never touched; 1/3-octave cosine ramps at both
    // edges. 0 / 0 = whole spectrum (default, identical to the original engine).
    double lowHz = 0.0;
    double highHz = 0.0;
    // Hit guard (AIR BED mode): a frame whose in-band energy jumps by attackRiseDb or more over the quietest of the
    // previous 3 frames is a hit; the cut is lifted from one frame before it for attackGuardMs, then released over the
    // same time. The bed between hits is cut, the hits keep their attack. 0 = off (default).
    double attackGuardMs = 0.0;
    double attackRiseDb = 3.0;
};
// Per-frame protection in [0, 1] from the hit guard (all 0 when the guard is off).
std::vector<double> attackProtection(const std::vector<double>& x, const NoiseConfig& cfg, double sampleRate);
// Per-bin weight in [0, 1] for the band limits above (1 everywhere when no limits are set).
std::vector<double> bandWeights(const NoiseConfig& cfg, double sampleRate);
NoiseConfig configForRate(double sampleRate);

struct NoiseProfile {
    double sampleRate = 0.0;
    std::size_t fftSize = 0, hop = 0, bins = 0, blockFrames = 0, blocks = 0, frames = 0;
    std::vector<float> lambda;      // blocks x bins: noise power E|N_k|^2 of a Hann-windowed frame
    std::vector<double> medianPsd;  // per bin, median over non-silent blocks
    double noiseRmsDbfs = -300.0;   // broadband noise level implied by medianPsd
    double stationaryFraction = 0.0;  // share of considered bins whose floor is stationary
    double exposedFraction = 0.0;     // share of considered bins that are stationary AND exposed
    std::vector<double> exposure;     // per bin: share of non-silent frames with |X|^2 < 2 x floor
    std::vector<unsigned char> confirmed; // per bin: stationary and exposed (only these bins are processed)
    double bias = 1.0;              // calibrated minimum-statistics bias factor used
    double lambdaAt(std::size_t frame, std::size_t bin) const; // linear interpolation between block centres
};

// Exponential integral E1(x), x > 0 (series below 1, continued fraction above).
double expint1(double x);
// MMSE log-spectral amplitude gain for a-priori SNR xi and a-posteriori SNR gamma, clamped to [0, 1].
double lsaGain(double xi, double gamma);
// Multiplicative bias of the minimum tracker for this configuration, measured on white Gaussian noise.
double calibratedBias(const NoiseConfig& cfg, double sampleRate);

NoiseProfile estimateNoise(const std::vector<double>& x, double sampleRate, const NoiseConfig& cfg);
bool floorIsStationary(const NoiseProfile& p, const NoiseConfig& cfg);

struct DenoiseStats {
    double meanGainDb = 0.0;    // mean over all (frame, bin) cells
    double cellsCutFraction = 0.0; // cells attenuated by more than 1 dB
};
// Applies the LSA gains computed from x to x and, with the same gains, to every shadow signal (test instrumentation:
// pass the clean music and the pure noise to see what happened to each). result[0] is x's output.
std::vector<std::vector<double>> denoiseChannel(const std::vector<double>& x, const NoiseProfile& profile, const NoiseConfig& cfg,
                                                double strength, const std::vector<const std::vector<double>*>& shadows = {},
                                                DenoiseStats* stats = nullptr);

class DenoiseEngine final : public IEngine {
public:
    DenoiseEngine();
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
    NoiseConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::denoise
