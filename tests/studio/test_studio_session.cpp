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
#include <atomic>
#include <memory>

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

// ------------------------------------------------------------------ Phase L: stem mode

namespace {
// A three-stem song in a folder, Suno style: "Song (Label).wav" plus "Song.wav" (the full mix), 16-bit WAV.
std::vector<AudioBuffer> writeStemFolder(const std::filesystem::path& dir, bool withMix, double seconds) {
    const lab::Material mats[3] = {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats};
    const char* names[3] = {"Vocals", "Guitar", "Drums"};
    std::vector<AudioBuffer> src;
    for (int i = 0; i < 3; ++i) {
        auto a = lab::makeCleanStereo(mats[i], kFs, seconds, 500 + static_cast<std::uint64_t>(i));
        for (int c = 0; c < 2; ++c)
            for (double& v : a.channel(c)) v = std::round(v * 0.5 * 32767.0) / 32768.0; // exact 16-bit values
        src.push_back(std::move(a));
    }
    AudioBuffer mix(2, src[0].frames(), kFs);
    for (const auto& a : src) lab::addInto(mix, a, 0.5);
    EncodeOptions eo;
    eo.format = SampleFormat::Pcm16;
    for (int i = 0; i < 3; ++i) (void)writeWavUtf8(pathToUtf8(dir / (std::string("Song (") + names[i] + ").wav")), src[static_cast<std::size_t>(i)], eo);
    if (withMix) (void)writeWavUtf8(pathToUtf8(dir / "Song.wav"), mix, eo);
    return src;
}

double maxAbsDiff(const Track& t, const AudioBuffer& a) {
    double m = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) m = std::max(m, std::fabs(static_cast<double>(t.sample(i, c)) - a.channel(c)[i]));
    return m;
}
} // namespace

TEST(session_stem_folder_renders_and_focuses_stems) {
    const auto dir = tempDir("cw_studio_stems");
    const auto src = writeStemFolder(dir, true, 3.0);
    PlaybackEngine e;
    StudioSession s(e);
    auto r = s.openStemFolder(pathToUtf8(dir));
    CHECK(r.has_value());
    if (!r) { INFO("%s", r.error().c_str()); return; }
    CHECK(s.stemMode() && s.stems().size() == 3);
    CHECK(s.stems()[0].label == "Drums" && s.stems()[1].label == "Guitar" && s.stems()[2].label == "Vocals"); // sorted by file name
    auto mix = decodeSongFile(pathToUtf8(dir / "Song.wav"));
    CHECK(mix.has_value());
    if (!mix) return;
    CHECK(maxAbsDiff(*s.track(Slot::Original), mix->audio) < 1e-7); // BEFORE = the full mix
    CHECK(s.song().formatLabel.find("full mix") != std::string::npos);

    s.startRender(clean::Preset::GentleClean);
    CHECK(!s.focusStem(0).has_value()); // refused while rendering
    CHECK(s.waitForRenders(600.0));
    const auto v = s.render(clean::Preset::GentleClean);
    CHECK(v.state == RenderState::Ready);
    if (v.state != RenderState::Ready) { INFO("render: %s", v.error.c_str()); return; }
    INFO("%s", v.reportText.c_str());
    CHECK(v.reportText.find("STEM SESSION") != std::string::npos);
    CHECK(e.sourceAvailable(Source::Gentle) && e.sourceAvailable(Source::GentleRemoved));
    CHECK(s.stemsDone(clean::Preset::GentleClean) == 0); // job adopted
    const auto out = dir / "HEM_GENTLE_CLEAN_STEMS";
    CHECK(std::filesystem::exists(out / "REBUILT_MIX_GENTLE_CLEAN.wav"));
    CHECK(std::filesystem::exists(out / "REBUILT_MIX_GENTLE_CLEAN_DIFFERENCE.wav"));
    CHECK(std::filesystem::exists(out / "stem_session_report.txt"));
    for (const auto& row : s.stems()) {
        CHECK(std::filesystem::exists(pathFromUtf8(row.cleanPath[0])));
        CHECK(row.removedDb[0] < -3.0 && row.removedDb[0] > -200.0);
    }
    auto files = s.exportResult(clean::Preset::GentleClean);
    CHECK(files.has_value() && files->size() >= 6);

    // Focus the Guitar stem: BEFORE = the stem file, GENTLE = its cleaned file.
    CHECK(s.focusStem(1).has_value());
    CHECK(s.focusedStem() == 1);
    CHECK(maxAbsDiff(*s.track(Slot::Original), src[1]) < 1e-7);
    auto cg = decodeSongFile(s.stems()[1].cleanPath[0]);
    CHECK(cg.has_value() && maxAbsDiff(*s.track(Slot::Gentle), cg->audio) < 1e-6);
    CHECK(e.sourceAvailable(Source::Gentle) && !e.sourceAvailable(Source::Deep));
    CHECK(s.render(clean::Preset::GentleClean).removedRmsDb < -3.0);
    // Back to the whole song.
    CHECK(s.focusStem(-1).has_value());
    CHECK(maxAbsDiff(*s.track(Slot::Original), mix->audio) < 1e-7);
    auto rb = decodeSongFile(pathToUtf8(out / "REBUILT_MIX_GENTLE_CLEAN.wav"));
    CHECK(rb.has_value() && maxAbsDiff(*s.track(Slot::Gentle), rb->audio) < 1e-6);
    CHECK(!s.focusStem(3).has_value());
    s.closeSong();
    CHECK(!s.stemMode() && s.stems().empty());
    std::filesystem::remove_all(dir);
}

TEST(session_stem_folder_without_mix_and_bad_folders) {
    const auto dir = tempDir("cw_studio_stems_nomix");
    const auto src = writeStemFolder(dir, false, 1.0);
    PlaybackEngine e;
    StudioSession s(e);
    auto r = s.openStemFolder(pathToUtf8(dir));
    CHECK(r.has_value());
    if (!r) return;
    AudioBuffer sum(2, src[0].frames(), kFs);
    for (const auto& a : src) lab::addInto(sum, a);
    CHECK(maxAbsDiff(*s.track(Slot::Original), sum) < 1e-6); // BEFORE = stems added up
    CHECK(s.song().formatLabel.find("no full mix") != std::string::npos);

    const auto one = tempDir("cw_studio_stems_one");
    EncodeOptions eo;
    (void)writeWavUtf8(pathToUtf8(one / "only.wav"), src[0], eo);
    auto r1 = s.openStemFolder(pathToUtf8(one));
    CHECK(!r1.has_value() && r1.error().find("need at least 2") != std::string::npos);
    CHECK(s.stemMode()); // the open song stays when a folder is refused

    const auto bad = tempDir("cw_studio_stems_bad");
    (void)writeWavUtf8(pathToUtf8(bad / "a.wav"), src[0], eo);
    (void)writeWavUtf8(pathToUtf8(bad / "b.wav"), lab::makeCleanStereo(lab::Material::HiHats, kFs, 0.5, 1), eo);
    auto r2 = s.openStemFolder(pathToUtf8(bad));
    CHECK(!r2.has_value() && r2.error().find("line up") != std::string::npos);
    for (const auto& d : {dir, one, bad}) std::filesystem::remove_all(d);
}

namespace {
// Fake AI pack for the studio: every model scales the spectrum by 0.5 and counts how often a model is loaded.
class HalfModel final : public neural::ISpectralModel {
public:
    explicit HalfModel(float g = 0.5f) : g_(g) {}
    std::expected<void, std::string> run(const std::vector<float>& spec, std::size_t, std::vector<float>& out) override {
        out.resize(spec.size());
        for (std::size_t i = 0; i < spec.size(); ++i) out[i] = g_ * spec[i];
        return {};
    }

private:
    float g_;
};
} // namespace

TEST(session_ai_rebuild_switch_renders_ai_stems_once_for_both_presets) {
    const auto dir = tempDir("cw_studio_ai");
    const auto src = writeStemFolder(dir, true, 3.0); // Drums, Guitar, Vocals
    PlaybackEngine e;
    StudioSession s(e);
    // Not in stem mode: refused.
    CHECK(!s.setAiRebuild(true).has_value());
    auto loads = std::make_shared<std::atomic<int>>(0);
    // The guitar model wipes its stem out: the safety catch must hand that stem back to the normal cleaning.
    s.setAiLoader([loads](const std::string& file) -> std::expected<std::unique_ptr<neural::ISpectralModel>, std::string> {
        loads->fetch_add(1);
        return std::unique_ptr<neural::ISpectralModel>(new HalfModel(file == "gtr_mss.onnx" ? 0.0f : 0.8f));
    });
    CHECK(s.openStemFolder(pathToUtf8(dir)).has_value());
    CHECK(s.aiRebuildProblem().empty());
    const auto targets = s.aiRebuildTargets();
    CHECK(targets.size() == 3); // drums, guitar, vocals all have recipes
    CHECK(!s.aiRebuild());
    CHECK(s.setAiRebuild(true).has_value());
    CHECK(s.aiRebuild());
    s.setParallelRenders(1);
    s.startRender(clean::Preset::GentleClean);
    s.startRender(clean::Preset::DeepClean);
    CHECK(!s.setAiRebuild(false).has_value()); // refused while rendering
    CHECK(s.waitForRenders(900.0));
    const auto g = s.render(clean::Preset::GentleClean), d = s.render(clean::Preset::DeepClean);
    CHECK(g.state == RenderState::Ready && d.state == RenderState::Ready);
    if (g.state != RenderState::Ready) { INFO("%s", g.error.c_str()); return; }
    // drums 3 steps, guitar 2, vocals 3 = 8 model loads, once for both renders (the second reuses the results and the
    // guitar verdict)
    INFO("model loads: %d", loads->load());
    CHECK(loads->load() == 8);
    CHECK(s.stems()[0].aiRebuilt[0] && s.stems()[0].aiRebuilt[1]);
    CHECK(!s.stems()[1].aiRebuilt[0] && !s.stems()[1].aiRebuilt[1]); // guitar: rejected, normally cleaned
    CHECK(std::filesystem::exists(pathFromUtf8(s.stems()[1].cleanPath[0])));
    CHECK(s.stems()[2].aiRebuilt[0] && s.stems()[2].aiRebuilt[1]);
    CHECK(!std::filesystem::exists(dir / "HEM_AI_REBUILD" / "2_Guitar_AI_REBUILD.wav"));
    const auto ai = dir / "HEM_AI_REBUILD";
    CHECK(std::filesystem::exists(ai / "3_Vocals_AI_REBUILD.wav"));
    CHECK(std::filesystem::exists(ai / "3_Vocals_AI_REBUILD_DIFFERENCE.wav"));
    CHECK(std::filesystem::exists(ai / "1_Drums_AI_REBUILD_report.txt"));
    CHECK(g.reportText.find("AI REBUILD") != std::string::npos);
    // Vocal recipe = three 0.8 models (de-noise, rebuild, de-reverb; within both guards): 0.512 x vocal.
    auto v = decodeSongFile(pathToUtf8(ai / "3_Vocals_AI_REBUILD.wav"));
    CHECK(v.has_value());
    if (v) {
        // Up to the 44.1 kHz band limit of the models (the lab voice has partials above 20.9 kHz that the resampler drops).
        double ee = 0.0, r = 0.0;
        for (int c = 0; c < 2; ++c) {
            const auto band = neural::resample(neural::resample(src[0].channel(c), 48000, 44100), 44100, 48000); // src order: Vocals, Guitar, Drums
            for (std::size_t k = 4800; k + 4800 < v->audio.frames(); ++k) {
                const double want = 0.512 * band[k];
                ee += (v->audio.channel(c)[k] - want) * (v->audio.channel(c)[k] - want);
                r += want * want;
            }
        }
        const double errDb = 10.0 * std::log10(ee / r + 1e-300);
        INFO("AI vocal vs 0.512 x vocal: %.1f dB", errDb);
        CHECK(errDb < -30.0);
    }
    INFO("vocal row change %.3f dB (0.488 x vocal = %.3f dB; plus the lab voice partials above 20.9 kHz)", s.stems()[2].removedDb[0], 20.0 * std::log10(0.488));
    CHECK(std::fabs(s.stems()[2].removedDb[0] - 20.0 * std::log10(0.488)) < 0.5);
    // Switching off clears the renders and returns to the whole song.
    CHECK(s.focusStem(2).has_value());
    CHECK(s.setAiRebuild(false).has_value());
    CHECK(!s.aiRebuild() && s.focusedStem() == -1);
    CHECK(s.render(clean::Preset::GentleClean).state == RenderState::NotStarted);
    CHECK(!e.sourceAvailable(Source::Gentle));
    CHECK(s.stems()[0].cleanPath[0].empty() && !s.stems()[0].aiRebuilt[0]);
    std::filesystem::remove_all(dir);
}

TEST(session_ai_rebuild_reports_a_missing_pack) {
    const auto dir = tempDir("cw_studio_ai_nopack");
    (void)writeStemFolder(dir, false, 1.0);
    PlaybackEngine e;
    StudioSession s(e);
    s.setAiPackDir(pathToUtf8(dir / "no_such_pack"));
    CHECK(s.openStemFolder(pathToUtf8(dir)).has_value());
    const auto p = s.aiRebuildProblem();
    INFO("%s", p.c_str());
    CHECK(p.find("AI_PACK") != std::string::npos);
    CHECK(!s.setAiRebuild(true).has_value() && !s.aiRebuild());
    std::filesystem::remove_all(dir);
}
