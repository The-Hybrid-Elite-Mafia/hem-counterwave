#pragma once
// HEM CounterWave competitive algorithm laboratory (spec Section 08, Phase N).
//
// Competing, independently implemented algorithms for the same restoration problem are run on
// the controlled ground-truth laboratory (core/lab) where the clean answer is known, and scored
// on the Section 08 criteria that can be measured without listeners:
//   reconstruction accuracy, musical preservation (damage done when a detection was a false
//   alarm), false positives, numerical stability (failures, non-finite output), failure severity
//   (repairs that end up worse than leaving the defect), CPU time and peak heap memory.
// Subjective quality is NOT measured here (needs listening tests, Phase W) and is reported as such.
//
// Verdict rule ("prefer the simplest algorithm that meets the objectives"): a contender qualifies
// when it meets every written objective; the simplest qualifying contender wins. When nobody
// qualifies the laboratory abstains and the current default stays.
#include "core/lab/DegradationLab.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace cw::compete {

// Facts about the machine and build, recorded with every run (spec Section 34).
struct RunInfo {
    std::string gitCommit, buildType, compiler, os, cpu, simd, command, startedUtc;
    std::uint64_t ramBytes = 0;
    unsigned hardwareThreads = 0;
};
RunInfo collectRunInfo(const std::string& command);

// Optional heap measurement hook (the CLI installs a counting allocator; tests leave it empty
// and the reports then say "not measured").
struct MemoryProbe {
    std::function<void()> resetPeak;
    std::function<std::uint64_t()> peakBytes; // peak extra bytes since the last reset
    bool active() const { return resetPeak && peakBytes; }
};

struct LabConfig {
    std::vector<double> sampleRates{44100.0, 48000.0, 96000.0};
    std::vector<lab::Material> materials{lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats,
                                         lab::Material::Mix};
    std::vector<double> gapMs{0.1, 0.33, 1.0, 2.0}; // spec detection range 0.02-5 ms
    int trialsPerCell = 40;
    double secondsPerMaterial = 6.0;
    std::uint64_t seed = 2026;
    double contextMs = 12.0;
    std::size_t arOrder = 32;
    MemoryProbe memory;
    std::function<void(const std::string&)> progress;
};
LabConfig quickConfig(); // small sizes for tests and smoke runs

// ---------------------------------------------------------------- contest 1: gap reconstruction
struct GapTrial {
    double sampleRate = 0.0;
    std::string material;
    std::size_t gapSamples = 0;
    double gapMs = 0.0;
    int trial = 0;
    std::size_t start = 0;
    std::string contender;
    bool ok = false;
    bool finite = true;
    double cleanEnergy = 0.0, errorEnergy = 0.0, errorBeforeEnergy = 0.0; // inside the gap, for pooled figures
    double snrDb = 0.0;            // clean vs repaired, inside the gap (higher = better)
    double improvementDb = 0.0;    // error before repair / error after repair (positive = better than leaving the click)
    double falseAlarmDamageDb = 0.0; // gap was CLEAN: change made re signal energy (-400 = untouched)
    bool abstainedOnClick = false;
    bool abstainedOnClean = false;
    double micros = 0.0;
    std::uint64_t peakBytes = 0;
    std::string chosen;            // referee only: which method it picked for the corrupted gap
};

struct ContenderSummary {
    std::string id, name;
    int simplicity = 0;          // lower = simpler
    bool eligible = true;        // baselines are scored but can never be adopted
    std::string note;
    std::size_t trials = 0, failures = 0, nonFinite = 0, worseThanLeaving = 0;
    double medianSnrDb = 0.0, pooledSnrDb = 0.0, p5SnrDb = 0.0;
    double medianImprovementDb = 0.0, pooledImprovementDb = 0.0;
    double worstImprovementDb = 0.0; // failure severity
    double medianFalseAlarmDamageDb = 0.0, p95FalseAlarmDamageDb = 0.0;
    double abstainOnClickRate = 0.0, abstainOnCleanRate = 0.0;
    double meanMicros = 0.0, maxMicros = 0.0;
    std::uint64_t peakBytes = 0;
    bool memoryMeasured = false;
    bool qualified = false;
    std::vector<std::string> failedObjectives;
};

struct CellWinner {
    double sampleRate = 0.0;
    std::string material;
    std::size_t gapSamples = 0;
    double gapMs = 0.0;
    std::string bestId;     // highest pooled SNR among eligible contenders
    double bestPooledSnrDb = 0.0;
    std::string simplestId; // simplest eligible contender within 1 dB of the best
    double simplestPooledSnrDb = 0.0;
};

struct Verdict {
    std::string winnerId;  // empty = abstain
    std::string text;      // plain English
    std::vector<std::string> objectives;
};

struct GapContestResult {
    std::vector<GapTrial> trials;
    std::vector<ContenderSummary> contenders;
    std::vector<CellWinner> cells;
    Verdict verdict;
};

GapContestResult runGapContest(const LabConfig& cfg);

// ---------------------------------------------------------------- contest 2: click detection
struct DetectRow {
    double sampleRate = 0.0;
    std::string material;
    std::string contender;
    std::size_t injected = 0, detected = 0, fullyCovered = 0, falseAlarmsOnCorrupted = 0, falseAlarmsOnClean = 0;
    double seconds = 0.0;          // audio duration scored (per channel, both channels counted)
    double millisPerAudioSecond = 0.0;
    std::uint64_t peakBytes = 0;
};

struct DetectSummary {
    std::string id, name;
    int simplicity = 0;
    std::size_t injected = 0, detected = 0, fullyCovered = 0, falseAlarmsOnCorrupted = 0, falseAlarmsOnClean = 0;
    double recall = 0.0, coverage = 0.0, falseAlarmsPerMinuteClean = 0.0, falseAlarmsPerMinuteCorrupted = 0.0;
    double millisPerAudioSecond = 0.0;
    std::uint64_t peakBytes = 0;
    bool memoryMeasured = false;
    bool qualified = false;
    std::vector<std::string> failedObjectives;
};

struct DetectContestResult {
    std::vector<DetectRow> rows;
    std::vector<DetectSummary> contenders;
    Verdict verdict;
};

DetectContestResult runDetectContest(const LabConfig& cfg);

// ---------------------------------------------------------------- reports (generated from the raw results only)
std::string gapTrialsCsv(const GapContestResult& r);
std::string gapCellsCsv(const GapContestResult& r);
std::string detectCsv(const DetectContestResult& r);
std::string toJson(const RunInfo& info, const LabConfig& cfg, const GapContestResult& gap, const DetectContestResult& det);
std::string toMarkdown(const RunInfo& info, const LabConfig& cfg, const GapContestResult& gap, const DetectContestResult& det);

} // namespace cw::compete
