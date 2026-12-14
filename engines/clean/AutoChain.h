#pragma once
// HEM Continuum default automatic cleaning chain for AI-generated (Suno) music.
//
// Fixed stage order:
//   1. Stem bleed removal            (only when stems are supplied)
//   2. Metallic shimmer & digital haze suppression
//   3. Adaptive sibilance control    (4.5-12 kHz, consonant-aware)
//   4. Dynamic resonance suppression
//   5. Conservative declick / declip (high threshold, transient + hi-hat protection, file-edge gate)
//   Mastering: always bypassed by default (no mastering module is built yet).
//
// Safety: after stages 2-4 the DIFFERENCE (input - output) is measured. If it contains vocal body
// (150-2000 Hz energy above the limit) or drum transients (energy in percussive bins above the limit),
// the shared strength is multiplied by 0.7 and the stages are recomputed, until the difference passes
// or strength falls below 5% (then stages 2-4 are bypassed and the input passes through them unchanged).
#include "core/audio/AudioBuffer.h"
#include "core/residual/CounterWave.h"

#include <expected>
#include <string>
#include <utility>
#include <vector>

namespace cw::clean {

enum class Preset { GentleClean, DeepClean };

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
    double resonanceThresholdDb = 8.0;   // how far a peak must stand above its neighbours to count as ringing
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
// Memory: single-precision magnitudes of the active stems for one channel at a time plus one spectrogram and one gain field.
// Returns per stem the estimated bleed from every other stem in dB (worst 1/3-octave band, -400 = none; empty = stage not run).
std::expected<std::vector<std::vector<double>>, std::string> applyStemBleed(std::vector<AudioBuffer>& stems, const std::vector<bool>& use,
                                                                            const ChainSettings& s);

std::string toJson(const ChainReport& r);
std::string toPlainText(const ChainReport& r);

} // namespace cw::clean
