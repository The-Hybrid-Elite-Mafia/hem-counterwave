#pragma once
// Controlled ground-truth degradation laboratory (spec Phase D).
//
// Generates deterministic, legally unencumbered clean test material (synthesised
// here, no third-party recordings) and injects KNOWN defects, so every restoration
// can be scored against the exact clean reference.
#include "core/audio/AudioBuffer.h"

#include <cstdint>
#include <string>
#include <vector>

namespace cw::lab {

struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) : s(seed) {}
    std::uint64_t next();
    double uniform();            // [0,1)
    double uniform(double a, double b) { return a + (b - a) * uniform(); }
    double gaussian();
};

enum class Material {
    HarmonicVoice,  // vowel-like harmonic tone with vibrato and slow amplitude envelope
    PluckedString,  // Karplus–Strong plucks: sharp, legitimate transients (adversarial)
    HiHats,         // band-limited noise bursts with fast attacks (adversarial)
    Mix             // all of the above summed
};
const char* toString(Material m) noexcept;

// Mono clean signal, peak around -6 dBFS.
std::vector<double> makeClean(Material m, double sampleRate, double seconds, std::uint64_t seed);
AudioBuffer makeCleanStereo(Material m, double sampleRate, double seconds, std::uint64_t seed);

struct InjectedDefect {
    int channel = 0;
    std::size_t start = 0;
    std::size_t length = 0;
    std::string shape;
};

struct ClickSpec {
    double clicksPerSecond = 4.0;
    std::size_t minLength = 1;
    std::size_t maxLength = 24;
    double minAmplitude = 0.05; // absolute (full scale = 1.0)
    double maxAmplitude = 0.6;
};

// Adds clicks in place. Returns the exact list of corrupted regions.
std::vector<InjectedDefect> injectClicks(AudioBuffer& audio, const ClickSpec& spec, std::uint64_t seed);

} // namespace cw::lab

#include "core/audio/AudioBuffer.h"
namespace cw::lab {

// Per-defect outcome of a detection + repair run scored against the clean reference.
struct DefectOutcome {
    InjectedDefect defect;
    double peakAmplitude = 0.0;
    bool detected = false;      // overlapped by any reported "click" event
    bool fullyCovered = false;  // every corrupted sample was inside a repaired event
    double errorBefore = 0.0;   // sum of squared error vs clean over defect +-32 samples
    double errorAfter = 0.0;
};

struct BenchmarkSummary {
    std::string material;
    std::size_t injected = 0, detected = 0, fullyCovered = 0, falseAlarmEvents = 0, worsened = 0;
    std::size_t materiallyWorsened = 0;      // repairs that raised the error around a defect by more than 3 dB
    double totalErrorReductionDb = 0.0;      // over all injected defects
    double medianDetectedReductionDb = 0.0;  // over detected defects only
    std::size_t samplesChangedOutsideDefects = 0;
    double changeOutsideDefectsDb = -400.0;  // energy of changes made outside true defects, dB re clean signal energy
    std::vector<DefectOutcome> outcomes;
};

// Scores a restored buffer against clean/corrupted references and the detection list.
BenchmarkSummary scoreRestoration(const std::string& material, const AudioBuffer& clean, const AudioBuffer& corrupted,
                                  const AudioBuffer& restored, const std::vector<InjectedDefect>& truth,
                                  const std::vector<std::pair<int, std::pair<std::size_t, std::size_t>>>& detectedEvents);

} // namespace cw::lab
