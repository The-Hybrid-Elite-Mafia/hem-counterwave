// Phase L ground-truth tests for the stem session (12-13 stem songs): loading checks, silent-stem pass-through,
// RAM planning, parallel cleanup that matches the sequential auto-chain, and the recombine check against a full mix.
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/validation/Metrics.h"
#include "engines/clean/AutoChain.h"
#include "engines/stems/StemSession.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;
constexpr std::uint64_t kGiB = 1024ull * 1024ull * 1024ull;

// Three lab sources, each stem holding its own source plus -16.5 dB of the other two (as in the auto-chain stage 1 test).
std::vector<stems::StemInput> bleedStems(double seconds, std::vector<AudioBuffer>* sources = nullptr) {
    const lab::Material mats[3] = {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats};
    const char* names[3] = {"Vocals", "Guitar", "Percussion"};
    std::vector<AudioBuffer> src;
    for (auto m : mats) src.push_back(lab::makeCleanStereo(m, kFs, seconds, 2026));
    std::vector<stems::StemInput> out;
    for (std::size_t i = 0; i < 3; ++i) {
        auto s = src[i];
        for (std::size_t j = 0; j < 3; ++j)
            if (j != i) lab::addInto(s, src[j], 0.15);
        out.push_back({names[i], std::move(s)});
    }
    if (sources) *sources = std::move(src);
    return out;
}

AudioBuffer quietTone(double seconds, double dbfs) {
    AudioBuffer a(2, static_cast<std::size_t>(seconds * kFs), kFs);
    const double amp = std::pow(10.0, dbfs / 20.0);
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < a.frames(); ++i)
            a.channel(c)[i] = amp * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / kFs);
    return a;
}

stems::SessionOptions opts(int workers) {
    stems::SessionOptions o;
    o.maxWorkers = workers;
    o.ramBytesOverride = 64 * kGiB;
    return o;
}
} // namespace

TEST(stems_label_from_filename) {
    CHECK(stems::labelFromFilename("C:/Songs/Fingertips (Backing Vocals).wav") == "Backing Vocals");
    CHECK(stems::labelFromFilename("Fingertips (Vocals).wav") == "Vocals");
    CHECK(stems::labelFromFilename("/x/Lead_Guitar.wav") == "Lead Guitar");
    CHECK(stems::labelFromFilename("Bass.wav") == "Bass");
    CHECK(stems::labelFromFilename("Song (2) final.wav") == "Song (2) final"); // parentheses not at the end: not a Suno label
}

TEST(stems_memory_plan_for_13_full_length_stems) {
    const std::size_t frames = static_cast<std::size_t>(232.8 * kFs); // Fingertips length
    const auto p16 = stems::planMemory(13, 13, frames, 2, kFs, true, 16 * kGiB, 0.5, 8);
    const auto p32 = stems::planMemory(13, 13, frames, 2, kFs, true, 32 * kGiB, 0.5, 8);
    const auto p64 = stems::planMemory(13, 13, frames, 2, kFs, true, 64 * kGiB, 0.5, 8);
    const auto p4 = stems::planMemory(13, 13, frames, 2, kFs, true, 4 * kGiB, 0.5, 8);
    INFO("16 GB: %s", p16.note.c_str());
    INFO("32 GB: %s", p32.note.c_str());
    INFO("64 GB: %s", p64.note.c_str());
    INFO(" 4 GB: %s", p4.note.c_str());
    CHECK(p16.fits && p32.fits && p64.fits);
    CHECK(!p4.fits);
    CHECK(p16.workers >= 1 && p16.workers <= p32.workers && p32.workers <= p64.workers && p64.workers <= 8);
    CHECK(p32.workers >= 3);
    CHECK(p16.peakBytes <= 16 * kGiB * 8 / 10); // the 16 GB plan stays inside 80% of RAM
    // 13 stereo stems in double precision: 13 * 11.17 M * 2 * 8 bytes
    CHECK_NEAR(static_cast<double>(p16.inputBytes) / 1e9, 13.0 * static_cast<double>(frames) * 16.0 / 1e9, 1e-6);
    const auto pSilent = stems::planMemory(13, 1, frames, 2, kFs, false, 64 * kGiB, 0.5, 8);
    CHECK(pSilent.workers == 1 && pSilent.bleedBytes == 0); // one active stem: no bleed stage, no point in more workers
}

TEST(stems_session_matches_sequential_chain_and_passes_silent_stems) {
    auto st = bleedStems(8.0);
    std::vector<AudioBuffer> plain;
    for (const auto& s : st) plain.push_back(s.audio);
    const AudioBuffer silentZero(2, st[0].audio.frames(), kFs);
    const AudioBuffer silentQuiet = quietTone(8.0, -70.0);
    st.push_back({"Brass", silentZero});
    st.push_back({"Woodwinds", silentQuiet});

    const auto s = clean::presetSettings(clean::Preset::DeepClean);
    std::vector<AudioBuffer> ref;
    auto refReps = clean::runAutoChainStems(plain, s, ref);
    CHECK(refReps.has_value() && ref.size() == 3);
    if (!refReps || ref.size() != 3) return;

    std::vector<AudioBuffer> got(st.size());
    std::set<std::size_t> seen;
    int calls = 0;
    auto res = stems::runStemSession(st, nullptr, s, opts(3),
                                     [&](std::size_t i, const AudioBuffer& out, const clean::ChainReport&) {
                                         ++calls;
                                         seen.insert(i);
                                         got[i] = out;
                                     },
                                     nullptr);
    CHECK(res.has_value());
    if (!res) { INFO("error: %s", res.error().c_str()); return; }
    INFO("%s", stems::toPlainText(*res).c_str());
    CHECK(calls == 5 && seen.size() == 5);
    CHECK(res->workersUsed == 3);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(metrics::bitIdentical(got[i], ref[i])); // three stems side by side = the sequential auto-chain, bit for bit
        CHECK(!res->stems[i].silent);
        CHECK(res->stems[i].bleedRemovedReStemDb > -40.0 && res->stems[i].bleedRemovedReStemDb < -3.0);
        CHECK(res->stems[i].bleedFromDb.size() == 2); // silent stems are not counted as bleed sources
        CHECK(res->reports[i].stages[0].status == "applied (see stem session report)");
    }
    CHECK(res->stems[3].silent && res->stems[4].silent);
    CHECK(metrics::bitIdentical(got[3], silentZero));
    CHECK(metrics::bitIdentical(got[4], silentQuiet));
    CHECK(res->reports[4].notes.size() == 1);
}

TEST(stems_recombine_check_against_full_mix) {
    auto st = bleedStems(6.0);
    AudioBuffer mix(2, st[0].audio.frames(), kFs);
    for (const auto& s : st) lab::addInto(mix, s.audio, 0.8); // the "full mix" is the stems at -1.94 dB
    auto bypass = clean::presetSettings(clean::Preset::GentleClean);
    bypass.strength = 0.0;
    for (int k = 1; k <= 5; ++k) bypass.enableStage[k] = false;
    AudioBuffer rebuilt;
    auto res = stems::runStemSession(st, &mix, bypass, opts(2), nullptr, &rebuilt);
    CHECK(res.has_value());
    if (!res) return;
    const auto& rc = res->recombine;
    INFO("bypass: gain %+.3f dB, mix minus stems %.1f dB, cleaned vs sum %.1f dB", rc.fittedGainDb, rc.sumVsMixResidualDb, rc.cleanedVsSumDb);
    CHECK(rc.mixGiven);
    CHECK_NEAR(rc.fittedGainDb, 20.0 * std::log10(0.8), 1e-9);
    CHECK(rc.sumVsMixResidualDb < -250.0);
    CHECK(rc.cleanedVsSumDb < -250.0);
    CHECK(metrics::snrDb(mix.channel(0), rebuilt.channel(0)) > 250.0); // with everything off the rebuilt mix is the mix

    // Now clean for real: the rebuilt mix differs from the mix by what cleaning removed, at the mix's level.
    auto st2 = bleedStems(6.0);
    AudioBuffer rebuilt2;
    auto res2 = stems::runStemSession(st2, &mix, clean::presetSettings(clean::Preset::GentleClean), opts(2), nullptr, &rebuilt2);
    CHECK(res2.has_value());
    if (!res2) return;
    INFO("gentle: cleaned vs sum %.1f dB, rebuilt peak %.2f dBFS", res2->recombine.cleanedVsSumDb, res2->recombine.rebuiltPeakDbfs);
    CHECK(res2->recombine.cleanedVsSumDb > -60.0 && res2->recombine.cleanedVsSumDb < -3.0);
    CHECK_NEAR(res2->recombine.fittedGainDb, 20.0 * std::log10(0.8), 1e-9);
    CHECK(rebuilt2.frames() == mix.frames());
}

TEST(stems_rebuilt_mix_keeps_what_the_separation_missed) {
    // Separated stems never add back up to the song exactly. Mix = 0.9 * stems + material no stem holds (a fourth source).
    // The rebuilt mix must keep that material and change only by what cleaning took out of the stems.
    auto st = bleedStems(6.0);
    const auto extra = lab::makeCleanStereo(lab::Material::Mix, kFs, 6.0, 77);
    AudioBuffer mix(2, st[0].audio.frames(), kFs);
    for (const auto& s : st) lab::addInto(mix, s.audio, 0.9);
    lab::addInto(mix, extra, 0.3);
    std::vector<AudioBuffer> orig;
    for (const auto& s : st) orig.push_back(s.audio);
    std::vector<AudioBuffer> cleaned(st.size());
    AudioBuffer rebuilt, sum;
    auto res = stems::runStemSession(st, &mix, clean::presetSettings(clean::Preset::GentleClean), opts(3),
                                     [&](std::size_t i, const AudioBuffer& out, const clean::ChainReport&) { cleaned[i] = out; }, &rebuilt, &sum);
    CHECK(res.has_value());
    if (!res) return;
    const double g = std::pow(10.0, res->recombine.fittedGainDb / 20.0);
    INFO("fitted gain %.4f, mix minus stems %.1f dB", g, res->recombine.sumVsMixResidualDb);
    CHECK(res->recombine.sumVsMixResidualDb > -30.0); // the stems really do not rebuild this mix
    double worst = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t k = 0; k < mix.frames(); ++k) {
            double removed = 0.0, cs = 0.0;
            for (std::size_t i = 0; i < st.size(); ++i) {
                removed += orig[i].channel(c)[k] - cleaned[i].channel(c)[k];
                cs += cleaned[i].channel(c)[k];
            }
            worst = std::max(worst, std::fabs(rebuilt.channel(c)[k] - (mix.channel(c)[k] - g * removed)));
            worst = std::max(worst, std::fabs(sum.channel(c)[k] - g * cs));
        }
    CHECK(worst < 1e-12);
    // The fourth source survives in the rebuilt mix but is missing from the plain stem sum.
    auto corr = [&](const AudioBuffer& y) {
        double xy = 0.0, xx = 0.0;
        for (std::size_t k = 0; k < y.frames(); ++k) { xy += y.channel(0)[k] * extra.channel(0)[k]; xx += extra.channel(0)[k] * extra.channel(0)[k]; }
        return xy / xx;
    };
    INFO("share of the unseparated part: rebuilt %.3f, stem sum %.3f (put in: 0.300)", corr(rebuilt), corr(sum));
    CHECK(std::fabs(corr(rebuilt) - corr(mix)) < 0.02);
}

TEST(stems_rejects_bad_sets) {
    auto st = bleedStems(2.0);
    const auto s = clean::presetSettings(clean::Preset::GentleClean);
    {
        auto bad = st;
        bad[1].audio = AudioBuffer(2, bad[0].audio.frames() - 10, kFs);
        auto r = stems::runStemSession(bad, nullptr, s, opts(1), nullptr, nullptr);
        CHECK(!r.has_value() && r.error().find("Guitar") != std::string::npos && r.error().find("length") != std::string::npos);
    }
    {
        auto bad = st;
        bad[2].audio.setSampleRate(44100.0);
        auto r = stems::runStemSession(bad, nullptr, s, opts(1), nullptr, nullptr);
        CHECK(!r.has_value() && r.error().find("sample rate") != std::string::npos);
    }
    {
        auto many = st;
        while (many.size() <= stems::kMaxStems) many.push_back(st[0]);
        auto r = stems::runStemSession(many, nullptr, s, opts(1), nullptr, nullptr);
        CHECK(!r.has_value() && r.error().find("too many") != std::string::npos);
    }
    {
        auto ok = st;
        const AudioBuffer mix(2, st[0].audio.frames() + 1, kFs);
        auto r = stems::runStemSession(ok, &mix, s, opts(1), nullptr, nullptr);
        CHECK(!r.has_value() && r.error().find("full mix") != std::string::npos);
    }
    {
        auto ok = st;
        stems::SessionOptions tiny = opts(1);
        tiny.ramBytesOverride = 16ull * 1024ull * 1024ull; // 16 MB
        auto r = stems::runStemSession(ok, nullptr, s, tiny, nullptr, nullptr);
        CHECK(!r.has_value() && r.error().find("not enough memory") != std::string::npos);
    }
}

TEST(stems_thirteen_stem_song) {
    // A whole song as 13 stems: 10 real parts (bleeding lab sources at different levels) and 3 empty ones.
    std::vector<AudioBuffer> src;
    const lab::Material mats[4] = {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix};
    std::vector<stems::StemInput> st;
    for (int i = 0; i < 10; ++i) {
        auto a = lab::makeCleanStereo(mats[i % 4], kFs, 4.0, 3000 + static_cast<std::uint64_t>(i));
        const double g = std::pow(10.0, -0.1 * i); // 0 to -9 dB
        for (int c = 0; c < 2; ++c)
            for (double& v : a.channel(c)) v *= g;
        src.push_back(std::move(a));
    }
    for (int i = 0; i < 10; ++i) {
        auto s = src[static_cast<std::size_t>(i)];
        lab::addInto(s, src[static_cast<std::size_t>((i + 1) % 10)], 0.05);
        st.push_back({"Part " + std::to_string(i + 1), std::move(s)});
    }
    for (const char* n : {"Brass", "Woodwinds", "FX"}) st.push_back({n, AudioBuffer(2, src[0].frames(), kFs)});
    AudioBuffer mix(2, src[0].frames(), kFs);
    for (const auto& s : st) lab::addInto(mix, s.audio, 1.0);
    int calls = 0;
    AudioBuffer rebuilt;
    auto res = stems::runStemSession(st, &mix, clean::presetSettings(clean::Preset::GentleClean), opts(4),
                                     [&](std::size_t, const AudioBuffer& out, const clean::ChainReport&) {
                                         ++calls;
                                         CHECK(out.frames() == src[0].frames() && out.channels() == 2);
                                     },
                                     &rebuilt);
    CHECK(res.has_value());
    if (!res) { INFO("error: %s", res.error().c_str()); return; }
    INFO("%s", stems::toPlainText(*res).c_str());
    CHECK(calls == 13 && res->stems.size() == 13 && res->reports.size() == 13);
    int silent = 0;
    for (const auto& s : res->stems) silent += s.silent ? 1 : 0;
    CHECK(silent == 3);
    CHECK(res->workersUsed == 4);
    CHECK_NEAR(res->recombine.fittedGainDb, 0.0, 1e-9);
    CHECK(res->recombine.sumVsMixResidualDb < -250.0);
    CHECK(res->recombine.cleanedVsSumDb < -3.0);
    for (const auto& st2 : st) CHECK(st2.audio.frames() == 0 || st2.label == "Brass" || st2.label == "Woodwinds" || st2.label == "FX"); // inputs freed after cleaning
}
