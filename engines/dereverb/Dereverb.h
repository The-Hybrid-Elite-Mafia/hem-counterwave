#pragma once
// cw.dereverb: SPACE RECLAIM (rack module 14). Turns down diffuse room / reverb sound in a STEREO song.
//
// What it is, honestly: a two-channel diffuseness suppressor. Reverb arrives from everywhere, so left and right
// decorrelate; dry sound placed in the stereo field (vocal, bass, kick, snare) stays coherent. It cannot tell reverb
// from deliberately wide, uncorrelated parts (double-tracked guitars, wide pads); when the song's tails are not
// clearly less coherent than its onsets it does not offer a repair. It is OFF unless the user switches it on.
//
// 1. Rough blind T60 (reported). Per octave band (250 Hz - 4 kHz) the diffuse band level (power x (1 - coherence))
//    is followed; every free decay (a peak, then an unbroken fall of at least 8 dB over at least 120 ms) is fitted
//    with a straight line in dB from the 3rd frame on; band T60 = median of at least 5 decays, song T60 = median of
//    the bands. A busy mix rarely lets the room decay freely, so this is ROUGH and often missing: then 1.0 s is
//    assumed and flagged (t60_measured = 0). In stereo the T60 is only reported; in mono it sets the room model (4).
// 2. Coherence per cell: recursive cross-spectra (alpha 0.9, ~100 ms at 48 kHz) after +-4-bin pooling, then
//    corrected for the estimator's floor on pure diffuse sound (0.15).
// 3. Stereo gain, the same for both channels (the image is kept): power share removed = 1 - coherence.
//    Never cut: a cell that rose by 6 dB or more within the last ~20 ms or for ~30 ms after (attacks), and anything
//    below 120 Hz (80-150 Hz taper: 808 / bass sustain, room modes).
// 4. Mono gain: no diffuseness cue, so only cells clearly FALLING (by 40-80% of what the room would do over
//    ~150 ms) lose the late reverb predicted from 48 ms earlier (Lebart, Boucher & Denbigh 2001:
//    lambda = exp(-2 delta Td) P(t - Td), delta = 3 ln 10 / T60). Mono is never offered unless 'force' is set.
// 5. gain = max(sqrt(1 - share), floor)^strength, floor = -reduction_db; 3-bin smoothing; a cut fades in over
//    ~30 ms, a recovering gain follows at once. Nothing is ever added: gains are real and <= 1.
// 6. Decision. "excess-reverb" (offered) needs: stereo, tail coherence <= 0.6, at least 0.1 below onset coherence,
//    and an estimated removable diffuse energy of at least -20 dB re the song. Otherwise "room-reverb" (reported).
// Lab (tests/integration/test_space_reclaim.cpp): a known room (T60 1.2 s, discrete early reflections, diffuse
// tail as loud as the direct sound) - late-tail error -1.85 -> -3.66 dB (an ideal oracle mask reaches -6.2 dB);
// a dry, coherent mix is not changed at all; a 40%-wide dry part is not offered (forced, it loses -14 dB re song).
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::dereverb {

struct ReverbConfig {
    std::size_t fftSize = 2048;
    std::size_t hop = 512;
    double lateBoundaryMs = 48.0;  // Td
    double gateWindowMs = 150.0;   // fall measured over this span
    double reductionDb = 9.0;      // deepest cut
    double lowCutHz = 120.0;       // nothing below (taper 80-150 Hz)
};
ReverbConfig configForRate(double sampleRate);

struct ReverbProfile {
    double sampleRate = 0.0;
    std::size_t fftSize = 0, hop = 0, frames = 0, bins = 0;
    std::vector<double> bandHz;       // octave centres
    std::vector<double> bandT60;      // seconds, 0 = not measured
    std::vector<std::size_t> bandDecays; // decays found per band
    double t60 = 0.0;                 // song T60 (seconds) used for processing, 0 = song too short to analyse
    bool t60Measured = false;         // false: no band decayed freely enough; t60 is the 1.0 s fallback (or the override)
    bool stereo = false;
    double tailCoherence = 1.0;       // mean coherence in decaying tail cells
    double onsetCoherence = 1.0;      // mean coherence in rising (onset) cells
    double lateEnergyDbReSong = -300.0; // estimated late-tail energy that the gain would address, re song
};

// Measures the room from the song (both channels; mono allowed).
ReverbProfile analyzeReverb(const AudioBuffer& in, const ReverbConfig& cfg, double t60OverrideSec = 0.0);

struct DereverbStats {
    double meanCutDb = 0.0;        // mean over cells above lowCut
    double cellsCutFraction = 0.0; // cells cut by more than 1 dB
};
// Applies the tail suppression to every channel with channel-linked gains. strength in [0, 1].
AudioBuffer suppressTails(const AudioBuffer& in, const ReverbProfile& p, const ReverbConfig& cfg, double strength,
                          DereverbStats* stats = nullptr);

class DereverbEngine final : public IEngine {
public:
    DereverbEngine();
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
    ReverbConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::dereverb
