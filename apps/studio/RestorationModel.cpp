#include "apps/studio/RestorationModel.h"

#include "apps/studio/Media.h"

#include "core/audio/WavFile.h"
#include "core/budget/CorrectionBudget.h"
#include "core/numerics/Parallel.h"
#include "core/residual/CounterWave.h"
#include "core/validation/Validation.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <thread>

namespace cw::studio {

namespace {

constexpr std::array<RackModule, kRackSize> kRackTable = {{
    {1, "IMPULSE ZERO", ModuleKind::Engine, "declick", "Click and pop repair (AR detection + LSAR gap repair)"},
    {2, "POP SURGE", ModuleKind::Engine, "dethump", "Low pulses and thumps"},
    {3, "CRACKLE MATRIX", ModuleKind::Engine, "decrackle", "Dense crackle"},
    {4, "FIZZ ERASER", ModuleKind::Off, "", continuum::kOffModules[0].why},
    {5, "ATMOS AIR CLEAN", ModuleKind::Engine, "spectral", "Haze / shimmer cleanup (shares one engine with 08 and 23)"},
    {6, "ATMOS AIR REBUILD", ModuleKind::Engine, "air", "Synthesises a missing top band: GENERATIVE, needs permission"},
    {7, "CLIP REBUILD", ModuleKind::Engine, "declip", "Hard-clipping repair (A-SPADE)"},
    {8, "SIBILANCE ZERO", ModuleKind::Engine, "spectral", "Harsh S / T / CH (shares one engine with 05 and 23)"},
    {9, "NOISE PHANTOM", ModuleKind::Engine, "denoise", "Steady hiss / noise floor"},
    {10, "HUM NULL", ModuleKind::Engine, "hum", "Hum, buzz and steady tones"},
    {11, "PHASE ARCHITECT", ModuleKind::Engine, "stereo", "Polarity, channel delay, out-of-phase bass (shares one engine with 21)"},
    {12, "VOCAL RECONSTRUCT", ModuleKind::NotBuilt, "", "Not built for a single mix. The AI vocal rebuild works in Stem View (vocal stem)."},
    {13, "SPECTRAL SURGEON", ModuleKind::Engine, "surgeon", "Repairs the boxes you draw in the SPECTRAL SURGERY tab (turn down or rebuild). No box, no change"},
    {14, "SPACE RECLAIM", ModuleKind::Off, "", continuum::kOffModules[1].why},
    {15, "TRANSIENT FORGE", ModuleKind::Engine, "transient", "Smeared-attack repair (pre-echo before hits). Off unless switched on: new"},
    {16, "GAP RECOVERY", ModuleKind::NotBuilt, "", "Built into IMPULSE ZERO and on whenever that is: every hole a click leaves is filled by the method that does best right there. No separate control"},
    {17, "HARMONIC INTEGRITY", ModuleKind::Engine, "warble", "Unsteady (warbling) harmonics"},
    {18, "ALIAS GUARD", ModuleKind::Engine, "alias", "Mirrored copies left by a bad sample-rate change (gritty, metallic top end)"},
    {19, "CODEC RECOVERY", ModuleKind::Engine, "comb", "COMB GUARD: a fixed short echo inside a channel (hollow, phasey comb notches), undone exactly"},
    {20, "DYNAMIC INTEGRITY", ModuleKind::Engine, "dropout", "Short level drop-outs (the whole sound falls and comes back)"},
    {21, "STEREO RESTORE", ModuleKind::Engine, "stereo", "Stereo fixes (shares one engine with 11)"},
    {22, "STEM SURGERY", ModuleKind::NotBuilt, "", "Works on a stem folder: open one in Stem View"},
    {23, "RESONANCE GUARD", ModuleKind::Engine, "spectral", "Ringing resonances (shares one engine with 05 and 08)"},
    {24, "GENERATIVE LAB", ModuleKind::NotBuilt, "", "AI Rebuild works on stems: open a stem folder in Stem View"},
    {25, "COUNTERWAVE CORE", ModuleKind::Service, "", "Always on: records every stage's residual and checks they add up"},
    {26, "MASTER & FINISH", ModuleKind::Engine, "glue", "GLUE BUS: bus compressor + 2-band dynamic EQ, loudness matched. A finish, off unless switched on"},
    {27, "CONTINUUM (MASTER)", ModuleKind::Master, "", "Master strength for every module, DNA and budget guards on every stage"},
}};

const RackModule& info(int number) { return kRackTable[static_cast<std::size_t>(number - 1)]; }

std::unique_ptr<Track> makeTrack(const AudioBuffer& b) { return std::make_unique<Track>(toTrack(b)); }

std::string fmt1(double v) {
    char b[48];
    std::snprintf(b, sizeof b, "%.1f", v);
    return b;
}

bool writeText(const std::filesystem::path& p, const std::string& s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
    return static_cast<bool>(f);
}

} // namespace

const std::array<RackModule, kRackSize>& rack() { return kRackTable; }

const char* dnaGroupName(DnaGroup g) noexcept {
    switch (g) {
    case DnaGroup::Vocals: return "Vocals (Identity & Lyrics)";
    case DnaGroup::Drums: return "Drums & Transients";
    case DnaGroup::Instruments: return "Instruments & Timbre";
    case DnaGroup::Dynamics: return "Dynamics & Groove";
    case DnaGroup::Stereo: return "Stereo Image";
    case DnaGroup::Effects: return "Intentional Effects";
    }
    return "";
}

std::vector<std::string> dnaGroupCriteria(DnaGroup g) {
    switch (g) {
    case DnaGroup::Vocals: return {"intelligibility", "pitch", "voicing", "vibrato", "formant"};
    case DnaGroup::Drums: return {"attack_low", "attack_mid", "attack_high", "timing"};
    case DnaGroup::Instruments: return {"bass", "harmony", "timbre", "balance"};
    case DnaGroup::Dynamics: return {"dynamics_range", "dynamics_contour", "tempo"};
    case DnaGroup::Stereo: return {"stereo_level", "stereo_corr", "ambience"};
    case DnaGroup::Effects: return {"distortion_crest", "distortion_texture"};
    }
    return {};
}

const char* toString(WorkState s) noexcept {
    switch (s) {
    case WorkState::Idle: return "idle";
    case WorkState::Analyzing: return "analyzing";
    case WorkState::Analyzed: return "analyzed";
    case WorkState::Restoring: return "restoring";
    case WorkState::Restored: return "restored";
    case WorkState::NothingRepaired: return "nothing repaired";
    case WorkState::Failed: return "failed";
    }
    return "";
}

// The RESULT page. Slow: which repairs overlap is measured over the whole song.
static std::string reportOf(const continuum::Result& r) {
    return continuum::toPlainText(r) + (r.ledger ? residual::toPlainText(*r.ledger) : std::string());
}

struct RestorationModel::Job {
    enum class Kind { Analyze, Restore, Validate } kind = Kind::Analyze;
    std::shared_ptr<const AudioBuffer> x;
    continuum::Settings settings;
    std::unique_ptr<continuum::Plan> plan;     // input (restore) / output (analyze)
    std::unique_ptr<continuum::Result> result; // output (restore)
    std::shared_ptr<const SpectrumImage> specRestored, specDiff; // output (restore)
    std::array<ModuleState, kRackSize> mods{};                  // the rack as it was when RESTORE was pressed (settings.boxes: the boxes)
    std::shared_ptr<const continuum::Result> check; // input (validate)
    std::unique_ptr<validation::RealSongReport> report;
    validation::AudibleChange audible; // output (restore)
    std::shared_ptr<const std::string> resultText; // output (restore)
    par::Meter meter;                  // how much of the work is done
    std::string error;
    std::atomic<bool> done{false};
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    double seconds = 0.0;
};

struct RestorationModel::SpecJob {
    std::shared_ptr<const AudioBuffer> x;
    std::shared_ptr<const SpectrumImage> image;
    std::atomic<bool> done{false};
};

struct RestorationModel::DetailJob {
    SpectrumKind kind = SpectrumKind::Original;
    std::uint64_t serial = 0; // specSerial_ when it was asked for: an older one shows audio that is gone
    std::shared_ptr<const AudioBuffer> x;
    std::shared_ptr<const continuum::Result> result; // B and C
    double startSec = 0.0, lenSec = 0.0;
    SpectrumImage image;
    std::atomic<bool> done{false};
};

RestorationModel::RestorationModel(StudioSession& session, PlaybackEngine& engine) : session_(session), engine_(engine) {
    dna_.fill(true);
    engine_.setInputGainDb(0.0);
    engine_.setOutputGainDb(0.0);
}

// A running job owns everything it touches through its shared_ptr and finishes on its own.
RestorationModel::~RestorationModel() {
    engine_.publish(Slot::Restored, nullptr);
    engine_.publish(Slot::Solo, nullptr);
}

void RestorationModel::retire(std::unique_ptr<Track> t) {
    if (t) retired_.push_back({std::move(t), std::chrono::steady_clock::now()});
}

void RestorationModel::resetForSong() {
    // StudioSession already unpublished the restored and solo slots with the audio callback stopped.
    auto_ = AutoStep::Off; // a new song never inherits an auto run
    autoMsg_.clear();
    autoFiles_.clear();
    autoStopRequested_ = false;
    engine_.publish(Slot::Restored, nullptr);
    engine_.publish(Slot::Solo, nullptr);
    retire(std::move(restored_));
    retire(std::move(solo_track_));
    job_.reset();
    plan_.reset();
    result_.reset();
    versions_.clear();
    current_ = -1;
    restoreCounter_ = 0;
    specOriginal_.reset();
    specRestored_.reset();
    specDiff_.reset();
    specJob_.reset();
    ++specSerial_;
    detail_.reset();
    detailJob_.reset();
    boxes_.clear(); // they were drawn on the other song
    restoredOv_.reset();
    diffOv_.reset();
    validation_.reset();
    diagnosis_.reset();
    removedDb_ = -400.0;
    repaired_ = false;
    solo_ = 0;
    error_.clear();
    state_ = WorkState::Idle;
    source_ = session_.originalAudio();
    loudRestored_ = {};
    loudOriginal_ = {};
    if (source_) {
        measureLoudness(false);
        // the spectrogram is display only: it reads the song, it never changes it
        auto sj = std::make_shared<SpecJob>();
        sj->x = source_;
        specJob_ = sj;
        std::thread([sj] {
            sj->image = std::make_shared<const SpectrumImage>(computeSpectrum(*sj->x));
            sj->done.store(true, std::memory_order_release);
        }).detach();
    }
    // a new song starts in the zero state (spec Section 30)
    resetZeroState();
}

void RestorationModel::measureLoudness(bool restored) {
    const AudioBuffer* a = nullptr;
    AudioBuffer tmp;
    if (restored) {
        if (!result_) return;
        a = &result_->restored;
    } else {
        if (!source_) return;
        a = source_.get();
    }
    LoudnessView v;
    v.valid = true;
    v.lufs = budget::integratedLoudness(*a);
    v.lra = budget::loudnessRange(*a);
    v.truePeakDbtp = validation::truePeakDbtp(*a);
    (restored ? loudRestored_ : loudOriginal_) = v;
}

double RestorationModel::matchedDb(bool restored) const {
    if (!result_ || !loudOriginal_.valid || !loudRestored_.valid || loudOriginal_.lufs < -60.0 || loudRestored_.lufs < -60.0) return 0.0;
    const double louder = loudRestored_.lufs - loudOriginal_.lufs; // of AFTER
    if (std::fabs(louder) < 0.05) return 0.0;                       // the same already: both play untouched
    return restored ? std::min(0.0, -louder) : std::min(0.0, louder);
}

void RestorationModel::applyGains() {
    engine_.setInputGainDb(matched_ ? matchedDb(false) : inGainDb_);
    engine_.setOutputGainDb(matched_ ? matchedDb(true) : outGainDb_);
}

void RestorationModel::setMatchedListening(bool on) {
    if (matched_ == on) return;
    matched_ = on;
    applyGains();
}

bool RestorationModel::update() {
    bool changed = false;
    if (session_.songSerial() != serial_) {
        serial_ = session_.songSerial();
        resetForSong();
        changed = true;
    }
    const auto now = std::chrono::steady_clock::now();
    while (!retired_.empty() && now - retired_.front().at > std::chrono::seconds(1)) retired_.pop_front();
    if (specJob_ && specJob_->done.load(std::memory_order_acquire)) {
        specOriginal_ = specJob_->image;
        specJob_.reset();
        ++specSerial_;
        changed = true;
    }
    if (detailJob_ && detailJob_->done.load(std::memory_order_acquire)) {
        detail_ = std::move(detailJob_);
        ++detailSerial_;
        changed = true;
    }
    if (job_ && job_->done.load(std::memory_order_acquire)) {
        auto j = std::move(job_);
        lastJobSeconds_ = j->seconds;
        changed = true;
        if (!j->error.empty()) {
            error_ = j->error;
            state_ = plan_ ? (result_ ? resultState() : WorkState::Analyzed) : WorkState::Failed;
            if (j->kind != Job::Kind::Validate && !plan_) state_ = WorkState::Failed;
        } else if (j->kind == Job::Kind::Analyze) {
            plan_ = std::move(j->plan);
            state_ = WorkState::Analyzed;
            error_.clear();
        } else if (j->kind == Job::Kind::Restore) {
            plan_ = std::make_unique<continuum::Plan>(*j->plan); // the approved copy
            RestoreVersion v;
            v.plan = std::shared_ptr<const continuum::Plan>(std::move(j->plan));
            v.result = std::shared_ptr<const continuum::Result>(std::move(j->result));
            v.restoredSpectrum = j->specRestored;
            v.differenceSpectrum = j->specDiff;
            std::string slots;
            for (std::size_t i = 0; i < j->mods.size(); ++i) {
                v.power[i] = j->mods[i].power;
                v.strengthPct[i] = j->mods[i].strengthPct;
            }
            v.boxes = j->settings.boxes;
            for (const auto& a : v.plan->actions)
                if (a.approved) slots += (slots.empty() ? "" : ", ") + a.id;
            v.seconds = j->seconds;
            v.audible = j->audible;
            v.report = j->resultText;
            v.label = "Restore " + std::to_string(++restoreCounter_) + ": " + slots + " (master " + fmt1(j->mods.back().power ? j->mods.back().strengthPct : 0.0) + "%)";
            // a new restore drops anything that was undone (no redo past a new version), and keeps the newest few
            if (current_ + 1 < static_cast<int>(versions_.size())) versions_.erase(versions_.begin() + (current_ + 1), versions_.end());
            versions_.push_back(std::move(v));
            while (static_cast<int>(versions_.size()) > kMaxRestoreVersions) versions_.erase(versions_.begin());
            activateVersion(static_cast<int>(versions_.size()) - 1);
            error_.clear();
        } else {
            validation_ = std::move(j->report);
            error_.clear();
        }
        if (autoRunning()) advanceAuto();
    }
    followProgress();
    return changed;
}

namespace {
// What the steps of AUTO RESTORE take, measured on 102 s pieces of 15 real songs (1.3.3): scan 27%, repair 36%, check 37%. Only the start
// of the count depends on it: the time left follows how fast this song really goes.
constexpr double kAutoPart[3] = {0.27, 0.36, 0.37};
} // namespace

void RestorationModel::followProgress() {
    if (!job_) { progress_ = {}; finishAt_ = -1.0; return; }
    const auto now = std::chrono::steady_clock::now();
    const bool autoRun = autoRunning();
    if (!progress_.running) {
        progress_ = {};
        progress_.running = true;
        progressFrom_ = progressAt_ = now;
        finishAt_ = -1.0;
    }
    const int step = auto_ == AutoStep::Restoring ? 1 : auto_ == AutoStep::Validating ? 2 : 0;
    const double before = !autoRun ? 0.0 : step == 0 ? 0.0 : step == 1 ? kAutoPart[0] : kAutoPart[0] + kAutoPart[1];
    const double share = std::clamp(before + (autoRun ? kAutoPart[step] : 1.0) * std::clamp(job_->meter.share(), 0.0, 1.0), 0.0, 1.0);
    progress_.share = std::max(progress_.share, share); // never goes back
    const double elapsed = std::chrono::duration<double>(now - progressFrom_).count(), dt = std::chrono::duration<double>(now - progressAt_).count();
    progressAt_ = now;
    if (elapsed < 2.0 || share < 0.02) return; // too early to say
    const double finish = elapsed / share;
    finishAt_ = finishAt_ < 0.0 ? finish : finishAt_ + (finish - finishAt_) * std::min(1.0, dt / 5.0); // follows within about 5 s, so the number does not jump about
    progress_.secondsLeft = std::max(0.0, finishAt_ - elapsed);
}

std::string timeLeftText(double s) {
    if (s < 0.0) return "working out the time";
    if (s < 5.0) return "almost done";
    if (s < 55.0) return "about " + std::to_string(5 * static_cast<int>(s / 5.0 + 0.999)) + " seconds left";
    if (s < 90.0) return "about 1 minute left";
    return "about " + std::to_string(static_cast<int>(s / 60.0 + 0.5)) + " minutes left";
}

std::string RestorationModel::repairedList() const {
    if (!result_) return {};
    std::vector<std::string> items;
    for (const auto& st : result_->stages) {
        if (st.status.rfind("kept", 0) != 0 && st.status.rfind("backed off", 0) != 0) continue;
        const auto n = st.eventsAtRun;
        const auto count = [&](const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); };
        std::string t;
        if (st.id == "declip") t = "clipped peaks";
        else if (st.id == "declick") t = count("click", "clicks");
        else if (st.id == "decrackle") t = count("crackle", "crackles");
        else if (st.id == "dethump") t = count("thump", "thumps");
        else if (st.id == "dropout") t = count("dropout", "dropouts");
        else if (st.id == "hum") t = "hum";
        else if (st.id == "alias") t = "mirror tones";
        else if (st.id == "comb") t = "comb ringing";
        else if (st.id == "surgeon") t = count("box you drew", "boxes you drew");
        else if (st.id == "denoise") t = "hiss";
        else if (st.id == "spectral") { // the S sounds are counted; the rest of that step is not
            const std::size_t ss = result_->budgetBasis.sSounds.size();
            if (!ss) items.emplace_back("haze");
            t = ss ? std::to_string(ss) + (ss == 1 ? " harsh S sound" : " harsh S sounds") : "ringing";
        }
        else if (st.id == "warble") t = "warble";
        else if (st.id == "stereo") t = "stereo faults";
        else t = st.name;
        items.push_back(t);
    }
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) out += (i == 0 ? "" : i + 1 == items.size() ? " and " : ", ") + items[i];
    return out;
}

Summary RestorationModel::summary() const {
    Summary s;
    if (job_ || !source_) return s;
    static const char* clean = "This song was already clean.";
    static const char* same = "You probably won't hear a difference.";
    if (result_) {
        s.ready = true;
        const auto* v = version(current_);
        const bool heard = !v || v->audible.probablyHeard;
        if (!repaired_) {
            s.nothingToHear = true;
            s.headline = "Nothing was changed. Your song is exactly as it was.";
            s.detail = "The repairs it tried did not pass the safety checks, so none was used.";
            s.file = autoFiles_.empty() ? "No new file was saved." : "No new song was saved, only the reports.";
        } else {
            const std::string list = repairedList();
            s.nothingToHear = !heard;
            s.headline = heard ? "Done. Fixed: " + list : clean;
            s.detail = heard ? "Press BEFORE and AFTER to compare. Both play at the same loudness." : std::string(same) + " Only tiny things were touched: " + list + ".";
            s.saved = v && !v->savedAs.empty();
            s.file = !s.saved ? "Not saved yet: press EXPORT on the ADVANCED screen."
                   : heard    ? "New file: " + v->savedAs
                              : "A new file was saved anyway: " + v->savedAs;
        }
        if (validation_) {
            s.warning = validation::warningText(*validation_);
            s.reason = validation::warningReason(*validation_);
            s.spots = validation_->spots;
        }
        return s;
    }
    if (!plan_) return s;
    s.ready = true;
    bool any = false;
    for (const auto& a : plan_->actions) any = any || (a.proposed && (!a.generative || generative_));
    if (!any) {
        s.nothingToHear = true;
        s.headline = clean;
        s.detail = std::string(same) + " The scan found nothing to fix.";
        s.file = "No new file was saved. Your song is as it was.";
    }
    return s;
}

std::expected<void, std::string> RestorationModel::startAuto() {
    if (job_) return std::unexpected("busy: wait for the current job");
    if (!session_.song().loaded) return std::unexpected("open a song first");
    autoFiles_.clear();
    autoMsg_.clear();
    autoStopRequested_ = false;
    error_.clear();
    if (auto r = startAnalyze(); !r) {
        auto_ = AutoStep::Failed;
        autoMsg_ = r.error();
        return r;
    }
    auto_ = AutoStep::Analyzing;
    return {};
}

void RestorationModel::stopAuto() {
    if (autoRunning()) autoStopRequested_ = true;
}

void RestorationModel::advanceAuto() {
    // called from update() right after a job of the auto run has been adopted
    auto fail = [&](const std::string& why) {
        auto_ = AutoStep::Failed;
        autoMsg_ = why;
    };
    if (!error_.empty()) return fail(error_);
    if (autoStopRequested_) {
        auto_ = AutoStep::Stopped;
        autoMsg_ = "Stopped. Everything done so far is kept; nothing was exported.";
        return;
    }
    switch (auto_) {
    case AutoStep::Analyzing: {
        int approved = 0;
        for (const auto& l : planLines()) {
            if (!l.proposed || (l.generative && !generative_)) continue;
            if (setPlanLineApproved(l.slot, true)) ++approved;
        }
        if (approved == 0) {
            auto_ = AutoStep::NothingToDo;
            autoMsg_ = "This song was already clean. You probably won't hear a difference. The scan found nothing to repair; nothing was written.";
            return;
        }
        auto& master = mods_[static_cast<std::size_t>(kRackSize - 1)];
        master.power = true;
        if (master.strengthPct <= 0.0) master.strengthPct = 100.0;
        if (auto r = startRestore(); !r) return fail(r.error());
        auto_ = AutoStep::Restoring;
        return;
    }
    case AutoStep::Restoring:
        if (!result_) return fail("the restore produced no result");
        if (auto r = startValidate(); !r) return fail(r.error());
        auto_ = AutoStep::Validating;
        return;
    case AutoStep::Validating: {
        auto files = exportAll();
        if (!files) return fail("export failed: " + files.error());
        autoFiles_ = std::move(*files);
        auto_ = AutoStep::Done;
        int kept = 0, total = 0;
        for (const auto& a : plan_->actions) total += a.approved; // plan_ is the approved copy the restore ran
        for (const auto& st : result_->stages)
            if (st.status.rfind("kept", 0) == 0 || st.status.rfind("backed off", 0) == 0) ++kept;
        if (!repaired_)
            autoMsg_ = "Done, but nothing was repaired: no repair passed the safety checks, so the song is as it was. Only the reports were saved next to the song (" +
                       std::to_string(autoFiles_.size()) + " files).";
        else {
            const auto r = summary();
            autoMsg_ = std::string(r.nothingToHear ? "Done. This song was already clean. You probably won't hear a difference. " : "Done. ") + (r.warning.empty() ? "" : r.warning + " ") +
                       std::to_string(kept) + " of " + std::to_string(total) + " repairs kept (removed " + fmt1(removedDb_) +
                       " dB re song). Next: compare A and B. The files are next to your song (" + std::to_string(autoFiles_.size()) + ").";
        }
        return;
    }
    default:
        return;
    }
}

std::string RestorationModel::autoText() const {
    switch (auto_) {
    case AutoStep::Off: return {};
    case AutoStep::Analyzing: return "AUTO 1/4: scanning the whole song with every engine...";
    case AutoStep::Restoring: return "AUTO 2/4: repairing what the scan found (every stage checked against the Musical DNA)...";
    case AutoStep::Validating: return "AUTO 3/4: measuring the result against the original...";
    case AutoStep::Done:
    case AutoStep::NothingToDo:
    case AutoStep::Stopped: return autoMsg_;
    case AutoStep::Failed: return "AUTO stopped: " + autoMsg_;
    }
    return {};
}

bool RestorationModel::waitIdle(double timeoutSeconds) {
    const auto t0 = std::chrono::steady_clock::now();
    while (busy()) {
        update();
        if (!busy()) break;
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > timeoutSeconds) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    update();
    return true;
}

void RestorationModel::activateVersion(int index) {
    current_ = index;
    validation_.reset();
    if (index < 0) {
        result_.reset();
        specRestored_.reset();
        specDiff_.reset();
        restoredOv_.reset();
        diffOv_.reset();
        removedDb_ = -400.0;
        repaired_ = false;
        loudRestored_ = {};
        publishRestored(); // unpublishes
        if (engine_.requestedSource() == Source::Restored || engine_.requestedSource() == Source::RestoredDifference ||
            engine_.requestedSource() == Source::Solo)
            engine_.selectSource(Source::Before);
        state_ = plan_ ? WorkState::Analyzed : WorkState::Idle;
    } else {
        const auto& v = versions_[static_cast<std::size_t>(index)];
        result_ = v.result;
        specRestored_ = v.restoredSpectrum;
        specDiff_ = v.differenceSpectrum;
        for (std::size_t i = 0; i < mods_.size(); ++i) {
            mods_[i].power = v.power[i];
            mods_[i].strengthPct = v.strengthPct[i];
        }
        boxes_ = v.boxes;
        replanBoxes();
        publishRestored();
        measureLoudness(true);
        state_ = resultState();
    }
    applyGains();
    ++specSerial_;
}

bool RestorationModel::canUndo() const noexcept { return !job_ && current_ >= 0; }
bool RestorationModel::canRedo() const noexcept { return !job_ && current_ + 1 < static_cast<int>(versions_.size()); }

std::expected<void, std::string> RestorationModel::undo() {
    if (job_) return std::unexpected("busy: wait for the current job");
    if (current_ < 0) return std::unexpected("nothing to undo: you are hearing the original");
    activateVersion(current_ - 1);
    return {};
}

std::expected<void, std::string> RestorationModel::redo() {
    if (job_) return std::unexpected("busy: wait for the current job");
    if (current_ + 1 >= static_cast<int>(versions_.size())) return std::unexpected("nothing to redo");
    activateVersion(current_ + 1);
    return {};
}

const RestoreVersion* RestorationModel::version(int i) const {
    if (i < 0 || i >= static_cast<int>(versions_.size())) return nullptr;
    return &versions_[static_cast<std::size_t>(i)];
}

const SpectrumImage* RestorationModel::spectrum(SpectrumKind k) const {
    switch (k) {
    case SpectrumKind::Original: return specOriginal_.get();
    case SpectrumKind::Restored: return specRestored_.get();
    case SpectrumKind::Difference: return specDiff_.get();
    }
    return nullptr;
}

bool RestorationModel::spectrumPending() const noexcept { return static_cast<bool>(specJob_); }

const SpectrumImage* RestorationModel::spectrumDetail(SpectrumKind k, double startSec, double lenSec) {
    if (!source_ || !(lenSec > 0.0) || (k != SpectrumKind::Original && !result_)) return nullptr;
    const double song = source_->durationSeconds();
    const double from = std::max(0.0, startSec), to = std::min(song, startSec + lenSec);
    const bool mine = detail_ && detail_->kind == k && detail_->serial == specSerial_ && detail_->image.valid();
    const bool covers = mine && detail_->startSec <= from && detail_->startSec + detail_->lenSec >= to;
    // measured half as wide again as the view, so scrolling and small zooms need no new one
    if (!detailJob_ && !(covers && detail_->lenSec <= 3.0 * lenSec)) {
        auto j = std::make_shared<DetailJob>();
        j->kind = k;
        j->serial = specSerial_;
        j->x = source_;
        if (k != SpectrumKind::Original) j->result = result_;
        j->startSec = std::max(0.0, from - 0.25 * lenSec);
        j->lenSec = std::min(song, to + 0.25 * lenSec) - j->startSec;
        detailJob_ = j;
        std::thread([j] {
            const AudioBuffer& a = j->kind == SpectrumKind::Restored ? j->result->restored : *j->x;
            j->image = computeSpectrumStretch(a, j->kind == SpectrumKind::Difference ? &j->result->restored : nullptr, j->startSec, j->lenSec);
            j->done.store(true, std::memory_order_release);
        }).detach();
    }
    return covers ? &detail_->image : nullptr;
}

// ------------------------------------------------------------------ boxes (module 13)

namespace {
const char* const kBoxBusy = "busy: wait for the current job, then change the boxes";
}

void RestorationModel::replanBoxes() {
    if (!plan_ || !source_) return;
    continuum::Settings s; // at full strength, as the scan proposes
    s.boxes = boxes_;
    if (auto r = continuum::replanBoxes(*plan_, *source_, s); !r) error_ = r.error();
}

std::expected<int, std::string> RestorationModel::addBox(const surgeon::Box& b) {
    if (job_) return std::unexpected(kBoxBusy);
    if (!source_) return std::unexpected("open a song first");
    const auto fitted = surgeon::fitBox(b, source_->durationSeconds(), source_->sampleRate());
    if (!fitted) return std::unexpected(fitted.error());
    boxes_.push_back(*fitted);
    replanBoxes();
    if (!planLineApproved("surgeon")) (void)setPlanLineApproved("surgeon", true);
    return static_cast<int>(boxes_.size()) - 1;
}

std::expected<void, std::string> RestorationModel::setBox(int index, const surgeon::Box& b) {
    if (job_) return std::unexpected(kBoxBusy);
    if (index < 0 || index >= static_cast<int>(boxes_.size())) return std::unexpected("no such box");
    const auto fitted = surgeon::fitBox(b, source_->durationSeconds(), source_->sampleRate());
    if (!fitted) return std::unexpected(fitted.error());
    boxes_[static_cast<std::size_t>(index)] = *fitted;
    replanBoxes();
    return {};
}

std::expected<void, std::string> RestorationModel::removeBox(int index) {
    if (job_) return std::unexpected(kBoxBusy);
    if (index < 0 || index >= static_cast<int>(boxes_.size())) return std::unexpected("no such box");
    boxes_.erase(boxes_.begin() + index);
    replanBoxes();
    return {};
}

std::expected<void, std::string> RestorationModel::clearBoxes() {
    if (job_) return std::unexpected(kBoxBusy);
    boxes_.clear();
    replanBoxes();
    return {};
}

void RestorationModel::publishRestored() {
    engine_.publish(Slot::Restored, nullptr);
    engine_.publish(Slot::Solo, nullptr);
    retire(std::move(restored_));
    retire(std::move(solo_track_));
    solo_ = 0;
    if (!result_) return;
    restored_ = makeTrack(result_->restored);
    restoredOv_ = std::make_unique<Overview>(buildOverview(*restored_));
    if (const Track* o = session_.track(Slot::Original)) diffOv_ = std::make_unique<Overview>(buildDifferenceOverview(*o, *restored_));
    removedDb_ = validation::correctionEnergyDb(*source_, result_->restored);
    repaired_ = continuum::repairedAnything(*source_, *result_);
    engine_.publish(Slot::Restored, restored_.get());
}

// ------------------------------------------------------------------ rack

const ModuleState& RestorationModel::module(int number) const {
    static const ModuleState none{};
    if (number < 1 || number > kRackSize) return none;
    return mods_[static_cast<std::size_t>(number - 1)];
}

std::vector<int> RestorationModel::linkedModules(int number) const {
    std::vector<int> v;
    if (number < 1 || number > kRackSize) return v;
    const auto& m = info(number);
    if (m.kind != ModuleKind::Engine) return v;
    for (const auto& r : kRackTable)
        if (r.number != number && r.kind == ModuleKind::Engine && std::string(r.slot) == m.slot) v.push_back(r.number);
    return v;
}

std::expected<void, std::string> RestorationModel::setPower(int number, bool on) {
    if (number < 1 || number > kRackSize) return std::unexpected("no such module");
    const auto& m = info(number);
    if (m.kind == ModuleKind::NotBuilt) return std::unexpected(std::string(m.name) + ": " + m.role);
    if (m.kind == ModuleKind::Off) return std::unexpected(std::string(m.name) + " is off in this version. " + m.role);
    if (m.kind == ModuleKind::Service) return std::unexpected(std::string(m.name) + " is always on: it only records, it never changes audio");
    if (on && m.kind == ModuleKind::Engine && std::string(m.slot) == "air" && !generative_)
        return std::unexpected("ATMOS AIR REBUILD synthesises new content: allow generative reconstruction first");
    mods_[static_cast<std::size_t>(number - 1)].power = on;
    for (int k : linkedModules(number)) mods_[static_cast<std::size_t>(k - 1)].power = on;
    return {};
}

std::expected<void, std::string> RestorationModel::setStrength(int number, double pct) {
    if (number < 1 || number > kRackSize) return std::unexpected("no such module");
    const auto& m = info(number);
    if (m.kind == ModuleKind::Off) return std::unexpected(std::string(m.name) + " is off in this version. " + m.role);
    if (m.kind == ModuleKind::NotBuilt || m.kind == ModuleKind::Service) return std::unexpected(std::string(m.name) + " has no strength control");
    if (!(pct >= 0.0 && pct <= 100.0)) return std::unexpected("strength must be 0-100%");
    mods_[static_cast<std::size_t>(number - 1)].strengthPct = pct;
    for (int k : linkedModules(number)) mods_[static_cast<std::size_t>(k - 1)].strengthPct = pct;
    return {};
}

void RestorationModel::bypassAll() {
    for (auto& m : mods_) m.power = false;
}

void RestorationModel::resetZeroState() {
    for (auto& m : mods_) m = ModuleState{};
    dna_.fill(true);
    deep_ = false;
    generative_ = false;
    setInputGainDb(0.0);
    setOutputGainDb(0.0);
}

double RestorationModel::masterPct() const {
    const auto& m = mods_[static_cast<std::size_t>(kRackSize - 1)];
    return m.power ? m.strengthPct : 0.0;
}

std::vector<std::string> RestorationModel::presetNames() {
    return {"Zero state", "Gentle (Continuum)", "Deep (Continuum)", "Clicks only", "Diagnosis suggestion"};
}

std::expected<void, std::string> RestorationModel::applyPreset(const std::string& name) {
    auto on = [&](std::initializer_list<int> ns) {
        for (int n : ns) {
            (void)setPower(n, true);
            (void)setStrength(n, 100.0);
        }
    };
    if (name == "Zero state") {
        resetZeroState();
        return {};
    }
    if (name == "Diagnosis suggestion") return applyDiagnosis();
    if (name == "Gentle (Continuum)" || name == "Deep (Continuum)") {
        resetZeroState();
        deep_ = name[0] == 'D';
        on({1, 5, 7, 27}); // the auto-chain's stages that Continuum has: spectral cleanup, clicks, clipping
        return {};
    }
    if (name == "Clicks only") {
        resetZeroState();
        on({1, 2, 3, 27});
        return {};
    }
    return std::unexpected("unknown preset '" + name + "'");
}

void RestorationModel::setInputGainDb(double db) {
    inGainDb_ = std::clamp(db, -24.0, 24.0);
    applyGains();
}

void RestorationModel::setOutputGainDb(double db) {
    outGainDb_ = std::clamp(db, -24.0, 24.0);
    applyGains();
}

continuum::Settings RestorationModel::settings() const {
    continuum::Settings s;
    s.strength = masterPct() / 100.0;
    s.deepSpectral = deep_;
    s.allowGenerative = generative_;
    s.allowTransientRepair = mods_[14].power; // TRANSIENT FORGE (module 15) is scanned only when switched on
    s.allowGlue = mods_[25].power;            // GLUE BUS (module 26): a finish, scanned only when switched on
    s.boxes = boxes_;                         // SPECTRAL SURGEON (module 13) works only inside these
    for (const auto& r : kRackTable) {
        if (r.kind != ModuleKind::Engine) continue;
        const auto& m = mods_[static_cast<std::size_t>(r.number - 1)];
        s.slotStrength[r.slot] = m.power ? m.strengthPct / 100.0 : 0.0; // linked modules always agree
    }
    for (int g = 0; g < kDnaGroups; ++g)
        if (!dna_[static_cast<std::size_t>(g)])
            for (const auto& c : dnaGroupCriteria(static_cast<DnaGroup>(g))) s.dna.overrides.disabled.insert(c);
    return s;
}

// ------------------------------------------------------------------ work

bool RestorationModel::busy() const noexcept { return static_cast<bool>(job_); }

double RestorationModel::jobSeconds() const {
    if (job_) return std::chrono::duration<double>(std::chrono::steady_clock::now() - job_->started).count();
    return lastJobSeconds_;
}

std::string RestorationModel::statusText() const {
    if (!source_) return "No song loaded. IMPORT a song to begin (nothing is processed until you ask).";
    if (job_) {
        const char* what = job_->kind == Job::Kind::Analyze ? "Analyzing the whole song with every engine (nothing is changed)"
                         : job_->kind == Job::Kind::Restore ? "Restoring: every stage is checked against the Musical DNA and the correction budget"
                                                             : "Validating the restored song against the original";
        return std::string(what) + "... " + fmt1(jobSeconds()) + " s";
    }
    if (!error_.empty()) return "Problem: " + error_;
    switch (state_) {
    case WorkState::Idle: return "Song loaded. Zero state: every module is bypassed. ANALYZE to scan the whole song.";
    case WorkState::Analyzing: return "Analyzing...";
    case WorkState::Analyzed:
        if (const auto r = summary(); !r.headline.empty()) return "Scan done. " + r.headline + " " + r.detail;
        return "Scan done. Next: tick what you want fixed in the RESTORATION PLAN, then press RESTORE.";
    case WorkState::Restoring: return "Restoring...";
    case WorkState::Restored:
        return std::string(summary().nothingToHear ? "Restored. This song was already clean. You probably won't hear a difference. "
                           : summary().saved       ? "Restored and saved. Next: compare A ORIGINAL and B RESTORED. "
                                                   : "Restored. Next: compare A ORIGINAL and B RESTORED, then press EXPORT. ") +
               "Removed: " + fmt1(removedDb_) + " dB re the song.";
    case WorkState::NothingRepaired:
        return "Nothing was repaired: no repair passed the safety checks, so the song is as it was (B is the same as A). EXPORT saves only the reports.";
    case WorkState::Failed: return "Failed: " + error_;
    }
    return "";
}

std::expected<void, std::string> RestorationModel::startAnalyze() {
    if (job_) return std::unexpected("busy: wait for the current job");
    if (!source_) return std::unexpected("no song loaded");
    auto j = std::make_shared<Job>();
    j->kind = Job::Kind::Analyze;
    j->x = source_;
    // The scan proposes at full strength so the plan shows everything; the rack's strengths apply at RESTORE.
    j->settings = settings();
    j->settings.strength = 1.0;
    j->settings.slotStrength.clear();
    job_ = j;
    if (!autoRunning()) auto_ = AutoStep::Off; // a job of its own: what an earlier AUTO RESTORE said is over
    state_ = WorkState::Analyzing;
    error_.clear();
    plan_.reset();
    result_.reset();
    versions_.clear();
    current_ = -1;
    specRestored_.reset();
    specDiff_.reset();
    ++specSerial_;
    diagnosis_.reset();
    validation_.reset();
    engine_.publish(Slot::Restored, nullptr);
    engine_.publish(Slot::Solo, nullptr);
    retire(std::move(restored_));
    retire(std::move(solo_track_));
    restoredOv_.reset();
    diffOv_.reset();
    loudRestored_ = {};
    solo_ = 0;
    std::thread([j] {
        const par::Watch watch(&j->meter);
        auto p = continuum::analyze(*j->x, j->settings);
        if (p) j->plan = std::make_unique<continuum::Plan>(std::move(*p));
        else j->error = p.error();
        j->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - j->started).count();
        j->done.store(true, std::memory_order_release);
    }).detach();
    return {};
}

std::expected<void, std::string> RestorationModel::startRestore() {
    if (job_) return std::unexpected("busy: wait for the current job");
    if (!plan_) return std::unexpected("ANALYZE the song first");
    if (masterPct() <= 0.0) return std::unexpected("CONTINUUM (MASTER) is off or at 0%: switch it on and raise it");
    const auto s = settings();
    // Opt-in modules (14 SPACE RECLAIM, 15 TRANSIENT FORGE, 26 GLUE BUS) are only scanned when they are on at ANALYZE,
    // and 06 ATMOS AIR REBUILD is only planned when generative reconstruction was allowed at ANALYZE. Switched on
    // afterwards they would silently do nothing, so say so instead.
    for (const auto& a : plan_->actions) {
        const auto it = s.slotStrength.find(a.id);
        if (it == s.slotStrength.end() || it->second <= 0.0) continue;
        const bool notScanned = a.abstainReason.rfind("off unless you switch it on", 0) == 0;
        const bool generativeLater = s.allowGenerative && a.abstainReason.rfind("generative", 0) == 0; // allowed after the scan
        if (!notScanned && !generativeLater) continue;
        std::string mod;
        for (const auto& r : kRackTable)
            if (r.kind == ModuleKind::Engine && a.id == r.slot) mod = std::string(r.number < 10 ? "0" : "") + std::to_string(r.number) + " " + r.name;
        return std::unexpected(mod + (notScanned ? " was switched on after the scan, so it has not measured this song yet"
                                                 : " was allowed after the scan, so the plan has no step for it yet") +
                               ": press ANALYZE again, then RESTORE");
    }
    std::string approve;
    for (const auto& a : plan_->actions) {
        const auto it = s.slotStrength.find(a.id);
        if (it == s.slotStrength.end() || it->second <= 0.0 || !a.proposed) continue;
        approve += (approve.empty() ? "" : ",") + a.id;
    }
    if (approve.empty()) return std::unexpected("no switched-on module has anything to repair (zero state: nothing is processed)");
    auto plan = std::make_unique<continuum::Plan>(*plan_);
    for (auto& a : plan->actions) a.approved = false;
    if (auto r = continuum::approve(*plan, approve); !r) return std::unexpected(r.error());
    auto j = std::make_shared<Job>();
    j->kind = Job::Kind::Restore;
    j->x = source_;
    j->mods = mods_;
    j->settings = s;
    j->plan = std::move(plan);
    job_ = j;
    if (!autoRunning()) auto_ = AutoStep::Off;
    state_ = WorkState::Restoring;
    error_.clear();
    std::thread([j] {
        const par::Watch watch(&j->meter);
        std::expected<continuum::Result, std::string> r = [&] {
            const par::Share part(0.97);
            return continuum::execute(*j->x, *j->plan, j->settings);
        }();
        if (r) {
            j->result = std::make_unique<continuum::Result>(std::move(*r));
            par::together({[&] { j->specRestored = std::make_shared<const SpectrumImage>(computeSpectrum(j->result->restored)); },
                           [&] { j->specDiff = std::make_shared<const SpectrumImage>(computeSpectrum(*j->x, &j->result->restored)); },
                           [&] { j->audible = validation::audibleChange(*j->x, j->result->restored); },
                           [&] { j->resultText = std::make_shared<const std::string>(reportOf(*j->result)); }});
        } else {
            j->error = r.error();
        }
        j->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - j->started).count();
        j->done.store(true, std::memory_order_release);
    }).detach();
    return {};
}

std::expected<void, std::string> RestorationModel::startValidate() {
    if (job_) return std::unexpected("busy: wait for the current job");
    if (!result_) return std::unexpected("RESTORE first: there is nothing to validate yet");
    auto j = std::make_shared<Job>();
    j->kind = Job::Kind::Validate;
    j->x = source_;
    j->check = result_;
    job_ = j;
    std::thread([j] {
        const par::Watch watch(&j->meter);
        auto r = validation::validateRealSong(*j->x, j->check->restored, &j->check->budgetBasis, j->check->dnaSettings);
        if (r) j->report = std::make_unique<validation::RealSongReport>(std::move(*r));
        else j->error = r.error();
        j->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - j->started).count();
        j->done.store(true, std::memory_order_release);
    }).detach();
    return {};
}

// ------------------------------------------------------------------ plan

std::vector<PlanLine> RestorationModel::planLines() const {
    std::vector<PlanLine> out;
    if (!plan_) return out;
    for (const auto& a : plan_->actions) {
        PlanLine l;
        l.slot = a.id;
        l.label = a.name;
        l.proposed = a.proposed;
        l.generative = a.generative;
        l.abstain = a.abstainReason;
        if (a.id == "spectral" || a.id == "warble") l.amount = std::to_string(a.regionsSec.size()) + " regions";
        else if (a.id == "surgeon") l.amount = std::to_string(a.actionable) + (a.actionable == 1 ? " box" : " boxes");
        else if (a.scale == continuum::Scale::Global && a.actionable > 0) l.amount = "continuous";
        else l.amount = std::to_string(a.actionable) + " events";
        for (const auto& r : kRackTable)
            if (r.kind == ModuleKind::Engine && a.id == r.slot) l.modules.push_back(r.number);
        out.push_back(std::move(l));
    }
    return out;
}

std::string RestorationModel::planText() const { return plan_ ? continuum::toPlainText(*plan_) : std::string(); }

std::expected<void, std::string> RestorationModel::setPlanLineApproved(const std::string& slot, bool on) {
    for (const auto& r : kRackTable) {
        if (r.kind != ModuleKind::Engine || slot != r.slot) continue;
        if (auto p = setPower(r.number, on); !p) return p;
        if (on && mods_[static_cast<std::size_t>(r.number - 1)].strengthPct <= 0.0) (void)setStrength(r.number, 100.0);
        if (on) {
            auto& master = mods_[static_cast<std::size_t>(kRackSize - 1)];
            master.power = true;
            if (master.strengthPct <= 0.0) master.strengthPct = 100.0;
        }
        return {};
    }
    return std::unexpected("no rack module uses '" + slot + "'");
}

bool RestorationModel::planLineApproved(const std::string& slot) const {
    for (const auto& r : kRackTable)
        if (r.kind == ModuleKind::Engine && slot == r.slot) {
            const auto& m = mods_[static_cast<std::size_t>(r.number - 1)];
            return m.power && m.strengthPct > 0.0;
        }
    return false;
}

std::string RestorationModel::resultText() const {
    if (!result_) return {};
    const auto* v = version(current_);
    return v && v->report ? *v->report : reportOf(*result_); // never worked out again: the page is drawn many times a second
}

// ------------------------------------------------------------------ solo

bool RestorationModel::hasStage(int number) const {
    if (!result_ || !result_->ledger || number < 1 || number > kRackSize) return false;
    const auto& m = info(number);
    if (m.kind != ModuleKind::Engine) return false;
    for (const auto& st : result_->ledger->stages())
        if (st.id == m.slot) return true;
    return false;
}

std::expected<void, std::string> RestorationModel::setSolo(int number) {
    engine_.publish(Slot::Solo, nullptr);
    retire(std::move(solo_track_));
    if (number == 0) {
        solo_ = 0;
        if (engine_.requestedSource() == Source::Solo) engine_.selectSource(Source::Restored);
        return {};
    }
    if (!hasStage(number)) {
        solo_ = 0;
        return std::unexpected("this module did not change anything in the current restoration");
    }
    const auto& m = info(number);
    for (const auto& st : result_->ledger->stages())
        if (st.id == m.slot) {
            solo_track_ = makeTrack(result_->ledger->stageResidual(st.index));
            break;
        }
    solo_ = number;
    engine_.publish(Slot::Solo, solo_track_.get());
    engine_.selectSource(Source::Solo);
    return {};
}

// ------------------------------------------------------------------ assistant

std::expected<void, std::string> RestorationModel::diagnose(const std::string& description) {
    if (!plan_) return std::unexpected("ANALYZE the song first: the assistant measures the song before it answers");
    diagnosis_ = std::make_unique<diagnostics::Diagnosis>(diagnostics::diagnose(description, *plan_, settings()));
    return {};
}

std::expected<void, std::string> RestorationModel::applyDiagnosis() {
    if (!diagnosis_) return std::unexpected("ask the diagnostic assistant first");
    if (diagnosis_->proposedSlots.empty()) return std::unexpected("the assistant proposes no repair: leave the song as it is");
    bypassAll();
    for (const auto& slot : diagnosis_->proposedSlots)
        if (auto r = setPlanLineApproved(slot, true); !r) return r;
    return {};
}

// ------------------------------------------------------------------ export

std::expected<std::vector<std::string>, std::string> RestorationModel::exportAll(const std::string& folderUtf8) {
    if (!result_ || !source_ || !plan_) return std::unexpected("RESTORE first: there is nothing to export yet");
    namespace fs = std::filesystem;
    const auto& song = session_.song();
    const fs::path songPath = pathFromUtf8(song.path);
    const fs::path dir = folderUtf8.empty() ? songPath.parent_path() : pathFromUtf8(folderUtf8);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string base = pathToUtf8(dir / songPath.stem());
    std::vector<std::string> written;
    EncodeOptions eo;
    eo.format = SampleFormat::Float32;
    const std::string restoredPath = base + "_RESTORED.wav";
    std::error_code eq;
    if (fs::exists(songPath) && fs::equivalent(songPath, pathFromUtf8(restoredPath), eq)) return std::unexpected("refused: would overwrite the original");
    if (repaired_) { // nothing repaired: no file may be called restored
        if (auto r = writeWavUtf8(restoredPath, result_->restored, eo); !r) return std::unexpected(r.error());
        written.push_back(restoredPath);
        if (current_ >= 0) versions_[static_cast<std::size_t>(current_)].savedAs = pathToUtf8(pathFromUtf8(restoredPath).filename());
    }
    if (repaired_ && result_->ledger) {
        if (auto r = writeWavUtf8(base + "_DIFFERENCE.wav", result_->ledger->removedDifference(), eo); !r) return std::unexpected(r.error());
        written.push_back(base + "_DIFFERENCE.wav");
    }
    const std::string txt = planText() + "\n" + resultText() + (validation_ ? "\n" + validation::toPlainText(*validation_) : std::string()) +
                            (diagnosis_ ? "\n" + diagnostics::toPlainText(*diagnosis_) : std::string());
    if (!writeText(pathFromUtf8(base + "_RESTORATION_REPORT.txt"), txt)) return std::unexpected("cannot write the report");
    written.push_back(base + "_RESTORATION_REPORT.txt");
    std::string j = "{\"plan\":" + continuum::toJson(*plan_) + ",\"result\":" + continuum::toJson(*result_);
    if (validation_) j += ",\"validation\":" + validation::toJson(*validation_);
    if (diagnosis_) j += ",\"diagnosis\":" + diagnostics::toJson(*diagnosis_);
    j += "}";
    if (!writeText(pathFromUtf8(base + "_RESTORATION_REPORT.json"), j)) return std::unexpected("cannot write the report");
    written.push_back(base + "_RESTORATION_REPORT.json");
    return written;
}

} // namespace cw::studio
