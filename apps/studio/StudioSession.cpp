#include "apps/studio/StudioSession.h"

#include "apps/studio/Media.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <mutex>
#include <thread>

namespace cw::studio {

namespace {
double toDb(double lin) { return lin > 0.0 ? 20.0 * std::log10(lin) : -400.0; }
const char* presetTag(clean::Preset p) { return p == clean::Preset::GentleClean ? "GENTLE" : "DEEP"; }
Slot slotOf(clean::Preset p) { return p == clean::Preset::GentleClean ? Slot::Gentle : Slot::Deep; }
} // namespace

// ------------------------------------------------------------------ overview

Track toTrack(const AudioBuffer& b) {
    Track t;
    t.channels = b.channels();
    t.frames = b.frames();
    t.sampleRate = b.sampleRate();
    t.interleaved.resize(t.frames * static_cast<std::size_t>(std::max(t.channels, 0)));
    for (int c = 0; c < t.channels; ++c) {
        const auto& x = b.channel(c);
        for (std::size_t i = 0; i < t.frames; ++i)
            t.interleaved[i * static_cast<std::size_t>(t.channels) + static_cast<std::size_t>(c)] = static_cast<float>(x[i]);
    }
    return t;
}

namespace {
template <class Get>
Overview buildOverviewImpl(std::size_t frames, int channels, std::size_t bucket, Get get) {
    Overview ov;
    ov.bucket = std::max<std::size_t>(1, bucket);
    const std::size_t nb = (frames + ov.bucket - 1) / ov.bucket;
    ov.mn.assign(nb, 0.f);
    ov.mx.assign(nb, 0.f);
    for (std::size_t b = 0; b < nb; ++b) {
        const std::size_t f0 = b * ov.bucket, f1 = std::min(frames, f0 + ov.bucket);
        float lo = get(f0, 0), hi = lo;
        for (std::size_t f = f0; f < f1; ++f)
            for (int c = 0; c < channels; ++c) {
                const float v = get(f, c);
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
        ov.mn[b] = lo;
        ov.mx[b] = hi;
    }
    return ov;
}
} // namespace

Overview buildOverview(const Track& t, std::size_t bucket) {
    return buildOverviewImpl(t.frames, t.channels, bucket, [&](std::size_t f, int c) { return t.sample(f, c); });
}

Overview buildDifferenceOverview(const Track& a, const Track& b, std::size_t bucket) {
    const std::size_t n = std::min(a.frames, b.frames);
    const int ch = std::min(a.channels, b.channels);
    return buildOverviewImpl(n, ch, bucket, [&](std::size_t f, int c) { return a.sample(f, c) - b.sample(f, c); });
}

ColumnPeak overviewRange(const Overview& ov, std::size_t f0, std::size_t f1, const Track* raw, const Track* rawMinus) {
    ColumnPeak p;
    if (f1 <= f0 || ov.mn.empty()) return p;
    const std::size_t bk = ov.bucket;
    const std::size_t b0 = f0 / bk, b1 = (f1 + bk - 1) / bk;
    const bool useBuckets = (f1 - f0) >= bk || raw == nullptr;
    if (useBuckets) {
        const std::size_t e = std::min(b1, ov.mn.size());
        if (b0 >= e) return p;
        p.mn = ov.mn[b0];
        p.mx = ov.mx[b0];
        for (std::size_t b = b0 + 1; b < e; ++b) { p.mn = std::min(p.mn, ov.mn[b]); p.mx = std::max(p.mx, ov.mx[b]); }
        return p;
    }
    const std::size_t end = std::min(f1, raw->frames);
    if (f0 >= end) return p;
    bool first = true;
    for (std::size_t f = f0; f < end; ++f)
        for (int c = 0; c < raw->channels; ++c) {
            float v = raw->sample(f, c);
            if (rawMinus) v -= rawMinus->sample(f, c);
            if (first) { p.mn = p.mx = v; first = false; }
            p.mn = std::min(p.mn, v);
            p.mx = std::max(p.mx, v);
        }
    return p;
}

// ------------------------------------------------------------------ render jobs

// AI Rebuild results of the open song, by source stem path: computed by whichever render reaches the stem first
// (the other render waits on the mutex and reuses it).
struct StudioSession::AiCache {
    std::mutex m;
    std::map<std::string, std::shared_ptr<const AudioBuffer>> done;
    std::set<std::string> rejected; // stems whose AI result failed the safety catch
};

struct StudioSession::Job {
    enum : int { Running = 0, Done = 1, Failed = 2 };
    std::atomic<int> state{Running};
    std::chrono::steady_clock::time_point start;
    std::atomic<double> seconds{0.0};
    clean::Preset preset = clean::Preset::GentleClean;
    std::shared_ptr<const AudioBuffer> in;
    AudioBuffer out;
    clean::ChainReport report;
    std::string error;
    // stem mode
    bool stemMode = false;
    std::vector<std::string> stemPaths, labels;
    std::shared_ptr<const AudioBuffer> mix; // null = the folder has no full mix
    std::string outDir;
    std::atomic<int> stemsDone{0};
    stems::SessionResult stemResult;
    std::vector<std::string> cleanPaths, written;
    std::string rebuiltPath;
    // AI Rebuild
    bool aiRebuild = false;
    std::string stemFolder;
    std::string aiPackDir;
    neural::ModelLoader aiLoader;
    std::vector<const neural::Recipe*> aiRecipes; // recipes whose models are available
    std::shared_ptr<AiCache> aiCache;
    std::vector<neural::RebuildReport> aiReports;
    mutable std::mutex progressMutex;
    std::string progress;
    void setProgress(std::string t) {
        std::lock_guard lock(progressMutex);
        progress = std::move(t);
    }
    std::string progressText() const {
        std::lock_guard lock(progressMutex);
        return progress;
    }
};

namespace {
// Stem render, on its own thread: load the stems, run the stem session, write every file as it is ready.
template <class J>
void runStemJobImpl(J& job) {
    const auto settings = clean::presetSettings(job.preset);
    const std::string tag = std::string(presetTag(job.preset)) + "_CLEAN";
    std::vector<stems::StemInput> in;
    for (std::size_t i = 0; i < job.stemPaths.size(); ++i) {
        auto d = decodeSongFile(job.stemPaths[i]);
        if (!d) { job.error = job.labels[i] + ": " + d.error(); return; }
        in.push_back({job.labels[i], std::move(d->audio)});
    }
    std::error_code ec;
    std::filesystem::create_directories(pathFromUtf8(job.outDir), ec);
    if (ec) { job.error = "could not create " + job.outDir + ": " + ec.message(); return; }
    EncodeOptions eo;
    eo.format = SampleFormat::Float32;
    job.cleanPaths.assign(in.size(), std::string());
    std::string writeError;
    const auto dir = pathFromUtf8(job.outDir);
    auto sink = [&](std::size_t i, const AudioBuffer& out, const clean::ChainReport& rep) {
        std::string safe = job.labels[i];
        for (char& c : safe)
            if (c == ' ' || c == '/' || c == '\\' || c == ':') c = '_';
        const std::string base = pathToUtf8(dir / pathFromUtf8(std::to_string(i + 1) + "_" + safe + "_" + tag));
        if (auto r = writeWavUtf8(base + ".wav", out, eo); !r) { if (writeError.empty()) writeError = r.error(); return; }
        (void)writeTextUtf8(base + "_report.json", clean::toJson(rep));
        job.cleanPaths[i] = base + ".wav";
        job.written.push_back(base + ".wav");
        job.stemsDone.fetch_add(1);
    };
    stems::SessionOptions opts;
    if (job.aiRebuild) {
        neural::ModelLoader loader = job.aiLoader;
        if (!loader) {
            auto pack = neural::openPack(neural::findPackDir(pathFromUtf8(job.aiPackDir)));
            if (!pack) { job.error = "AI Rebuild: " + pack.error(); return; }
            loader = std::move(*pack);
        }
        opts.aiRebuild = [&job, loader](std::size_t i, const std::string& label,
                                        const AudioBuffer& stem) -> std::expected<std::optional<AudioBuffer>, std::string> {
            const neural::Recipe* recipe = neural::recipeForLabel(label);
            if (!recipe || std::find(job.aiRecipes.begin(), job.aiRecipes.end(), recipe) == job.aiRecipes.end()) return std::optional<AudioBuffer>{};
            auto& cache = *job.aiCache;
            std::lock_guard lock(cache.m);
            const std::string key = job.stemPaths[i];
            if (cache.rejected.count(key)) return std::optional<AudioBuffer>{};
            if (auto it = cache.done.find(key); it != cache.done.end() && it->second->sameShape(stem)) {
                job.setProgress("AI Rebuild: reusing the " + label + " result from the other render");
                return std::optional<AudioBuffer>(*it->second);
            }
            AudioBuffer out;
            auto rep = neural::rebuildStem(stem, *recipe, loader, out, [&job, &label](double f, const std::string& text) {
                char b[32];
                std::snprintf(b, sizeof b, " (%.0f%%)", f * 100.0);
                job.setProgress(label + " stem - " + text + b);
            });
            if (!rep) return std::unexpected(rep.error());
            if (rep->rejected) {
                // The model removed the stem: keep the normal cleaning for it, remember the verdict for the other render.
                job.aiReports.push_back(*rep);
                cache.rejected.insert(key);
                job.setProgress("AI Rebuild: " + label + " rejected (the model removed it); normal cleaning used");
                return std::optional<AudioBuffer>{};
            }
            // Save the AI stem and everything it changed, once per song.
            std::string safe = label;
            for (char& c : safe)
                if (c == ' ' || c == '/' || c == '\\' || c == ':') c = '_';
            const auto aiDir = pathFromUtf8(job.stemFolder) / "HEM_AI_REBUILD";
            std::error_code aiEc;
            std::filesystem::create_directories(aiDir, aiEc);
            EncodeOptions aiEo;
            aiEo.format = SampleFormat::Float32;
            const std::string base = pathToUtf8(aiDir / pathFromUtf8(std::to_string(i + 1) + "_" + safe + "_AI_REBUILD"));
            if (auto w = writeWavUtf8(base + ".wav", out, aiEo); w) job.written.push_back(base + ".wav");
            AudioBuffer d(stem.channels(), stem.frames(), stem.sampleRate());
            for (int c = 0; c < d.channels(); ++c)
                for (std::size_t k = 0; k < d.frames(); ++k) d.channel(c)[k] = stem.channel(c)[k] - out.channel(c)[k];
            if (auto w = writeWavUtf8(base + "_DIFFERENCE.wav", d, aiEo); w) job.written.push_back(base + "_DIFFERENCE.wav");
            (void)writeTextUtf8(base + "_report.txt", neural::toPlainText(*rep));
            (void)writeTextUtf8(base + "_report.json", neural::toJson(*rep));
            job.aiReports.push_back(*rep);
            cache.done[key] = std::make_shared<const AudioBuffer>(out);
            job.setProgress("AI Rebuild: " + label + " done");
            return std::optional<AudioBuffer>(std::move(out));
        };
    }
    AudioBuffer rebuilt;
    auto res = stems::runStemSession(in, job.mix.get(), settings, opts, sink, &rebuilt);
    if (!res) { job.error = res.error(); return; }
    if (!writeError.empty()) { job.error = "could not save a stem: " + writeError; return; }
    const std::string rb = pathToUtf8(dir / pathFromUtf8("REBUILT_MIX_" + tag));
    if (auto r = writeWavUtf8(rb + ".wav", rebuilt, eo); !r) { job.error = r.error(); return; }
    job.rebuiltPath = rb + ".wav";
    job.written.insert(job.written.begin(), rb + ".wav");
    if (job.mix) {
        AudioBuffer d(rebuilt.channels(), rebuilt.frames(), rebuilt.sampleRate());
        for (int c = 0; c < d.channels(); ++c)
            for (std::size_t k = 0; k < d.frames(); ++k) d.channel(c)[k] = job.mix->channel(c)[k] - rebuilt.channel(c)[k];
        if (auto r = writeWavUtf8(rb + "_DIFFERENCE.wav", d, eo); r) job.written.insert(job.written.begin() + 1, rb + "_DIFFERENCE.wav");
    }
    const std::string rp = pathToUtf8(dir / pathFromUtf8("stem_session_report"));
    std::string txt = stems::toPlainText(*res);
    for (const auto& r : job.aiReports) txt += neural::toPlainText(r);
    job.aiReports.clear();
    (void)writeTextUtf8(rp + ".txt", txt);
    (void)writeTextUtf8(rp + ".json", stems::toJson(*res));
    job.written.push_back(rp + ".txt");
    job.stemResult = std::move(*res);
    job.out = std::move(rebuilt);
    job.mix.reset();
}
} // namespace

void StudioSession::runStemJob(Job& job) { runStemJobImpl(job); }

StudioSession::StudioSession(PlaybackEngine& engine) : engine_(engine) {}

// Running render threads own their job through a shared_ptr and finish on their own; a result nobody
// adopts is simply dropped. Nothing to join here.
StudioSession::~StudioSession() {
    for (int s = 0; s < kSlotCount; ++s) engine_.publish(static_cast<Slot>(s), nullptr);
}

void StudioSession::resetLanes() {
    for (Lane* l : {&gentle_, &deep_}) {
        l->job.reset();
        l->track.reset();
        l->overview.reset();
        l->removed.reset();
        l->view = RenderView{};
    }
}

void StudioSession::closeSong() {
    for (int s = 0; s < kSlotCount; ++s) engine_.publish(static_cast<Slot>(s), nullptr);
    resetLanes();
    originalTrack_.reset();
    originalOverview_.reset();
    original_.reset();
    ++serial_;
    song_ = SongView{};
    stemMode_ = false;
    stemFolder_.clear();
    stemMixPath_.clear();
    stemRows_.clear();
    wholeSong_.reset();
    for (int k = 0; k < 2; ++k) { rebuiltPath_[k].clear(); written_[k].clear(); }
    focus_ = -1;
    aiCache_.reset();
}

void StudioSession::setOriginal(std::shared_ptr<const AudioBuffer> a) {
    // v1.3.1: a new song starts stopped at its top (it used to carry on from the old song's play position)
    engine_.stop();
    // the restoration workspace's tracks belong to the previous BEFORE (the audio callback is not running here)
    engine_.publish(Slot::Restored, nullptr);
    engine_.publish(Slot::Solo, nullptr);
    engine_.publish(Slot::Anchor, nullptr);
    ++serial_;
    originalTrack_ = std::make_unique<Track>(toTrack(*a));
    originalOverview_ = std::make_unique<Overview>(buildOverview(*originalTrack_));
    original_ = std::move(a);
    engine_.publish(Slot::Original, originalTrack_.get());
}

std::expected<void, std::string> StudioSession::openStemFolder(const std::string& utf8Folder) {
    const auto dir = pathFromUtf8(utf8Folder);
    auto sf = stems::scanStemFolder(dir);
    if (!sf) return std::unexpected(sf.error());
    std::vector<StemRow> rows;
    std::shared_ptr<AudioBuffer> sum;
    double fs = 0.0;
    int ch = 0;
    std::size_t frames = 0;
    for (const auto& sp : sf->stems) {
        const std::string u = pathToUtf8(sp);
        auto d = decodeSongFile(u);
        if (!d) return std::unexpected(pathToUtf8(sp.filename()) + ": " + d.error());
        const AudioBuffer& a = d->audio;
        if (rows.empty()) {
            fs = a.sampleRate();
            ch = a.channels();
            frames = a.frames();
            sum = std::make_shared<AudioBuffer>(ch, frames, fs);
        } else if (a.sampleRate() != fs || a.channels() != ch || a.frames() != frames) {
            return std::unexpected(pathToUtf8(sp.filename()) + " does not line up with the other stems (sample rate, channels or length differ)");
        }
        StemRow r;
        r.label = stems::labelFromFilename(u);
        r.path = u;
        double pk = 0.0;
        for (int c = 0; c < ch; ++c) {
            const auto& x = a.channel(c);
            auto& y = sum->channel(c);
            for (std::size_t i = 0; i < frames; ++i) { pk = std::max(pk, std::fabs(x[i])); y[i] += x[i]; }
        }
        r.peakDbfs = toDb(pk);
        r.silent = r.peakDbfs < stems::SessionOptions{}.silentPeakDbfs;
        rows.push_back(std::move(r));
    }
    std::shared_ptr<const AudioBuffer> whole = sum;
    std::string mixPath, label = "STEMS: " + std::to_string(rows.size()) + " stems, no full mix (BEFORE = stems added up)";
    if (!sf->mix.empty()) {
        mixPath = pathToUtf8(sf->mix);
        auto d = decodeSongFile(mixPath);
        if (!d) return std::unexpected("full mix " + pathToUtf8(sf->mix.filename()) + ": " + d.error());
        if (d->audio.sampleRate() != fs || d->audio.channels() != ch || d->audio.frames() != frames)
            return std::unexpected("the full mix " + pathToUtf8(sf->mix.filename()) + " does not line up with the stems");
        whole = std::make_shared<const AudioBuffer>(std::move(d->audio));
        label = "STEMS: " + std::to_string(rows.size()) + " stems + full mix " + pathToUtf8(sf->mix.filename());
    }
    sum.reset();
    std::string folderName = pathToUtf8(dir.filename());
    if (folderName.empty()) folderName = pathToUtf8(dir.parent_path().filename());
    closeSong();
    stemMode_ = true;
    stemFolder_ = utf8Folder;
    stemMixPath_ = mixPath;
    stemRows_ = std::move(rows);
    wholeSong_ = whole;
    double pk = 0.0;
    for (int c = 0; c < whole->channels(); ++c)
        for (double v : whole->channel(c)) pk = std::max(pk, std::fabs(v));
    song_.loaded = true;
    song_.path = utf8Folder;
    song_.name = folderName;
    song_.formatLabel = label;
    song_.lossless = true;
    song_.channels = whole->channels();
    song_.sampleRate = whole->sampleRate();
    song_.durationSeconds = whole->durationSeconds();
    song_.peakDbfs = toDb(pk);
    setOriginal(whole);
    return {};
}

std::vector<const neural::Recipe*> StudioSession::availableRecipes() const {
    if (aiLoader_) {
        std::vector<const neural::Recipe*> all;
        for (const auto& r : neural::recipes()) all.push_back(&r);
        return all;
    }
    return neural::availableRecipes(neural::findPackDir(pathFromUtf8(aiPackDir_)));
}

std::vector<std::string> StudioSession::aiRebuildTargets() const {
    std::vector<std::string> out;
    const auto avail = availableRecipes();
    for (const auto& r : stemRows_) {
        if (r.silent) continue;
        const auto* rc = neural::recipeForLabel(r.label);
        if (rc && std::find(avail.begin(), avail.end(), rc) != avail.end()) out.push_back(r.label + " (" + rc->name + ")");
    }
    return out;
}

std::string StudioSession::aiRebuildProblem() const {
    if (!stemMode_) return "Open a stem folder to use it (it works on separated stems).";
    if (!aiLoader_) {
        const auto dir = neural::findPackDir(pathFromUtf8(aiPackDir_));
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec)) return "The AI pack folder (AI_PACK) is not next to the program.";
        if (auto p = neural::packProblem(dir, &neural::recipes().front()); p.find("ONNX Runtime") != std::string::npos) return p;
    }
    bool anyModel = false;
    for (const auto& r : stemRows_) anyModel = anyModel || (!r.silent && neural::recipeForLabel(r.label));
    if (!anyModel) return "No stem in this folder has an AI model (vocals, guitar, bass, keys, synth, strings, drums, percussion).";
    if (aiRebuildTargets().empty()) return "The AI pack has no model for these stems.";
    return {};
}

std::expected<void, std::string> StudioSession::setAiRebuild(bool on) {
    if (on == aiRebuild_) return {};
    if (rendering()) return std::unexpected("wait until the renders have finished");
    if (on)
        if (auto p = aiRebuildProblem(); !p.empty()) return std::unexpected(p);
    aiRebuild_ = on;
    if (!stemMode_) return {};
    // The finished renders were made with the other setting: clear them and go back to the whole song.
    for (int s = 0; s < kSlotCount; ++s) engine_.publish(static_cast<Slot>(s), nullptr);
    resetLanes();
    for (auto& r : stemRows_)
        for (int k = 0; k < 2; ++k) {
            r.removedDb[k] = -400.0;
            r.cleanPath[k].clear();
            r.aiRebuilt[k] = false;
        }
    for (int k = 0; k < 2; ++k) { rebuiltPath_[k].clear(); written_[k].clear(); }
    focus_ = -1;
    if (wholeSong_) setOriginal(wholeSong_);
    return {};
}

int StudioSession::stemsDone(clean::Preset p) const noexcept {
    const Lane& l = lane(p);
    return l.job ? l.job->stemsDone.load() : 0;
}

std::expected<void, std::string> StudioSession::openFile(const std::string& utf8Path) {
    auto d = decodeSongFile(utf8Path);
    if (!d) return std::unexpected(d.error());
    openBuffer(std::move(d->audio), utf8Path, d->formatLabel, d->lossless);
    return {};
}

void StudioSession::openBuffer(AudioBuffer audio, const std::string& displayPath, const std::string& formatLabel, bool lossless) {
    closeSong();
    auto orig = std::make_shared<AudioBuffer>(std::move(audio));
    originalTrack_ = std::make_unique<Track>(toTrack(*orig));
    originalOverview_ = std::make_unique<Overview>(buildOverview(*originalTrack_));
    double pk = 0.0;
    for (int c = 0; c < orig->channels(); ++c)
        for (double v : orig->channel(c)) pk = std::max(pk, std::fabs(v));
    song_.loaded = true;
    song_.path = displayPath;
    song_.name = pathToUtf8(pathFromUtf8(displayPath).filename());
    song_.formatLabel = formatLabel;
    song_.lossless = lossless;
    song_.channels = orig->channels();
    song_.sampleRate = orig->sampleRate();
    song_.durationSeconds = orig->durationSeconds();
    song_.peakDbfs = toDb(pk);
    original_ = std::move(orig);
    engine_.publish(Slot::Original, originalTrack_.get());
}

std::expected<void, std::string> StudioSession::focusStem(int index) {
    if (!stemMode_) return std::unexpected("no stem folder is open");
    if (rendering()) return std::unexpected("wait until the renders have finished");
    if (index < -1 || index >= static_cast<int>(stemRows_.size())) return std::unexpected("no such stem");
    std::shared_ptr<const AudioBuffer> src;
    if (index < 0) {
        src = wholeSong_;
    } else {
        auto d = decodeSongFile(stemRows_[static_cast<std::size_t>(index)].path);
        if (!d) return std::unexpected(d.error());
        src = std::make_shared<const AudioBuffer>(std::move(d->audio));
    }
    AudioBuffer cleaned[2];
    for (int k = 0; k < 2; ++k) {
        const auto p = k == 0 ? clean::Preset::GentleClean : clean::Preset::DeepClean;
        if (lane(p).view.state != RenderState::Ready) continue;
        const std::string path = index < 0 ? rebuiltPath_[k] : stemRows_[static_cast<std::size_t>(index)].cleanPath[k];
        auto d = decodeSongFile(path);
        if (!d) return std::unexpected(d.error());
        if (!d->audio.sameShape(*src)) return std::unexpected(path + " does not match its source");
        cleaned[k] = std::move(d->audio);
    }
    for (int s = 0; s < kSlotCount; ++s) engine_.publish(static_cast<Slot>(s), nullptr);
    setOriginal(std::move(src));
    for (int k = 0; k < 2; ++k) {
        const auto p = k == 0 ? clean::Preset::GentleClean : clean::Preset::DeepClean;
        if (lane(p).view.state == RenderState::Ready) adoptLane(p, std::move(cleaned[k]));
    }
    focus_ = index;
    return {};
}

void StudioSession::adoptLane(clean::Preset p, AudioBuffer out) {
    Lane& l = lane(p);
    l.track = std::make_unique<Track>(toTrack(out));
    out = AudioBuffer{}; // free the double copy now
    l.overview = std::make_unique<Overview>(buildOverview(*l.track));
    l.removed = std::make_unique<Overview>(buildDifferenceOverview(*originalTrack_, *l.track));
    double es = 0.0, os = 0.0, dpk = 0.0;
    for (int c = 0; c < original_->channels(); ++c) {
        const auto& x = original_->channel(c);
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double d = x[i] - static_cast<double>(l.track->sample(i, c));
            es += d * d;
            os += x[i] * x[i];
            dpk = std::max(dpk, std::fabs(d));
        }
    }
    l.view.removedRmsDb = (os > 0.0 && es > 0.0) ? 10.0 * std::log10(es / os) : -400.0;
    l.view.removedPeakDbfs = toDb(dpk);
    engine_.publish(slotOf(p), l.track.get());
}

int StudioSession::running() const noexcept {
    return (gentle_.view.state == RenderState::Running ? 1 : 0) + (deep_.view.state == RenderState::Running ? 1 : 0);
}

void StudioSession::startRender(clean::Preset p) {
    if (!original_) return;
    Lane& l = lane(p);
    if (l.view.state == RenderState::Queued || l.view.state == RenderState::Running || l.view.state == RenderState::Ready) return;
    l.view = RenderView{};
    if (running() >= parallel_) { l.view.state = RenderState::Queued; return; }
    launch(p);
}

void StudioSession::startQueued() {
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean})
        if (lane(p).view.state == RenderState::Queued && running() < parallel_) launch(p);
}

void StudioSession::launch(clean::Preset p) {
    Lane& l = lane(p);
    auto job = std::make_shared<Job>();
    job->preset = p;
    job->in = original_;
    job->start = std::chrono::steady_clock::now();
    l.job = job;
    l.view = RenderView{};
    l.view.state = RenderState::Running;
    if (stemMode_) {
        job->in.reset();
        job->stemMode = true;
        for (const auto& r : stemRows_) { job->stemPaths.push_back(r.path); job->labels.push_back(r.label); }
        if (!stemMixPath_.empty()) job->mix = wholeSong_;
        job->outDir = pathToUtf8(pathFromUtf8(stemFolder_) / pathFromUtf8(std::string("HEM_") + presetTag(p) + "_CLEAN_STEMS"));
        job->stemFolder = stemFolder_;
        if (aiRebuild_) {
            if (!aiCache_) aiCache_ = std::make_shared<AiCache>();
            job->aiRebuild = true;
            job->aiPackDir = aiPackDir_;
            job->aiLoader = aiLoader_;
            job->aiCache = aiCache_;
            job->aiRecipes = availableRecipes();
        }
    }
    std::thread([job] {
        try {
            if (job->stemMode) {
                runStemJob(*job);
            } else {
                auto rep = clean::runAutoChain(*job->in, clean::presetSettings(job->preset), job->out);
                if (rep) {
                    job->report = std::move(*rep);
                } else {
                    job->error = rep.error();
                }
            }
        } catch (const std::exception& e) {
            job->error = std::string("render stopped: ") + e.what();
        } catch (...) {
            job->error = "render stopped by an unknown error";
        }
        job->in.reset();
        job->seconds.store(std::chrono::duration<double>(std::chrono::steady_clock::now() - job->start).count());
        job->state.store(job->error.empty() ? Job::Done : Job::Failed, std::memory_order_release);
    }).detach();
}

bool StudioSession::poll() {
    bool changed = false;
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        Lane& l = lane(p);
        if (!l.job) continue;
        const int st = l.job->state.load(std::memory_order_acquire);
        if (st == Job::Running) {
            l.view.elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - l.job->start).count();
            l.view.progressText = l.job->progressText();
            continue;
        }
        l.view.progressText.clear();
        auto job = std::move(l.job);
        l.view.elapsedSeconds = job->seconds.load();
        changed = true;
        if (st == Job::Failed || !originalTrack_ || job->out.channels() != originalTrack_->channels ||
            job->out.frames() != originalTrack_->frames) {
            l.view.state = RenderState::Failed;
            l.view.error = job->error.empty() ? "the render returned audio of a different length" : job->error;
            continue;
        }
        adoptLane(p, std::move(job->out));
        if (job->stemMode) {
            const int k = p == clean::Preset::GentleClean ? 0 : 1;
            const auto& sr = job->stemResult;
            for (std::size_t i = 0; i < stemRows_.size() && i < sr.stems.size(); ++i) {
                const auto& row = sr.stems[i];
                const double e = (row.bleedRemovedReStemDb > -390.0 ? std::pow(10.0, row.bleedRemovedReStemDb / 10.0) : 0.0) +
                                 (row.cleanupRemovedReStemDb > -390.0 ? std::pow(10.0, row.cleanupRemovedReStemDb / 10.0) : 0.0);
                stemRows_[i].removedDb[k] = row.aiRebuilt ? row.aiChangedReStemDb : (e > 0.0 ? 10.0 * std::log10(e) : -400.0);
                stemRows_[i].aiRebuilt[k] = row.aiRebuilt;
                stemRows_[i].cleanPath[k] = i < job->cleanPaths.size() ? job->cleanPaths[i] : std::string();
            }
            rebuiltPath_[k] = job->rebuiltPath;
            written_[k] = job->written;
            l.view.outputPeakDbfs = sr.recombine.rebuiltPeakDbfs;
            l.view.backoffSteps = 0;
            l.view.differencePass = true;
            l.view.reportText = stems::toPlainText(sr);
            if (job->aiRebuild)
                l.view.reportText += "  AI Rebuild files: " + pathToUtf8(pathFromUtf8(stemFolder_) / "HEM_AI_REBUILD") + "\n";
            l.view.reportJson = stems::toJson(sr);
            l.view.state = RenderState::Ready;
            continue;
        }
        l.view.outputPeakDbfs = job->report.outputPeakDbfs;
        l.view.backoffSteps = job->report.backoffSteps;
        l.view.differencePass = job->report.checks.empty() ? true : job->report.checks.back().pass;
        l.view.reportText = clean::toPlainText(job->report);
        l.view.reportJson = clean::toJson(job->report);
        l.view.state = RenderState::Ready; // adoptLane published into the empty slot: safe while playing
    }
    if (changed) startQueued();
    return changed;
}

bool StudioSession::waitForRenders(double timeoutSeconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    for (;;) {
        poll();
        auto busy = [](RenderState st) { return st == RenderState::Running || st == RenderState::Queued; };
        if (!busy(gentle_.view.state) && !busy(deep_.view.state)) return true;
        if (std::chrono::steady_clock::now() > until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

RenderView StudioSession::render(clean::Preset p) const { return lane(p).view; }

const Track* StudioSession::track(Slot s) const noexcept {
    switch (s) {
    case Slot::Original: return originalTrack_.get();
    case Slot::Gentle: return gentle_.track.get();
    case Slot::Deep: return deep_.track.get();
    case Slot::Restored:
    case Slot::Solo:
    case Slot::Anchor: return nullptr; // owned by the restoration workspace / listening lab
    }
    return nullptr;
}

const Overview* StudioSession::overview(Slot s) const noexcept {
    switch (s) {
    case Slot::Original: return originalOverview_.get();
    case Slot::Gentle: return gentle_.overview.get();
    case Slot::Deep: return deep_.overview.get();
    case Slot::Restored:
    case Slot::Solo:
    case Slot::Anchor: return nullptr; // owned by the restoration workspace / listening lab
    }
    return nullptr;
}

const Overview* StudioSession::removedOverview(clean::Preset p) const noexcept { return lane(p).removed.get(); }

std::expected<std::vector<std::string>, std::string> StudioSession::exportResult(clean::Preset p, const std::string& folderUtf8) const {
    const Lane& l = lane(p);
    if (!original_ || !l.track || l.view.state != RenderState::Ready)
        return std::unexpected(std::string(presetTag(p)) + " CLEAN has not been rendered yet");
    if (stemMode_) {
        // A stem render saves its files as it goes; nothing more to write.
        (void)folderUtf8;
        const auto& w = written_[p == clean::Preset::GentleClean ? 0 : 1];
        if (w.empty()) return std::unexpected("the stem render wrote no files");
        return w;
    }
    const auto src = pathFromUtf8(song_.path);
    const auto dir = folderUtf8.empty() ? src.parent_path() : pathFromUtf8(folderUtf8);
    const std::string stem = pathToUtf8(src.stem().empty() ? std::filesystem::path("song") : src.stem());
    const std::string base = pathToUtf8(dir / pathFromUtf8(stem + "_" + presetTag(p) + "_CLEAN"));

    AudioBuffer cleanBuf(l.track->channels, l.track->frames, l.track->sampleRate);
    AudioBuffer diffBuf(l.track->channels, l.track->frames, l.track->sampleRate);
    for (int c = 0; c < l.track->channels; ++c) {
        const auto& x = original_->channel(c);
        auto& o = cleanBuf.channel(c);
        auto& d = diffBuf.channel(c);
        for (std::size_t i = 0; i < l.track->frames; ++i) {
            o[i] = static_cast<double>(l.track->sample(i, c));
            d[i] = x[i] - o[i];
        }
    }
    EncodeOptions eo;
    eo.format = SampleFormat::Float32;
    std::vector<std::string> written;
    const std::string cleanPath = base + ".wav", diffPath = base + "_DIFFERENCE.wav";
    if (auto r = writeWavUtf8(cleanPath, cleanBuf, eo); !r) return std::unexpected(r.error());
    written.push_back(cleanPath);
    if (auto r = writeWavUtf8(diffPath, diffBuf, eo); !r) return std::unexpected(r.error());
    written.push_back(diffPath);
    if (auto r = writeTextUtf8(base + "_report.json", l.view.reportJson); !r) return std::unexpected(r.error());
    written.push_back(base + "_report.json");
    if (auto r = writeTextUtf8(base + "_report.txt", l.view.reportText); !r) return std::unexpected(r.error());
    written.push_back(base + "_report.txt");
    return written;
}

} // namespace cw::studio
