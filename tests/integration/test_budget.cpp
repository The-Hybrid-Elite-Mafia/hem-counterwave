// Phase R: HEM Full-Song Correction Budget (spec Section 11).
#include "core/budget/CorrectionBudget.h"
#include "core/lab/DegradationLab.h"
#include "core/residual/CounterWave.h"
#include "engines/clean/AutoChain.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <numbers>
#include <random>

using namespace cw;

namespace {

constexpr double kFs = 48000.0;

const AudioBuffer& song() {
    static const AudioBuffer x = lab::makeCleanStereo(lab::Material::Mix, kFs, 12, 5);
    return x;
}

const budget::Item* item(const budget::Report& r, const std::string& id) {
    for (const auto& it : r.items)
        if (it.id == id) return &it;
    return nullptr;
}

bool over(const budget::Report& r, const std::string& id) {
    const auto* it = item(r, id);
    return it && it->applicable && !it->pass;
}

std::string overList(const budget::Report& r) {
    std::string s;
    for (const auto& it : r.items)
        if (it.applicable && !it.pass) s += (s.empty() ? "" : ",") + it.id;
    return s.empty() ? "none" : s;
}

// Gentle high shelf: y = x - g * (x - lowpass(x)), i.e. the part above ~3 kHz turned down by about 'cutDb'.
AudioBuffer trebleCut(const AudioBuffer& x, double cutDb) {
    AudioBuffer y = x;
    const double g = 1.0 - std::pow(10.0, -cutDb / 20.0);
    const double a = std::exp(-2.0 * std::numbers::pi * 3000.0 / x.sampleRate());
    for (int c = 0; c < x.channels(); ++c) {
        double z = 0.0;
        auto& v = y.channel(c);
        for (std::size_t i = 0; i < v.size(); ++i) {
            z = a * z + (1.0 - a) * x.channel(c)[i];
            v[i] = x.channel(c)[i] - g * (x.channel(c)[i] - z);
        }
    }
    return y;
}

AudioBuffer allpass(const AudioBuffer& x, int sections) {
    AudioBuffer y = x;
    for (int c = 0; c < x.channels(); ++c) {
        auto& v = y.channel(c);
        for (int s = 0; s < sections; ++s) {
            const double a = -0.6;
            double x1 = 0.0, y1 = 0.0;
            for (double& q : v) {
                const double o = a * q + x1 - a * y1;
                x1 = q;
                y1 = o;
                q = o;
            }
        }
    }
    return y;
}

AudioBuffer gain(const AudioBuffer& x, double db) {
    AudioBuffer y = x;
    const double g = std::pow(10.0, db / 20.0);
    for (int c = 0; c < y.channels(); ++c)
        for (double& v : y.channel(c)) v *= g;
    return y;
}

AudioBuffer widen(const AudioBuffer& x, double sideGain) {
    AudioBuffer y = x;
    for (std::size_t i = 0; i < x.frames(); ++i) {
        const double m = 0.5 * (x.channel(0)[i] + x.channel(1)[i]), s = 0.5 * (x.channel(0)[i] - x.channel(1)[i]);
        y.channel(0)[i] = m + sideGain * s;
        y.channel(1)[i] = m - sideGain * s;
    }
    return y;
}

// Fast transient shaper: attacks above the slow envelope are pulled down (what an over-eager de-clicker does to drums).
AudioBuffer softenAttacks(const AudioBuffer& x) {
    AudioBuffer y = x;
    const double af = std::exp(-1.0 / (0.001 * kFs)), as = std::exp(-1.0 / (0.03 * kFs));
    for (int c = 0; c < x.channels(); ++c) {
        double ef = 0.0, es = 0.0;
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double v = std::fabs(x.channel(c)[i]);
            ef = af * ef + (1.0 - af) * v;
            es = as * es + (1.0 - as) * v;
            y.channel(c)[i] = x.channel(c)[i] * (ef > 1.2 * es ? 1.2 * es / ef : 1.0);
        }
    }
    return y;
}

AudioBuffer addTones(const AudioBuffer& x, const std::vector<double>& hz, double db) {
    AudioBuffer y = x;
    double ms = 0.0;
    for (double v : x.channel(0)) ms += v * v;
    const double a = std::sqrt(2.0 * ms / static_cast<double>(x.frames())) * std::pow(10.0, db / 20.0);
    for (int c = 0; c < y.channels(); ++c)
        for (std::size_t i = 0; i < y.frames(); ++i)
            for (double f : hz) y.channel(c)[i] += a * std::sin(2.0 * std::numbers::pi * f * static_cast<double>(i) / kFs);
    return y;
}

AudioBuffer noiseSegments(const std::vector<std::pair<double, double>>& segSecDb, std::uint64_t seed) {
    std::size_t n = 0;
    for (const auto& s : segSecDb) n += static_cast<std::size_t>(s.first * kFs);
    AudioBuffer x(1, n, kFs);
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> nd(0.0, 1.0);
    std::size_t i = 0;
    for (const auto& [sec, db] : segSecDb) {
        const double a = std::pow(10.0, db / 20.0);
        for (std::size_t k = 0; k < static_cast<std::size_t>(sec * kFs); ++k) x.channel(0)[i++] = a * nd(rng);
    }
    return x;
}

} // namespace

TEST(budget_loudness_follows_bs1770) {
    // K-weighting at 48 kHz against the coefficients published in ITU-R BS.1770-4 (shelf exact form, high-pass poles).
    const auto k = budget::kWeightingCoefficients(48000.0);
    CHECK_NEAR(k[0][0], 1.53512485958697, 1e-6);
    CHECK_NEAR(k[0][1], -2.69169618940638, 1e-6);
    CHECK_NEAR(k[0][2], 1.19839281085285, 1e-6);
    CHECK_NEAR(k[0][3], -1.69065929318241, 1e-6);
    CHECK_NEAR(k[0][4], 0.73248077421585, 1e-6);
    CHECK_NEAR(k[1][3], -1.99004745483398, 1e-6);
    CHECK_NEAR(k[1][4], 0.99007225036621, 1e-6);
    // 997 Hz sine at 0 dBFS on one channel reads -3.01 LUFS (BS.1770-4 calibration)
    AudioBuffer s(1, static_cast<std::size_t>(10 * kFs), kFs);
    for (std::size_t i = 0; i < s.frames(); ++i) s.channel(0)[i] = std::sin(2.0 * std::numbers::pi * 997.0 * static_cast<double>(i) / kFs);
    const double l = budget::integratedLoudness(s);
    INFO("997 Hz, 0 dBFS, one channel: %.3f LUFS (expected -3.01)", l);
    CHECK_NEAR(l, -3.01, 0.05);
    // loudness range: 20 s of noise at -20 dBFS then 20 s at -30 dBFS -> about 10 LU
    const auto seg = noiseSegments({{20.0, -20.0}, {20.0, -30.0}}, 3);
    const double lra = budget::loudnessRange(seg);
    INFO("two 20 s noise sections 10 dB apart: LRA %.2f LU", lra);
    CHECK(lra > 8.5 && lra < 10.5);
    const double lra2 = budget::loudnessRange(noiseSegments({{40.0, -20.0}}, 4));
    INFO("steady noise: LRA %.2f LU", lra2);
    CHECK(lra2 < 1.0);
}

TEST(budget_untouched_song_spends_nothing) {
    budget::CorrectionBudget b(song(), budget::Limits{});
    const auto r = b.measure(song());
    INFO("%s", r.text.c_str());
    CHECK(r.pass);
    CHECK(r.worstSpent < 1e-9);
    CHECK(r.items.size() == std::size(budget::kItems));
    for (std::size_t i = 0; i < r.items.size(); ++i) CHECK(r.items[i].id == budget::kItems[i]);
    // a length mismatch is an error, not a pass
    AudioBuffer shorter(2, song().frames() - 10, kFs);
    CHECK(!budget::comparePair(song(), shorter).has_value());
}

TEST(budget_each_prevention_rule_catches_its_damage) {
    const auto& x = song();
    budget::CorrectionBudget b(x, budget::Limits{});
    struct Case {
        const char* what;
        AudioBuffer y;
        std::vector<std::string> mustFail;
    };
    std::vector<Case> cases;
    cases.push_back({"top end turned down 3 dB (dullness)", trebleCut(x, 3.0), {"treble_cut", "band", "balance"}});
    cases.push_back({"4 all-pass sections (phase distortion)", allpass(x, 4), {"phase", "phase_phrase"}});
    cases.push_back({"side x 1.4 (stereo alteration)", widen(x, 1.4), {"stereo_width", "stereo_corr"}});
    cases.push_back({"+1 dB (loudness)", gain(x, 1.0), {"loudness"}});
    cases.push_back({"attacks pulled down (transient suppression)", softenAttacks(x), {"transients"}});
    cases.push_back({"new tones at 1234 and 2345 Hz, -25 dB (synthesis)", addTones(x, {1234.0, 2345.0}, -25.0), {"synthesis"}});
    for (const auto& c : cases) {
        const auto r = b.measure(c.y);
        INFO("%-50s over budget: %s", c.what, overList(r).c_str());
        CHECK(!r.pass);
        for (const auto& id : c.mustFail) {
            const bool f = over(r, id);
            if (!f) INFO("   expected %s to be over budget", id.c_str());
            CHECK(f);
        }
    }
    // things each rule must NOT flag
    const auto rPhase = b.measure(trebleCut(x, 3.0));
    CHECK(!over(rPhase, "stereo_width") && !over(rPhase, "synthesis"));
    const auto rWide = b.measure(widen(x, 1.4));
    CHECK(!over(rWide, "phase") && !over(rWide, "treble_cut") && !over(rWide, "synthesis"));
    const auto rGain = b.measure(gain(x, 1.0));
    CHECK(!over(rGain, "phase") && !over(rGain, "stereo_width") && !over(rGain, "transients") && !over(rGain, "synthesis"));
    const auto rAp = b.measure(allpass(x, 4));
    CHECK(!over(rAp, "treble_cut") && !over(rAp, "synthesis"));
    // small, legitimate changes stay within budget
    CHECK(b.measure(gain(x, 0.2)).pass);
    CHECK(b.measure(trebleCut(x, 0.3)).pass);
}

TEST(budget_strict_is_tighter_than_normal) {
    const auto& x = song();
    const auto y = trebleCut(x, 0.8);
    budget::CorrectionBudget normal(x, budget::Limits::forLevel(budget::Level::Normal));
    budget::CorrectionBudget strict(x, budget::Limits::forLevel(budget::Level::Strict));
    const auto rn = normal.measure(y), rs = strict.measure(y);
    INFO("0.8 dB top-end cut: normal %s (worst %.0f%%), strict %s (worst %.0f%%)", rn.pass ? "kept" : "over", 100 * rn.worstSpent,
         rs.pass ? "kept" : "over", 100 * rs.worstSpent);
    CHECK(rn.pass);
    CHECK(!rs.pass);
    CHECK(rs.worstSpent > rn.worstSpent);
    CHECK(budget::parseLevel("STRICT").has_value() && *budget::parseLevel("STRICT") == budget::Level::Strict);
    CHECK(!budget::parseLevel("loud").has_value());
}

TEST(budget_tracks_cumulative_and_repeated_treble_cuts) {
    const auto& x = song();
    budget::CorrectionBudget b(x, budget::Limits{});
    // three stages, each a small top-end cut that would pass on its own
    AudioBuffer y = x;
    std::vector<budget::StageReport> rs;
    for (int k = 0; k < 3; ++k) {
        const AudioBuffer next = trebleCut(y, 0.3);
        auto sr = b.evaluateStage("cut" + std::to_string(k + 1), y, next);
        INFO("stage %d: stage top end %+.2f dB (treble cut: %d); cumulative %s", k + 1, sr.charge.stageTrebleDb, sr.charge.trebleCut ? 1 : 0,
             sr.report.text.c_str());
        CHECK(sr.charge.trebleCut);
        rs.push_back(sr);
        b.commit(sr.charge);
        y = next;
    }
    CHECK(rs[0].report.pass);
    CHECK(rs[1].report.pass);
    CHECK(!rs[2].report.pass);
    CHECK(over(rs[2].report, "treble_cut_stages")); // repeated high-frequency attenuation
    // the same cumulative cut in ONE stage is judged by level only (it passes the stage-count rule)
    budget::CorrectionBudget b1(x, budget::Limits{});
    const auto one = b1.evaluateStage("one", x, y);
    CHECK(!over(one.report, "treble_cut_stages"));
    // progressive dullness: many tiny cuts eventually exceed the cumulative top-end budget even if each is tiny
    budget::Limits L;
    L.maxTrebleCutStages = 100;
    budget::CorrectionBudget b2(x, L);
    AudioBuffer z = x;
    int failedAt = 0;
    for (int k = 1; k <= 12 && failedAt == 0; ++k) {
        const AudioBuffer next = trebleCut(z, 0.25);
        auto sr = b2.evaluateStage("tiny" + std::to_string(k), z, next);
        if (!sr.report.pass) {
            failedAt = k;
            INFO("tiny cuts: over budget at stage %d: %s", k, overList(sr.report).c_str());
            CHECK(over(sr.report, "treble_cut") || over(sr.report, "band"));
        }
        b2.commit(sr.charge);
        z = next;
    }
    CHECK(failedAt >= 3 && failedAt <= 12);
}

TEST(budget_limits_repeated_harmonic_synthesis) {
    const auto& x = song();
    budget::Limits L;
    L.synthesisDbReSong = -20.0; // this test is about the stage-count rule, not the total amount
    budget::CorrectionBudget b(x, L);
    const auto y1 = addTones(x, {3456.0}, -28.0);
    auto s1 = b.evaluateStage("synth1", x, y1);
    INFO("first synthesis stage: %.1f dB re song new tonal content; %s", s1.charge.stageSynthesisDbReSong, s1.report.text.c_str());
    CHECK(s1.charge.synthesis);
    CHECK(s1.report.pass);
    b.commit(s1.charge);
    const auto y2 = addTones(y1, {5678.0}, -28.0);
    auto s2 = b.evaluateStage("synth2", y1, y2);
    INFO("second synthesis stage: %s", s2.report.text.c_str());
    CHECK(s2.charge.synthesis);
    CHECK(over(s2.report, "synthesis_stages"));
    // a pure gain stage is not synthesis
    auto g = b.evaluateStage("gain", y1, gain(y1, 0.1));
    CHECK(!g.charge.synthesis);
}

TEST(budget_allows_removing_confirmed_hum_lines) {
    const auto& clean = song();
    const auto humming = addTones(clean, {50.0, 100.0, 150.0}, -35.0);
    budget::CorrectionBudget b(humming, budget::Limits{});
    // removing the hum exactly: band levels at 50-150 Hz drop a lot
    auto blind = b.evaluateStage("hum", humming, clean);
    INFO("hum removed, lines not declared: %s", overList(blind.report).c_str());
    CHECK(!blind.report.pass);
    budget::HzRanges lines = {{20.0, 80.0}, {70.0, 130.0}, {120.0, 180.0}};
    auto declared = b.evaluateStage("hum", humming, clean, lines);
    INFO("hum removed, lines declared: %s", declared.report.text.c_str());
    CHECK(declared.report.pass);
    b.commit(declared.charge);
    // once committed the lines stay allowed for the whole-chain check
    CHECK(b.measure(clean).pass);
    // in a quiet passage a hum is most of the signal: removing it must not count as "samples replaced" once declared
    AudioBuffer quiet = clean;
    for (int ch = 0; ch < 2; ++ch)
        for (std::size_t i = 0; i < quiet.frames() / 3; ++i) quiet.channel(ch)[i] *= 0.01;
    const auto quietHum = addTones(quiet, {50.0, 100.0, 150.0}, -35.0);
    auto q0 = budget::comparePair(quietHum, quiet);
    auto q1 = budget::comparePair(quietHum, quiet, 4.0, lines);
    CHECK(q0.has_value() && q1.has_value());
    if (q0 && q1) {
        INFO("hum removed over a quiet passage: samples replaced %.2f%% (lines not declared) vs %.4f%% (declared); longest %.0f vs %.1f ms",
             q0->sampleChangePct, q1->sampleChangePct, q0->longestEventMs, q1->longestEventMs);
        CHECK(q0->sampleChangePct > 5.0);
        CHECK(q1->sampleChangePct < 0.05);
        CHECK(q1->longestEventMs < 20.0);
    }
    // an exclusion far from the change leaves the sample measurements as they were (exact overlap-add)
    AudioBuffer clicked = clean;
    for (std::size_t i = 100000; i < 100040; ++i) clicked.channel(0)[i] += 0.5;
    auto c0 = budget::comparePair(clean, clicked);
    auto c1 = budget::comparePair(clean, clicked, 4.0, {{19000.0, 19500.0}});
    CHECK(c0.has_value() && c1.has_value());
    if (c0 && c1) {
        INFO("click with and without an unrelated exclusion: %.4f%% / %.4f%% samples, %.2f / %.2f ms", c0->sampleChangePct, c1->sampleChangePct,
             c0->longestEventMs, c1->longestEventMs);
        CHECK(std::fabs(c0->sampleChangePct - c1->sampleChangePct) < 0.002);
        CHECK(std::fabs(c0->longestEventMs - c1->longestEventMs) < 0.2);
    }
}

TEST(budget_guard_backs_off_until_within_budget) {
    const auto& x = song();
    const auto y = trebleCut(x, 2.0); // about twice the top-end budget
    const auto g = budget::guard(x, y, budget::Limits{});
    INFO("%s", g.text.c_str());
    CHECK(g.scale > 0.0 && g.scale < 1.0);
    CHECK(g.report.pass);
    const auto keep = budget::guard(x, trebleCut(x, 0.3), budget::Limits{});
    CHECK(keep.scale == 1.0);
    const auto none = budget::guard(x, allpass(x, 8), budget::Limits{});
    INFO("8 all-pass sections: kept %.0f%%", 100.0 * none.scale);
    CHECK(none.scale < 0.5);
    CHECK(none.report.pass);
}

TEST(budget_audits_a_chain_and_judges_overlaps) {
    const auto& x = song();
    residual::CorrectionLedger L(x);
    // stage 1 cuts the top end, stage 2 cuts the same top end again: repeated work
    const auto y1 = trebleCut(x, 0.6);
    const auto y2 = trebleCut(y1, 0.6);
    const auto y3 = addTones(y2, {3456.0}, -28.0);
    CHECK(L.addStage("cut1", "cut", "test", "1", residual::Provenance::Deterministic, {}, x, y1).has_value());
    CHECK(L.addStage("cut2", "cut again", "test", "1", residual::Provenance::Deterministic, {}, y1, y2).has_value());
    CHECK(L.addStage("tone", "tone", "test", "1", residual::Provenance::Generative, {}, y2, y3).has_value());
    auto a = budget::auditLedger(L, budget::Limits{});
    CHECK(a.has_value());
    if (!a) return;
    INFO("%s", a->text.c_str());
    CHECK(a->stages.size() == 3);
    CHECK(a->stages[0].charge.trebleCut && a->stages[1].charge.trebleCut && !a->stages[2].charge.trebleCut);
    CHECK(a->stages[2].charge.synthesis);
    // the audit's final report is the same as measuring the end result directly with the same history
    budget::CorrectionBudget b(x, budget::Limits{});
    for (const auto& s : a->stages) b.commit(s.charge);
    const auto direct = b.measure(y3);
    CHECK(direct.pass == a->final.pass);
    CHECK_NEAR(direct.worstSpent, a->final.worstSpent, 1e-9);
    // stage 2 repeats stage 1's work: found, and judged not beneficial
    bool found = false;
    for (const auto& f : a->overlaps)
        if (f.idA == "cut1" && f.idB == "cut2") {
            found = true;
            INFO("overlap: %s", f.text.c_str());
            CHECK(f.repeatedShare > 0.5);
            CHECK(!f.beneficial);
        }
    CHECK(found);
    // JSON is produced
    CHECK(budget::toJson(*a).find("\"overlaps\"") != std::string::npos);
}

TEST(budget_gentle_and_deep_on_the_lab_song) {
    const auto& x = song();
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        residual::CorrectionLedger L(x);
        AudioBuffer out;
        auto rep = clean::runAutoChain(x, clean::presetSettings(p), out, &L);
        CHECK(rep.has_value());
        auto a = budget::auditLedger(L, budget::Limits{});
        CHECK(a.has_value());
        if (!a) continue;
        INFO("%s: %s", p == clean::Preset::GentleClean ? "Gentle" : "Deep", a->final.text.c_str());
        CHECK(a->stages.size() == L.stages().size());
        CHECK(!a->final.items.empty());
    }
}
