#pragma once
// HEM CounterWave full-song benchmark (spec Sections 34 and 35 phase V).
//
// Runs the finished restoration paths on WHOLE songs and records only measured numbers:
//   * lab songs: full-length laboratory mixes with a known clean original. "damaged" = clicks + mains hum family +
//     steady hiss + digital haze over the middle third; "clean" = the same music with nothing injected (everything a
//     method changes there is a false repair). Scored against the clean original (SDR, change, outside-defect change).
//   * real songs: the user's own files (no clean reference). Scored by the real-song validation (detector counts before
//     and after, Musical DNA, correction budget, loudness / true-peak change, spectral distance).
// Methods: Gentle Clean, Deep Clean, HEM Continuum (every proposed repair approved, default settings).
// Every row records processing time, real-time factor and peak heap (when a memory probe is installed); the run
// records commit, build, compiler, OS, CPU, RAM, fixture SHA-256s and seeds. Raw rows go to CSV and JSON; the
// markdown report is generated from those rows only.
#include "core/audio/AudioBuffer.h"
#include "core/competition/Competition.h"
#include "core/lab/DegradationLab.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace cw::bench {

inline constexpr const char* kMethods[] = {"gentle", "deep", "continuum"};

struct RealSong {
    std::string name, path;
    AudioBuffer audio; // already decoded
};

struct Config {
    double labSeconds = 180.0;                 // full-song length
    double labSampleRate = 48000.0;
    std::vector<std::uint64_t> labSeeds{201, 202};
    bool labClean = true;                      // also run the clean (no defect) lab song per seed
    std::vector<std::string> methods{"gentle", "deep", "continuum"};
    std::vector<RealSong> realSongs;
    compete::MemoryProbe memory;
    std::function<void(const std::string&)> progress;
    static Config quick();                     // 8 s, one seed: tests and CI smoke runs
};

struct Fixture {
    std::string set, name, sha256; // set: lab | real
    double seconds = 0.0, sampleRate = 0.0;
    int channels = 0;
    std::uint64_t seed = 0;        // lab only
    std::string source;            // how it was made / where it came from
};

struct Row {
    std::string set, fixture, method;
    double audioSeconds = 0.0, processSeconds = 0.0, realtimeFactor = 0.0; // audio seconds per processing second
    double peakHeapMb = -1.0;                                              // -1 = not measured
    std::map<std::string, double> m;                                       // metric columns (NaN = not applicable)
    std::string note;
    bool ok = true;
};
extern const std::vector<std::string> kRowMetrics;

struct Result {
    compete::RunInfo info;
    Config config;
    std::vector<Fixture> fixtures;
    std::vector<Row> rows;
    double seconds = 0.0;
};

// The damaged lab song (and its clean original) for a seed, exactly as the benchmark makes it.
struct LabSong {
    AudioBuffer clean, damaged;
    std::vector<lab::InjectedDefect> clicks; // exact injected click regions (channel, start, length)
};
LabSong makeLabSong(double seconds, double sampleRate, std::uint64_t seed);

Result run(const Config& cfg, const compete::RunInfo& info);

std::string rowsCsv(const std::vector<Row>& rows);
std::string toJson(const Result& r);
std::string toMarkdown(const Result& r);

} // namespace cw::bench
