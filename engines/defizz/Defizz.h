#pragma once
// cw.defizz: high-frequency "fizz" (frame-rate band-energy flicker) suppression. Phase I.
//
// Hypothesis (not yet confirmed on a Suno recording, see reports/phase_I_noise_fizz_air.md): neural-codec
// resynthesis can make the energy of whole high-frequency bands jump up and down from one short frame to the next,
// heard as fizz or a granular "swirl" on cymbals, breath and sibilants. Natural sounds rise at an attack and then
// decay; they rarely make a single-frame spike above BOTH neighbouring frames across a whole 1/3-octave band.
//
// Detection: STFT (512 at 44.1/48 kHz = 10.7 ms, hop 128), 1/3-octave bands from 4 kHz to 0.95 x Nyquist (max 20 kHz).
// A band-frame is a spike when its energy exceeds both neighbouring windows (one full window earlier and later, so
// they share no samples) by more than threshold_db, it is no more than 50 dB below the band's loudest frame, and no
// broadband attack (150 Hz-4 kHz up 3 dB) and no high-frequency attack (at least 60% of the bands up 3 dB at once: a
// hi-hat or consonant lifts them together, flicker is independent per band) is within +-2 windows.
// The fizz index is the share of band-frames that are spikes. The same measurement on white Gaussian noise gives the
// chance level (calibrated, not assumed); fizz is reported when the index is at least 3x chance and at least 1%.
//
// Repair (only on a channel where fizz is confirmed): every band-frame outside attacks that stands more than 1.5 dB
// above the mean (dB) of its two neighbouring windows is lowered toward that mean (by strength x excess, dB). Band gains are
// interpolated per bin on a log-frequency axis between band centres, so there are no band-edge steps. Dips cannot be
// filled without inventing signal, so they are left alone. Gains are <= 1: nothing is added.
//
// Held notes (0.4 s or more) are repaired first by the steady-harmonics method (SteadyHarmonics.h): its events carry the
// note's pitch line. The repair of a note is kept only when the note, measured again, flickers by a third less. The spike
// rule above is for everything outside those notes.
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::defizz {

struct FizzConfig {
    std::size_t fftSize = 512;
    std::size_t hop = 128;
    double loHz = 4000.0;
    double hiHz = 20000.0;
    double thresholdDb = 3.0;
    double repairDb = 1.5;       // repair: band-frames this far above their neighbours' mean are lowered to it
    double rangeDb = 50.0;       // ignore band-frames this far below the band's loudest frame
    double attackDb = 3.0;       // broadband attack protection
    std::size_t attackGuard = 2; // windows each side
    double minIndex = 0.01;
    double chanceFactor = 3.0;
};
FizzConfig configForRate(double sampleRate);

struct FizzAnalysis {
    std::size_t frames = 0, bands = 0;
    std::vector<double> bandLoHz, bandHiHz, bandCentreHz;
    std::vector<float> energyDb;      // frames x bands
    std::vector<unsigned char> spike; // frames x bands: marked for repair
    std::vector<double> excessDb;     // frames x bands: dB above the neighbours' mean (0 where not marked)
    std::size_t spikes = 0, cells = 0; // spikes: band-frames above BOTH neighbours by thresholdDb (detection)
    double index = 0.0;               // spikes / cells
};
FizzAnalysis analyzeFizz(const std::vector<double>& x, double sampleRate, const FizzConfig& cfg);
// Spike share measured on deterministic white Gaussian noise with this configuration (cached).
double chanceIndex(const FizzConfig& cfg, double sampleRate);

struct DefizzStats {
    std::size_t spikesLowered = 0;
    double meanCutDb = 0.0; // mean cut over lowered spikes
};
std::vector<double> defizzChannel(const std::vector<double>& x, double sampleRate, const FizzConfig& cfg, double strength,
                                  DefizzStats* stats = nullptr);

class DefizzEngine final : public IEngine {
public:
    DefizzEngine();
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
    FizzConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::defizz
