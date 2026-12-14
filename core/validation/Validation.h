#pragma once
// HEM independent validation framework (spec Sections 15, 18, 33, 34, 37).
//
// Everything here is measured from the audio alone, with implementations of its own (own pitch tracker, onset finder,
// LPC envelope, loudness and true-peak meters): no restoration engine code is called to judge a restoration engine.
// The numbers are cross-checked against NumPy/SciPy re-implementations in reference_python/verify_reference.py.
//
// Heuristic confidence scores reported by engines are never treated as calibrated probabilities here.
#include "core/audio/AudioBuffer.h"

#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cw::validation {

// ---------------------------------------------------------------- reference metrics (clean reference available)

double mse(const AudioBuffer& ref, const AudioBuffer& test);
// 10 log10(|ref|^2 / |ref - test|^2) over all channels. Plain energy ratio (no distortion filter allowed), so it is
// both the "SNR" and the "SDR" of this framework. +400 when identical.
double sdrDb(const AudioBuffer& ref, const AudioBuffer& test);
// Scale-invariant SDR (Le Roux et al. 2019), per channel then averaged over channels.
double siSdrDb(const AudioBuffer& ref, const AudioBuffer& test);
// SDR restricted to sample regions [start, start + length) on one channel each.
struct Region {
    int channel = 0;
    std::size_t start = 0, length = 0;
};
double regionSdrDb(const AudioBuffer& ref, const AudioBuffer& test, const std::vector<Region>& regions);
// Log-spectral distance (dB): per frame RMS over bins of the dB difference (floor 100 dB under the frame peak of the
// reference), mean over frames that hold signal. STFT 2048 / hop 512, periodic Hann.
double logSpectralDistanceDb(const AudioBuffer& ref, const AudioBuffer& test);
// Spectral convergence: || |S| - |T| ||_F / || |S| ||_F.
double spectralConvergence(const AudioBuffer& ref, const AudioBuffer& test);

// Pitch (normalised autocorrelation, 40 ms frames, 10 ms hop, 60-1000 Hz; voiced when the peak is above 0.6) on the
// channel mean. Returns f0 per frame (0 = unvoiced).
std::vector<double> pitchTrack(const AudioBuffer& x);
struct PitchDeviation {
    std::size_t frames = 0;   // frames voiced in both
    double medianCents = 0.0, p95Cents = 0.0;
    double voicingLoss = 0.0; // share of the reference's voiced frames that are unvoiced in the test
};
PitchDeviation pitchDeviation(const AudioBuffer& ref, const AudioBuffer& test);
// Harmonic trajectory deviation: amplitudes of harmonics 1-8 along the reference pitch track, dB RMS difference
// (harmonics within 60 dB of the frame's strongest one).
double harmonicTrajectoryDeviationDb(const AudioBuffer& ref, const AudioBuffer& test, std::size_t* framesUsed = nullptr);
// Formant deviation: LPC (order 2 + fs/1000, at most 24) envelopes on voiced frames, 64 log-spaced points 200 Hz -
// 5 kHz, gain-free dB RMS difference. Returns NaN when fewer than 10 voiced frames (not measurable).
double formantDeviationDb(const AudioBuffer& ref, const AudioBuffer& test);
// Onsets: 1 ms energy envelope of the first difference (high-frequency emphasis); rise over 3 ms, local maxima above
// 4x the median rise and within 30 dB of the largest. Returns onset times in samples.
std::vector<std::size_t> onsets(const AudioBuffer& x);
struct TransientTiming {
    std::size_t refOnsets = 0, matched = 0, extra = 0;
    double meanAbsOffsetMs = 0.0, maxAbsOffsetMs = 0.0;
    double missedShare = 0.0;
};
TransientTiming transientTiming(const AudioBuffer& ref, const AudioBuffer& test, double toleranceMs = 20.0);
// Stereo coherence deviation: largest |change| of the inter-channel correlation, broadband and in 4 band groups
// (< 250 Hz, 250 Hz - 2 kHz, 2 - 8 kHz, > 8 kHz). 0 for mono.
double stereoCoherenceDeviation(const AudioBuffer& ref, const AudioBuffer& test);
// ITU-R BS.1770-4 integrated loudness (own implementation) and true peak (4x oversampling, 48-tap windowed-sinc
// polyphase interpolator), dBTP.
double loudnessLufs(const AudioBuffer& x);
double truePeakDbtp(const AudioBuffer& x);

// ---------------------------------------------------------------- detection scoring

struct DetectionScore {
    std::size_t truths = 0, detections = 0;
    std::size_t truePositives = 0;  // detections that touch a true defect (same channel, within the tolerance)
    std::size_t found = 0;          // true defects touched by at least one detection
    double precision = 1.0, recall = 1.0, f1 = 1.0;
};
DetectionScore scoreDetections(const std::vector<Region>& truth, const std::vector<Region>& detected, std::size_t toleranceSamples);
// Frequency-line detection (hum / steady tones): a line is found when a detection is within 'tolHz'.
DetectionScore scoreLines(const std::vector<double>& truthHz, const std::vector<double>& detectedHz, double tolHz);

// Changes made outside the true defect regions (expanded by 'guard' samples): share of those samples changed, and
// the energy of those changes re the clean signal (dB).
struct OutsideChange {
    double sampleShare = 0.0;
    double energyDbReClean = -400.0;
    std::size_t samples = 0;
};
OutsideChange changesOutside(const AudioBuffer& clean, const AudioBuffer& corrupted, const AudioBuffer& restored,
                             const std::vector<Region>& truth, std::size_t guard);
// 10 log10(|restored - corrupted|^2 / |corrupted|^2).
double correctionEnergyDb(const AudioBuffer& corrupted, const AudioBuffer& restored);
std::size_t nonFiniteSamples(const AudioBuffer& x);

// ---------------------------------------------------------------- statistics

struct Summary {
    std::size_t n = 0;
    double mean = 0.0, median = 0.0, sd = 0.0, min = 0.0, max = 0.0;
    double ciLow = 0.0, ciHigh = 0.0; // 95% percentile bootstrap CI of the mean (2000 resamples, fixed seed)
};
Summary summarize(const std::vector<double>& v, std::uint64_t seed = 12345);
// Paired comparison of b vs a (b - a): Wilcoxon signed-rank (normal approximation, tie and zero corrections),
// two-sided p; exact two-sided sign test p.
struct Paired {
    std::size_t n = 0, positive = 0, negative = 0, zero = 0;
    Summary diff;
    double wilcoxonP = 1.0, signP = 1.0;
};
Paired pairedCompare(const std::vector<double>& a, const std::vector<double>& b, std::uint64_t seed = 12345);

// ---------------------------------------------------------------- acceptance gates (Section 18)

struct Criterion {
    std::string module, metric; // metric = a column of the trial table
    std::string aggregate;      // mean | median | worst_min | worst_max | ci_low | ci_high
    std::string op;             // >= or <=
    double threshold = 0.0;
    std::string kind;           // accuracy | detection | preservation | performance
    std::string rationale;
};
struct CriteriaSet {
    std::string version;
    std::vector<Criterion> criteria;
};
std::expected<CriteriaSet, std::string> parseCriteria(const std::string& json);
std::string toJson(const CriteriaSet& c);           // canonical form (what the hash is taken over)
std::string criteriaHash(const CriteriaSet& c);     // SHA-256 hex of the canonical JSON

} // namespace cw::validation
