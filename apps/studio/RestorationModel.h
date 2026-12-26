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
#include "core/validation/Audible.h"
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

enum class ModuleKind { Engine, Master, Service, NotBuilt, Off }; // Off: built, but switched off in this version (continuum::kOffModules)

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

enum class WorkState { Idle, Analyzing, Analyzed, Restoring, Restored, NothingRepaired, Failed }; // NothingRepaired: RESTORE ran and the song is as it was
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
    std::vector<surgeon::Box> boxes; // SPECTRAL SURGEON: the boxes it was made with
    double seconds = 0.0;
    validation::AudibleChange audible; // would you hear the difference to the original?
    std::shared_ptr<const std::string> report; // resultText(), worked out once: it measures the whole song
    std::string label; // "Restore 2: declick, decrackle at 100%"
    std::string savedAs; // the file name it was exported to; empty while it has not been saved
};
inline constexpr int kMaxRestoreVersions = 3; // each version holds a full restored song and its residuals in RAM

// How far the running job is: the share of the work that is really finished (core/numerics/Parallel.h counts it), and the time left worked
// out from how long that took. secondsLeft < 0: too early to say.
struct Progress {
    bool running = false;
    double share = 0.0;
    double secondsLeft = -1.0;
};
std::string timeLeftText(double secondsLeft); // "about 2 minutes left", "about 40 seconds left", "almost done", "working out the time"

// What came out, in plain words (the simple screen and the status bar show it).
struct Summary {
    bool ready = false;            // a scan or a restore is done and its outcome is known
    bool nothingToHear = false;    // the song is as it was, or changed so little that you probably will not hear it
    std::string headline, detail;
    std::string file;              // the name of the new file, or that none was saved
    bool saved = false;            // a new song file was written
    std::string warning, reason;   // what the check found: with the times (warningText), and without (warningReason)
    std::vector<validation::Spot> spots; // where to listen
};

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

    // ----- SPECTRAL SURGEON (module 13): the boxes drawn on the spectrogram. They belong to the song; a new song starts with none.
    // Refused while a job runs. The first box switches module 13 (and the master) on, like ticking a line of the plan.
    const std::vector<surgeon::Box>& boxes() const noexcept { return boxes_; }
    std::expected<int, std::string> addBox(const surgeon::Box& b); // the new box's index, or why it cannot be used
    std::expected<void, std::string> setBox(int index, const surgeon::Box& b);
    std::expected<void, std::string> removeBox(int index);
    std::expected<void, std::string> clearBoxes();

    // ----- Musical DNA groups
    bool dnaGroup(DnaGroup g) const noexcept { return dna_[static_cast<int>(g)]; }
    void setDnaGroup(DnaGroup g, bool on) noexcept { dna_[static_cast<int>(g)] = on; }

    // ----- gains (0 dB = bit-identical); input = the BEFORE source you hear, output = everything else you hear
    double inputGainDb() const noexcept { return inGainDb_; }
    double outputGainDb() const noexcept { return outGainDb_; }
    void setInputGainDb(double db);
    void setOutputGainDb(double db);
    // The simple screen: BEFORE and AFTER play at the same loudness (the louder one is turned down, never the quieter one up), so the ear
    // judges the sound and not the level. Listening only: no file is changed, and the two gains above come back when it is switched off.
    void setMatchedListening(bool on);
    bool matchedListening() const noexcept { return matched_; }
    double matchedDb(bool restored) const; // what the BEFORE / AFTER source is turned down by, 0 or less

    // ----- work
    std::expected<void, std::string> startAnalyze();
    std::expected<void, std::string> startRestore(); // needs an analysis and at least one powered engine module
    std::expected<void, std::string> startValidate(); // needs a restored result
    WorkState state() const noexcept { return state_; }
    bool busy() const noexcept;
    std::string statusText() const;                   // plain English, one line
    double jobSeconds() const;                        // running time of the current job, or of the last one
    const std::string& error() const noexcept { return error_; }
    const Progress& progress() const noexcept { return progress_; } // of the running job; during AUTO RESTORE of all its steps together
    Summary summary() const;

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
    // A finer picture of the stretch being looked at, for a zoomed-in view. Asking is cheap and may be done every frame: it is measured in
    // the background when the newest one does not cover the view. nullptr until one of this kind that covers the view is there.
    const SpectrumImage* spectrumDetail(SpectrumKind k, double startSec, double lenSec);
    std::uint64_t spectrumDetailSerial() const noexcept { return detailSerial_; }
    bool spectrumDetailPending() const noexcept { return static_cast<bool>(detailJob_); }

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
    bool autoStopping() const noexcept { return autoRunning() && autoStopRequested_; } // stop was asked for; the running step finishes first
    std::string autoText() const;        // plain English, one line
    const std::vector<std::string>& autoFiles() const noexcept { return autoFiles_; }

    // ----- export (when nothing was repaired: only the reports, no _RESTORED and no _DIFFERENCE file): <song>_RESTORED.wav, _DIFFERENCE.wav (32-bit float), reports (.txt/.json), plan, validation
    std::expected<std::vector<std::string>, std::string> exportAll(const std::string& folderUtf8 = {});

    // The settings the next restore will use (exposed for tests and the report).
    continuum::Settings settings() const;

private:
    struct Job;
    void resetForSong();
    void retire(std::unique_ptr<Track> t);
    void publishRestored();
    void measureLoudness(bool restored);
    void applyGains();
    void activateVersion(int index); // -1 = back to the original
    void advanceAuto();
    void replanBoxes(); // the plan's Spectral Surgeon step follows the boxes
    void followProgress();
    std::string repairedList() const; // "4 crackles, 2 clicks and harsh S sounds"
    Progress progress_;
    double finishAt_ = -1.0;    // when the job should be done, smoothed, in seconds since autoStarted_ (or since the job started)
    double doneShare_ = 0.0;    // AUTO RESTORE: how much of the whole the finished steps were
    std::chrono::steady_clock::time_point progressFrom_{}, progressAt_{};
    AutoStep auto_ = AutoStep::Off;
    std::string autoMsg_;
    std::vector<std::string> autoFiles_;
    bool autoStopRequested_ = false;
    struct SpecJob;
    struct DetailJob;

    StudioSession& session_;
    PlaybackEngine& engine_;
    std::uint64_t serial_ = ~0ull;
    std::array<ModuleState, kRackSize> mods_{};
    std::array<bool, kDnaGroups> dna_{};
    bool deep_ = false, generative_ = false;
    double inGainDb_ = 0.0, outGainDb_ = 0.0;
    bool matched_ = false;
    std::vector<surgeon::Box> boxes_;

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
    std::shared_ptr<DetailJob> detailJob_, detail_; // the one being measured, and the newest finished one
    std::uint64_t detailSerial_ = 0;
    std::unique_ptr<Track> restored_, solo_track_;
    std::unique_ptr<Overview> restoredOv_, diffOv_;
    double removedDb_ = -400.0;
    bool repaired_ = false; // the current result changed the song (continuum::repairedAnything)
    WorkState resultState() const noexcept { return repaired_ ? WorkState::Restored : WorkState::NothingRepaired; }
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
