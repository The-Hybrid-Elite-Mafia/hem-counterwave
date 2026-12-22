#pragma once
// cw.dereverb: SPACE RECLAIM (rack module 14). Takes room / reverb sound out of a STEREO song.
//
// Stereo (v0.2.0): see RoomSplit.h. Dry sound sits at a fixed left/right balance, room sound does not; what is left of
// the tail is predicted from the song's own past. Timing and length are kept. It is OFF unless the user switches it on.
// Decision (roomEvidence): "excess-reverb" (offered) when the wide part holds at least 5% of the dry energy, its level
// follows the music's past and comes late; "reverb-suspected" (reported) when there is that much wide sound but it may
// as well be wide playing; otherwise "room-reverb" (reported).
//
// Mono has no left/right cue: only cells clearly FALLING (by 40-80% of what the room would do over ~150 ms) lose the late
// reverb predicted from 48 ms earlier (Lebart, Boucher & Denbigh 2001: lambda = exp(-2 delta Td) P(t - Td), delta =
// 3 ln 10 / T60), at most 9 dB, nothing below 120 Hz. Never offered unless 'force' is set.
//
// Rough blind T60 (reported; mono also uses it): per octave band (250 Hz - 4 kHz) every free decay of the diffuse level
// (at least 8 dB over at least 120 ms) is fitted with a straight line; band T60 = median of at least 5 decays, song T60 =
// median of the bands. A busy mix rarely lets the room decay freely: then 1.0 s is assumed and flagged (t60_measured = 0).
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
