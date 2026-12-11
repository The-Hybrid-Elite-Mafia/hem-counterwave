// End-to-end: import -> analyze -> plan -> (refuse unapproved) -> approve -> restore -> residual -> export.
#include "core/analysis/SongAnalyzer.h"
#include "core/audio/WavFile.h"
#include "core/continuum/RestorationPlan.h"
#include "core/lab/DegradationLab.h"
#include "core/project/Sha256.h"
#include "core/validation/Metrics.h"
#include "tests/TestHarness.h"

#include <filesystem>

using namespace cw;

TEST(pipeline_analysis_never_modifies_audio_and_plan_needs_approval) {
    auto audio = lab::makeCleanStereo(lab::Material::Mix, 44100.0, 4.0, 1);
    lab::injectClicks(audio, {}, 2);
    const auto before = audio;
    auto rep = analyzeSong(audio, "abc");
    CHECK(metrics::bitIdentical(before, audio));
    CHECK(!rep.plainEnglish.empty());
    CHECK(rep.channelStats.size() == 2);
    auto plan = buildPlan(rep);
    CHECK(!plan.actions.empty());
    CHECK(!plan.actions[0].approved); // never pre-approved
    auto refused = executePlan(audio, "abc", plan, 100.0);
    CHECK(!refused.has_value());
    plan.actions[0].approved = true;
    auto wrongSource = executePlan(audio, "different-hash", plan, 100.0);
    CHECK(!wrongSource.has_value());
    auto ok = executePlan(audio, "abc", plan, 100.0);
    CHECK(ok.has_value());
    if (!ok) return;
    CHECK(ok->report.eventsRepaired > 0);
    // Residual identity: original + residual == restored, exactly.
    std::size_t mismatches = 0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < audio.frames(); ++i)
            if (audio.channel(c)[i] + ok->residual.channel(c)[i] != ok->restored.channel(c)[i]) ++mismatches;
    CHECK(mismatches == 0);
}

TEST(pipeline_clean_file_gets_no_plan) {
    auto audio = lab::makeCleanStereo(lab::Material::HiHats, 48000.0, 4.0, 3);
    auto plan = buildPlan(analyzeSong(audio, "x"));
    CHECK(plan.actions.empty()); // doing nothing is the correct decision
}

TEST(pipeline_measurements_match_known_signal) {
    // Full-scale-relative sine: peak 0.5 -> -6.02 dBFS, RMS 0.5/sqrt2 -> -9.03 dBFS.
    AudioBuffer a(1, 48000, 48000.0);
    for (std::size_t i = 0; i < a.frames(); ++i) a.channel(0)[i] = 0.5 * std::sin(2.0 * 3.141592653589793 * 1000.0 * static_cast<double>(i) / 48000.0);
    auto r = analyzeSong(a, "s");
    CHECK_NEAR(r.channelStats[0].peakDbfs, -6.0206, 0.01);
    CHECK_NEAR(r.channelStats[0].rmsDbfs, -9.0309, 0.01);
    CHECK_NEAR(r.channelStats[0].dcOffset, 0.0, 1e-6);
    CHECK(r.channelStats[0].fullScaleRuns == 0);
    CHECK(r.spectrum.bandwidthHz > 900.0 && r.spectrum.bandwidthHz < 2500.0);
    // Hard clip detection.
    for (std::size_t i = 0; i < a.frames(); ++i) a.channel(0)[i] = std::clamp(4.0 * a.channel(0)[i], -1.0, 1.0);
    auto clipped = analyzeSong(a, "s");
    CHECK(clipped.channelStats[0].fullScaleRuns > 0);
    CHECK(!buildPlan(clipped).reportedButNotRepaired.empty());
}

TEST(pipeline_file_round_trip_preserves_untouched_samples) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "cw_pipeline_test";
    fs::create_directories(dir);
    auto audio = lab::makeCleanStereo(lab::Material::HarmonicVoice, 48000.0, 3.0, 4);
    lab::injectClicks(audio, {}, 5);
    EncodeOptions eo; eo.format = SampleFormat::Pcm24;
    CHECK(writeWav((dir / "in.wav").string(), audio, eo).has_value());
    auto in = readWav((dir / "in.wav").string());
    CHECK(in.has_value());
    if (!in) return;
    const std::string sha = Sha256::hex(in->rawSampleBytes);
    auto plan = buildPlan(analyzeSong(in->audio, sha));
    for (auto& a : plan.actions) a.approved = true;
    auto res = executePlan(in->audio, sha, plan, 100.0);
    CHECK(res.has_value());
    if (!res) return;
    CHECK(writeWav((dir / "out.wav").string(), res->restored, eo).has_value());
    auto out = readWav((dir / "out.wav").string());
    CHECK(out.has_value());
    // Every sample outside the repaired events must be byte-identical to the source.
    const int bps = 3, ch = 2;
    std::vector<char> touched(in->audio.frames(), 0);
    for (const auto& a : plan.actions)
        for (const auto& e : a.events.events)
            for (std::size_t i = e.start; i < e.start + e.length; ++i) touched[i] = 1;
    std::size_t diffs = 0;
    for (std::size_t n = 0; n < in->audio.frames(); ++n)
        if (!touched[n])
            for (int k = 0; k < bps * ch; ++k)
                if (in->rawSampleBytes[n * bps * ch + static_cast<std::size_t>(k)] != out->rawSampleBytes[n * bps * ch + static_cast<std::size_t>(k)]) ++diffs;
    CHECK(diffs == 0);
    fs::remove_all(dir);
}
