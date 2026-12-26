#pragma once
// HEM real-song validation (Section 15, no clean reference). A real Suno song has no known clean original, so no
// accuracy number (SDR, recall, ...) can be computed for it. What CAN be measured honestly, and what this reports:
//   1. Detector findings before and after: every restoration detector runs on the original and on the restored file.
//      A good restoration lowers the defect counts; a defect count that rises means a repair created new artefacts.
//   2. Uncertainty: the spread of the detectors' own confidence values (heuristics, not calibrated probabilities).
//   3. Musical DNA: the 21 preservation checks of the restored file against the original.
//   4. Correction budget: how much of each kind of change was spent.
//   5. Change measures: energy of the removed signal, loudness and true-peak change, spectral distance, bad samples.
// The report states in plain words that these are change and consistency measures, not proof of improvement.
#include "core/audio/AudioBuffer.h"
#include "core/budget/CorrectionBudget.h"
#include "core/preservation/MusicalDna.h"
#include "core/validation/Audible.h"

#include <expected>
#include <string>
#include <vector>

namespace cw::validation {

struct DetectorDelta {
    std::string engine, kind;          // engine id and the repairable event kind it counts
    std::size_t before = 0, after = 0; // events in the original / restored file
    double meanConfidenceBefore = 0.0, meanConfidenceAfter = 0.0;
    double lowConfidenceShareBefore = 0.0; // share of events with confidence < 0.5 (uncertain findings)
    // Short defects (clicks, crackles, thumps) that were not found at that place before the restoration (1.3.3):
    std::size_t fresh = 0; // how many of 'after' are at a new place
    std::size_t made = 0;  // ... and really sit in what the restoration changed, so the restoration made them. The others were in the song before and only stand out now
    double firstMadeSec = -1.0; // where to listen
};

// A place in the restored song to listen to before using it.
struct Spot {
    double sec = 0.0;
    std::string what; // "new click", "new crackle", "new thump", "long change"
    int channel = -1; // -1 = both or not one of them
};

struct RealSongReport {
    double seconds = 0.0, sampleRate = 0.0;
    int channels = 0;
    std::vector<DetectorDelta> detectors;
    bool dnaPass = true;
    std::size_t dnaApplicable = 0, dnaPassed = 0;
    std::string dnaWorst, dnaWorstName; // the check closest to (or furthest over) its limit: its id, and in words
    std::string dnaNote;            // which checks do not hold with everything done on purpose counted in (dna::judge); empty when they all do
    // Correction budget, by the rule both reports share (budget::spend): side effects only, when it is known what was done on purpose.
    bool budgetPass = true, budgetCredited = false;
    std::size_t budgetItems = 0, budgetOver = 0;
    std::string budgetWorst;
    std::string budgetNote;         // what it comes to with everything done on purpose counted in; empty when nothing was credited
    std::string longChange;         // set when the longest single change is over the limit with everything counted in: what, how long, where
    double removedDbReSong = 0.0;   // energy of (original - restored) relative to the original
    double loudnessChangeLu = 0.0, truePeakChangeDb = 0.0, spectralDistanceDb = 0.0;
    std::size_t nonFinite = 0;
    AudibleChange audible;          // would you hear it? (level per band, Audible.h)
    std::vector<Spot> spots;        // where to listen, in order of time: what the restoration itself made, and a change longer than the limit
    std::vector<std::string> findings; // plain-English conclusions drawn only from the numbers above
};

// basis, checks: what the restoration did on purpose and which checks it was judged with (continuum::Result::budgetBasis, dnaSettings), so that the
// budget and the Musical DNA are judged by the same rule as in the restoration report. Without them (two files alone) everything that changed
// counts, which can come out higher.
std::expected<RealSongReport, std::string> validateRealSong(const AudioBuffer& original, const AudioBuffer& restored, const budget::Basis* basis = nullptr,
                                                            const dna::Settings& checks = {});

// What the check found that the listener should know, in plain words; empty when there is nothing. warningReason() is the same without the
// times (the simple screen shows those as buttons). timesText: "0:41, 1:07 and 5 more".
std::string warningText(const RealSongReport& r);
std::string warningReason(const RealSongReport& r);
std::vector<Spot> spotsBySecond(const std::vector<Spot>& spots); // one per second on the clock: what the times on the screen stand for
std::string clockText(double sec);                               // 1:07
std::string toPlainText(const RealSongReport& r);
std::string toJson(const RealSongReport& r);

} // namespace cw::validation
