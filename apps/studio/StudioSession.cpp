#include "apps/studio/StudioSession.h"

#include "apps/studio/Media.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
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
};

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
    song_ = SongView{};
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

int StudioSession::running() const {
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
    std::thread([job] {
        try {
            auto rep = clean::runAutoChain(*job->in, clean::presetSettings(job->preset), job->out);
            if (rep) {
                job->report = std::move(*rep);
            } else {
                job->error = rep.error();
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
            continue;
        }
        auto job = std::move(l.job);
        l.view.elapsedSeconds = job->seconds.load();
        changed = true;
        if (st == Job::Failed || !originalTrack_ || job->out.channels() != originalTrack_->channels ||
            job->out.frames() != originalTrack_->frames) {
            l.view.state = RenderState::Failed;
            l.view.error = job->error.empty() ? "the render returned audio of a different length" : job->error;
            continue;
        }
        l.track = std::make_unique<Track>(toTrack(job->out));
        job->out = AudioBuffer{}; // free the double copy now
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
        l.view.outputPeakDbfs = job->report.outputPeakDbfs;
        l.view.backoffSteps = job->report.backoffSteps;
        l.view.differencePass = job->report.checks.empty() ? true : job->report.checks.back().pass;
        l.view.reportText = clean::toPlainText(job->report);
        l.view.reportJson = clean::toJson(job->report);
        l.view.state = RenderState::Ready;
        engine_.publish(slotOf(p), l.track.get()); // slot was empty: safe while playing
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
    }
    return nullptr;
}

const Overview* StudioSession::overview(Slot s) const noexcept {
    switch (s) {
    case Slot::Original: return originalOverview_.get();
    case Slot::Gentle: return gentle_.overview.get();
    case Slot::Deep: return deep_.overview.get();
    }
    return nullptr;
}

const Overview* StudioSession::removedOverview(clean::Preset p) const noexcept { return lane(p).removed.get(); }

std::expected<std::vector<std::string>, std::string> StudioSession::exportResult(clean::Preset p, const std::string& folderUtf8) const {
    const Lane& l = lane(p);
    if (!original_ || !l.track || l.view.state != RenderState::Ready)
        return std::unexpected(std::string(presetTag(p)) + " CLEAN has not been rendered yet");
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
