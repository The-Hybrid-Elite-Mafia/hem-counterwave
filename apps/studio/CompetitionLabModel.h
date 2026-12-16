#pragma once
// HEM CounterWave Studio - COMPETITION LAB controller (spec Section 08, phase N). No GUI code; covered by studio_tests.
//
// Runs the real competitive algorithm laboratory (core/competition: the gap-repair contest and the click-detection
// contest on the ground-truth lab, where the clean answer is known) on a background thread, from the studio, and
// keeps the raw results for the COMPETITION LAB tab. Nothing here is a table copied from an earlier run: every
// number the tab shows comes from the run the user started. When a run finishes, the same files `counterwave_cli
// compete` writes (COMPETITION_REPORT.md, competition_results.json, three CSVs) are saved into the chosen folder.
//
// Quick run: the small lab (48 kHz, voice + hi-hats, 2 gap lengths, 8 trials) - about a minute. Full run: the
// complete lab (3 sample rates, 4 materials, 4 gap lengths, 40 trials) - about 10 minutes. A run can be stopped;
// a stopped run keeps nothing. Heap memory is not measured in the studio (the command line installs a counting
// allocator for that); the report says "not measured".
#include "core/competition/Competition.h"

#include <atomic>
#include <chrono>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cw::studio {

struct CompetitionRun {
    bool quick = true;
    compete::RunInfo info;
    compete::LabConfig config; // without the progress / memory hooks
    compete::GapContestResult gap;
    compete::DetectContestResult detect;
    double seconds = 0.0;
    std::string folder;              // where the files were written ("" = not written)
    std::vector<std::string> files;  // written files
    std::string writeError;          // why they could not be written
};

enum class CompetitionState { Idle, Running, Finished, Stopped, Failed };
const char* toString(CompetitionState s) noexcept;

class CompetitionLabModel {
public:
    CompetitionLabModel() = default;
    ~CompetitionLabModel(); // stops a running contest and waits for it
    CompetitionLabModel(const CompetitionLabModel&) = delete;
    CompetitionLabModel& operator=(const CompetitionLabModel&) = delete;

    // Starts a run. quick = the small lab; trialsPerCell > 0 overrides the trial count (tests). outputFolderUtf8:
    // where the result files go when it finishes (a new sub-folder CounterWave_Competition_<UTC time> is made in
    // it); empty = do not write files.
    std::expected<void, std::string> start(bool quick, const std::string& outputFolderUtf8 = {}, int trialsPerCell = 0);
    void stop(); // asks the run to stop at the next lab cell; nothing is kept
    // Call once per GUI frame: adopts a finished run and writes its files. Returns true if anything visible changed.
    bool update();
    bool waitIdle(double timeoutSeconds); // test helper

    CompetitionState state() const noexcept { return state_; }
    bool running() const noexcept { return state_ == CompetitionState::Running; }
    std::string progressText() const;    // plain English, one line
    double elapsedSeconds() const;
    int stepsDone() const noexcept;      // lab cells finished so far in this run
    int stepsTotal() const noexcept { return stepsTotal_; }
    const CompetitionRun* result() const noexcept { return result_.get(); }
    const std::string& error() const noexcept { return error_; }

    // Writes the result files of the last finished run into folderUtf8/CounterWave_Competition_<UTC time>/.
    std::expected<std::vector<std::string>, std::string> exportResults(const std::string& folderUtf8);

    // Number of progress steps (lab cells) a run with this configuration reports.
    static int stepsFor(const compete::LabConfig& cfg);

private:
    struct Job;
    void join();
    std::shared_ptr<Job> job_;
    std::thread thread_;
    CompetitionState state_ = CompetitionState::Idle;
    std::unique_ptr<CompetitionRun> result_;
    std::string error_;
    std::string outputFolder_;
    int stepsTotal_ = 0;
    double lastSeconds_ = 0.0;
};

} // namespace cw::studio
