#pragma once
// HEM CounterWave Core (spec Module 25, Sections 3, 19 and 20): corrective residual bookkeeping.
//
// Every restoration stage k turns y[k-1] into y[k]. Its residual is r[k] = y[k] - y[k-1]
// (the "corrective signal" c[n] of Section 3). The ledger keeps every r[k], with the stage's
// identity, parameters and provenance class, so that
//   - every modification of every module can be listened to, exported and measured;
//   - sum_k r[k] = y_final - x is verified with a documented floating-point tolerance;
//   - a stage or a whole provenance class can be rejected (rollback);
//   - stages that act on the same time-frequency information are found (one undoing or
//     repeating another's correction), so a chain cannot silently correct the same thing twice.
//
// Rollback by residual subtraction (y' = x + sum of accepted r[k]) is EXACT for the bookkeeping
// identity but only an approximation of re-running the chain without that stage, because later
// stages saw the rejected stage's output. Every rollback says when this applies.
//
// The bounded correction tools implement y = x + w * (s_hat - x) with confidence weights,
// frequency-dependent masks and stereo-linked weights.
#include "core/audio/AudioBuffer.h"

#include <cstdint>
#include <expected>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace cw::residual {

// Section 20 provenance classes. They describe how a change was made, not whether it is correct.
enum class Provenance : char {
    Deterministic = 'A',  // rule-based correction (gain masks, exact polarity/delay fixes)
    Statistical = 'B',    // statistical estimation (AR interpolation, noise estimates)
    ModelBased = 'C',     // model-based reconstruction (sparse declipping)
    Generative = 'D',     // generatively synthesised (neural AI Rebuild, synthesised air band)
    Uncertain = 'E',      // uncertain; requires review
    Unrecoverable = 'F',  // left unrepaired: not recoverable with the available methods
};
char toLetter(Provenance p) noexcept;
const char* describe(Provenance p) noexcept;
std::expected<Provenance, std::string> parseProvenance(char letter);

// A stage residual stored as runs of samples that differ from zero (silent stretches cost nothing).
struct SparseChannel {
    struct Run { std::size_t start = 0; std::vector<double> v; };
    std::vector<Run> runs;
    std::size_t nonZero = 0;
};

struct ChangedRegion {
    int channel = 0;
    std::size_t start = 0, length = 0; // samples
    double peak = 0.0;                 // largest |r| inside
};

struct StageRecord {
    int index = 0;                 // 1-based order of application
    std::string id;                // short id, e.g. "haze", "declick"
    std::string name;              // plain English
    std::string engineId, engineVersion;
    Provenance provenance = Provenance::Deterministic;
    std::vector<std::pair<std::string, double>> parameters;
    std::vector<SparseChannel> residual; // per channel
    double residualEnergy = 0.0;
    double residualDbReInput = -400.0; // energy of r[k] re energy of x
    double peak = 0.0;
    std::size_t samplesChanged = 0;
    std::vector<ChangedRegion> regions; // merged across gaps shorter than 10 ms
};

struct Verification {
    bool pass = false;
    double maxAbsError = 0.0;   // max |x + sum r - y_final|
    double tolerance = 0.0;     // documented bound used for the pass/fail decision
    std::size_t samplesChecked = 0;
    std::string text;
};

enum class ConflictKind { Undo, Repeat };
struct Conflict {
    int stageA = 0, stageB = 0; // stageA applied before stageB
    ConflictKind kind = ConflictKind::Repeat;
    double sharedTileFraction = 0.0; // share of time-frequency tiles where both stages acted
    double energyDbReInput = -400.0; // energy of stage B's residual inside those tiles, re input energy
    std::string text;
};

struct RollbackResult {
    AudioBuffer audio;
    std::vector<int> rejected, kept;
    bool approximate = false; // a rejected stage came before a kept one (see header note)
    std::string text;
};

// Per-octave change of each stage and of the whole chain (cumulative processing analysis).
struct BandChange {
    double loHz = 0.0, hiHz = 0.0;
    std::vector<double> stageDb; // residual energy in the band re input band energy, per stage
    double totalDb = -400.0;     // (y_final - x) in the band re input band energy
    double sumOfStagesDb = -400.0; // sum of the stages' band energies; above totalDb = stages partly cancelled
};

class CorrectionLedger {
public:
    explicit CorrectionLedger(const AudioBuffer& original);

    // Records the stage that turned 'before' into 'after'. 'before' must equal the ledger's current
    // output (the end of the previous stage) bit for bit, so the chain cannot skip bookkeeping.
    std::expected<void, std::string> addStage(std::string id, std::string name, std::string engineId, std::string engineVersion,
                                              Provenance provenance, std::vector<std::pair<std::string, double>> parameters,
                                              const AudioBuffer& before, const AudioBuffer& after);

    const AudioBuffer& original() const noexcept { return original_; }
    const AudioBuffer& current() const noexcept { return current_; }
    const std::vector<StageRecord>& stages() const noexcept { return stages_; }

    AudioBuffer stageResidual(int index) const;    // r[k] as audio ("individual engine residual")
    AudioBuffer addedCorrection() const;           // y_final - x
    AudioBuffer removedDifference() const;         // x - y_final

    Verification verify() const;
    std::vector<Conflict> conflicts(double tileThresholdDb = -60.0) const;
    std::vector<BandChange> bandChanges() const;
    RollbackResult rollback(const std::set<int>& rejectStages, const std::set<char>& rejectProvenance = {}) const;

private:
    AudioBuffer original_, current_;
    std::vector<StageRecord> stages_;
    double inputEnergy_ = 0.0;
};

// ---------------------------------------------------------------- bounded correction (Section 3)
// y = x + w * (candidate - x), per sample and channel. weights: one vector per channel (or one shared
// vector), values are clamped to [0, 1]. Empty weights = w = 1.
std::expected<AudioBuffer, std::string> applyBounded(const AudioBuffer& x, const AudioBuffer& candidate,
                                                     const std::vector<std::vector<double>>& weights);
// Stereo-linked weights: every channel gets the same weight (the mean of the channels' weights),
// so a correction can never move the stereo image.
std::vector<std::vector<double>> linkWeights(const std::vector<std::vector<double>>& perChannel);
// Frequency-dependent correction masking: the correction (candidate - x) is filtered in the STFT
// domain by mask(f_Hz) in [0, 1] before it is applied.
std::expected<AudioBuffer, std::string> applyFrequencyMasked(const AudioBuffer& x, const AudioBuffer& candidate,
                                                             const std::vector<std::pair<double, double>>& maskPoints);

// ---------------------------------------------------------------- candidate comparison
struct CandidateStats {
    std::string label;
    double changeDbReInput = -400.0;
    std::vector<double> octaveChangeDb; // per octave band re input band energy (same bands as bandChanges)
    double peakChange = 0.0;
};
struct CandidateComparison {
    std::vector<CandidateStats> candidates;
    std::vector<std::vector<double>> residualCorrelation; // corr(c_i, c_j) of the corrections
    std::vector<double> bandEdgesHz;
};
std::expected<CandidateComparison, std::string> compareCandidates(const AudioBuffer& x, const std::vector<AudioBuffer>& candidates,
                                                                  const std::vector<std::string>& labels);

std::string toJson(const CorrectionLedger& l);
std::string toPlainText(const CorrectionLedger& l);

} // namespace cw::residual
