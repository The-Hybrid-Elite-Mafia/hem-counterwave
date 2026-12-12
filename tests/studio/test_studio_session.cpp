// Phase U: studio session model (background Gentle/Deep renders, overviews, export) on synthetic ground truth.
#include "apps/studio/Media.h"
#include "apps/studio/StudioSession.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <algorithm>
#include <filesystem>
#include <thread>

using namespace cw;
using namespace cw::studio;

namespace {
constexpr double kFs = 48000.0;

AudioBuffer dirtySong(double seconds) {
    auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, seconds, 77);
    auto dirty = clean;
    lab::addInto(dirty, lab::makeHaze(clean, -30.0, 5));
    lab::addInto(dirty, lab::makeShimmer(clean, -28.0, 6));
    return dirty;
}

std::filesystem::path tempDir(const char* name) {
    auto d = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(d);
    std::filesystem::create_directories(d);
    return d;
}
} // namespace

TEST(session_overview_matches_brute_force) {
    Track t;
    t.channels = 2;
    t.sampleRate = kFs;
    t.frames = 10000;
    t.interleaved.resize(20000);
    for (std::size_t i = 0; i < 20000; ++i) t.interleaved[i] = static_cast<float>(std::sin(0.37 * double(i)) * (1.0 + double(i % 97) / 97.0) * 0.4);
    auto ov = buildOverview(t, 256);
    CHECK(ov.mn.size() == (10000 + 255) / 256);
    std::size_t bad = 0;
    for (std::size_t b = 0; b < ov.mn.size(); ++b) {
        float lo = 1e9f, hi = -1e9f;
        for (std::size_t f = b * 256; f < std::min<std::size_t>(10000, (b + 1) * 256); ++f)
            for (int c = 0; c < 2; ++c) { lo = std::min(lo, t.sample(f, c)); hi = std::max(hi, t.sample(f, c)); }
        bad += (lo != ov.mn[b]) || (hi != ov.mx[b]);
    }
    CHECK(bad == 0);
    // zoomed-in column (fewer frames than a bucket) reads raw samples
    auto p = overviewRange(ov, 1000, 1010, &t);
    float lo = 1e9f, hi = -1e9f;
    for (std::size_t f = 1000; f < 1010; ++f)
        for (int c = 0; c < 2; ++c) { lo = std::min(lo, t.sample(f, c)); hi = std::max(hi, t.sample(f, c)); }
    CHECK(p.mn == lo && p.mx == hi);
    // difference overview of a track with itself is silent
    auto z = buildDifferenceOverview(t, t, 256);
    CHECK(std::all_of(z.mx.begin(), z.mx.end(), [](float v) { return v == 0.f; }));
}

TEST(session_renders_both_presets_in_background_and_publishes) {
    PlaybackEngine e;
    StudioSession s(e);
    auto song = dirtySong(4.0);
    const auto input = song;
    s.openBuffer(std::move(song), "/tmp/synthetic_song.wav", "WAV FLOAT32", true);
    CHECK(s.song().loaded && s.song().channels == 2);
    CHECK_NEAR(s.song().durationSeconds, 4.0, 1e-9);
    CHECK(e.sourceAvailable(Source::Before));
    CHECK(!e.sourceAvailable(Source::Gentle));

    // playback runs while the renders happen
    e.play();
    std::vector<float> buf(512 * 2);
    s.startRender(clean::Preset::GentleClean);
    s.startRender(clean::Preset::DeepClean);
    CHECK(s.render(clean::Preset::GentleClean).state == RenderState::Running);
    CHECK(s.render(clean::Preset::DeepClean).state == RenderState::Queued); // one render at a time (memory)
    for (int k = 0; k < 20; ++k) e.render(buf.data(), 512, 2);
    const bool finished = s.waitForRenders(300.0);
    CHECK(finished);
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        const auto v = s.render(p);
        INFO("%s: %s in %.2f s, removed %.1f dB re song, out peak %.2f dBFS, back-off %d, difference check %s",
             p == clean::Preset::GentleClean ? "Gentle" : "Deep", v.state == RenderState::Ready ? "ready" : v.error.c_str(),
             v.elapsedSeconds, v.removedRmsDb, v.outputPeakDbfs, v.backoffSteps, v.differencePass ? "PASS" : "FAIL");
        CHECK(v.state == RenderState::Ready);
        CHECK(v.removedRmsDb < -10.0 && v.removedRmsDb > -80.0); // it removed something, and not the music
        CHECK(!v.reportText.empty() && v.reportJson.find("\"preset\"") != std::string::npos);
        CHECK(s.removedOverview(p) != nullptr);
    }
    CHECK(e.sourceAvailable(Source::Gentle) && e.sourceAvailable(Source::Deep));
    CHECK(e.sourceAvailable(Source::GentleRemoved) && e.sourceAvailable(Source::DeepRemoved));
    // Deep takes out at least as much as Gentle
    CHECK(s.render(clean::Preset::DeepClean).removedRmsDb >= s.render(clean::Preset::GentleClean).removedRmsDb - 0.5);

    // the studio plays exactly what the command-line chain produces (deterministic, float32)
    AudioBuffer ref;
    auto rep = clean::runAutoChain(input, clean::presetSettings(clean::Preset::GentleClean), ref);
    CHECK(rep.has_value());
    const Track* g = s.track(Slot::Gentle);
    std::size_t diff = 0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < ref.frames(); ++i) diff += g->sample(i, c) != static_cast<float>(ref.channel(c)[i]);
    CHECK(diff == 0);

    // switching to the finished render while playing
    e.selectSource(Source::Deep);
    for (int k = 0; k < 4; ++k) e.render(buf.data(), 512, 2);
    CHECK(e.audibleSource() == Source::Deep);
}

TEST(session_export_writes_clean_difference_and_report) {
    PlaybackEngine e;
    StudioSession s(e);
    auto song = dirtySong(2.0);
    const auto input = song;
    const auto dir = tempDir("cw_studio_export");
    s.openBuffer(std::move(song), (dir / "My Song.wav").string(), "WAV FLOAT32", true);
    CHECK(!s.exportResult(clean::Preset::GentleClean).has_value()); // not rendered yet
    s.startRender(clean::Preset::GentleClean);
    CHECK(s.waitForRenders(300.0));
    auto files = s.exportResult(clean::Preset::GentleClean);
    CHECK(files.has_value());
    if (!files) { INFO("%s", files.error().c_str()); return; }
    CHECK(files->size() == 4);
    CHECK(std::filesystem::exists(dir / "My Song_GENTLE_CLEAN.wav"));
    CHECK(std::filesystem::exists(dir / "My Song_GENTLE_CLEAN_DIFFERENCE.wav"));
    CHECK(std::filesystem::exists(dir / "My Song_GENTLE_CLEAN_report.json"));
    CHECK(std::filesystem::exists(dir / "My Song_GENTLE_CLEAN_report.txt"));
    auto cleanBack = decodeSongFile(pathToUtf8(dir / "My Song_GENTLE_CLEAN.wav"));
    auto diffBack = decodeSongFile(pathToUtf8(dir / "My Song_GENTLE_CLEAN_DIFFERENCE.wav"));
    CHECK(cleanBack.has_value() && diffBack.has_value());
    if (!cleanBack || !diffBack) return;
    const Track* g = s.track(Slot::Gentle);
    std::size_t notExact = 0;
    double nullErr = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < g->frames; ++i) {
            notExact += cleanBack->audio.channel(c)[i] != static_cast<double>(g->sample(i, c));
            // clean + difference must rebuild the original (null test)
            nullErr = std::max(nullErr, std::fabs(cleanBack->audio.channel(c)[i] + diffBack->audio.channel(c)[i] - input.channel(c)[i]));
        }
    INFO("exported clean vs played track: %zu differing samples; clean + difference vs original: max error %.3g", notExact, nullErr);
    CHECK(notExact == 0);
    CHECK(nullErr < 1e-6);
    std::filesystem::remove_all(dir);
}

TEST(session_opening_new_song_discards_running_render) {
    PlaybackEngine e;
    StudioSession s(e);
    s.openBuffer(dirtySong(3.0), "/tmp/a.wav", "WAV", true);
    s.startRender(clean::Preset::DeepClean);
    s.openBuffer(dirtySong(1.0), "/tmp/b.wav", "WAV", true); // while the first render still runs
    CHECK(s.render(clean::Preset::DeepClean).state == RenderState::NotStarted);
    CHECK_NEAR(s.song().durationSeconds, 1.0, 1e-9);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    s.poll();
    CHECK(!e.sourceAvailable(Source::Deep));
    s.startRender(clean::Preset::DeepClean);
    CHECK(s.waitForRenders(300.0));
    CHECK(s.render(clean::Preset::DeepClean).state == RenderState::Ready);
    CHECK(s.track(Slot::Deep)->frames == s.track(Slot::Original)->frames);
    s.closeSong();
    CHECK(!s.song().loaded && !e.sourceAvailable(Source::Before));
}

TEST(session_parallel_renders_when_allowed) {
    PlaybackEngine e;
    StudioSession s(e);
    s.setParallelRenders(2);
    s.openBuffer(dirtySong(1.5), "/tmp/p.wav", "WAV", true);
    s.startRender(clean::Preset::GentleClean);
    s.startRender(clean::Preset::DeepClean);
    CHECK(s.render(clean::Preset::DeepClean).state == RenderState::Running);
    CHECK(s.waitForRenders(300.0));
    CHECK(s.render(clean::Preset::GentleClean).state == RenderState::Ready);
    CHECK(s.render(clean::Preset::DeepClean).state == RenderState::Ready);
}
