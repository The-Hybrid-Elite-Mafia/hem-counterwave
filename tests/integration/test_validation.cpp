// Phase S: HEM independent validation framework (spec Sections 15, 18, 33, 34).
#include "core/lab/DegradationLab.h"
#include "core/validation/RealSong.h"
#include "core/validation/Validation.h"
#include "core/validation/ValidationSuite.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <random>

using namespace cw;
using namespace cw::validation;

namespace {

constexpr double kFs = 48000.0;

AudioBuffer sine(double hz, double amp, double sec, double fs = kFs, int ch = 2) {
    AudioBuffer x(ch, static_cast<std::size_t>(sec * fs), fs);
    for (int c = 0; c < ch; ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) x.channel(c)[i] = amp * std::sin(2 * std::numbers::pi * hz * static_cast<double>(i) / fs);
    return x;
}

AudioBuffer plusNoise(const AudioBuffer& x, double sd, std::uint64_t seed) {
    AudioBuffer y = x;
    std::mt19937_64 r(seed);
    std::normal_distribution<double> n(0.0, sd);
    for (int c = 0; c < y.channels(); ++c)
        for (double& v : y.channel(c)) v += n(r);
    return y;
}

} // namespace

TEST(validation_sdr_and_si_sdr_known_values) {
    const auto x = sine(440.0, 0.5, 1.0);
    // noise power = 1% of signal power -> SDR 20 dB
    const double sigPow = 0.125;
    const auto y = plusNoise(x, std::sqrt(sigPow / 100.0), 1);
    CHECK_NEAR(sdrDb(x, y), 20.0, 0.3);
    CHECK_NEAR(siSdrDb(x, y), 20.0, 0.3);
    // a pure gain change: SI-SDR is blind to it, SDR is not
    AudioBuffer g = x;
    for (int c = 0; c < 2; ++c)
        for (double& v : g.channel(c)) v *= 0.5;
    CHECK(siSdrDb(x, g) > 100.0);
    CHECK_NEAR(sdrDb(x, g), 0.0 - 20.0 * std::log10(0.5), 1e-6); // error = 0.5x -> 6.02 dB
    CHECK(sdrDb(x, x) > 200.0);
    CHECK_NEAR(logSpectralDistanceDb(x, x), 0.0, 1e-9);
    CHECK_NEAR(spectralConvergence(x, x), 0.0, 1e-12);
}

TEST(validation_true_peak_and_loudness_reference_points) {
    // BS.1770: a 997 Hz full-scale sine on one channel... both channels at -3.01 dB RMS-equivalent gives -3.01 LUFS
    const auto x = sine(997.0, 1.0, 5.0, 48000.0, 1);
    CHECK_NEAR(loudnessLufs(x), -3.01, 0.05);
    // inter-sample peak: fs/4 sine sampled at 45 degrees has sample peak 0.707 but a true peak of 1.0
    AudioBuffer t(1, 48000, 48000.0);
    for (std::size_t i = 0; i < t.frames(); ++i) t.channel(0)[i] = std::sin(std::numbers::pi / 2.0 * static_cast<double>(i) + std::numbers::pi / 4.0);
    CHECK_NEAR(truePeakDbtp(t), 0.0, 0.2);
}

TEST(validation_pitch_tracker_finds_cents_shift) {
    const auto a = sine(220.0, 0.4, 2.0);
    const auto b = sine(220.0 * std::pow(2.0, 20.0 / 1200.0), 0.4, 2.0); // +20 cents
    const auto pd = pitchDeviation(a, b);
    CHECK(pd.frames > 100);
    CHECK_NEAR(pd.medianCents, 20.0, 3.0);
    CHECK(pd.voicingLoss < 0.05);
    CHECK_NEAR(pitchDeviation(a, a).p95Cents, 0.0, 1e-9);
}

TEST(validation_transient_timing_measures_shift) {
    AudioBuffer a(2, static_cast<std::size_t>(2 * kFs), kFs);
    for (std::size_t p = 4800; p + 2000 < a.frames(); p += 9600)
        for (int c = 0; c < 2; ++c)
            for (std::size_t k = 0; k < 1500; ++k) a.channel(c)[p + k] = 0.6 * std::exp(-static_cast<double>(k) / 200.0) * std::sin(0.3 * static_cast<double>(k));
    AudioBuffer b(2, a.frames(), kFs);
    const std::size_t shift = 240; // 5 ms
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = shift; i < a.frames(); ++i) b.channel(c)[i] = a.channel(c)[i - shift];
    const auto t = transientTiming(a, b);
    CHECK(t.refOnsets >= 8);
    CHECK_NEAR(t.meanAbsOffsetMs, 5.0, 1.5);
    CHECK(t.missedShare < 0.2);
}

TEST(validation_detection_scoring) {
    const std::vector<Region> truth = {{0, 1000, 10}, {0, 5000, 10}, {1, 9000, 10}};
    const std::vector<Region> det = {{0, 1005, 4}, {1, 9002, 3}, {0, 20000, 5}};
    const auto s = scoreDetections(truth, det, 16);
    CHECK(s.found == 2);
    CHECK(s.truePositives == 2);
    CHECK_NEAR(s.precision, 2.0 / 3.0, 1e-12);
    CHECK_NEAR(s.recall, 2.0 / 3.0, 1e-12);
    // channel matters
    CHECK(scoreDetections({{0, 100, 5}}, {{1, 100, 5}}, 16).found == 0);
    const auto l = scoreLines({50, 100, 150}, {50.4, 149.2, 300}, 1.0);
    CHECK(l.found == 2);
    CHECK_NEAR(l.precision, 2.0 / 3.0, 1e-12);
}

TEST(validation_outside_change_counts_false_positive_repairs) {
    const auto clean = sine(300.0, 0.3, 1.0);
    AudioBuffer bad = clean;
    bad.channel(0)[10000] += 0.5;
    AudioBuffer fixed = clean; // perfect repair
    const auto ok = changesOutside(clean, bad, fixed, {{0, 10000, 1}}, 8);
    CHECK(ok.samples == 0);
    AudioBuffer harmed = fixed;
    harmed.channel(1)[30000] += 0.1; // a change where there was no defect
    const auto h = changesOutside(clean, bad, harmed, {{0, 10000, 1}}, 8);
    CHECK(h.samples == 1);
    CHECK(h.energyDbReClean > -80.0);
    CHECK(nonFiniteSamples(harmed) == 0);
    harmed.channel(0)[5] = std::nan("");
    CHECK(nonFiniteSamples(harmed) == 1);
}

TEST(validation_statistics_bootstrap_and_wilcoxon) {
    const std::vector<double> v = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    const auto s = summarize(v);
    CHECK_NEAR(s.mean, 5.5, 1e-12);
    CHECK_NEAR(s.median, 5.5, 1e-12);
    CHECK(s.ciLow < 5.5 && s.ciHigh > 5.5);
    CHECK(s.ciLow > 3.0 && s.ciHigh < 8.0);
    CHECK(summarize(v).ciLow == s.ciLow); // fixed seed: reproducible
    std::vector<double> a, b;
    for (int i = 0; i < 20; ++i) { a.push_back(i); b.push_back(i + 1.0 + 0.1 * (i % 3)); }
    const auto p = pairedCompare(a, b);
    CHECK(p.positive == 20 && p.negative == 0);
    CHECK(p.wilcoxonP < 0.001);
    CHECK(p.signP < 0.001);
    const auto same = pairedCompare(a, a);
    CHECK(same.zero == 20);
    CHECK_NEAR(same.wilcoxonP, 1.0, 1e-12);
}

TEST(validation_criteria_parse_hash_and_freeze) {
    const std::string json = R"({"version":"t1","criteria":[
        {"module":"declick","metric":"recall","aggregate":"mean","op":">=","threshold":0.8,"kind":"detection","rationale":"r"},
        {"module":"declick","metric":"clean:outside_db","aggregate":"worst_max","op":"<=","threshold":-60,"kind":"preservation","rationale":"q"}]})";
    auto c = parseCriteria(json);
    CHECK(c.has_value());
    if (!c) return;
    CHECK(c->criteria.size() == 2);
    const std::string h = criteriaHash(*c);
    CHECK(h.size() == 64);
    // canonical: re-parsing the canonical text gives the same hash
    auto c2 = parseCriteria(toJson(*c));
    CHECK(c2.has_value() && criteriaHash(*c2) == h);
    CHECK(checkFrozen(*c, h + "  criteria.json\n").has_value());
    // any change after freezing is caught
    auto changed = *c;
    changed.criteria[0].threshold = 0.7;
    CHECK(!checkFrozen(changed, h).has_value());
    CHECK(!checkFrozen(*c, "not a hash").has_value());
    // bad input is rejected, not guessed
    CHECK(!parseCriteria(R"({"version":"x","criteria":[{"module":"declick","metric":"recall","aggregate":"avg","op":">=","threshold":1,"kind":"detection"}]})").has_value());
    CHECK(!parseCriteria("{").has_value());
}

TEST(validation_judge_classifies_modules) {
    Trial a;
    a.module = "declick";
    a.kind = "defect";
    a.m["recall"] = 0.9;
    a.m["outside_db"] = -50.0;
    Trial b = a;
    b.kind = "clean";
    b.m["outside_db"] = -70.0;
    CriteriaSet cs;
    cs.version = "t";
    cs.criteria.push_back({"declick", "recall", "mean", ">=", 0.8, "detection", ""});
    cs.criteria.push_back({"declick", "clean:outside_db", "worst_max", "<=", -60.0, "preservation", ""});
    auto v = judge(cs, {a, b}, {}, "held-out");
    CHECK(v.size() == 1 && v[0].status == "validated (held-out)");
    CHECK(judge(cs, {a, b}, {}, "dev")[0].status.rfind("passes development gates", 0) == 0);
    cs.criteria[1].threshold = -80.0; // preservation fails -> restricted
    CHECK(judge(cs, {a, b}, {}, "held-out")[0].status == "restricted");
    cs.criteria[0].threshold = 0.95; // accuracy/detection fails -> experimental
    CHECK(judge(cs, {a, b}, {}, "held-out")[0].status == "experimental");
    // an engineering invariant failure overrides everything
    InvariantCheck bad{"bypass_bit_identical", "x", "declick", false, "differs"};
    CHECK(judge(cs, {a, b}, {bad}, "held-out")[0].status == "unavailable");
}

TEST(validation_engineering_invariants_all_pass) {
    const auto dir = (std::filesystem::temp_directory_path() / "cw_validation_invariants").string();
    const auto inv = runInvariants(dir);
    std::filesystem::remove_all(dir);
    CHECK(inv.size() > 40);
    for (const auto& c : inv) {
        if (!c.pass) INFO("%s / %s: %s", c.id.c_str(), c.module.c_str(), c.detail.c_str());
        CHECK(c.pass);
    }
}

TEST(validation_quick_suite_runs_and_repairs_help) {
    SuiteConfig cfg;
    cfg.quick = true;
    cfg.modules = {"declick", "declip"};
    const auto trials = runTrials(cfg);
    CHECK(trials.size() == 2u * 2u * 2u * 2u); // modules x materials x seeds x (defect, clean)
    for (const auto& t : trials) {
        if (t.note.rfind("ERROR", 0) == 0) INFO("%s %s %s %s", t.module.c_str(), t.material.c_str(), t.kind.c_str(), t.note.c_str());
        CHECK(t.note.rfind("ERROR", 0) != 0);
        CHECK(t.m.at("non_finite") == 0.0);
        CHECK(t.m.size() == kMetricColumns.size());
        if (t.kind == "defect") {
            CHECK(t.m.at("sdr_gain") > 0.0);   // repair brings the audio closer to the known clean original
            CHECK(t.m.at("recall") > 0.3);
        } else {
            CHECK(t.m.at("outside_db") < -60.0); // clean input: nothing (or almost nothing) is touched
        }
    }
    SuiteResult r;
    r.config = cfg;
    r.trials = trials;
    const std::string csv = trialsCsv(trials);
    CHECK(std::count(csv.begin(), csv.end(), '\n') == static_cast<long>(trials.size() + 1));
    CHECK(toJson(r).find("\"trials\":[") != std::string::npos);
    CHECK(toMarkdown(r).find("## Engineering invariants") != std::string::npos);
}

TEST(validation_held_out_seeds_differ_from_dev) {
    SuiteConfig d, h;
    h.split = "held-out";
    for (auto s : d.seeds())
        for (auto t : h.seeds()) CHECK(s != t);
}

TEST(validation_real_song_report) {
    AudioBuffer x = lab::makeCleanStereo(lab::Material::Mix, kFs, 8.0, 3);
    lab::ClickSpec cs;
    cs.clicksPerSecond = 3.0;
    lab::injectClicks(x, cs, 4);
    // "restored" = the clean original: the click detector must find fewer events, everything else stays put
    const AudioBuffer y = lab::makeCleanStereo(lab::Material::Mix, kFs, 8.0, 3);
    auto r = validateRealSong(x, y);
    CHECK(r.has_value());
    if (!r) return;
    bool sawClicks = false;
    for (const auto& d : r->detectors)
        if (d.engine == "declick") {
            sawClicks = true;
            CHECK(d.before > d.after);
        }
    CHECK(sawClicks);
    CHECK(r->nonFinite == 0);
    CHECK(!r->findings.empty());
    CHECK(toPlainText(*r).find("no clean reference") != std::string::npos);
    CHECK(toJson(*r).find("\"detectors\":[") != std::string::npos);
    // identical files: nothing changed
    auto same = validateRealSong(y, y);
    CHECK(same.has_value() && same->dnaPass && same->budgetPass);
    // shape mismatch is refused
    CHECK(!validateRealSong(x, AudioBuffer(2, 100, kFs)).has_value());
}
