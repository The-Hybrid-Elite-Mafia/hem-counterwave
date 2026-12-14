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

#include <expected>
#include <string>
#include <vector>

namespace cw::validation {

struct DetectorDelta {
    std::string engine, kind;          // engine id and the repairable event kind it counts
    std::size_t before = 0, after = 0; // events in the original / restored file
    double meanConfidenceBefore = 0.0, meanConfidenceAfter = 0.0;
    double lowConfidenceShareBefore = 0.0; // share of events with confidence < 0.5 (uncertain findings)
};

struct RealSongReport {
    double seconds = 0.0, sampleRate = 0.0;
    int channels = 0;
    std::vector<DetectorDelta> detectors;
    bool dnaPass = true;
    std::size_t dnaApplicable = 0, dnaPassed = 0;
    std::string dnaWorst;
    bool budgetPass = true;
    std::size_t budgetItems = 0, budgetOver = 0;
    std::string budgetWorst;
    double removedDbReSong = 0.0;   // energy of (original - restored) relative to the original
    double loudnessChangeLu = 0.0, truePeakChangeDb = 0.0, spectralDistanceDb = 0.0;
    std::size_t nonFinite = 0;
    std::vector<std::string> findings; // plain-English conclusions drawn only from the numbers above
};

std::expected<RealSongReport, std::string> validateRealSong(const AudioBuffer& original, const AudioBuffer& restored);
std::string toPlainText(const RealSongReport& r);
std::string toJson(const RealSongReport& r);

} // namespace cw::validation
