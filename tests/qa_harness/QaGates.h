#pragma once
// HEM QA harness: the engine-agnostic gates. Each runs every check on one adapter and records the results.
//
//   G0  metering self-check: the harness's own meters against known answers (EBU / ITU reference tones, true-peak
//       inter-sample peak, correlation +1 / 0 / -1), so a wrong meter cannot pass a wrong engine
//   G2  real work and transparency: bypass and 0 % bit-identical; 0 -> 25 -> 50 -> 75 -> 100 % monotonic, finite,
//       no dry/wet phase cancellation; loudness-matched defect reduction at 100 % (no credit for a gain drop), no
//       top-end dulling against the clean original, output aligned with the input, true peak not raised; on the clean
//       bed a null / Bark-band transparency check (finishes: loudness and tonal balance); measurement signals
//       (sweep, 997 Hz THD+N, 19+20 kHz IMD) reported
//   G3  sample rates 44.1 / 48 / 88.2 / 96 kHz; odd / prime / tiny lengths or block sizes (1, 13, 127, 512, 4096,
//       variable); re-prepare in the middle of a stream; reset() gives bit-identical repeats
//   G4  heap allocations in the real-time callback (0 allowed); subnormal / 1e-30 input costs < 1.5x normal audio;
//       NaN / Inf / +100 dBFS input gives finite output and the engine recovers
//   G6  threads: separate instances on separate threads give the single-thread answer; parameter changes from another
//       thread while processing runs (run under ThreadSanitizer in CI)
#include "tests/qa_harness/IEngineTestAdapter.h"
#include "tests/qa_harness/QaReport.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace qa {

using AdapterFactory = std::function<std::unique_ptr<IEngineTestAdapter>()>;

struct GateOptions {
    bool timingGates = true;   // false in sanitizer builds (instrumentation distorts timing): the ratio is still reported
    double cleanSeconds = 8.0; // length of the clean bed
    std::filesystem::path dumpDir; // non-empty: write signals + C++ measurements for the Python cross-check
};

void gate0MeterSelfCheck(Report& r);
void gate2RealWork(const AdapterFactory& make, Report& r, const GateOptions& o);
void gate3Invariance(const AdapterFactory& make, Report& r, const GateOptions& o);
void gate4RealtimeSafety(const AdapterFactory& make, Report& r, const GateOptions& o);
void gate6Threads(const AdapterFactory& make, Report& r, const GateOptions& o);

// Runs the adapter the way its processing model says (offline: process(); realtime: load() then processBlock() in
// blocks following `blocks`, cycling).
std::expected<void, std::string> runAdapter(IEngineTestAdapter& a, const Signal& in, Signal& out, const std::vector<int>& blocks = {512});

// Signals and the C++ measurements of them, for reference_python/verify_reference.py (QA section).
class CrossCheckDump {
public:
    explicit CrossCheckDump(std::filesystem::path dir);
    // Writes `s` (planar float32 little-endian) and records the listed measurements, computed here in C++.
    // ref: the name of an earlier signal to compare against (SDR, null, Bark error), or empty.
    void add(const std::string& name, const Signal& s, const std::string& ref = {}, double thdnHz = 0.0);
    bool finish() const; // writes manifest.json
    bool enabled() const { return !dir_.empty(); }

private:
    std::filesystem::path dir_;
    std::map<std::string, Signal> kept_;
    std::vector<std::string> entries_;
};
CrossCheckDump& crossCheck(); // process-wide instance (set up by main)
void setCrossCheckDir(const std::filesystem::path& dir);

} // namespace qa
