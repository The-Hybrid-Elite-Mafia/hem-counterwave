#pragma once
// HEM validation suite: runs the restoration modules on the controlled ground-truth laboratory (known clean
// references), measures them with the independent metrics of Validation.h, checks the mandatory engineering
// invariants of Section 18, and judges the modules against acceptance criteria that were frozen BEFORE the
// held-out set is opened.
//
// Splits: "dev" (seeds 1-4) is for development and for choosing the criteria; "held-out" (seeds 101-104) is opened
// only with a criteria file whose SHA-256 matches the frozen hash file, so the criteria cannot be changed after
// seeing the held-out results without that showing.
#include "core/audio/AudioBuffer.h"
#include "core/competition/Competition.h"
#include "core/validation/Validation.h"

#include <expected>
#include <map>
#include <string>
#include <vector>

namespace cw::validation {

inline constexpr const char* kModules[] = {"declick", "decrackle", "dethump", "declip", "hum", "denoise", "continuum"};

struct SuiteConfig {
    std::string split = "dev";              // dev | held-out
    double seconds = 6.0;
    std::vector<std::string> modules;       // empty = all of kModules
    bool quick = false;                     // 2 seeds, 3 s, 2 materials (tests and smoke runs)
    compete::MemoryProbe memory;            // optional heap measurement (the CLI installs one)
    std::vector<std::uint64_t> seeds() const;
};

// One run of one module on one lab signal. "defect" = corrupted input; "clean" = adversarial clean input (no defect
// injected: everything the module changes is a false-positive repair).
struct Trial {
    std::string module, material, kind, split;
    std::uint64_t seed = 0;
    std::map<std::string, double> m; // metric columns (see kMetricColumns); NaN = not applicable
    std::string note;
};
extern const std::vector<std::string> kMetricColumns;

struct InvariantCheck {
    std::string id, name, module; // module empty = applies to the whole application
    bool pass = true;
    std::string detail;
};

struct GateResult {
    Criterion criterion;
    double value = 0.0;
    std::size_t n = 0;
    bool pass = false;
    std::string text;
};

struct ModuleVerdict {
    std::string module;
    std::string status; // validated (held-out) | passes development gates | experimental | restricted | unavailable | no criteria
    std::vector<GateResult> gates;
    std::string reason;
};

struct SuiteResult {
    compete::RunInfo info;
    SuiteConfig config;
    std::string criteriaVersion, criteriaHash;
    bool criteriaFrozen = false;
    std::vector<Trial> trials;
    std::vector<InvariantCheck> invariants;
    std::vector<ModuleVerdict> verdicts;
    std::map<std::string, Paired> pairedSdr; // per module: SDR after vs before (defect trials)
    double seconds = 0.0;
};

std::vector<Trial> runTrials(const SuiteConfig& cfg, const std::function<void(const std::string&)>& progress = {});
std::vector<InvariantCheck> runInvariants(const std::string& tempDir);
std::vector<ModuleVerdict> judge(const CriteriaSet& criteria, const std::vector<Trial>& trials, const std::vector<InvariantCheck>& inv,
                                 const std::string& split);
// Freeze: the criteria's hash written next to them; checkFrozen compares.
std::expected<void, std::string> checkFrozen(const CriteriaSet& criteria, const std::string& frozenHashText);

std::string trialsCsv(const std::vector<Trial>& t);
std::string toJson(const SuiteResult& r);
std::string toMarkdown(const SuiteResult& r);

} // namespace cw::validation
