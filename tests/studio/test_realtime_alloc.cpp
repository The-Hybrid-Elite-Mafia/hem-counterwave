// Real-time safety, measured: the audio callback (PlaybackEngine::render) never touches the heap.
//
// studio_tests replaces the global operator new / delete (plain and array forms; aligned forms keep the library's)
// with malloc-based versions that count allocations made on the calling thread while a probe is armed. render() is
// then driven through every kind of event the GUI can request while it plays: source switches with crossfades, seeks,
// loops and loop wraps, pause / play, gain and listening-lab changes, publishing and unpublishing tracks, the end of
// the song.
#include "apps/studio/PlaybackEngine.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <cstdlib>
#include <new>
#include <numbers>
#include <vector>

namespace {
thread_local bool g_armed = false;
thread_local std::size_t g_count = 0;

void* countedNew(std::size_t n) {
    if (g_armed) ++g_count;
    if (void* p = std::malloc(n == 0 ? 1 : n)) return p;
    throw std::bad_alloc();
}
void* countedNewNoThrow(std::size_t n) noexcept {
    if (g_armed) ++g_count;
    return std::malloc(n == 0 ? 1 : n);
}
} // namespace

void* operator new(std::size_t n) { return countedNew(n); }
void* operator new[](std::size_t n) { return countedNew(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return countedNewNoThrow(n); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return countedNewNoThrow(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }

using namespace cw::studio;

namespace {
constexpr double kFs = 48000.0;

Track tone(double seconds, double hz, float amp) {
    Track t;
    t.channels = 2;
    t.sampleRate = kFs;
    t.frames = static_cast<std::size_t>(seconds * kFs);
    t.interleaved.resize(t.frames * 2);
    for (std::size_t i = 0; i < t.frames; ++i)
        for (int c = 0; c < 2; ++c)
            t.interleaved[i * 2 + static_cast<std::size_t>(c)] =
                amp * static_cast<float>(std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / kFs + 0.3 * c));
    return t;
}
} // namespace

TEST(realtime_probe_counts_allocations) {
    // the probe itself works (otherwise a 0 below would prove nothing)
    g_count = 0;
    g_armed = true;
    auto* v = new std::vector<int>(100);
    g_armed = false;
    delete v;
    CHECK(g_count >= 2); // the vector object and its buffer
}

TEST(realtime_render_never_allocates) {
    const Track orig = tone(3.0, 220.0, 0.5f), gentle = tone(3.0, 220.0, 0.45f), deep = tone(3.0, 220.0, 0.4f),
                restored = tone(3.0, 220.0, 0.42f), solo = tone(3.0, 3000.0, 0.05f), anchor = tone(3.0, 220.0, 0.3f);
    PlaybackEngine e;
    std::vector<float> out(512 * 2);
    // everything the audio thread will see is set up before the probe is armed (GUI-thread work may allocate)
    e.publish(Slot::Original, &orig);
    e.publish(Slot::Gentle, &gentle);
    e.publish(Slot::Deep, &deep);
    e.render(out.data(), 256, 2); // stopped: silence
    std::size_t total = 0, blocks = 0;
    auto run = [&](int n, std::uint32_t frames = 256) {
        g_count = 0;
        g_armed = true;
        for (int i = 0; i < n; ++i) e.render(out.data(), frames, 2);
        g_armed = false;
        total += g_count;
        blocks += static_cast<std::size_t>(n);
    };
    e.play();
    run(20);
    e.selectSource(Source::Gentle);
    run(10);
    e.selectSource(Source::DeepRemoved);
    e.setRemovedBoostDb(12.0);
    run(10, 511);
    e.publish(Slot::Restored, &restored); // a finished restore appears while playing
    e.publish(Slot::Solo, &solo);
    e.selectSource(Source::Restored);
    run(10);
    e.selectSource(Source::Solo);
    run(5);
    e.seekSeconds(1.5);
    run(10);
    e.setLoop(true, 0.5, 0.7);
    run(40, 333); // several loop wraps
    e.setLoop(false, 0.0, 0.0);
    e.pause();
    run(5);
    e.play();
    e.setInputGainDb(-6.0);
    e.setOutputGainDb(3.0);
    e.setMonitorGainDb(-10.0);
    run(5);
    e.publish(Slot::Anchor, &anchor);
    e.setListenSource(0, Slot::Original, 0.0);
    e.setListenSource(1, Slot::Anchor, 2.5);
    e.selectSource(listenSource(1));
    run(10);
    e.publish(Slot::Restored, nullptr); // unpublishing what is not playing
    e.selectSource(Source::Before);
    e.seekSeconds(2.95);
    run(40); // runs off the end of the song: stops and rewinds
    (void)e.meters();
    (void)e.inputMeters();
    INFO("render(): %zu blocks through switches, seeks, loops, pause, gains, listening sources and end of song: %zu heap allocations",
         blocks, total);
    CHECK(blocks > 150);
    CHECK(total == 0);
}
