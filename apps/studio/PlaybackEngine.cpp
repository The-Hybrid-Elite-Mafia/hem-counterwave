#include "apps/studio/PlaybackEngine.h"

#include <algorithm>
#include <cmath>

namespace cw::studio {

const char* sourceLabel(Source s) noexcept {
    switch (s) {
    case Source::Before: return "BEFORE";
    case Source::Gentle: return "GENTLE CLEAN";
    case Source::Deep: return "DEEP CLEAN";
    case Source::GentleRemoved: return "WHAT GENTLE REMOVED";
    case Source::DeepRemoved: return "WHAT DEEP REMOVED";
    case Source::Restored: return "RESTORED";
    case Source::RestoredDifference: return "DIFFERENCE";
    case Source::Solo: return "SOLO (ONE MODULE'S CHANGE)";
    case Source::Listen0:
    case Source::Listen1:
    case Source::Listen2:
    case Source::Listen3:
    case Source::Listen4:
    case Source::Listen5: return "BLIND STIMULUS";
    }
    return "?";
}

namespace {
float dbToLin(double db) { return static_cast<float>(std::pow(10.0, db / 20.0)); }
} // namespace

int PlaybackEngine::slotOf(Source s, const int* ls) noexcept { // 1,3 -> gentle; 2,4 -> deep; 5,6 -> restored; 7 -> solo; 8.. -> listen setting
    const int source = static_cast<int>(s);
    if (source == 1 || source == 3) return 1;
    if (source == 2 || source == 4) return 2;
    if (source == 5 || source == 6) return 3;
    if (source == 7) return 4;
    if (source >= static_cast<int>(Source::Listen0) && source < static_cast<int>(Source::Listen0) + kListenSources)
        return ls[source - static_cast<int>(Source::Listen0)];
    return 0;
}

PlaybackEngine::PlaybackEngine() {
    for (auto& s : slots_) s.store(nullptr);
    for (int c = 0; c < 2; ++c) { meterPeak_[c].store(0.f); meterRms_[c].store(0.f); inPeak_[c].store(0.f); inRms_[c].store(0.f); }
    for (int i = 0; i < kListenSources; ++i) { listenSlot_[i].store(0); listenGain_[i].store(1.0f); }
}

void PlaybackEngine::setListenSource(int i, Slot slot, double gainDb) noexcept {
    if (i < 0 || i >= kListenSources) return;
    listenGain_[i].store(gainDb == 0.0 ? 1.0f : dbToLin(gainDb), std::memory_order_relaxed);
    listenSlot_[i].store(static_cast<int>(slot), std::memory_order_relaxed);
}

void PlaybackEngine::publish(Slot slot, const Track* track) noexcept {
    slots_[static_cast<int>(slot)].store(track, std::memory_order_release);
}
const Track* PlaybackEngine::published(Slot slot) const noexcept {
    return slots_[static_cast<int>(slot)].load(std::memory_order_acquire);
}

bool PlaybackEngine::sourceReady(Source s, const Track* const* t, const int* ls) noexcept {
    if (!t[0]) return false;
    const int k = slotOf(s, ls);
    if (k == 0) return true;
    return t[k] && t[k]->channels == t[0]->channels && t[k]->frames == t[0]->frames;
}

bool PlaybackEngine::sourceAvailable(Source s) const noexcept {
    const Track* t[kSlotCount];
    for (int i = 0; i < kSlotCount; ++i) t[i] = slots_[i].load(std::memory_order_acquire);
    int ls[kListenSources];
    for (int i = 0; i < kListenSources; ++i) ls[i] = listenSlot_[i].load(std::memory_order_relaxed);
    return sourceReady(s, t, ls);
}

void PlaybackEngine::play() noexcept { wantPlay_.store(true); }
void PlaybackEngine::pause() noexcept { wantPlay_.store(false); }
void PlaybackEngine::stop() noexcept {
    wantPlay_.store(false);
    seekRequest_.store(0);
}
bool PlaybackEngine::isPlaying() const noexcept { return playingOut_.load() || wantPlay_.load(); }

void PlaybackEngine::seekSeconds(double t) noexcept {
    const Track* o = slots_[0].load(std::memory_order_acquire);
    if (!o || o->sampleRate <= 0.0) return;
    const double f = std::clamp(t * o->sampleRate, 0.0, static_cast<double>(o->frames));
    seekRequest_.store(static_cast<std::int64_t>(f));
}

void PlaybackEngine::selectSource(Source s) noexcept { requestedSource_.store(static_cast<int>(s)); }
Source PlaybackEngine::requestedSource() const noexcept { return static_cast<Source>(requestedSource_.load()); }
Source PlaybackEngine::audibleSource() const noexcept { return static_cast<Source>(audibleOut_.load()); }
void PlaybackEngine::setMonitorGainDb(double db) noexcept { monitorGain_.store(db == 0.0 ? 1.0f : dbToLin(db)); }
void PlaybackEngine::setInputGainDb(double db) noexcept { inputGain_.store(dbToLin(db)); }
void PlaybackEngine::setOutputGainDb(double db) noexcept { outputGain_.store(dbToLin(db)); }
void PlaybackEngine::setRemovedBoostDb(double db) noexcept { removedGain_.store(db == 0.0 ? 1.0f : dbToLin(db)); }

void PlaybackEngine::setLoop(bool enabled, double startSeconds, double endSeconds) noexcept {
    const Track* o = slots_[0].load(std::memory_order_acquire);
    const double fs = o ? o->sampleRate : 0.0;
    if (!o || fs <= 0.0) { loopOn_.store(false); return; }
    const double total = static_cast<double>(o->frames);
    loopStart_.store(static_cast<std::int64_t>(std::clamp(std::min(startSeconds, endSeconds) * fs, 0.0, total)));
    loopEnd_.store(static_cast<std::int64_t>(std::clamp(std::max(startSeconds, endSeconds) * fs, 0.0, total)));
    loopOn_.store(enabled);
}

double PlaybackEngine::positionSeconds() const noexcept {
    const Track* o = slots_[0].load(std::memory_order_acquire);
    return o && o->sampleRate > 0.0 ? static_cast<double>(posOut_.load()) / o->sampleRate : 0.0;
}
double PlaybackEngine::durationSeconds() const noexcept {
    const Track* o = slots_[0].load(std::memory_order_acquire);
    return o && o->sampleRate > 0.0 ? static_cast<double>(o->frames) / o->sampleRate : 0.0;
}

MeterSnapshot PlaybackEngine::meters() const noexcept {
    MeterSnapshot m;
    for (int c = 0; c < 2; ++c) { m.peak[c] = meterPeak_[c].load(); m.rms[c] = meterRms_[c].load(); }
    m.blocks = blocks_.load();
    return m;
}

MeterSnapshot PlaybackEngine::inputMeters() const noexcept {
    MeterSnapshot m;
    for (int c = 0; c < 2; ++c) { m.peak[c] = inPeak_[c].load(); m.rms[c] = inRms_[c].load(); }
    m.blocks = blocks_.load();
    return m;
}

void PlaybackEngine::setFadeMilliseconds(double ms) noexcept {
    const Track* o = slots_[0].load(std::memory_order_acquire);
    const double fs = o && o->sampleRate > 0.0 ? o->sampleRate : 48000.0;
    fadeLen_.store(std::max(1, static_cast<int>(std::lround(ms * 1e-3 * fs))));
}

float PlaybackEngine::sourceSample(Source s, std::size_t frame, int trackCh, const Track* const* t) const noexcept {
    const Track* o = t[0];
    const float orig = o->sample(frame, trackCh);
    const float rg = removedGain_.load(std::memory_order_relaxed);
    const float og = outGainNow_;
    switch (s) {
    case Source::Before: return orig * inGainNow_;
    case Source::Gentle: return t[1]->sample(frame, trackCh) * og;
    case Source::Deep: return t[2]->sample(frame, trackCh) * og;
    case Source::GentleRemoved: return (orig - t[1]->sample(frame, trackCh)) * rg * og;
    case Source::DeepRemoved: return (orig - t[2]->sample(frame, trackCh)) * rg * og;
    case Source::Restored: return t[3]->sample(frame, trackCh) * og;
    case Source::RestoredDifference: return (orig - t[3]->sample(frame, trackCh)) * rg * og;
    case Source::Solo: return t[4]->sample(frame, trackCh) * rg * og;
    case Source::Listen0:
    case Source::Listen1:
    case Source::Listen2:
    case Source::Listen3:
    case Source::Listen4:
    case Source::Listen5: {
        const int i = static_cast<int>(s) - static_cast<int>(Source::Listen0);
        const int k = blockListenSlot_[i];
        return (k == 0 ? orig : t[k]->sample(frame, trackCh)) * blockListenGain_[i] * og;
    }
    }
    return 0.f;
}

void PlaybackEngine::publishMeters(const float* out, std::uint32_t frames, int outChannels) noexcept {
    for (int c = 0; c < 2; ++c) {
        const int src = std::min(c, outChannels - 1);
        float pk = 0.f;
        double ss = 0.0;
        for (std::uint32_t i = 0; i < frames; ++i) {
            const float v = out[static_cast<std::size_t>(i) * static_cast<std::size_t>(outChannels) + static_cast<std::size_t>(src)];
            pk = std::max(pk, std::fabs(v));
            ss += static_cast<double>(v) * v;
        }
        meterPeak_[c].store(pk, std::memory_order_relaxed);
        meterRms_[c].store(frames ? static_cast<float>(std::sqrt(ss / frames)) : 0.f, std::memory_order_relaxed);
    }
    blocks_.fetch_add(1, std::memory_order_relaxed);
}

void PlaybackEngine::render(float* out, std::uint32_t frames, int outChannels) noexcept {
    if (!out || outChannels <= 0) return;
    const std::size_t total = static_cast<std::size_t>(frames) * static_cast<std::size_t>(outChannels);
    const Track* t[kSlotCount];
    for (int i = 0; i < kSlotCount; ++i) t[i] = slots_[i].load(std::memory_order_acquire);
    const Track* o = t[0];
    if (!o || o->frames == 0 || o->channels <= 0) {
        std::fill(out, out + total, 0.f);
        playingOut_.store(false);
        for (int c = 0; c < 2; ++c) { inPeak_[c].store(0.f, std::memory_order_relaxed); inRms_[c].store(0.f, std::memory_order_relaxed); }
        publishMeters(out, frames, outChannels);
        return;
    }
    for (int i = 0; i < kListenSources; ++i) {
        blockListenSlot_[i] = listenSlot_[i].load(std::memory_order_relaxed);
        blockListenGain_[i] = listenGain_[i].load(std::memory_order_relaxed);
    }
    const int* ls = blockListenSlot_;
    // A clean track was unpublished under us: fall back to BEFORE without reading it.
    if (!sourceReady(static_cast<Source>(current_), t, ls)) { current_ = 0; fadingFrom_ = -1; }
    if (fadingFrom_ >= 0 && !sourceReady(static_cast<Source>(fadingFrom_), t, ls)) fadingFrom_ = -1;

    const int fadeLen = std::max(1, fadeLen_.load(std::memory_order_relaxed));
    const float step = 1.0f / static_cast<float>(fadeLen);
    const float mon = monitorGain_.load(std::memory_order_relaxed);
    const std::size_t n = o->frames;
    if (pos_ > n) pos_ = n;

    // ---- requests from the GUI, taken once per block
    const int req = requestedSource_.load(std::memory_order_relaxed);
    if (req != current_ && fadingFrom_ < 0 && req >= 0 && req < kSourceCount && sourceReady(static_cast<Source>(req), t, ls)) {
        if (mode_ == Mode::Stopped) {
            current_ = req; // nothing audible: switch instantly
        } else {
            fadingFrom_ = current_;
            current_ = req;
            xfadePos_ = 0;
        }
    }
    const std::int64_t seek = seekRequest_.exchange(-1, std::memory_order_relaxed);
    if (seek >= 0) {
        const auto target = std::min(static_cast<std::size_t>(seek), n);
        if (mode_ == Mode::Playing || mode_ == Mode::FadeOutSeek) { pendingSeek_ = static_cast<std::int64_t>(target); mode_ = Mode::FadeOutSeek; }
        else if (mode_ == Mode::FadeOutPause) pendingSeek_ = static_cast<std::int64_t>(target);
        else { pos_ = target; gain_ = 0.f; }
    }
    const bool want = wantPlay_.load(std::memory_order_relaxed);
    if (want && (mode_ == Mode::Stopped || mode_ == Mode::FadeOutPause)) {
        if (pendingSeek_ >= 0 && mode_ == Mode::FadeOutPause) mode_ = Mode::FadeOutSeek; // finish the jump, then play
        else mode_ = Mode::Playing;
        if (mode_ == Mode::Playing && pos_ >= n) pos_ = 0; // play after the end starts again from the top
    } else if (!want && (mode_ == Mode::Playing || mode_ == Mode::FadeOutSeek)) {
        mode_ = Mode::FadeOutPause;
    }

    const bool loopOn = loopOn_.load(std::memory_order_relaxed);
    const auto loopStart = static_cast<std::size_t>(std::max<std::int64_t>(0, loopStart_.load(std::memory_order_relaxed)));
    const auto loopEnd = static_cast<std::size_t>(std::max<std::int64_t>(0, loopEnd_.load(std::memory_order_relaxed)));
    const bool loopValid = loopOn && loopEnd > loopStart + static_cast<std::size_t>(2 * fadeLen) && loopEnd <= n;

    const int tc = o->channels;
    const float ig = inputGain_.load(std::memory_order_relaxed);
    const float og = outputGain_.load(std::memory_order_relaxed);
    if (mode_ == Mode::Stopped || gain_ <= 0.f) { inGainNow_ = ig; outGainNow_ = og; } // nothing is heard: no need to glide
    const auto glide = [step](float& now, float to) {
        if (now != to) now = to > now ? std::min(to, now + step) : std::max(to, now - step);
    };
    float inPk[2] = {0.f, 0.f};
    double inSs[2] = {0.0, 0.0};
    std::uint32_t inCount = 0;
    for (std::uint32_t i = 0; i < frames; ++i) {
        float* frameOut = out + static_cast<std::size_t>(i) * static_cast<std::size_t>(outChannels);
        if (mode_ == Mode::Stopped) {
            for (int c = 0; c < outChannels; ++c) frameOut[c] = 0.f;
            continue;
        }
        // automatic transitions: loop wrap and end of song
        if (mode_ == Mode::Playing) {
            if (loopValid && pos_ < loopEnd && pos_ + static_cast<std::size_t>(fadeLen) >= loopEnd) {
                pendingSeek_ = static_cast<std::int64_t>(loopStart);
                mode_ = Mode::FadeOutSeek;
            } else if (pos_ + static_cast<std::size_t>(fadeLen) >= n) {
                pendingSeek_ = 0;
                mode_ = Mode::FadeOutPause;
                wantPlay_.store(false, std::memory_order_relaxed);
            }
        }
        // ramp gain
        if (mode_ == Mode::Playing) gain_ = std::min(1.0f, gain_ + step);
        else {
            gain_ -= step;
            if (gain_ <= 0.f) {
                gain_ = 0.f;
                if (pendingSeek_ >= 0) { pos_ = static_cast<std::size_t>(pendingSeek_); pendingSeek_ = -1; }
                if (mode_ == Mode::FadeOutSeek) mode_ = Mode::Playing;
                else { mode_ = Mode::Stopped; for (int c = 0; c < outChannels; ++c) frameOut[c] = 0.f; continue; }
            }
        }
        glide(inGainNow_, ig);
        glide(outGainNow_, og);
        const std::size_t f = std::min(pos_, n - 1);
        const float a = fadingFrom_ >= 0 ? static_cast<float>(xfadePos_) / static_cast<float>(fadeLen) : 1.0f;
        const float g = gain_ * mon;
        for (int c = 0; c < outChannels; ++c) {
            float cur = 0.f, old = 0.f;
            auto get = [&](int src) {
                if (tc == 1) return sourceSample(static_cast<Source>(src), f, 0, t);
                if (outChannels == 1) {
                    float s = 0.f;
                    for (int k = 0; k < tc; ++k) s += sourceSample(static_cast<Source>(src), f, k, t);
                    return s / static_cast<float>(tc);
                }
                return c < tc ? sourceSample(static_cast<Source>(src), f, c, t) : 0.f;
            };
            cur = get(current_);
            if (fadingFrom_ >= 0) old = get(fadingFrom_);
            const float v = fadingFrom_ >= 0 ? a * cur + (1.0f - a) * old : cur;
            const float w = (g == 1.0f) ? v : v * g;
            // v1.3.1: a NaN / Inf sample in a published track never reaches the device (silence for that sample)
            frameOut[c] = std::isfinite(w) ? w : 0.f;
        }
        for (int c = 0; c < 2; ++c) {
            const float v = o->sample(f, std::min(c, tc - 1)) * ig;
            inPk[c] = std::max(inPk[c], std::fabs(v));
            inSs[c] += static_cast<double>(v) * v;
        }
        ++inCount;
        if (fadingFrom_ >= 0 && ++xfadePos_ >= fadeLen) fadingFrom_ = -1;
        if (pos_ < n) ++pos_;
    }
    for (int c = 0; c < 2; ++c) {
        inPeak_[c].store(inPk[c], std::memory_order_relaxed);
        inRms_[c].store(inCount ? static_cast<float>(std::sqrt(inSs[c] / inCount)) : 0.f, std::memory_order_relaxed);
    }
    posOut_.store(pos_, std::memory_order_relaxed);
    audibleOut_.store(current_, std::memory_order_relaxed);
    playingOut_.store(mode_ != Mode::Stopped, std::memory_order_relaxed);
    publishMeters(out, frames, outChannels);
}

} // namespace cw::studio
