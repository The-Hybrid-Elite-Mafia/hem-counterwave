#pragma once
// HEM CounterWave — Phase L: stem session.
//
// Loads a whole song as separated stems (built for 12-13, accepts up to kMaxStems) and runs the Continuum auto-chain
// across them:
//   1. silent-stem check: a stem whose peak is below the silence threshold passes through bit-exact and is left out
//      of the bleed estimate (Suno splits often contain empty Brass / Woodwinds stems)
//   2. stage 1, stem bleed, in place across the active stems (single-precision magnitudes, one channel at a time)
//   3. stages 2-5 on each active stem, several stems side by side; how many is set by a RAM budget
//   4. each cleaned stem is handed to the caller's sink the moment it is done and then freed
//   5. recombine check: the cleaned stems are compared with the original stem sum and, when supplied, the original full
//      mix (a single least-squares gain matches the stem sum to the mix level). Separated stems (Suno's included) do not
//      add back up to the mix exactly, so the rebuilt mix is mix-preserving: the original mix minus what cleaning took
//      out of the stems.
// Mastering stays bypassed: no limiter, no loudness change. The rebuilt mix keeps floating-point headroom and its
// peak is reported.

#include "core/audio/AudioBuffer.h"
#include "engines/clean/AutoChain.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cw::stems {

inline constexpr std::size_t kMaxStems = 16;

struct StemInput {
    std::string label; // "Vocals", "Backing Vocals", ...
    AudioBuffer audio;
};

// "Fingertips (Backing Vocals).wav" -> "Backing Vocals" (Suno's naming); otherwise the file stem with '_' as spaces.
std::string labelFromFilename(const std::string& path);

// One song's stems in a folder. Every .wav in the folder (not sub-folders), sorted by name. The full mix is
// `mixOverride` when given, else a file whose name starts with MIX, else "Song.wav" when at least two stems are named
// "Song (Label).wav". Fails when fewer than 2 or more than kMaxStems stems are found.
struct StemFolder {
    std::vector<std::filesystem::path> stems;
    std::filesystem::path mix; // empty = none
};
std::expected<StemFolder, std::string> scanStemFolder(const std::filesystem::path& folder, const std::filesystem::path& mixOverride = {});

// Installed RAM in bytes (Windows: GlobalMemoryStatusEx, POSIX: sysconf). 0 if unknown.
std::uint64_t physicalMemoryBytes();

struct MemoryPlan {
    std::uint64_t physicalBytes = 0;
    std::uint64_t budgetBytes = 0;
    std::uint64_t inputBytes = 0;     // all stems in memory (double precision)
    std::uint64_t sumsBytes = 0;      // original stem sum, cleaned sum, and the mix when given
    std::uint64_t bleedBytes = 0;     // stage 1 working set (one channel)
    std::uint64_t perWorkerBytes = 0; // stages 2-5 on one stem
    std::uint64_t peakBytes = 0;      // estimated peak with the chosen worker count
    int workers = 1;
    bool fits = true;                 // peak with one worker is within 80% of installed RAM
    std::string note;
};
// Measured: stages 2-5 peak at about 144 bytes per channel-sample (Fingertips vocals, 232.8 s stereo 48 kHz: 3.2 GB);
// the plan uses 150.
inline constexpr double kCleanupBytesPerChannelSample = 150.0;
MemoryPlan planMemory(std::size_t stems, std::size_t activeStems, std::size_t frames, int channels, double sampleRate, bool mixGiven,
                      std::uint64_t physicalBytes, double budgetFraction, int maxWorkers);

struct StemStatus {
    std::string label;
    double peakDbfs = -400.0;
    double rmsDbfs = -400.0;
    bool silent = false;
    double bleedRemovedReStemDb = -400.0;   // energy taken out by stage 1, relative to the stem
    double cleanupRemovedReStemDb = -400.0; // energy taken out by stages 2-5, relative to the stem
    std::vector<std::pair<std::string, double>> bleedFromDb; // estimated bleed from each other active stem (label, dB)
    bool aiRebuilt = false;                 // AI Rebuild replaced this stem's output
    double aiChangedReStemDb = -400.0;      // what the AI changed, relative to the stem
};

struct RecombineReport {
    bool mixGiven = false;
    double stemSumRmsDbfs = -400.0;
    double mixRmsDbfs = -400.0;
    double fittedGainDb = 0.0;          // least-squares gain that best matches the original stem sum to the mix
    double sumVsMixResidualDb = -400.0; // mix - gain * stem sum, relative to the mix (how well the stems rebuild it)
    double cleanedVsSumDb = -400.0;     // cleaned sum - original sum, relative to the original sum (what cleaning changed)
    double rebuiltPeakDbfs = -400.0;    // peak of the rebuilt mix
    bool rebuiltAboveFullScale = false;
};

struct SessionOptions {
    double silentPeakDbfs = -60.0; // a stem whose peak is below this passes through untouched
    double budgetFraction = 0.5;   // share of installed RAM the session may plan for
    std::uint64_t ramBytesOverride = 0; // pretend this much RAM is installed (0 = ask the system)
    int maxWorkers = 0;            // 0 = half the hardware threads, at least 1
    // Optional AI Rebuild (generative; unset = off, the default). Called before stage 1, one stem at a time, for every
    // non-silent stem, with the original stem. Returning audio replaces that stem's cleaned output (the DSP chain is not
    // run on it) and it goes into the rebuilt mix like any other cleaning change; returning nullopt leaves the stem to
    // the normal chain. The stem's original audio still serves as the bleed reference for the other stems.
    std::function<std::expected<std::optional<AudioBuffer>, std::string>(std::size_t index, const std::string& label, const AudioBuffer& stem)> aiRebuild;
    // Optional Musical DNA guard (Phase P; unset = off, the default). Called from the worker for every stem the DSP chain
    // cleaned (not for silent or AI-rebuilt stems), with the stem as it entered stages 2-5 and the chain's output. Returns
    // the audio to keep (the output, a protected / backed-off version, or the input itself) and may add notes to the report.
    // Called concurrently for different stems: it must be thread-safe.
    std::function<std::expected<AudioBuffer, std::string>(std::size_t index, const std::string& label, const AudioBuffer& in, AudioBuffer cleaned,
                                                          clean::ChainReport& report)> guard;
};

struct SessionResult {
    std::vector<StemStatus> stems;
    std::vector<clean::ChainReport> reports;
    RecombineReport recombine;
    MemoryPlan memory;
    int workersUsed = 1;
    double seconds = 0.0;
};

// Called once per stem, in completion order, never concurrently. `cleaned` is freed after the call returns.
using StemSink = std::function<void(std::size_t index, const AudioBuffer& cleaned, const clean::ChainReport& report)>;

// The stems are modified in place (stage 1) to avoid a second copy of a 13-stem song. `mix` may be null.
// `rebuiltMix` (may be null): with a mix, mix - gain * (original stem sum - cleaned stem sum) (mix-preserving: separation
// leftovers stay, only what cleaning removed goes); without one, the cleaned stem sum.
// `stemSum` (may be null): the cleaned stems summed, scaled by the fitted gain when a mix is given.
std::expected<SessionResult, std::string> runStemSession(std::vector<StemInput>& stems, const AudioBuffer* mix, const clean::ChainSettings& s,
                                                         const SessionOptions& o, const StemSink& sink, AudioBuffer* rebuiltMix,
                                                         AudioBuffer* stemSum = nullptr);

std::string toPlainText(const SessionResult& r);
std::string toJson(const SessionResult& r);

} // namespace cw::stems
