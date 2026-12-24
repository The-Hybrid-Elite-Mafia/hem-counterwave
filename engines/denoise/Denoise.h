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
//    v1.4 (repairs, item 3), hidden floor: in a full mix the music covers the hiss most of the time and the test
//    above never passes (the smoothed power does not fall to the floor between hi-hat hits). The hiss still shows in
//    the gaps. Pooled over a band 1.5 kHz wide, stationary noise holds its level from frame to frame within a
//    fraction of a dB (measured on white noise with this STFT, not assumed), so a band whose quietest 30% of frames
//    are that level (a plateau) has an exposed steady floor; the troughs between hi-hat hits keep decaying and spread
//    far wider. The floor is reported when, from some band up to 0.9 x Nyquist (at least one octave), 70% of the bands
//    show a plateau, the floor levels lie on one straight line that tilts no more than pink noise does, and the level
//    is the same in each third of the song. The level per 4 bins is the mean over the plateau frames of its band (the
//    noise print taken in the gaps). Below the lowest such band the floor is extended along the fitted tilt and can
//    never exceed a band's own quietest level.
//    Stereo with a hidden floor: hiss that is independent in the two channels at the same level (left and right
//    floors within 3 dB, and the mid and side floors within 3 dB of each other, which is what independent noise
//    gives) is cleaned in mid and side instead of left and right. Music that sits in the centre is absent from the
//    side signal, so the half of the hiss that lands there is exposed even while the music plays. Hiss in one
//    channel only, or the same hiss in both, is cleaned per channel (nothing is moved across channels). A hidden
//    floor confirmed in one channel only is cleaned when the other channel is at least 6 dB quieter in those bands;
//    otherwise both may carry it and nothing is offered (no lopsided repair).
// 4. Repair: MMSE log-spectral amplitude estimator (Ephraim & Malah 1985) with decision-directed a-priori SNR
//    (alpha 0.98, xi >= -25 dB) and a gain floor of -reduction_db. The output is a real-valued gain per (frame, bin)
//    in [floor, 1]: nothing is ever added. On a hidden floor (v1.4) the gain is the two-step one (Plapous et al.
//    2006): the decision-directed estimate (alpha 0.90) gives a first gain, the a-priori SNR is re-estimated from
//    the current frame cleaned by it, and the Wiener gain of that is applied. It follows drum hits without the
//    one-frame lag of the plain decision-directed rule and closes again between them.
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
    double colourDbPerOctave = 3.0; // a hiss floor tilts by at most 3 dB per octave (pink) ...
    double floorSpread = 2.0;       // ... with x2 headroom over each octave's 10th-percentile floor
    double toneOverFloor = 2.0;   // a bin over 2x (3 dB) the 1/3-octave lower-quartile floor is a tone, never confirmed noise
    double steadyRatioDb = 4.5;   // ... and its 75th/25th level ratio (4-bin pooled) is noise-like (3 dB for pure noise)
    double stationaryFraction = 0.4;  // share of considered bins that must be confirmed to report a floor
    // v1.4 (repairs, item 3): a hiss floor under a full mix. See "hidden floor" in the header comment.
    // SWITCHED OFF for now. With it on, hiss under a full mix is found and removed (QA gate 7, full mix: 0 -> 3.19 /
    // 4.01 / 5.20 dB with the safety checks on) and the unit test denoise_removes_hiss_and_keeps_music fails on two
    // lines that require the engine to do NOTHING on plucked strings + hiss and on a mix + loud hiss, where it now
    // removes hiss and lowers the error by 3.3 and 3.8 dB. Whether those two lines change is the owner's call
    // (docs/REPAIR_RESEARCH.md, item 3). Until then the engine behaves exactly as 1.3.1.
    bool hiddenFloorSearch = false;
    double plateauTolDb = 0.3;        // a 1.5 kHz band's quietest moments must be as level as stationary noise, within this
    double hiddenCoverage = 0.7;      // share of the bands from the lowest such one up to 0.9 x Nyquist that must be so
    double hiddenMinOctaves = 1.0;    // ... over at least this many octaves
    double hiddenSmoothDb = 2.0;      // ... their floor within this of one straight line (noise is smooth across frequency)
    double hiddenSmoothShare = 0.8;   // ... for at least this share of them
    double hiddenDriftDb = 2.0;       // ... and the floor may not move more than this between the thirds of the song
    double hiddenAlpha = 0.90;        // decision-directed smoothing of the two-step gain used on such a floor
    double midSideMatchDb = 3.0;      // mid/side cleaning needs left and right floors, and mid and side floors, this close
    double oneSidedDb = 6.0;          // a hidden floor in one channel only is cleaned when the other channel is this much quieter there
};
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
    bool hiddenFloor = false;       // v1.4: the floor was found under a mix by its quietest moments (constant over the song)
    double hiddenFromHz = 0.0;      // ... seen directly from this frequency up; below it the floor is extended, never above the music's own quietest level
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

// v1.4: the mid/side decision for a stereo file whose left and right both carry a hidden floor (see the header).
struct MidSidePlan {
    bool use = false;
    std::vector<double> mid, side; // (L + R) / 2, (L - R) / 2
    NoiseProfile midProfile, sideProfile;
};
MidSidePlan planMidSide(const std::vector<double>& left, const std::vector<double>& right, const NoiseProfile& leftProfile,
                        const NoiseProfile& rightProfile, double sampleRate, const NoiseConfig& cfg);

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
