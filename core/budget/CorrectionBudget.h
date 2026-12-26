#pragma once
// HEM Full-Song Correction Budget (spec Section 11): cumulative restoration damage prevention.
//
// The budget compares a processed song with the UNTOUCHED original (never with the previous stage only, so damage
// cannot creep in a little at a time) and measures how much of each kind of change has been spent:
//   sample amplitude, frequency distribution, harmonic energy, non-harmonic energy, transients, stereo coherence,
//   phase, loudness, dynamic range, instrumental balance and vocal intelligibility / vocal smoothing,
// at several scales: individual samples, individual events (runs of changed samples), frequency bands (1/3 octave),
// musical phrases (4 s sections), individual stems (one budget per stem in a stem session) and the entire recording.
//
// Every measurement has a limit; "spent" = measured / limit (100% = the budget is used up). A stage is accepted only
// while every budget item stays at or below 100%.
//
// Stage history adds the rules that need to know about earlier stages:
//   - repeated high-frequency attenuation: at most maxTrebleCutStages stages may each turn the top end (> 4 kHz) down;
//   - repeated harmonic synthesis: at most maxSynthesisStages stages may each add new tonal (harmonic) content.
// Stages that act on the same time-frequency information are found from the CounterWave ledger (Phase O); a stage
// that mostly re-cuts what an earlier one already cut is reported as "combined processing not beneficial".
//
// Analysis grid: periodic Hann STFT, 2048 points at 44.1/48 kHz (scaled with the sample rate), hop = half the window.
// Loudness follows ITU-R BS.1770-4 (K-weighting, 400 ms blocks, 75% overlap, absolute -70 LUFS and relative -10 LU
// gates); loudness range follows EBU Tech 3342 (3 s short-term, 10th to 95th percentile, -20 LU relative gate).
#include "core/audio/AudioBuffer.h"
#include "core/residual/CounterWave.h"

#include <array>
#include <expected>
#include <string>
#include <utility>
#include <vector>

namespace cw::budget {

enum class Level { Off, Normal, Strict };
const char* toString(Level l) noexcept;
std::expected<Level, std::string> parseLevel(const std::string& s); // off / normal / strict

enum class Scale { Sample, Event, Band, Phrase, Stem, Recording };
const char* toString(Scale s) noexcept;

struct Limits {
    // samples and events
    double sampleChangeShare = 1.0;     // % of samples changed by more than -10 dB re the local level (50 ms RMS), i.e. largely replaced
    double longestEventMs = 120.0;      // longest run of such samples (gaps under 5 ms merged)
    // frequency distribution
    double bandDb = 1.0;                // any 1/3-octave band (40 Hz - 16 kHz, within 50 dB of the loudest), whole song
    double bandPhraseDb = 3.0;          // any band in any phrase
    double trebleCutDb = 1.0;           // level above 4 kHz turned down (progressive dullness), whole song
    double balanceDb = 0.75;            // low (< 250 Hz) / mid / high (> 4 kHz) level change relative to the whole
    // harmonic / non-harmonic / synthesis
    double harmonicDb = 0.5;            // energy in tonal peaks of the original
    double nonHarmonicDb = 3.0;         // everything else (noise, haze, breath, reverb): restoration may remove some
    double synthesisDbReSong = -40.0;   // new tonal energy that was not in the original
    // transients
    double transientDb = 1.5;           // onset strength (positive spectral flux at the original's onsets) lost, whole song
    double transientPhraseDb = 3.0;     // same, any phrase
    // stereo
    double stereoWidthDb = 1.0;         // side/mid energy ratio change in any of 4 band groups
    double stereoCorr = 0.05;           // inter-channel correlation change in any band group
    // phase
    double phaseDeg = 10.0;             // energy-weighted RMS phase deviation, whole song
    double phasePhraseDeg = 20.0;       // any phrase
    // loudness and dynamics
    double loudnessLu = 0.5;            // integrated loudness change
    double loudnessPhraseLu = 1.0;      // short-term loudness change of any phrase relative to the song's change
    double rangeLu = 1.0;               // loudness range (LRA) change (artificial dynamics)
    // vocal band (300 Hz - 4 kHz)
    double vocalEnvelopeLoss = 0.02;    // 1 - correlation of band envelopes over time (intelligibility proxy)
    double vocalSmoothingDb = 1.0;      // loss of envelope modulation depth (excessive vocal smoothing)
    // stage history
    int maxTrebleCutStages = 2;         // stages that each turn > 4 kHz down by more than stageTrebleCutDb
    double stageTrebleCutDb = 0.1;
    int maxSynthesisStages = 1;         // stages that each add tonal content above stageSynthesisDbReSong
    double stageSynthesisDbReSong = -50.0;
    double phraseSec = 4.0;             // phrase length for the phrase scale

    static Limits forLevel(Level l);    // Normal = the values above; Strict = tighter
};

// Budget item ids, in report order.
inline constexpr const char* kItems[] = {
    "sample_change", "longest_event", "band", "band_phrase", "treble_cut", "balance", "harmonic", "non_harmonic",
    "synthesis", "transients", "transients_phrase", "stereo_width", "stereo_corr", "phase", "phase_phrase", "loudness",
    "loudness_phrase", "dynamics_range", "vocal_envelope", "vocal_smoothing", "treble_cut_stages", "synthesis_stages"};

struct Item {
    std::string id, name;       // id from kItems; plain-English name
    std::string rule;           // the Section 11 prevention rule it enforces (empty = general budget)
    Scale scale = Scale::Recording;
    std::string unit;
    double measured = 0.0, limit = 1.0;
    double spent = 0.0;         // measured / limit (1 = budget used up)
    bool applicable = true;     // false when the song has nothing to judge (e.g. mono for stereo items)
    bool pass = true;
    std::string where;          // worst place (time, band) when it applies
    std::string text;
};

struct Report {
    std::vector<Item> items;
    bool pass = true;
    std::string worstId;
    double worstSpent = 0.0;
    std::string text;
    double longestSec = 0.0, longestMs = 0.0; // the longest single change: where it starts, how long it is ...
    std::string longestWhat;                  // ... and what was done there, in plain words ("an S sound turned down 3.6 dB")
};

// The same measurements for any pair (reference, candidate). Exposed for tests and the reference checks.
struct PairStats {
    double sampleChangePct = 0.0, longestEventMs = 0.0;
    double longestEventSec = 0.0;               // where that longest run starts ...
    std::string longestEventWhat;               // ... and what was done there, in plain words ("top end turned down 3.6 dB")
    std::size_t events = 0;
    std::vector<double> bandHz;                 // band centres
    std::vector<double> bandDb;                 // whole-song level change per band (NaN = not judged)
    double bandPhraseDb = 0.0, bandPhraseHz = 0.0, bandPhraseSec = 0.0;
    double trebleDb = 0.0;                      // > 4 kHz level change (negative = turned down)
    std::array<double, 3> balanceDb{};          // low / mid / high change relative to the whole
    double harmonicDb = 0.0, nonHarmonicDb = 0.0, synthesisDbReSong = -400.0;
    double transientDb = 0.0, transientPhraseDb = 0.0, transientPhraseSec = 0.0;
    std::size_t onsetFrames = 0;
    bool stereo = false;
    double stereoWidthDb = 0.0, stereoCorr = 0.0;
    double phaseDeg = 0.0, phasePhraseDeg = 0.0, phasePhraseSec = 0.0;
    double loudnessRef = -70.0, loudnessCand = -70.0, loudnessPhraseLu = 0.0, loudnessPhraseSec = 0.0;
    double rangeRef = 0.0, rangeCand = 0.0;
    double vocalEnvelopeLoss = 0.0, vocalSmoothingDb = 0.0;
    double changeDbReSong = -400.0;
};
// 'excludedHz': frequency ranges left out of the spectral items (band, band per phrase, top end, balance, harmonic,
// non-harmonic): the narrow lines of a confirmed defect (hum, steady tones) whose removal is the point of the repair.
using HzRanges = std::vector<std::pair<double, double>>;
std::expected<PairStats, std::string> comparePair(const AudioBuffer& ref, const AudioBuffer& cand, double phraseSec = 4.0,
                                                  const HzRanges& excludedHz = {});

// ITU-R BS.1770-4 integrated loudness (LUFS) and EBU Tech 3342 loudness range (LU).
double integratedLoudness(const AudioBuffer& x);
double loudnessRange(const AudioBuffer& x);
// K-weighting biquads for a sample rate: {b0, b1, b2, a1, a2} for the shelf and the high-pass (a0 = 1).
std::array<std::array<double, 5>, 2> kWeightingCoefficients(double sampleRate);

struct StageCharge {
    std::string id;
    HzRanges allowedHz; // defect lines this stage was allowed to remove (kept out of the spectral items from then on)
    bool trebleCut = false, synthesis = false;
    double stageTrebleDb = 0.0, stageSynthesisDbReSong = -400.0;
};

struct StageReport {
    StageCharge charge;
    Report report; // cumulative against the original, including the stage-history rules
};

// Overlapping work found in a CounterWave ledger, with the "is the combination beneficial" judgement.
struct OverlapFinding {
    int stageA = 0, stageB = 0;
    std::string idA, idB;
    residual::ConflictKind kind = residual::ConflictKind::Repeat;
    double sharedTileFraction = 0.0;
    double repeatedShare = 0.0; // share of stage B's change that falls where stage A already acted
    bool beneficial = true;
    std::string text;
};

class CorrectionBudget {
public:
    CorrectionBudget(const AudioBuffer& original, Limits limits);
    const Limits& limits() const noexcept { return limits_; }

    // Cumulative check of any candidate against the untouched original (stage history included as committed so far).
    Report measure(const AudioBuffer& candidate) const;
    // Check a proposed stage (before -> after): cumulative against the original, plus the stage-history rules as if
    // this stage were committed. Nothing is recorded.
    // 'allowedHz': the narrow frequency lines of the defect this stage removes (e.g. hum tones), judged as allowed.
    StageReport evaluateStage(const std::string& id, const AudioBuffer& before, const AudioBuffer& after, const HzRanges& allowedHz = {}) const;
    // Record an accepted stage in the history.
    void commit(const StageCharge& c) {
        history_.push_back(c);
        allowed_.insert(allowed_.end(), c.allowedHz.begin(), c.allowedHz.end());
    }
    const std::vector<StageCharge>& history() const noexcept { return history_; }
    // S sounds that were turned down, in samples: the longest change is called by its name when it is one of them.
    void nameSSounds(std::vector<std::pair<std::size_t, std::size_t>> spans) { sSounds_ = std::move(spans); }

private:
    Report build(const PairStats& s, const std::vector<StageCharge>& hist) const;
    AudioBuffer x_;
    Limits limits_;
    std::vector<StageCharge> history_;
    HzRanges allowed_;
    std::vector<std::pair<std::size_t, std::size_t>> sSounds_;
};

// One rule for every report (1.3.3). The limits are there to catch side effects. What a repair was asked to do (an S sound turned down to
// the line, a click written over) is credited: it is taken out before the limits are applied, and then named in the note with everything
// counted in. The restoration and the validation both call spend() with the same Basis, so they cannot disagree.
struct Basis {
    Limits limits{};
    std::vector<StageCharge> history;  // the kept repairs, with the defect lines each was allowed to remove
    AudioBuffer onPurpose;             // what the kept repairs were credited for (no channels = nothing)
    std::vector<std::pair<std::size_t, std::size_t>> sSounds; // S sounds turned down, in samples
};
struct Spending {
    Report counted;        // side effects only: this one has to stay within the limits
    Report whole;          // everything the repair changed (the same as 'counted' when nothing was credited)
    bool credited = false; // something was done on purpose and taken out of 'counted'
    std::string note;      // one line: what the whole change comes to and where its longest piece is; empty when nothing was credited
};
Spending spend(const AudioBuffer& original, const AudioBuffer& restored, const Basis& basis);

// Audit a finished chain from its ledger: every stage judged in order (as if the budget had run during the chain),
// the final cumulative report, and the overlap findings.
struct Audit {
    std::vector<StageReport> stages;
    Report final;
    std::vector<OverlapFinding> overlaps;
    std::string text;
};
std::expected<Audit, std::string> auditLedger(const residual::CorrectionLedger& ledger, const Limits& limits);
std::vector<OverlapFinding> findOverlaps(const residual::CorrectionLedger& ledger);

// Budget guard for one stem / one song: as is -> 70 / 50 / 35 / 25 % of the change -> original kept.
struct GuardResult {
    AudioBuffer audio;
    double scale = 1.0;   // share of the change that was kept (0 = original kept)
    Report report;        // report of what was kept
    std::string text;
};
GuardResult guard(const AudioBuffer& original, const AudioBuffer& candidate, const Limits& limits);

std::string toPlainText(const Report& r);
std::string toJson(const Report& r);
std::string toPlainText(const Audit& a);
std::string toJson(const Audit& a);

} // namespace cw::budget
