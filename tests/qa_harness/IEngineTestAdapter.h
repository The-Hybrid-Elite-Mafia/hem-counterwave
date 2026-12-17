#pragma once
// HEM QA harness: the one interface every engine under test is wrapped in. Engine-agnostic.
//
// To put a new engine (another app's DSP, a plugin's processor) through the harness, write one adapter: say how to
// prepare it, switch it off, set its strength, run it, and how to plant the defect it is meant to repair. The gates
// do everything else. See tests/qa_harness/README.md.
//
// Two processing models:
//   Offline   the engine sees the whole signal at once (a restoration engine that analyses a song, then repairs it).
//             process() gets the whole signal. Block-size gates feed it odd / prime / tiny signal lengths instead.
//   Realtime  the engine runs in an audio callback. process() is never called by the gates; they call processBlock()
//             with odd / prime / variable block sizes, count heap allocations inside it and race it against
//             parameter changes from another thread.
#include "tests/qa_harness/QaSignal.h"

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <vector>

namespace qa {

enum class ProcessingModel { Offline, Realtime };

struct AdapterInfo {
    std::string id;                // short id, e.g. "declick"
    std::string sourceDir;         // engine source folder (relative to the repository), for the zero-unsupported policy
    std::string description;       // one line: what the engine does
    ProcessingModel model = ProcessingModel::Offline;
    bool strengthOnOff = false;    // only 0 and 1 are meaningful (an on/off fix)
    bool linearMix = false;        // y(s) = x + s (y(1) - x) exactly (a dry/wet blend)
    bool changesCleanByDesign = false; // a finish (compressor, EQ): the clean-null gate checks loudness and tonal
                                       // balance instead of a null
    bool generative = false;       // synthesises content (judged on the defect, not on a null)
    bool repairs = true;           // false: a transport / metering path with no defect to repair (Gate 2 artifact
                                   // check reports n/a; every other gate still applies)
    std::string pipelineNote;      // non-empty when the adapter can only test part of the engine (said in the report)
    double minReductionDb = 1.0;   // Gate 2: the loudness-matched defect must drop by at least this much
    double cleanNullMaxDb = -40.0; // Gate 2: change on the clean bed, dB re the bed (non-finishes)
    double cleanBarkMaxDb = 0.5;   // Gate 2: largest Bark-band level change on the clean bed (dB)
    double rateMinReductionDb = 0.0; // Gate 3: the defect must still drop by more than this at every sample rate
    std::vector<double> sampleRates{44100.0, 48000.0, 88200.0, 96000.0};
};

// A defect planted into a known clean original.
struct ArtifactCase {
    std::string name;   // "60 Hz hum + harmonics at -25 dB"
    Signal clean, dirty;
    // How bad the defect is in y (lower = better, dB or dB-like). Empty = error energy against `clean`.
    std::function<double(const Signal& y)> defectDb;
    std::string defectUnit = "dB error vs clean";
};

struct Reduction {
    double beforeDb = 0.0, afterDb = 0.0; // defect in the input and in the (loudness-matched) output
    double matchGainDb = 0.0;             // gain applied to the output to match the clean original's loudness
    double deltaDb() const { return beforeDb - afterDb; }
};

class IEngineTestAdapter {
public:
    virtual ~IEngineTestAdapter() = default;
    virtual const AdapterInfo& info() const = 0;

    // (Re)configure for a sample rate / channel count / largest block. Allowed in the middle of a stream.
    virtual std::expected<void, std::string> prepare(double sampleRate, int channels, int maxBlock) = 0;
    // Back to the state right after prepare(): no memory of earlier audio.
    virtual void reset() = 0;
    virtual void setStrength(float strength01) = 0;
    virtual void setBypass(bool bypassed) = 0;

    // Offline model: the whole signal. (Realtime adapters may implement it by calling processBlock in 512 blocks.)
    virtual std::expected<void, std::string> process(const Signal& in, Signal& out) = 0;
    // Realtime model only: in-place on `frames` frames of planar float. Must not allocate, lock or throw.
    virtual void processBlock(float* const* /*io*/, int /*channels*/, int /*frames*/) noexcept {}
    // Realtime model only: called before a block run with the whole input (non-real-time: may allocate), so a path
    // that plays from its own memory (a player) can take it.
    virtual std::expected<void, std::string> load(const Signal& /*in*/) { return {}; }

    // Plant this engine's defect into a clean original at `sampleRate`.
    virtual ArtifactCase generateArtifactInput(double sampleRate, std::uint64_t seed) const = 0;
    // A clean signal this engine must leave alone (default: the shared multi-stem music bed).
    virtual Signal cleanInput(double sampleRate, double seconds) const;
    // Defect before / after, with the output first matched to the clean original's integrated loudness, so a
    // reduction that comes from a gain drop does not count.
    virtual Reduction verifyArtifactReduction(const ArtifactCase& c, const Signal& out) const;

    // Gate 6: a parameter / power change made from another thread while processing runs (index = iteration).
    // Return false when the engine is not meant to be changed while it runs (the gate then checks that separate
    // instances can run on separate threads at the same time instead).
    virtual bool mutateFromOtherThread(int /*iteration*/) { return false; }

    // Optional one-line account of the last run (events found / approved, stages, back-off), shown in the report.
    virtual std::string lastRunNote() const { return {}; }
};

} // namespace qa
