#pragma once
// HEM Continuum auto-chain stages (time-frequency gain stages + time-domain repair stages).
//
// All TF stages compute a real gain per (frame, bin) in [floor, 1] and never add energy.
// Each stage is documented with the measurement it reacts to; nothing is applied as a fixed EQ.
//
//  Stage 1  Stem bleed removal         stemBleedGains()      (only when stems are supplied)
//  Stage 2  Shimmer & haze suppression shimmerHazeGains()    harmonic/percussive/residual separation
//  Stage 3  Adaptive sibilance control sibilanceGains()      4.5-12 kHz, consonant-aware
//  Stage 4  Dynamic resonance control  resonanceGains()      narrow cuts on persistent isolated peaks
//  Stage 5  Conservative declick + declip                    declipRuns() here, declick in engines/declick
#include "core/numerics/Stft.h"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace cw::clean {

// Frame-major real field (frames x bins).
struct FieldF; // float magnitude store, used by the stem session to keep 12-16 full-length stems in memory

struct Field {
    std::size_t frames = 0, bins = 0;
    std::vector<double> v;
    Field() = default;
    Field(std::size_t f, std::size_t b, double init) : frames(f), bins(b), v(f * b, init) {}
    double& at(std::size_t f, std::size_t k) { return v[f * bins + k]; }
    double at(std::size_t f, std::size_t k) const { return v[f * bins + k]; }
};

// Same layout as Field, single precision (half the memory). Used for large multi-stem magnitude stores.
struct FieldF {
    std::size_t frames = 0, bins = 0;
    std::vector<float> v;
    FieldF() = default;
    FieldF(std::size_t f, std::size_t b, float init) : frames(f), bins(b), v(f * b, init) {}
    float& at(std::size_t f, std::size_t k) { return v[f * bins + k]; }
    float at(std::size_t f, std::size_t k) const { return v[f * bins + k]; }
};

struct HazeFloor; // HazeFloor.h: a haze floor found in the gaps of the song (repair list item 4)

// Median-filter harmonic/percussive estimates (Fitzgerald 2010): H = median across time, P = median across frequency.
struct Hpss {
    Field H, P;
};
Hpss computeHpss(const Field& mag, std::size_t timeLen = 17, std::size_t freqLen = 17);

struct StageStats {
    double meanCutDb = 0.0;     // average attenuation over the bins the stage is allowed to touch
    double maxCutDb = 0.0;
    double activeFraction = 0.0; // fraction of frames where the stage cut more than 1 dB anywhere
    // Stage 3, line rule: sibilants over the line that were left alone because the file has nothing above 13 kHz, so
    // they could not be told from a cymbal.
    std::size_t undecidedSibilants = 0;
    std::size_t hatHits = 0; // stage 3 in a song with hats (HatSibilance.h): hits their level was learned from
    std::size_t drumHits = 0; // stage 3, line rule in a full mix: sounds over the line left alone because they go like a drum hit
};
// The same numbers for a gain field made elsewhere, over the bins between two frequencies.
StageStats gainStats(const Field& gains, double sampleRate, std::size_t fftSize, double loHz, double hiHz);

// Stage 2. Digital haze: above ~2 kHz (smooth 2-5 kHz onset) each bin's haze floor is tracked by minimum statistics
// (lowest ~150 ms-smoothed power over a ~2 s window, x2.5 bias). Energy near that floor is removed by spectral subtraction
// (over-subtraction 1+strength, floor -12 dB x strength); anything clearly above it, clearly harmonic bins and tonal
// peaks (a bin over 1.5x the median of its +-4 neighbours is partly, over 3x fully protected) pass.
// Repair list item 4: where a haze floor was found in the gaps of the song (HazeFloor.h, passed in as 'floor'), its
// own gain rule replaces the rule above in the cells it covers: at most floorMaxCutDb, loud cells untouched.
// No static high-cut: a bin with no haze floor is untouched. Metallic shimmer: isolated sparkles well above the
// harmonic and percussive estimates that die away within ~65 ms are cut by up to 12 dB, except where the peak lives on in
// the bins next to it (a harmonic of a sung vibrato or slide, followed from frame to frame) and within +-2 frames of a
// broadband attack (150 Hz-4 kHz up 3 dB, or 1-3.5 kHz up 6 dB), so plucks and drum hits keep their bright start.
Field shimmerHazeGains(const Field& mag, const Hpss& hp, double sampleRate, std::size_t fftSize, double strength, StageStats* st = nullptr,
                       const HazeFloor* floor = nullptr, double floorMaxCutDb = 0.0);

// Stage 3. Per frame, 4.5-12 kHz band energy is compared to its own running median (about 1.4 s). A frame is a
// sibilant when it exceeds that by thresholdDb, the band is noise rather than held partials (under 40% clearly
// harmonic), and a voice is present within ~90 ms (over 70% of 150-1000 Hz energy harmonic, at most 40 dB below the
// loudest low-mid level in the file). Events shorter than ~50 ms, without a ~40 ms plateau within 6 dB of their peak
// (a hat tick peaks and decays at once), or starting within ~30 ms of a broadband attack
// (150 Hz-4 kHz up 3 dB, or 1-3.5 kHz up 6 dB: a pluck, a drum, a clap), are left alone, and a hit landing inside a
// sibilant keeps its attack (no cut from ~20 ms before to ~45 ms after it).
// Reduction (v1.0.1 tuning): ratio x excess, at most maxCutDb, scaled by strength, with a smooth 4-4.5/12-13 kHz taper,
// and SHAPED per bin: a bin is cut only by as much as it stands above its own usual level (mean dB over +-64 frames),
// so the steady top end around a sibilant (hats, cymbal wash, air) keeps its level and only the burst itself is
// tamed. Before v1.0.1 the whole 4-13 kHz band was cut by the full excess (up to 12 dB), which turned the top end of
// Fingertips down by 0.7 dB (Gentle) / 1.0 dB (Deep) and a 10 kHz band by up to 1.6 dB.
// Budget self-limit (v1.1.1): the finished cut is scaled down (in dB) until no 1/3-octave band from 4 to 16.5 kHz loses
// more than phraseLimitDb in any 4 s phrase window, and no band, nor the 4-16.5 kHz top end as a whole, loses more
// than songLimitDb over the whole song. Up to burstCreditDb of extra loss is allowed when that much of a band's energy
// is the bursts themselves (the part of each cut bin more than thresholdDb above its usual level), so a really sibilant
// song can still be fixed. A limit of 0 or less switches that check off.
// ratio = 1, maxCutDb = 12, shaped = false and both limits 0 reproduce the pre-v1.0.1 behaviour exactly.
//
// "Line" rule (repair list items 5 and 18, docs/REPAIR_RESEARCH.md), used when lineDb > 0. The rule above asks only
// whether a sibilant stands out of the top end around it, which every sibilant does, so it shaved the natural ones
// too (a clean vocal changed by -41 dB) and its budget limit then kept it from doing much to the harsh ones (QA gate
// 7: 0.6 to 1.5 dB). A sibilant is too loud next to the voice it belongs to, not next to the top end. So:
//   - the "body level" is the level of everything from 100 Hz to 4 kHz while the song is playing (frames within
//     20 dB of the song's loud frames);
//   - the line sits lineDb under the body level;
//   - a sibilant is found by the same tests as above, with these changes: it is at most 0.4 s long; the voice may be
//     anywhere within a quarter of a second of it (a sibilant often stands in the breath before a phrase); a
//     "broadband attack" must jump to a level within 30 dB of the body level and within 10 dB of the level in the
//     sibilant band at that moment (the faint low skirt of a sibilant that starts out of silence is not a drum hit);
//   - it swells and holds: the middle of its energy lies at least 38% of the way through it (a hi-hat, a pick or a
//     pluck is loudest at its very start and dies away);
//   - its hiss falls away above 12 kHz: per Hz, what the burst adds in 13-16 kHz is at least 10 dB under what it
//     adds in 5-10 kHz (a hi-hat or a cymbal is as strong up there as lower down). A file with nothing above 13 kHz
//     (13-16 kHz holds less than -80 dB of the whole file's power, or the sample rate is under 32 kHz) cannot show
//     this either way: there every sibilant is left alone and counted (StageStats::undecidedSibilants);
//   - it is judged as a whole: its plateau level in 4.5-12 kHz (the frames within 3 dB of its peak) against the
//     line. Under the line it is left alone, exactly. Over the line the whole sibilant is turned down by its excess
//     (at most maxCutDb), times min(1, strength x ratio);
//   - the budget self-limit is not applied: what goes is the excess of a sibilant over the line and nothing else.
//   - in a full mix only (`drumHit` is given there): a sound over the line that goes like a drum hit is left alone and
//     counted (StageStats::drumHits; the test is strikesLikeADrum in HatSibilance.h).
// The sibilants that were turned down are listed in `events`.
struct SibilantEvent {
    std::size_t firstFrame = 0, endFrame = 0; // STFT frames [first, end)
    double overLineDb = 0.0;                   // how far its plateau stood over the line
    double cutDb = 0.0;                        // how far it was turned down
};
Field sibilanceGains(const Field& mag, const Hpss& hp, double sampleRate, std::size_t fftSize, double strength, double thresholdDb,
                     StageStats* st = nullptr, double ratio = 1.0, double maxCutDb = 12.0, bool shaped = false,
                     double songLimitDb = 0.0, double phraseLimitDb = 0.0, double burstCreditDb = 0.0, double lineDb = 0.0,
                     std::vector<SibilantEvent>* events = nullptr,
                     const std::function<bool(const SibilantEvent&)>& drumHit = {});

// Stage 4. Between 2 and 12 kHz, a spectral peak that stands thresholdDb above every other peak within +-1/3 octave each side
// and 15 dB above the local median is flagged. Only a bin (+-1 bin) flagged in at least half of the surrounding
// ~270 ms counts as ringing; it is cut by (mean excess - 3 dB), max 12 dB, scaled by strength, on that bin and half on
// each neighbour. Notes in a harmonic voice or instrument have neighbouring partials of similar level, so they are
// never isolated enough to be flagged. v1.2.0: a peak that belongs to a harmonic series (at least 3 other harmonics
// of some fundamental >= 80 Hz present, within 30 dB) is never flagged either: a high note's 2nd or 3rd harmonic can
// stand alone within +-1/3 octave (Fingertips at 3:36 lost 3-4.6 dB around 2 kHz that way).
Field resonanceGains(const Field& mag, double sampleRate, std::size_t fftSize, double strength, double thresholdDb,
                     StageStats* st = nullptr);

// Stage 1. Each stem is cleaned of the other stems' leakage with a Wiener-style subtraction. Leakage coefficients are
// estimated per 1/3-octave band as the 20th percentile of |own| / |other| over frames where the other stem is loud.
// Returns one gain field per stem. 'mags' are the magnitude fields of all stems (same channel).
std::vector<Field> stemBleedGains(const std::vector<Field>& mags, double sampleRate, std::size_t fftSize, double strength,
                                  std::vector<double>* bleedEstimateDb = nullptr);
// One stem at a time, from single-precision magnitudes: the gain field for stem i only, so a session never holds more
// than one gain field. Same estimate as stemBleedGains. use[j] = false leaves stem j out as a bleed source (silent stems).
Field stemBleedGainFor(std::size_t i, const std::vector<FieldF>& mags, const std::vector<bool>& use, double sampleRate, std::size_t fftSize,
                       double strength, std::vector<double>* bleedEstimateRowDb = nullptr);

// Stage 5b. Conservative declip: runs of >= 3 samples at or above 99.9% of the file's peak, where that peak is
// >= 0.98 full scale, are reconstructed with LSAR and then forced to stay at least at the clip level with the same
// sign (a clipped sample can only have been larger). Runs longer than maxRun samples are left alone.
struct DeclipReport {
    std::size_t runsFound = 0, runsRepaired = 0, samplesChanged = 0;
    double clipLevel = 0.0;
};
DeclipReport declipRuns(std::vector<double>& x, std::size_t maxRun, double strength);

} // namespace cw::clean
