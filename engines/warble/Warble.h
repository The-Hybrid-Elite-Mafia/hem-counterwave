#pragma once
// cw.warble (HEM Harmonic Integrity): "watery" held notes, where the harmonics of one note jitter and flutter
// independently of each other. Phase K.
//
// Why it works: a sung or played note is periodic, so all its harmonics move together. Vibrato, scoops and natural
// pitch jitter change every harmonic by the same number of cents. Codec warble (and AI-generation smear) disturbs
// each partial on its own. So the detector never looks at how much a note moves; it looks at how differently its
// harmonics move.
//
// Detection: 2048-point STFT (hop 128 at 44.1/48 kHz), peaks 20 dB over the +-5-bin median and within 40 dB of the
// frame's strongest peak, frequency from the phase advance between frames (phase-vocoder instantaneous frequency),
// peaks linked into partial tracks (nearest within 0.6 bin, at least 0.25 s long). Pairs of simultaneous tracks whose
// frequency ratio is an integer n = 2..8 (within 1%) are taken as harmonics of one note; their cents difference
// d(t) = 1200 log2(f_hi / (n f_lo)) is detrended with a 0.1 s moving average. Natural modulation cancels in d(t);
// independent jitter does not. Per 1 s segment, the score is the median over pairs of rms(d) / sqrt(2) in cents.
// A segment is "warble" when at least 3 pairs are measured there and the score passes the threshold.
//
// Notes that are held for 0.4 s or more and warble on their own are found and repaired by the harmonic lock
// (HarmonicLock.h): its events carry the note's pitch line and only the phase of that note's harmonics is turned. The
// repair of a note is kept only when the note, measured again, wobbles by a third less. Everything below is for the rest:
// segments outside those notes.
//
// Repair (only inside approved warble segments): phase-vocoder resynthesis on the same STFT, with each bin's
// magnitude and instantaneous frequency smoothed over +-8 frames (about 43 ms; vibrato at 5 Hz passes almost
// untouched) and identity phase locking around the peaks. Onset frames are not smoothed. Segments are crossfaded in
// and out over 20 ms. With strength 0 the resynthesis reproduces the input exactly (verified). Outside the approved
// segments the output is the input, bit for bit. v1.3.1: the output phase is the original phase plus the integrated
// frequency correction, leaking back to the original with a 50 ms time constant, so the repair stays time-aligned
// with the input over long segments (it used to random-walk away from it). It is still not a waveform-exact
// restoration: inside a segment the phase moves by up to the removed jitter.
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::warble {

struct WarbleConfig {
    std::size_t fftSize = 2048;
    std::size_t hop = 128;
    double peakProminenceDb = 20.0;
    // v1.3.1: was 10. A +-10-bin window around a harmonic of a note below ~250 Hz holds 2-3 neighbouring
    // harmonics whose main lobes fill over half of it, so the median sat on a lobe skirt only ~22 dB down and any
    // jitter dropped a G3 voice out of tracking (the engine could not see warble on it at all). +-5 bins reaches the
    // valleys between harmonics down to ~170 Hz (F3); lower notes need a longer FFT (documented limit).
    std::size_t prominenceHalfWidth = 5;
    double peakFloorDb = -50.0;  // re the strongest peak of the frame
    double linkBins = 0.6;
    double minTrackSec = 0.25;
    int maxHarmonic = 8;
    double ratioTol = 0.01;
    double trendSec = 0.04;
    double segmentSec = 1.0;
    std::size_t minPairs = 3;
    double thresholdCents = 1.5;
    std::size_t smoothFrames = 8;  // repair: +-frames
};
WarbleConfig configForRate(double sampleRate);

struct Track {
    std::size_t startFrame = 0;
    std::vector<double> freqHz;
    std::vector<double> levelDb;
};

struct SegmentScore {
    std::size_t start = 0;  // samples
    std::size_t length = 0;
    std::size_t pairs = 0;
    double scoreCents = 0.0; // median independent jitter of the measured harmonic pairs
};

struct WarbleAnalysis {
    std::vector<SegmentScore> segments;
    std::size_t tracks = 0;
    std::size_t pairs = 0;
    double medianCents = 0.0; // over all pairs, whole file
};

std::vector<Track> trackPartials(const std::vector<double>& x, double sampleRate, const WarbleConfig& cfg);
WarbleAnalysis analyzeWarble(const std::vector<double>& x, double sampleRate, const WarbleConfig& cfg);

// Smoothing resynthesis of x inside [start, start+length) (crossfaded), strength 0..1. Outside: x unchanged.
std::vector<double> smoothRegion(const std::vector<double>& x, double sampleRate, std::size_t start, std::size_t length, double strength,
                                 const WarbleConfig& cfg);

class WarbleEngine final : public IEngine {
public:
    WarbleEngine();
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
    WarbleConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::warble
