#pragma once
// HEM CounterWave Decrackle: removal of dense crackle (many tiny clicks, 1-6 samples each, often hundreds per second).
//
// Why a separate engine: the click detector (engines/declick) is tuned for sparse, loud events. Its threshold
// (8 robust sigmas) and per-event padding make it miss crackle, which is quiet, frequent and short.
//
// Method (iterative AR scheme after Vaseghi & Rayner 1990 and Godsill & Rayner 1998, ch. 5, adapted for density):
//  1. Per channel, blocks of ~46 ms with margins. Fit a Burg AR(p) model to each window, excluding samples
//     already marked as crackle (so crackle cannot bias the model it is detected against).
//  2. Forward and backward prediction errors ef, eb. Each is scaled by a LOCAL robust sigma: 1.4826 x median |e|,
//     the largest of the median around the sample, just before it and just after it (~11 ms each). Medians are not
//     inflated by crackle (which marks well under half the samples); they rise inside noisy music (hi-hats, breath),
//     and the louder side protects the onset of a pluck or a hit.
//  3. Candidate samples: min(|ef|/sf, |eb|/sb) > K. Candidates are grouped into runs (gaps <= 2 merge). Runs longer
//     than maxRun samples are not crackle (they are clicks or music) and are left alone.
//  4. Steps 1-3 repeat (passes), each refit excluding everything marked so far.
//  5. Blocks where more than maxDensity of the samples would be marked are abstained (left untouched): at that
//     density the "crackle" is more likely music the AR model cannot describe.
//  6. Burst protection (engine level): a dense burst (>= 8 events, gaps <= 100 ms) that is mostly stereo-coincident
//     (within 0.3 ms) is a roll or strum, reported as "protected-transient" and never repaired.
//  7. Repair: joint least-squares AR interpolation (LSAR, Janssen et al. 1986) of ALL marked samples of a window
//     at once, so neighbouring crackles do not corrupt each other's context. Every unmarked sample is returned
//     bit-identical.
//
// Repair list, items 9 and 17 (docs/REPAIR_RESEARCH.md). Steps 2-4 above are the 1.3.1 test (CrackleConfig::
// interpolationTest = false keeps it, bit for bit). The default is now:
//  2'. The leave-out interpolation error. For every start t and width w = 1..maxBurst the samples [t, t+w) are
//      treated as unknown and estimated from both sides (LSAR); the statistic is the whitened energy that estimate
//      explains, against the larger of the local robust error level and what is left unexplained in the burst's own
//      footprint (the next p + w error samples). An ADDED spike is inconsistent with the samples on both sides and
//      explains its whole footprint; a drum hit or a voice pulse is the music's own excitation: the samples after it
//      follow from it, so leaving it out and interpolating gives it back, and a noise burst leaves its footprint
//      unexplained. Each extra sample of width must add burstPenalty to the statistic.
//  3'. The strongest candidates are marked first; a candidate that touches a marked sample waits for the next pass.
//  4'. Every pass works on the signal with everything marked so far REPAIRED (detection and interpolation iterated,
//      Oudre 2015): a crackle left in the signal spreads through the prediction filter over the next p error samples
//      and hides its neighbours, which is why 1.3.1 found 16-35% of dense crackle.
//  6'. Stereo files (engine level): the same test also runs on the side signal (L-R)/2, where centre-panned music
//      cancels. Every marked run, wherever it was found, is then filled in BOTH channels: it is crackle of one
//      channel only if the fill removes at least ownerRatio times more energy there than in the other channel.
//      Anything that shows in both channels is the music (a centre-panned hit, a voice pulse) and is left alone.
//      Crackle that is identical in both channels is therefore left alone in a stereo file. A file that is not
//      stereo has no second channel to prove anything with and is judged at 1.5 times the bar.
//  8'. The 1.3.1 test still runs on files with two or more channels, for the report only: the dense
//      stereo-coincident bursts it protects (rolls, strums, the real 153 s glitch) are listed as
//      "protected-transient" exactly as before. Nothing it finds is repaired.
#include "core/audio/AudioBuffer.h"
#include "core/engine/Engine.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace cw::decrackle {

struct CrackleConfig {
    // local robust-sigma multiples. With the interpolation test, 8: on the QA mix, lab material and the real Suno
    // excerpts 5 changed clean music by -53 dB re song, 6 by -61 dB, 8 changed 0-3 samples per song (1.3.1's test: 5.0)
    double thresholdK = 8.0;
    bool interpolationTest = true;    // false: the 1.3.1 single-sample forward/backward test (use thresholdK 5)
    std::size_t maxBurst = 3;         // widest burst the interpolation test tries (samples)
    double burstPenalty = 10.0;       // evidence (sigma squared) each extra sample of width must add
    double ownerRatio = 9.0;          // stereo: fill energy in the owning channel over the other channel's
    std::size_t arOrder = 48;
    std::size_t blockSamples = 2048;
    std::size_t localSamples = 1024;  // span of the local median scale
    std::size_t maxRun = 6;           // longest crackle run (samples); longer is left to the click engine
    double maxDensity = 0.10;         // abstain from a block when more than this share of samples are crackle candidates
    int passes = 4;                   // 1.3.1: 3
    std::size_t padSamples = 0;       // extra samples on each side of a detected run (hysteresis already follows the tail)
    double minEventPeak = 0.0003;     // -70 dBFS: crackle on samples quieter than this is not reported
};

struct ChannelCrackle {
    std::vector<unsigned char> mask;  // 1 = repaired sample
    std::size_t runs = 0;             // crackle events (runs of marked samples)
    std::size_t samplesMarked = 0;
    std::size_t blocksAbstained = 0;
    std::size_t blocks = 0;
};

// Detection only (the mask of what would be repaired).
ChannelCrackle detectCrackle(const std::vector<double>& x, const CrackleConfig& cfg);
// The joint LSAR estimate of every masked sample of x (block by block, as the repair does it); unmasked samples and
// samples that cannot be estimated (file edges, a failed solve) are returned as they are.
std::vector<double> fillMasked(const std::vector<double>& x, const std::vector<unsigned char>& mask, const CrackleConfig& cfg);
// Detection + repair. 'out' gets x with every marked sample replaced by its joint LSAR estimate.
ChannelCrackle decrackleChannel(const std::vector<double>& x, const CrackleConfig& cfg, std::vector<double>& out);

// Joint LSAR: estimates every masked sample of x[w0, w1) from the unmasked ones with AR coefficients a.
// Masked samples closer than p to the window edges are left as they are. Returns false if the solve failed.
bool jointLsar(std::vector<double>& x, const std::vector<unsigned char>& mask, std::size_t w0, std::size_t w1,
               const std::vector<double>& a);

class DecrackleEngine final : public IEngine {
public:
    DecrackleEngine();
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
    CrackleConfig config() const;

private:
    // The repair itself, at strength 0..1. shared: one flag per approved event, 1 = both channels carry the same there, left alone (SideCheck.h).
    void repair(const AudioBuffer& in, const std::vector<DetectedEvent>& approved, double strength, AudioBuffer& out, ProcessReport& rep,
                std::vector<unsigned char>& shared) const;
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::decrackle
