#pragma once
// HEM Continuum (spec Module 27, Section 2): continuous full-song restoration coordinator.
//
// Continuum does not replace the specialised engines; it coordinates them over the whole recording:
//
//   ANALYZE   every engine scans the complete song (analysis only, nothing is modified) at three scales:
//             microscopic (clicks, crackle, pulses, clipping), local (fizz, warble, haze / sibilance / resonance
//             regions) and global (noise floor, hum and steady tones, stereo faults, band limit).
//   MAPS      full-song corruption map (where engines found defects), musical protection map (Musical DNA mask)
//             and confidence map (corruption that is not musically protected), time x 1/3-octave band.
//   PLAN      one action per engine that found something: what was found, where, how much of the song it covers,
//             its strength trajectory over time, what it changes, preserves and estimates. Engines that found
//             nothing abstain. Nothing runs without approval.
//   RESTORE   approved actions run one after another. Before each, the engine re-detects on the current audio
//             ("re-evaluate after significant stages"). Its correction is applied with a time-varying weight
//             (only where its defects are, smooth raised-cosine ramps, never one strength for the whole song):
//                y_k = y_(k-1) + w_k(n) * (engine output - y_(k-1)).
//             The cumulative result is then judged against the UNTOUCHED ORIGINAL's Musical DNA. A failing stage
//             gets its protected regions restored, then backed off; if it still fails it is rejected and
//             Continuum stops (spec: stop when more correction increases predicted damage or fails validation).
//   VALIDATE  every kept stage is a CounterWave ledger stage (sample-aligned full-song residual, verified sum,
//             overlap check); the final result is judged against the original's DNA.
//
// The whole song is processed in one piece, so there are no chunk boundaries; weights are continuous (no gain
// steps, no abrupt mask changes).
#include "core/audio/AudioBuffer.h"
#include "core/engine/Engine.h"
#include "core/budget/CorrectionBudget.h"
#include "core/preservation/MusicalDna.h"
#include "core/residual/CounterWave.h"
#include "engines/surgeon/Surgeon.h"

#include <expected>
#include <optional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace cw::continuum {

enum class Scale { Microscopic, Local, Global };
const char* toString(Scale s) noexcept;

// Engine slots in execution order.
inline constexpr const char* kSlots[] = {"declip", "declick", "decrackle", "dethump", "dropout", "hum", "alias", "comb", "surgeon", "denoise",
                                         "transient", "spectral", "warble", "stereo", "air", "glue"};

// Modules that are OFF in this version by the owner's decision (2026-12-25). They are NOT fixed. Their engines stay in the
// build and keep their own tests, but they are no slot: nothing scans with them, no switch, setting or command reaches them.
// To bring one back: put it into kSlots (dereverb before transient, defizz after it) and into the studio's rack table.
struct OffModule { const char* id; const char* name; const char* why; };
inline constexpr OffModule kOffModules[] = {
    {"defizz", "FIZZ ERASER", "Parked, not fixed: off until it can be tested on a real fizzy song"},
    {"dereverb", "SPACE RECLAIM", "Dropped from this version, not fixed: it did not take the room out well enough"},
};
const OffModule* offModule(const std::string& id) noexcept; // nullptr: not one of them

struct Settings {
    double strength = 1.0;            // 0..1, master strength applied to every trajectory
    std::map<std::string, double> slotStrength; // 0..1 per slot, multiplies the master strength (missing = 1); the studio rack
    bool deepSpectral = false;        // spectral slot (haze / sibilance / resonance) uses Deep Clean settings instead of Gentle
    bool allowGenerative = false;     // the air rebuild synthesises new content: never proposed unless allowed
    bool allowReverbReduction = false; // Space Reclaim (dereverb): off in this version (kOffModules), so this does nothing
    bool allowTransientRepair = false; // Transient Forge: new in v1.2.0 and not yet judged by ear on real songs, so the slot
                                       // is not scanned unless the user switched it on (rack module 15 / --transients)
    bool allowGlue = false;           // GLUE BUS (rack module 26): a mastering-style finish, not a repair. Never proposed
                                       // unless switched on (--glue). Always last; its Musical DNA / budget results are
                                       // reported, not used to reject it (it changes dynamics on purpose).
    double glueAmountDb = 2.0;        // gain reduction aimed for on the loud half of the song (0.5 - 8 dB)
    std::vector<surgeon::Box> boxes;  // SPECTRAL SURGEON (rack module 13): the time x frequency boxes the user drew and the tool
                                      // for each. No box, no change; the scan never draws one.
    std::set<std::string> skip;       // slots the user switched off
    dna::Settings dna;                // Musical DNA profile and user overrides
    budget::Level budget = budget::Level::Normal; // Phase R correction budget (cumulative damage prevention); Off = DNA only
    std::optional<budget::Limits> budgetLimits;   // custom limits (default: Limits::forLevel(budget))
};

struct Action {
    std::string id, name, engineId;
    Scale scale = Scale::Global;
    residual::Provenance provenance = residual::Provenance::Deterministic;
    bool generative = false;
    DetectionResult detection;               // full detection (all event kinds)
    std::size_t actionable = 0;              // events this engine would repair
    std::vector<std::pair<double, double>> regionsSec; // where the trajectory is above zero (merged)
    double coverage = 0.0;                   // share of the song with weight > 0
    double meanWeight = 0.0;                 // mean weight over the song
    double loHz = 0.0, hiHz = 0.0;           // band the action works in (0 = full band)
    bool proposed = false;
    bool approved = false;
    std::string detected, change, preserve, estimated, abstainReason;
};

struct Plan {
    std::string sourceFingerprint; // SHA-256 of the samples
    double seconds = 0.0, sampleRate = 0.0;
    int channels = 0;
    std::vector<Action> actions;
    dna::Mask corruption, protection, confidence; // same grid as the Musical DNA analysis
    dna::DnaSummary dnaSummary;
    dna::Profile profile = dna::Profile::FullMix;
    std::vector<std::string> notes;
};

// Analysis only. Never modifies the audio.
std::expected<Plan, std::string> analyze(const AudioBuffer& x, const Settings& s);
std::string sampleFingerprint(const AudioBuffer& x);
// The user drew, moved or deleted a box after the scan: makes the plan's Spectral Surgeon step again from s.boxes. Nothing else
// in the plan depends on the boxes, so the song need not be scanned again. x must be the audio the plan was made for.
std::expected<void, std::string> replanBoxes(Plan& p, const AudioBuffer& x, const Settings& s);

// Approve: "all" approves every proposed action, otherwise a comma list of action ids. Unknown ids are an error.
std::expected<void, std::string> approve(Plan& p, const std::string& which);

struct StageOutcome {
    std::string id, name, status; // "kept", "kept, protected regions restored", "backed off to 50%", "rejected", ...
    std::size_t eventsAtRun = 0;   // actionable events found when re-detected on the current audio
    double weightScale = 1.0;      // back-off factor applied to the trajectory
    double keptShare = 1.0;        // share of the engine's proposed change left after the guards, by level (RMS ratio; 1 = all of it)
    bool masked = false;
    double changeDbReSong = -400.0;
    std::vector<float> frameWeight; // trajectory used, per analysis frame (max over the frame)
    dna::Verdict verdict;           // cumulative result vs the original's DNA after this stage (when judged)
    bool judged = false;
    budget::StageReport budget;     // cumulative correction budget after this stage (when the budget is on)
    bool budgetJudged = false;
    double footprintShare = 0.0;    // share of the kept change inside the defect the engine found (credited, see Result)
};

struct Result {
    AudioBuffer restored;
    std::optional<residual::CorrectionLedger> ledger;
    std::vector<StageOutcome> stages;
    dna::Verdict finalVerdict;                // side effects only, by the rule both reports share (dna::judge)
    std::string dnaNote;                      // which checks do not hold with everything done on purpose counted in; empty when they all do
    dna::Settings dnaSettings;                // what it was judged with, for a later check by the same rule (validation::validateRealSong)
    residual::Verification verification;
    budget::Report finalBudget;               // whole chain against the untouched original (when the budget is on)
    bool budgetOn = false;
    budget::Report wholeBudget;               // the same with everything the repairs did on purpose counted in (information, not a limit)
    std::string budgetNote;                   // one line about that; empty when nothing was credited
    budget::Basis budgetBasis;                // what a later check needs to apply the same rule (validation::validateRealSong)
    std::vector<budget::OverlapFinding> overlaps; // stages that re-worked the same time-frequency information
    // Stages the guards rejected at every strength, as "<id>: <reason>". A rejected stage is skipped: the song stays
    // as it was before that stage and every later approved stage still runs and is judged on its own.
    std::vector<std::string> rejected;
    // Energy of the repairs' footprint changes, credited to the defects they found (dB re song). The final DNA verdict
    // and budget judge the restored song with these taken out, i.e. only the collateral changes.
    double explainedDbReSong = -400.0;
};

// Runs the approved actions. Fails if nothing is approved or the plan was made for different audio.
std::expected<Result, std::string> execute(const AudioBuffer& x, const Plan& plan, const Settings& s);
// Did the run repair anything? false: no stage was kept, or the output is the input but for rounding. Then nothing may call the
// result "restored" and no file may be named so.
bool repairedAnything(const AudioBuffer& original, const Result& result);

// Strength trajectory (exposed for the independent reference check): 1 on [start - margin, end + margin), raised-cosine
// ramps of 'ramp' samples outside that, max over events, times 'strength'. Samples.
std::vector<double> trajectory(const std::vector<std::pair<std::size_t, std::size_t>>& events, std::size_t n, std::size_t margin,
                               std::size_t ramp, double strength);

std::string toPlainText(const Plan& p);
std::string toJson(const Plan& p);
std::string toPlainText(const Result& r);
std::string toJson(const Result& r);

} // namespace cw::continuum
