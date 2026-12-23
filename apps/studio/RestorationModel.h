#pragma once
// HEM CounterWave Studio - restoration workspace model (no GUI code; covered by studio_tests).
//
// Everything the main restoration workspace shows and every control it has, wired to the real engines:
//   * the 27-module Restoration Engine Rack. Each module is either a real Continuum slot (several rack modules can
//     share one engine: they are linked and always show the same setting), a non-engine service (CounterWave Core
//     ledger, Continuum master strength), or NOT BUILT: such a module says so and cannot be switched on;
//   * ANALYZE (HEM Continuum full-song scan, background thread, never changes audio), the restoration plan, its
//     categories and the corruption / protection / confidence maps;
//   * RESTORE (Continuum execute with the rack's per-module strengths, the Musical DNA groups and the correction
//     budget; background thread), the RESTORED and DIFFERENCE tracks and each stage's own residual for SOLO;
//   * VALIDATE (real-song validation of the restored file), the plain-English DIAGNOSTIC ASSISTANT, EXPORT,
//     input / output gain, loudness and true-peak readouts.
//
// Zero state (spec Section 30): every module bypassed at 0%, master strength 0%, gains 0 dB, nothing analysed,
// nothing processed. Importing a song never starts processing.
//
// Threading: all members are called from the GUI thread. Background jobs touch only their own job object. Tracks
// published to the PlaybackEngine are retired with a delay before they are freed, so the audio callback can never
// read a freed track.
#include "apps/studio/PlaybackEngine.h"
#include "apps/studio/SpectrumImage.h"
#include "apps/studio/StudioSession.h"
#include "core/continuum/Continuum.h"
#include "core/diagnostics/Diagnostics.h"
#include "core/validation/RealSong.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <string>
#include <vector>

namespace cw::studio {

enum class ModuleKind { Engine, Master, Service, NotBuilt };

struct RackModule {
    int number = 0;            // 1..27 as printed on the rack
    const char* name = "";
    ModuleKind kind = ModuleKind::NotBuilt;
    const char* slot = "";     // Continuum slot for Engine modules
    const char* role = "";     // one line: what it does (or why it is not available)
};
inline constexpr int kRackSize = 27;
const std::array<RackModule, kRackSize>& rack();

struct ModuleState {
    bool power = false;
    double strengthPct = 0.0;
};

// Musical DNA protection groups (the six switches of the DNA panel). On = those criteria are guarded.
enum class DnaGroup : int { Vocals = 0, Drums = 1, Instruments = 2, Dynamics = 3, Stereo = 4, Effects = 5 };
inline constexpr int kDnaGroups = 6;
const char* dnaGroupName(DnaGroup g) noexcept;
std::vector<std::string> dnaGroupCriteria(DnaGroup g);

enum class WorkState { Idle, Analyzing, Analyzed, Restoring, Restored, Unchanged, Failed }; // Unchanged = a restore ran, but nothing was really repaired
const char* toString(WorkState s) noexcept;

// One line of the RESTORATION PLAN panel: an engine slot the scan found something for.
struct PlanLine {
    std::string slot, label, amount; // amount: "3 events", "continuous", "111 regions"
    std::vector<int> modules;        // rack numbers that use this engine
    bool proposed = false;           // Continuum has something to do here
    bool generative = false;
    std::string abstain;             // why nothing is proposed
};

// One-press AUTO RESTORE: ANALYZE -> approve every proposed repair -> RESTORE -> VALIDATE -> EXPORT.
enum class AutoStep : int { Off = 0, Analyzing, Restoring, Validating, Done, NothingToDo, Failed, Stopped };

// Which spectrogram the display shows.
enum class SpectrumKind : int { Original = 0, Restored = 1, Difference = 2 };

// One RESTORE the user can step back to (UNDO) or forward to again (REDO).
struct RestoreVersion {
    std::shared_ptr<const continuum::Plan> plan;     // the approved plan it was made from
    std::shared_ptr<const continuum::Result> result;
    std::shared_ptr<const SpectrumImage> restoredSpectrum, differenceSpectrum;
    std::array<bool, 27> power{};
    std::array<double, 27> strengthPct{};
    double seconds = 0.0;
    bool changed = false;           // some 50 ms of the song changed by more than kNothingDb
    // Module names, for the status line. weak = the safety checks held back over 30% of it ("Fizz smoothing (32% kept)").
    std::string repaired, weak, didNothing;
    std::string summary() const;
    std::string label; // "Restore 2: declick, decrackle at 100%"
};
// A repair counts as done only where it changed the song: the most changed 50 ms, dB re the song's own level, must be over
// this. (Not the whole-song share: a few repaired clicks are tiny there and plain to hear.) Same mark as "a clean song
// stays clean".
inline constexpr double kNothingDb = continuum::kNothingChangedDb;
double largestChangeDb(const AudioBuffer& song, const AudioBuffer& change) noexcept;
inline constexpr int kMaxRestoreVersions = 3; // each version holds a full restored song and its residuals in RAM

struct LoudnessView {
    bool valid = false;
    double lufs = -70.0, lra = 0.0, truePeakDbtp = -400.0;
};

class RestorationModel {
public:
    RestorationModel(StudioSession& session, PlaybackEngine& engine);
    ~RestorationModel();
    RestorationModel(const RestorationModel&) = delete;
    RestorationModel& operator=(const RestorationModel&) = delete;

    // Call once per GUI frame: notices a new song (resets to zero state), adopts finished background jobs and frees
    // retired tracks. Returns true if anything visible changed.
    bool update();
    // Test helper: wait until no job is running (or timeout), calling update().
    bool waitIdle(double timeoutSeconds);

    // ----- rack
    const ModuleState& module(int number) const; // 1..27
    // Engine modules: sets power (and every linked module). Master: enables the master strength. Others: refused.
    std::expected<void, std::string> setPower(int number, bool on);
    std::expected<void, std::string> setStrength(int number, double pct); // 0..100; linked modules follow
    std::vector<int> linkedModules(int number) const;                     // other rack numbers on the same engine
    void bypassAll();        // every module off (strengths kept)
    void resetZeroState();   // every module off at 0%, master 0%, gains 0 dB, DNA groups on, deep off
    // Presets: "Zero state", "Gentle (Continuum)", "Deep (Continuum)", "Clicks only", "Diagnosis suggestion".
    static std::vector<std::string> presetNames();
    std::expected<void, std::string> applyPreset(const std::string& name);
    bool deepSpectral() const noexcept { return deep_; }
    void setDeepSpectral(bool on) { deep_ = on; }
    bool allowGenerative() const noexcept { return generative_; }
    void setAllowGenerative(bool on) { generative_ = on; }
    double masterPct() const;                  // module 27 strength when powered, else 0

    // ----- Musical DNA groups
    bool dnaGroup(DnaGroup g) const noexcept { return dna_[static_cast<int>(g)]; }
    void setDnaGroup(DnaGroup g, bool on) noexcept { dna_[static_cast<int>(g)] = on; }

    // ----- gains (0 dB = bit-identical); input = the BEFORE source you hear, output = everything else you hear
    double inputGainDb() const noexcept { return inGainDb_; }
    double outputGainDb() const noexcept { return outGainDb_; }
    void setInputGainDb(double db);
    void setOutputGainDb(double db);

    // ----- work
    std::expected<void, std::string> startAnalyze();
    std::expected<void, std::string> startRestore(); // needs an analysis and at least one powered engine module
    std::expected<void, std::string> startValidate(); // needs a restored result
    WorkState state() const noexcept { return state_; }
    bool busy() const noexcept;
    std::string statusText() const;                   // plain English, one line
    double jobSeconds() const;                        // running time of the current job, or of the last one
    const std::string& error() const noexcept { return error_; }

    const continuum::Plan* plan() const noexcept { return plan_.get(); }
    std::vector<PlanLine> planLines() const;
    std::string planText() const;          // continuum::toPlainText of the plan
    // Plan checkbox: an approved line powers its modules (and lifts 0% to 100%); unchecking switches them off.
    std::expected<void, std::string> setPlanLineApproved(const std::string& slot, bool on);
    bool planLineApproved(const std::string& slot) const;

    const continuum::Result* result() const noexcept { return result_.get(); }
    std::string resultText() const;
    const Track* restoredTrack() const noexcept { return restored_.get(); }
    const Overview* restoredOverview() const noexcept { return restoredOv_.get(); }
    const Overview* differenceOverview() const noexcept { return diffOv_.get(); }
    double removedDbReSong() const noexcept { return removedDb_; }

    // SOLO: hear only what one module's engine changed (its stage residual). number 0 = solo off.
    std::expected<void, std::string> setSolo(int number);
    int solo() const noexcept { return solo_; }
    // Rack numbers whose engine has a stage in the current result.
    bool hasStage(int number) const;

    // ----- undo / redo of RESTORE (the original is never changed; undo past the first restore = nothing restored)
    bool canUndo() const noexcept;
    bool canRedo() const noexcept;
    std::expected<void, std::string> undo();
    std::expected<void, std::string> redo();
    int versionCount() const noexcept { return static_cast<int>(versions_.size()); }
    int currentVersion() const noexcept { return current_; } // -1 = nothing restored (the original)
    const RestoreVersion* version(int i) const;

    // ----- spectrograms (display; computing them never changes audio). nullptr while not available.
    const SpectrumImage* spectrum(SpectrumKind k) const;
    bool spectrumPending() const noexcept;
    std::uint64_t spectrumSerial() const noexcept { return specSerial_; } // changes whenever a spectrum changes

    // ----- loudness (measured, never estimated)
    LoudnessView loudness(bool restored) const { return restored ? loudRestored_ : loudOriginal_; }

    // ----- validation
    const validation::RealSongReport* validationReport() const noexcept { return validation_.get(); }

    // ----- assistant
    std::expected<void, std::string> diagnose(const std::string& description); // needs an analysis
    const diagnostics::Diagnosis* diagnosis() const noexcept { return diagnosis_.get(); }
    std::expected<void, std::string> applyDiagnosis(); // powers exactly the proposed modules at 100%

    // ----- AUTO RESTORE (one press). Keeps the user's Musical DNA switches and Deep / generative choices; approves
    // every repair the analysis proposes (generative ones only when allowed), runs RESTORE at the master strength
    // (100% if it was off), VALIDATES and EXPORTS next to the song. Every stage still goes through the Musical DNA
    // and correction-budget checks. A song with nothing to repair is left untouched and nothing is written.
    std::expected<void, std::string> startAuto();
    void stopAuto();                     // stops after the step that is running (a running job is never torn)
    AutoStep autoStep() const noexcept { return auto_; }
    bool autoRunning() const noexcept { return auto_ == AutoStep::Analyzing || auto_ == AutoStep::Restoring || auto_ == AutoStep::Validating; }
    std::string autoText() const;        // plain English, one line
    const std::vector<std::string>& autoFiles() const noexcept { return autoFiles_; }

    // ----- export: <song>_RESTORED.wav, _DIFFERENCE.wav (32-bit float), reports (.txt/.json), plan, validation
    std::expected<std::vector<std::string>, std::string> exportAll(const std::string& folderUtf8 = {}) const;

    // The settings the next restore will use (exposed for tests and the report).
    continuum::Settings settings() const;

private:
    struct Job;
    void resetForSong();
    void retire(std::unique_ptr<Track> t);
    void publishRestored();
    void measureLoudness(bool restored);
    void activateVersion(int index); // -1 = back to the original
    void advanceAuto();
    AutoStep auto_ = AutoStep::Off;
    std::string autoMsg_;
    std::vector<std::string> autoFiles_;
    bool autoStopRequested_ = false;
    struct SpecJob;

    StudioSession& session_;
    PlaybackEngine& engine_;
    std::uint64_t serial_ = ~0ull;
    std::array<ModuleState, kRackSize> mods_{};
    std::array<bool, kDnaGroups> dna_{};
    bool deep_ = false, generative_ = false;
    double inGainDb_ = 0.0, outGainDb_ = 0.0;

    const RestoreVersion* currentRestore() const { return version(current_); }
    WorkState state_ = WorkState::Idle;
    std::string error_;
    std::shared_ptr<Job> job_;
    double lastJobSeconds_ = 0.0;
    std::shared_ptr<const AudioBuffer> source_; // the audio the plan was made for
    std::unique_ptr<continuum::Plan> plan_;
    std::shared_ptr<const continuum::Result> result_;
    std::vector<RestoreVersion> versions_;
    int current_ = -1;
    int restoreCounter_ = 0;
    std::shared_ptr<const SpectrumImage> specOriginal_, specRestored_, specDiff_;
    std::shared_ptr<SpecJob> specJob_;
    std::uint64_t specSerial_ = 0;
    std::unique_ptr<Track> restored_, solo_track_;
    std::unique_ptr<Overview> restoredOv_, diffOv_;
    double removedDb_ = -400.0;
    int solo_ = 0;
    LoudnessView loudOriginal_, loudRestored_;
    std::unique_ptr<validation::RealSongReport> validation_;
    std::unique_ptr<diagnostics::Diagnosis> diagnosis_;
    struct Retired {
        std::unique_ptr<Track> track;
        std::chrono::steady_clock::time_point at;
    };
    std::deque<Retired> retired_;
};

} // namespace cw::studio
