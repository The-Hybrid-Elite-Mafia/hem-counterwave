#pragma once
// HEM Continuum default automatic cleaning chain for AI-generated (Suno) music.
//
// Fixed stage order:
//   1. Stem bleed removal            (only when stems are supplied)
//   2. Metallic shimmer & digital haze suppression (single sparkles are subtracted first; see Sparkle.h)
//   3. Adaptive sibilance control    (4.5-12 kHz, consonant-aware)
//   4. Dynamic resonance suppression, and removal of a fixed resonance that is on for the whole song
//      (found from the whole song and undone with its exact inverse; see ResonanceFit.h)
//      and of a steady whistle-like tone (followed over seconds; see SteadyTone.h)
//   5. Conservative declick / declip (high threshold, transient + hi-hat protection, file-edge gate)
//   Mastering: always bypassed by default (no mastering module is built yet).
//
// Safety: after stages 2-4 the DIFFERENCE (input - output) is measured. If it contains vocal body
// (150-2000 Hz energy above the limit) or drum transients (energy in percussive bins above the limit),
// the shared strength is multiplied by 0.7 and the stages are recomputed, until the difference passes
// or strength falls below 5% (then stages 2-4 are bypassed and the input passes through them unchanged).
// The fixed-resonance inverse and the steady-tone cut of stage 4 are not part of that check: they are applied after
// it, only to a resonance or a tone that passed every acceptance rule in ResonanceFit.h / SteadyTone.h, and each one
// is listed in the report with its numbers. Neither are the sparkles stage 2 subtracts before anything else: pure tones above
// 4.5 kHz that passed every rule in Sparkle.h.
#include "core/audio/AudioBuffer.h"
#include "core/residual/CounterWave.h"

#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cw::clean {

enum class Preset { GentleClean, DeepClean };

// The line of the stage 3 "line" rule when it is switched on (ChainSettings::sibilanceLineDb): 8.5 dB under the
// level of everything below 4 kHz.
inline constexpr double kSibilanceLineDb = 8.5;

// Is this a whole song and not one stem? Bass and kick are in it: what comes and goes at 30 to 80 Hz, against 200 Hz to 4 kHz.
// (Numbers for the test songs: docs/REPAIR_RESEARCH.md, item 5. A song with no bass and no kick reads as a stem; a stem with a lot
// of bass bleed reads as a song, and Stem View, which knows it has a stem, treats it.)
struct Field; // CleanStages.h
inline constexpr double kFullMixLowEndDb = -12.0;
double lowEndDb(const Field& magnitude, double sampleRate, std::size_t fftSize);
bool isFullMix(const Field& magnitude, double sampleRate, std::size_t fftSize);

struct ChainSettings {
    std::string presetName = "Gentle Clean";
    double strength = 0.6;               // 0..1, master strength for stages 1-4 (0 = exact bypass)
    double stageScale[3] = {0.85, 1.0, 1.0}; // per-stage share of the master strength for stages 2, 3, 4
    double sibilanceThresholdDb = 6.0;   // band level above its running median before sibilance control acts
    double sibilanceRatio = 0.5;         // v1.0.1: cut = ratio x excess (was 1)
    double sibilanceMaxCutDb = 6.0;      // v1.0.1: largest cut (was 12 dB)
    bool sibilanceShaped = true;         // v1.0.1: cut each bin only by as much as it stands above its usual level
    double sibilanceSongLimitDb = 0.6;   // v1.1.1: largest whole-song loss of any 4-16.5 kHz band / the top end (0 = off)
    double sibilancePhraseLimitDb = 2.4; // v1.1.1: largest loss of any 4-16.5 kHz band in a 4 s phrase (0 = off)
    double sibilanceBurstCreditDb = 0.0; // v1.1.1: extra loss allowed when the band really is full of sibilant bursts
    // Repair list items 5 and 18: the "line" rule of stage 3 (CleanStages.h). A sibilant is too loud when its level
    // stands over a line this many dB under the level of everything below 4 kHz; it is turned down to the line and
    // a sibilant under the line is left alone. 0 = the 1.3.1 rule (ratio, max cut and budget limits above).
    // ON since the owner's go (2026-12-24): it repairs a vocal stem and leaves clean songs untouched
    // (docs/REPAIR_RESEARCH.md, items 5 and 18).
    double sibilanceLineDb = kSibilanceLineDb;
    double sibilanceLineRatio = 1.0;    // share of the excess that goes = min(1, stage strength x this)
    double sibilanceLineMaxCutDb = 6.0; // largest cut of one sibilant
    // Repair list item 5, full mix: S sounds beside the hats of a full mix (HatSibilance.h). DROPPED from this version by
    // the owner (2026-12-25), not fixed: no preset, button or command sets this. The code is kept and its own tests run it.
    // false = stage 3 works on a voice on its own and leaves a full mix alone (isFullMix below).
    bool hatSibilance = false;
    // Repair list items 15 and 19: before the level-based bleed rule, stage 1 looks for fixed leaks (FixedLeak.h: another
    // loaded stem that sits in this one as a fixed copy) and subtracts stage strength x the leak. false = the 1.3.1 stage.
    bool fixedLeak = true;
    // Repair list item 4: a haze floor found in the gaps of the song (HazeFloor.h) is turned down by the two-step
    // noise rule, by at most hazeFloorMaxCutDb x min(1, stage strength x hazeFloorRatio). false = the 1.3.1 stage.
    bool hazeFloor = true;
    double hazeFloorMaxCutDb = 12.0;
    double hazeFloorRatio = 1.0;
    // Repair list item 4, second half: metallic shimmer as single sparkles (Sparkle.h). Before the other parts of stage 2 each
    // sparkle of a song that provably has them is fitted and subtracted, by min(1, stage strength x sparkleRatio) of its
    // level. false = the 1.3.1 stage.
    bool sparkles = true;
    double sparkleRatio = 1.0;
    double resonanceThresholdDb = 8.0;   // how far a peak must stand above its neighbours to count as ringing
    bool staticResonance = true;         // stage 4 also looks for a fixed resonance that is on for the whole song and
                                         // removes it with its exact inverse (ResonanceFit.h); cut = strength x boost
    bool steadyTone = true;              // stage 4 also follows steady whistle-like lines over seconds and brings them
                                         // down toward the spectrum around them (SteadyTone.h); cut = strength x height.
                                         // Full songs only: never applied to a stem of a stem session.
    double declickK = 12.0;              // repair only clicks whose detector peak reaches this (robust-sigma multiples);
                                         // detection and roll protection always run at the analysis default 8
    bool enableStage[6] = {false, true, true, true, true, true}; // index 1..5
    bool masteringBypassed = true;
    double vocalBodyLimitDb = -30.0;     // DIFFERENCE vs input, 150-2000 Hz, 95th percentile of frames
    double transientLimitDb = -6.0;      // at most 25% of a hit's attack strength (about 1.2 dB) may go missing, 95th percentile
    double backoffFactor = 0.7;
    int maxBackoffSteps = 10;
};

ChainSettings presetSettings(Preset p);
std::expected<Preset, std::string> parsePreset(const std::string& name); // "gentle" / "deep" (case-insensitive)

struct PreservationResult {
    double vocalBodyDb = -400.0;  // 95th percentile of per-frame difference/input energy ratio, 150-2000 Hz
    double transientDb = -400.0;  // 95th percentile over drum hits: 10 log10(share of attack strength missing in output)
    std::size_t onsetFrames = 0;  // drum-hit frames measured
    bool pass = true;
};
// The DIFFERENCE check. Vocal body: per-frame difference/input energy in 150-2000 Hz (95th percentile of frames).
// Drum transients: at each hit frame (percussive bins, median-filter HPSS P >= 2H, energy >= 6 dB above the surrounding
// +-8 frames' median, and broadband: >= 20% of its onset strength below 4 kHz) the share of the hit's onset strength (positive spectral flux) that is missing from the output.
// Reported in dB (10 log10 of the missing share; -10 dB = 10% of the attack lost), 95th percentile over hits. Built once per input, then checked per candidate output.
class DifferenceProbe {
public:
    explicit DifferenceProbe(const AudioBuffer& in);
    PreservationResult check(const AudioBuffer& out, double vocalLimitDb, double transientLimitDb) const;
private:
    double sampleRate_ = 0.0;
    std::size_t n_ = 0, frames_ = 0, bins_ = 0, v0_ = 0, v1_ = 0;
    std::vector<double> in_, vocalIn_, percIn_, fluxIn_;
    std::vector<unsigned char> perc_, hit_;
};
PreservationResult checkDifference(const AudioBuffer& in, const AudioBuffer& out, double vocalLimitDb, double transientLimitDb);

struct StageReport {
    int index = 0;
    std::string name;
    std::string status; // "applied", "skipped: ...", "bypassed: ..."
    std::vector<std::pair<std::string, double>> numbers;
};

// A fixed resonance stage 4 found and removed (ResonanceFit.h).
struct RemovedResonance {
    double hz = 0.0, q = 0.0;
    double foundDb = 0.0; // the boost that was measured
    double cutDb = 0.0;   // how much of it was taken out (stage strength x foundDb)
};

// A steady tone (whistle) stage 4 found and turned down (SteadyTone.h).
struct RemovedTone {
    double hz = 0.0, loHz = 0.0, hiHz = 0.0;
    double startSec = 0.0, endSec = 0.0;
    double foundDb = 0.0; // how far the line stood above the spectrum around it
    double cutDb = 0.0;   // how much of that was taken out (stage strength x foundDb)
};

// A sibilant stage 3 found over the line and turned down (CleanStages.h, "line" rule).
struct RemovedSibilant {
    double startSec = 0.0, endSec = 0.0; // the stretch of the song its frames cover
    double overLineDb = 0.0;             // how far it stood over the line
    double cutDb = 0.0;                  // how far it was turned down
};

struct HazeFloor;
struct Sparkle;

// Metallic shimmer stage 2 found as single sparkles and subtracted (Sparkle.h).
struct RemovedSparkles {
    std::size_t count = 0;    // subtracted (0: the song has no proven shimmer)
    std::size_t sure = 0;     // how many of the ones found were beyond doubt (the proof)
    double provenSec = 0.0;   // length of the stretches with a proof
    double levelDb = -300.0;  // all of them together, re the song
    double share = 0.0;       // how much of each was subtracted
    std::shared_ptr<const std::vector<Sparkle>> sparkles; // for the safety checks; null when none
};

// A haze floor stage 2 found in the gaps of the song and turned down (HazeFloor.h).
struct RemovedHaze {
    bool found = false;
    double loHz = 0.0, hiHz = 0.0; // the band it was found in
    double levelDb = -300.0;       // its level re the whole song
    double openShare = 0.0;        // share of the song in which it lay open
    double maxCutDb = 0.0;         // the largest cut used on it (0: found but not treated)
    std::shared_ptr<const HazeFloor> floor; // the floor itself (HazeFloor.h), for the safety checks; null if not treated
};

struct ChainReport {
    std::string preset;
    double requestedStrength = 0.0;
    double usedStrength = 0.0;        // highest per-stage strength actually used
    double stageStrength[3] = {0, 0, 0}; // stages 2, 3, 4 after automatic back-off
    int backoffSteps = 0;
    std::vector<PreservationResult> checks; // one per attempt, last one is final
    std::vector<StageReport> stages;
    bool masteringBypassed = true;
    double outputPeakDbfs = -400.0;
    std::vector<RemovedResonance> staticResonances; // stage 4, fixed resonances removed (empty: none found)
    std::vector<RemovedTone> steadyTones;           // stage 4, steady tones turned down (empty: none found)
    bool sibilanceLeftMixAlone = false;             // stage 3 did not run: this is a full mix (see ChainSettings::hatSibilance)
    std::vector<RemovedSibilant> sibilants;         // stage 3, sibilants over the line turned down (empty: none)
    RemovedHaze haze;                               // stage 2, a haze floor found in the gaps
    RemovedSparkles shimmer;                        // stage 2, sparkles subtracted
    std::vector<std::string> notes;
};

// Mix mode (stage 1 is skipped).
// Optional 'ledger' (constructed from 'in'): records each stage's residual (Phase O, CounterWave Core). The output is
// bit-identical with or without a ledger; recording costs two extra resyntheses and the residuals' memory.
std::expected<ChainReport, std::string> runAutoChain(const AudioBuffer& in, const ChainSettings& s, AudioBuffer& out,
                                                     residual::CorrectionLedger* ledger = nullptr);
// Stem mode: stage 1 across all stems, then stages 2-5 on each stem. Reports are per stem.
std::expected<std::vector<ChainReport>, std::string> runAutoChainStems(const std::vector<AudioBuffer>& stems, const ChainSettings& s,
                                                                       std::vector<AudioBuffer>& out);

// Stages 2-5 on one buffer (the stem session runs these per stem, several stems at a time).
ChainReport runCleanupStages(const AudioBuffer& in, const ChainSettings& s, AudioBuffer& out, bool stemsLoaded,
                             residual::CorrectionLedger* ledger = nullptr);
// Stage 1 in place across all stems. use[i] = false leaves stem i untouched and out of the bleed estimate (silent stems).
// First the fixed leaks (ChainSettings::fixedLeak), learned from and subtracted against the stems as they came in; then
// the level-based rule on what is left.
// Memory: single-precision magnitudes of the active stems for one channel at a time plus one spectrogram and one gain field.
// Returns per stem the estimated bleed from every other stem in dB (worst 1/3-octave band, -400 = none; empty = stage not run).
std::expected<std::vector<std::vector<double>>, std::string> applyStemBleed(std::vector<AudioBuffer>& stems, const std::vector<bool>& use,
                                                                            const ChainSettings& s);

std::string toJson(const ChainReport& r);
std::string toPlainText(const ChainReport& r);

} // namespace cw::clean
