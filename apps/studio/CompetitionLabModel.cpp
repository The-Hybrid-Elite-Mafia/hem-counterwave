#include "apps/studio/CompetitionLabModel.h"

#include "apps/studio/Media.h"

#include <cstdio>
#include <ctime>
#include <filesystem>

namespace cw::studio {

const char* toString(CompetitionState s) noexcept {
    switch (s) {
    case CompetitionState::Idle: return "idle";
    case CompetitionState::Running: return "running";
    case CompetitionState::Finished: return "finished";
    case CompetitionState::Stopped: return "stopped";
    case CompetitionState::Failed: return "failed";
    }
    return "";
}

namespace {
// Thrown from the progress hook (on the contest's own thread) to stop a run between lab cells.
struct StopRequested {};

std::string utcStamp() {
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d_%H%M%S", &tmv);
    return buf;
}
} // namespace

struct CompetitionLabModel::Job {
    std::atomic<bool> stop{false};
    std::atomic<bool> done{false};
    std::atomic<int> steps{0};
    mutable std::mutex mu;
    std::string lastProgress; // guarded by mu
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    std::unique_ptr<CompetitionRun> run; // written by the worker before done = true
    std::string error;
    bool stopped = false;
};

int CompetitionLabModel::stepsFor(const compete::LabConfig& cfg) {
    const int cells = static_cast<int>(cfg.sampleRates.size() * cfg.materials.size());
    return cells * static_cast<int>(cfg.gapMs.size()) + cells; // gap contest cells + detection contest cells
}

CompetitionLabModel::~CompetitionLabModel() {
    if (job_) job_->stop.store(true, std::memory_order_relaxed);
    join();
}

void CompetitionLabModel::join() {
    if (thread_.joinable()) thread_.join();
}

std::expected<void, std::string> CompetitionLabModel::start(bool quick, const std::string& outputFolderUtf8, int trialsPerCell) {
    if (running()) return std::unexpected("a competition is already running: wait for it or STOP it");
    join();
    compete::LabConfig cfg = quick ? compete::quickConfig() : compete::LabConfig{};
    if (trialsPerCell > 0) cfg.trialsPerCell = trialsPerCell;
    auto j = std::make_shared<Job>();
    cfg.progress = [j](const std::string& m) {
        if (j->stop.load(std::memory_order_relaxed)) throw StopRequested{};
        j->steps.fetch_add(1, std::memory_order_relaxed);
        std::lock_guard lk(j->mu);
        j->lastProgress = m;
    };
    stepsTotal_ = stepsFor(cfg);
    outputFolder_ = outputFolderUtf8;
    error_.clear();
    result_.reset();
    job_ = j;
    state_ = CompetitionState::Running;
    thread_ = std::thread([j, cfg, quick] {
        try {
            auto run = std::make_unique<CompetitionRun>();
            run->quick = quick;
            run->info = compete::collectRunInfo(std::string("HEM CounterWave Studio: COMPETITION LAB, ") + (quick ? "quick run" : "full run"));
            run->gap = compete::runGapContest(cfg);
            run->detect = compete::runDetectContest(cfg);
            if (j->stop.load(std::memory_order_relaxed)) throw StopRequested{}; // stop pressed during the last cell
            run->config = cfg;
            run->config.progress = nullptr;
            run->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - j->started).count();
            j->run = std::move(run);
        } catch (const StopRequested&) {
            j->stopped = true;
        } catch (const std::exception& e) {
            j->error = e.what();
        } catch (...) {
            j->error = "the competition failed";
        }
        j->done.store(true, std::memory_order_release);
    });
    return {};
}

void CompetitionLabModel::stop() {
    if (job_) job_->stop.store(true, std::memory_order_relaxed);
}

bool CompetitionLabModel::update() {
    if (!job_ || !job_->done.load(std::memory_order_acquire)) return false;
    join();
    auto j = std::move(job_);
    lastSeconds_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - j->started).count();
    if (j->stopped) {
        state_ = CompetitionState::Stopped;
    } else if (!j->run) {
        state_ = CompetitionState::Failed;
        error_ = j->error.empty() ? "the competition failed" : j->error;
    } else {
        result_ = std::move(j->run);
        state_ = CompetitionState::Finished;
        if (!outputFolder_.empty()) {
            auto w = exportResults(outputFolder_);
            if (!w) result_->writeError = w.error();
        }
    }
    return true;
}

bool CompetitionLabModel::waitIdle(double timeoutSeconds) {
    const auto t0 = std::chrono::steady_clock::now();
    while (running()) {
        update();
        if (!running()) break;
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > timeoutSeconds) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

int CompetitionLabModel::stepsDone() const noexcept { return job_ ? job_->steps.load(std::memory_order_relaxed) : 0; }

double CompetitionLabModel::elapsedSeconds() const {
    if (job_) return std::chrono::duration<double>(std::chrono::steady_clock::now() - job_->started).count();
    return lastSeconds_;
}

std::string CompetitionLabModel::progressText() const {
    char b[96];
    switch (state_) {
    case CompetitionState::Idle: return "No competition run yet in this session.";
    case CompetitionState::Running: {
        std::string last;
        {
            std::lock_guard lk(job_->mu);
            last = job_->lastProgress;
        }
        std::snprintf(b, sizeof b, "Running: step %d of %d, %.0f s. ", std::min(stepsDone(), stepsTotal_), stepsTotal_, elapsedSeconds());
        return std::string(b) + (job_->stop.load() ? "Stopping after this step..." : last);
    }
    case CompetitionState::Finished:
        std::snprintf(b, sizeof b, "Finished in %.1f s.", result_ ? result_->seconds : lastSeconds_);
        return b;
    case CompetitionState::Stopped: return "Stopped. Nothing from the stopped run was kept.";
    case CompetitionState::Failed: return "Failed: " + error_;
    }
    return "";
}

std::expected<std::vector<std::string>, std::string> CompetitionLabModel::exportResults(const std::string& folderUtf8) {
    if (!result_) return std::unexpected("run a competition first: there are no results yet");
    if (folderUtf8.empty()) return std::unexpected("no folder given");
    namespace fs = std::filesystem;
    const fs::path dir = pathFromUtf8(folderUtf8) / ("CounterWave_Competition_" + utcStamp());
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return std::unexpected("could not create " + pathToUtf8(dir) + ": " + ec.message());
    const auto& r = *result_;
    const std::pair<const char*, std::string> files[] = {
        {"COMPETITION_REPORT.md", compete::toMarkdown(r.info, r.config, r.gap, r.detect)},
        {"competition_results.json", compete::toJson(r.info, r.config, r.gap, r.detect)},
        {"competition_gap_trials.csv", compete::gapTrialsCsv(r.gap)},
        {"competition_gap_cases.csv", compete::gapCellsCsv(r.gap)},
        {"competition_detection.csv", compete::detectCsv(r.detect)},
    };
    std::vector<std::string> written;
    for (const auto& [name, text] : files) {
        const std::string p = pathToUtf8(dir / name);
        if (auto w = writeTextUtf8(p, text); !w) return std::unexpected(w.error());
        written.push_back(p);
    }
    result_->folder = pathToUtf8(dir);
    result_->files = written;
    result_->writeError.clear();
    return written;
}

} // namespace cw::studio
