#pragma once
// cw.transient: TRANSIENT FORGE (rack module 15). Repairs SMEARED drum and instrument attacks: energy that swells in
// before a hit (codec pre-echo, diffusion-model blur) instead of the hit starting cleanly.
//
// What it is, honestly: a pre-attack smear suppressor.
// 1. Harmonic-percussive separation (Fitzgerald 2010): STFT magnitudes median-filtered along time (harmonic) and
//    along frequency (percussive), soft mask P^2 / (H^2 + P^2). It decides what is a HIT: an onset counts only when the
//    percussive part carries at least a quarter of its peak, so held notes, vocals and pads never create onsets.
// 2. Four bands (below 200 Hz, 200 Hz-2 kHz, 2-6 kHz, above 6 kHz) by zero-phase Butterworth low-passes and
//    subtraction (they add back exactly). Per band 0.5 ms channel-linked energy envelopes of the whole song and of the
//    percussive part.
// 3. Onsets (whole-song envelope): a local maximum (+-40 ms) at least 15 dB above the background (median of 60-120 ms
//    before), no more than 50 dB under the band's loudest hit, mostly percussive. Going back from the peak, the rise
//    lasts while the envelope stays above max(background + 3 dB, peak - 35 dB) and keeps falling (an earlier hit's
//    tail ends it). (v1.3.1 stopped at peak - 20 dB and so saw only the last few ms of a light smear.) The hit's
//    FRONT is the steepest 1 ms jump of the rise that ends within 1.5 dB of the peak, or that is an attack beyond
//    doubt (13 dB in 1 ms, ending within 6 dB of the peak: a noise-like hit can peak a few ms after it starts) (a smear
//    swells, the hit jumps); a hit starts at the earliest front of the same hit in any band (within 30 ms).
// 4. Smeared: the slow part (rise start to 0.5 ms before the hit start) lasts at least min_smear_ms (default 5 ms;
//    +5 ms in 200 Hz-2 kHz, +10 ms below 200 Hz, where one cycle alone takes that long), really swells (each third
//    louder than the one before, the last at least 3 dB above the first) and holds at least -23 dB of the hit's energy
//    (peak to 50 ms after). One more rule keeps it off sounds that are not smeared hits: smear is a property of
//    the song (the codec or the generator did it to every hit), not of one hit. In a band at least half of the
//    onsets must read smeared, at least six of them, and they must be smeared alike (the middle 80% of their
//    pre-energies re the hit within 8 dB), and they must stand out in time (the jump out of the swell plus the fall 30 ms later is
//    7 dB or more in the middle: a sung S is not a hit). If only a few do, or they are all different, they are taken for what
//    was played (a flam, a ghost note, sung consonants that swell in) and nothing in that band is touched.
// 5. Repair: inside the slow part only, the band is turned down to its background level there:
//    gain^2 = background / envelope, floor = -reduction_db, raised to the strength. The hit itself and everything after
//    it are untouched, so timing, groove and the hit's body are kept. Gains are <= 1: nothing is added and no new hit
//    can appear. It is deliberately cautious: it gives up part of the smear rather than touch the start of a hit.
// 6. Enhancement (enhance_db, default 0) is NOT a repair: it lifts every attack (hit start to 5 ms after the peak) by
//    up to 6 dB, scaled down wherever it would pass the input's own peak level. It is reported as a subjective
//    enhancement and Continuum never proposes it.
// Lab (tests/integration/test_transient_forge.cpp): drum hits smeared by a known anticausal pre-echo kernel.
#include "core/engine/Engine.h"

#include <array>
#include <cstddef>
#include <vector>

namespace cw::transient {

inline constexpr std::size_t kBands = 4;

struct TransientConfig {
    std::size_t fftSize = 1024;
    std::size_t hop = 256;
    std::size_t hpssTimeFrames = 17;  // harmonic median length (~90 ms at 48 kHz)
    std::size_t hpssFreqBins = 17;    // percussive median length (~800 Hz at 48 kHz)
    std::array<double, kBands - 1> crossoverHz{200.0, 2000.0, 6000.0};
    double blockMs = 0.5;             // envelope resolution
    double minPeakDb = 15.0;          // onset must rise this far above its background
    double rangeDb = 50.0;            // and be no more than this far below the band's loudest hit
    double minSmearMs = 5.0;          // slow part of the rise at least this long = smeared (+5 / +10 ms in the low bands)
    double minSwellDb = 3.0;          // the slow part must swell by this much (last third re first third)
    double minPreDb = -23.0;          // energy of the slow part re the hit
    double riseFloorDb = -35.0;       // a rise is followed back down to this far under its peak (and background + 3 dB)
    double minSongShare = 0.5;        // at least this share of a band's onsets must read smeared, or none counts
    std::size_t minSongCount = 6;     // ... and at least this many of them (a handful is not a pattern)
    double maxPreSpreadDb = 8.0;      // ... all smeared alike: the middle 80% of their pre-energies lie this close
    double minStandOutDb = 7.0;       // ... and they must be hits: the jump out of the swell plus the fall 30 ms later
    double reductionDb = 18.0;        // deepest cut
};
TransientConfig configForRate(double sampleRate);

// The percussive part of one channel (soft-mask HPSS); same length as x.
std::vector<double> percussivePart(const std::vector<double>& x, double sampleRate, const TransientConfig& cfg);
// Four bands of x that add back to x exactly (to rounding).
std::array<std::vector<double>, kBands> splitBands(const std::vector<double>& x, double sampleRate, const TransientConfig& cfg);

// Block envelopes (mean square per sample, channel-linked, 3-block smoothing) of every band.
struct TransientEnvelopes {
    std::size_t blockLength = 0;   // samples per block
    std::size_t frames = 0;
    std::array<std::vector<double>, kBands> percussive; // of the percussive part: decides what is a hit
    std::array<std::vector<double>, kBands> full;       // of the whole song: finds onsets, sets the repair gain
    double percussiveDbReSong = -300.0;
};
TransientEnvelopes measureEnvelopes(const AudioBuffer& in, const TransientConfig& cfg);

struct Onset {
    std::size_t band = 0;
    std::size_t riseStart = 0;   // sample where the rise begins
    std::size_t repairEnd = 0;   // end of the slow part: 0.5 ms before the hit starts (the repair never reaches the hit)
    std::size_t peak = 0;        // sample of the band's envelope peak
    double riseMs = 0.0;
    double swellDb = 0.0;        // last third of the slow part re its first third
    double preDbReHit = -300.0;  // energy above the background in the slow part, re the hit
    double standOutDb = 0.0;     // the hit's first 5 ms re the 3 ms before it, plus re the level 30-35 ms after its start
    double fullBackground = 0.0; // band background (mean square per sample, median of 60-120 ms before the peak)
    bool smeared = false;
};

struct TransientProfile {
    double sampleRate = 0.0;
    std::array<double, kBands> referenceRiseMs{};  // rise time of a perfect click through the same analysis
    std::array<double, kBands> medianRiseMs{};     // median rise time of the song's onsets per band (0 = none)
    std::array<std::size_t, kBands> onsets{};
    std::array<std::size_t, kBands> smeared{};
    double percussiveDbReSong = -300.0;            // energy of the percussive part re the song
    std::vector<Onset> list;
};

TransientProfile analyzeTransients(const AudioBuffer& in, const TransientEnvelopes& env, const TransientConfig& cfg);

struct TransientStats {
    std::size_t repaired = 0;
    std::size_t enhanced = 0;
    double changeDbReSong = -300.0;
};
// Repairs the smeared onsets p.list[i] for which repair[i] is true (strength 0..1) and, when enhanceDb > 0, lifts every
// onset's attack (enhancement). Gains are linked across channels. repair.size() must equal p.list.size().
AudioBuffer forge(const AudioBuffer& in, const TransientEnvelopes& env, const TransientProfile& p, const TransientConfig& cfg,
                  double strength, double enhanceDb, const std::vector<bool>& repair, TransientStats* stats = nullptr);

class TransientEngine final : public IEngine {
public:
    TransientEngine();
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
    TransientConfig config() const;

private:
    TransientConfig configFor(double sampleRate) const;
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::transient
