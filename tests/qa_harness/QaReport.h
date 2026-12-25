#pragma once
// HEM QA harness: results of every check, the per-engine summary, and the qa_report.json / qa_report.md writers.
// Engine-agnostic.
#include <cmath>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace qa {

struct Check {
    std::string gate;     // "G2"
    std::string subject;  // adapter id or "harness"
    std::string name;     // "bypass bit-identical"
    bool pass = true;
    bool informational = false; // measured and reported, not a pass/fail gate
    double value = NAN;
    double limit = NAN;
    std::string unit;
    std::string note;
    bool notBuilt = false;      // the thing does not exist: shown as NOT BUILT, never counted as a pass or a failure
    bool off = false;           // built, but switched off in this version: shown as OFF, never counted as a pass or a failure
    bool counted() const noexcept { return !informational && !notBuilt && !off; }
};

// A row for something the owner switched off: shown, never counted.
inline Check offRow(std::string gate, std::string subject, std::string name, std::string why) {
    Check c;
    c.gate = std::move(gate);
    c.subject = std::move(subject);
    c.name = std::move(name);
    c.note = std::move(why);
    c.pass = false;
    c.off = true;
    return c;
}

// One row of the per-engine table (NaN = not measured / not applicable).
struct EngineRow {
    std::string id, description, model, pipelineNote;
    double artifactDeltaDb = NAN;    // loudness-matched defect reduction at 100 %, 48 kHz
    std::string defectUnit;
    double cleanNullDb = NAN;        // change on the clean bed, dB re the bed
    double cleanBarkDb = NAN;        // largest Bark-band change on the clean bed
    double maxTruePeakDbtp = NAN;    // output true peak, artifact case at 100 %
    double inputTruePeakDbtp = NAN;
    double allocations = NAN;        // heap allocations inside the real-time callback (realtime) / per run (offline, info)
    bool rateInvariant = true, blockInvariant = true, deterministic = true, faultsClean = true, monotonic = true, bypassExact = true;
    double denormalRatio = NAN;      // time(subnormal tail) / time(normal quiet tail)
    double sweepMagDevDb = NAN, sweepLatency = NAN, thdnDeltaDb = NAN, imdDeltaDb = NAN;
    double thdnOutDb = NAN, imdOutDb = NAN; // absolute output values (a pure float input measures ~-150 dB, so a
                                            // change alone overstates a still-tiny distortion)
    double seconds = 0.0;            // harness time spent on this engine
};

class Report {
public:
    void add(Check c);
    EngineRow& row(const std::string& id); // created on first use, kept in insertion order
    std::vector<Check> checks() const;
    std::vector<EngineRow> rows() const;
    int failures() const;
    int notBuilt() const;
    int off() const;
    void setMeta(const std::string& k, const std::string& v);

    bool writeJson(const std::filesystem::path& file) const;
    bool writeMarkdown(const std::filesystem::path& file) const;

private:
    mutable std::mutex m_;
    std::vector<Check> checks_;
    std::vector<std::string> order_;
    std::map<std::string, EngineRow> rows_;
    std::vector<std::pair<std::string, std::string>> meta_;
};

std::string jsonEscape(const std::string& s);
std::string fmtNum(double v, int decimals = 2);

} // namespace qa
