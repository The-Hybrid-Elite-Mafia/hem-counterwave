// Phase N: competitive algorithm laboratory. Exact mathematical cases for the new contenders,
// the per-gap referee, the competing detectors, and the laboratory framework itself.
#include "core/competition/Competition.h"
#include "core/lab/DegradationLab.h"
#include "core/validation/Metrics.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declick/GapArbiter.h"
#include "engines/declick/GapCandidates.h"
#include "engines/declick/OutlierDetectors.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace cw;

namespace {

double gapSnr(const std::vector<double>& x, std::size_t st, const std::vector<double>& est) {
    std::vector<double> ref(x.begin() + static_cast<std::ptrdiff_t>(st), x.begin() + static_cast<std::ptrdiff_t>(st + est.size()));
    return metrics::snrDb(ref, est);
}

std::vector<double> sines(std::size_t n, double fs, std::initializer_list<std::pair<double, double>> parts) {
    std::vector<double> x(n, 0.0);
    for (std::size_t i = 0; i < n; ++i)
        for (auto [f, a] : parts) x[i] += a * std::sin(2.0 * std::numbers::pi * f * static_cast<double>(i) / fs + f * 0.001);
    return x;
}

} // namespace

TEST(hermite_is_exact_on_quadratics) {
    // Centred differences give the exact slope of a quadratic, so the cubic Hermite fill is exact.
    std::vector<double> x(200);
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double t = static_cast<double>(i) / 200.0;
        x[i] = 0.3 - 0.8 * t + 1.1 * t * t;
    }
    declick::GapRequest req{90, 12, 8, 64};
    auto g = declick::reconstructGap(x, {}, req, declick::Method::CubicHermite);
    CHECK(g.ok);
    double maxErr = 0.0;
    for (std::size_t i = 0; i < 12; ++i) maxErr = std::max(maxErr, std::fabs(g.estimate[i] - x[90 + i]));
    CHECK(maxErr < 1e-12);
    // A suspect border sample makes the method refuse rather than guess.
    std::vector<unsigned char> mask(x.size(), 0);
    mask[89] = 1;
    auto bad = declick::reconstructGap(x, mask, req, declick::Method::CubicHermite);
    CHECK(!bad.ok);
    CHECK(!bad.failureReason.empty());
}

TEST(sparse_dct_recovers_exact_dictionary_atoms) {
    // A frame made of three atoms of the twice-overcomplete DCT: OMP must find them from the trusted samples
    // and rebuild the hidden gap exactly.
    const std::size_t L = 20;
    const std::size_t F = declick::candidates::sparseFrameLength(L);
    std::vector<double> x(F, 0.0);
    const std::size_t ks[3] = {37, 90, 211};
    const double amps[3] = {0.5, -0.3, 0.2};
    for (std::size_t n = 0; n < F; ++n)
        for (int j = 0; j < 3; ++j)
            x[n] += amps[j] * std::cos(std::numbers::pi * static_cast<double>((2 * n + 1) * ks[j]) / static_cast<double>(4 * F));
    const std::size_t st = F / 2 - L / 2;
    declick::GapRequest req{st, L, 16, 64};
    auto g = declick::reconstructGap(x, {}, req, declick::Method::SparseDct);
    CHECK(g.ok);
    const double snr = gapSnr(x, st, g.estimate);
    INFO("sparse DCT exact-atom gap SNR %.1f dB (frame %zu)", snr, F);
    CHECK(snr > 80.0);
}

TEST(janssen_and_sparse_rebuild_tonal_gaps) {
    const double fs = 48000.0;
    auto x = sines(20000, fs, {{220.0, 0.4}, {660.0, 0.2}, {1430.0, 0.1}});
    for (std::size_t L : {8u, 48u}) {
        declick::GapRequest req{9000, L, 32, 600};
        for (auto m : {declick::Method::JanssenIterative, declick::Method::SparseDct, declick::Method::Lsar}) {
            auto g = declick::reconstructGap(x, {}, req, m);
            CHECK(g.ok);
            const double snr = g.ok ? gapSnr(x, 9000, g.estimate) : -400.0;
            INFO("%-18s gap %2zu: %.1f dB", declick::toString(m), L, snr);
            // Gates sit below the values measured 2026-12-13 (8: LSAR 259, Janssen 257, sparse 41 dB;
            // 48: LSAR 104 (MSVC 117), Janssen 30 (MSVC 12.1!), sparse 19 dB). Sparse DCT and Janssen are clearly
            // weaker on long tonal gaps. Janssen's 48-sample result on pure tones swings with last-bit differences
            // between compilers' sin() (the near-singular AR model of three pure sines amplifies them), so its gate
            // only proves it still beats leaving the gap empty by a clear margin.
            const double gate = L == 8 ? (m == declick::Method::SparseDct ? 35.0 : 60.0)
                                       : (m == declick::Method::Lsar ? 60.0 : m == declick::Method::JanssenIterative ? 8.0 : 15.0);
            CHECK(snr > gate);
        }
    }
}

TEST(janssen_ignores_masked_garbage_in_context) {
    const double fs = 48000.0;
    auto x = sines(20000, fs, {{300.0, 0.5}, {910.0, 0.2}});
    auto y = x;
    std::vector<unsigned char> mask(y.size(), 0);
    for (std::size_t i = 8800; i < 8810; ++i) { y[i] += 0.9; mask[i] = 1; } // another suspect region in the context
    declick::GapRequest req{9000, 16, 32, 600};
    auto clean = declick::reconstructGap(x, {}, req, declick::Method::JanssenIterative);
    auto masked = declick::reconstructGap(y, mask, req, declick::Method::JanssenIterative);
    CHECK(clean.ok && masked.ok);
    const double snrMasked = gapSnr(x, 9000, masked.estimate);
    INFO("Janssen with a masked corrupt region in its context: %.1f dB", snrMasked);
    CHECK(snrMasked > 35.0);
}

TEST(referee_repairs_real_clicks_and_abstains_on_clean_audio) {
    const double fs = 48000.0;
    auto x = sines(30000, fs, {{180.0, 0.4}, {540.0, 0.15}, {1250.0, 0.05}});
    declick::GapRequest req{15000, 24, 32, 576};
    // 1) a loud click: the referee must repair it well.
    auto y = x;
    for (std::size_t i = 0; i < 24; ++i) y[15000 + i] += 0.5 * std::exp(-0.2 * static_cast<double>(i));
    auto r = declick::arbitrateGap(y, {}, req);
    CHECK(r.ok);
    CHECK(!r.abstained);
    CHECK(r.usedHoldouts);
    CHECK(r.scores.size() == 4);
    const double snr = r.ok ? gapSnr(x, 15000, r.chosen.estimate) : -400.0;
    INFO("referee picked %s, gap SNR %.1f dB, departure %.1f dB", declick::toString(r.method), snr, r.departureDb);
    CHECK(snr > 40.0);
    // 2) nothing wrong in the gap (a false alarm): the samples sit inside the model error, so it abstains.
    auto c = declick::arbitrateGap(x, {}, req);
    CHECK(c.ok);
    CHECK(c.abstained);
    // 3) with abstention switched off it still returns an estimate.
    declick::ArbiterConfig noAbs;
    noAbs.allowAbstain = false;
    auto f = declick::arbitrateGap(x, {}, req, noAbs);
    CHECK(f.ok && !f.abstained && f.chosen.estimate.size() == 24);
}

TEST(referee_abstains_on_a_click_buried_in_noise) {
    // A tiny step hidden in loud white noise cannot be told apart from the noise itself.
    lab::Rng rng(9);
    std::vector<double> x(30000);
    for (auto& v : x) v = 0.3 * rng.gaussian();
    auto y = x;
    for (std::size_t i = 0; i < 8; ++i) y[12000 + i] += 0.01;
    auto r = declick::arbitrateGap(y, {}, declick::GapRequest{12000, 8, 32, 576});
    CHECK(r.ok);
    CHECK(r.abstained);
    INFO("noise case departure %.1f dB -> %s", r.departureDb, r.abstained ? "abstained" : "repaired");
}

TEST(declick_engine_compete_mode_matches_or_beats_lsar_on_the_lab) {
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString}) {
        const double fs = 44100.0;
        auto clean = lab::makeCleanStereo(m, fs, 6.0, 2026);
        auto dirty = clean;
        auto truth = lab::injectClicks(dirty, lab::ClickSpec{}, 77);
        double reduction[2] = {0.0, 0.0};
        std::size_t outside[2] = {0, 0};
        for (int mode = 0; mode < 2; ++mode) {
            declick::DeclickEngine eng;
            (void)eng.configure(fs, 2);
            auto det = eng.detect(dirty);
            CHECK(eng.setParameter("strength", 100.0).has_value());
            CHECK(eng.setParameter("method", mode == 0 ? 0.0 : 2.0).has_value());
            eng.setBypassed(false);
            AudioBuffer out;
            auto rep = eng.process(dirty, det, out);
            CHECK(rep.has_value());
            std::vector<std::pair<int, std::pair<std::size_t, std::size_t>>> evs;
            for (const auto& e : det.events)
                if (isRepairable(e)) evs.push_back({e.channel, {e.start, e.length}});
            auto s = lab::scoreRestoration(lab::toString(m), clean, dirty, out, truth, evs);
            reduction[mode] = s.totalErrorReductionDb;
            outside[mode] = s.samplesChangedOutsideDefects;
            if (mode == 1) {
                std::uint64_t wins = 0;
                for (const auto& [k, n] : rep->methodWins) wins += n;
                CHECK(wins == rep->eventsRepaired);
            }
        }
        INFO("%-15s total reduction: LSAR %.2f dB, compete %.2f dB; samples changed outside defects %zu vs %zu", lab::toString(m),
             reduction[0], reduction[1], outside[0], outside[1]);
        CHECK(reduction[1] > reduction[0] - 1.0);
        CHECK(outside[1] <= outside[0]); // abstention can only reduce changes to good audio
    }
}

TEST(declick_compete_mode_keeps_zero_state_and_bypass_identity) {
    auto clean = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 1.0, 5);
    auto dirty = clean;
    (void)lab::injectClicks(dirty, lab::ClickSpec{}, 3);
    declick::DeclickEngine eng;
    (void)eng.configure(48000.0, 2);
    CHECK(eng.parameter("method").value() == 0.0); // default unchanged: LSAR
    CHECK(eng.setParameter("method", 2.0).has_value());
    CHECK(!eng.setParameter("method", 3.0).has_value());
    CHECK(!eng.setParameter("method", 1.5).has_value());
    auto det = eng.detect(dirty);
    AudioBuffer out;
    (void)eng.process(dirty, det, out); // still bypassed (zero-state)
    CHECK(metrics::bitIdentical(out, dirty));
    eng.setBypassed(false); // strength still 0
    (void)eng.process(dirty, det, out);
    CHECK(metrics::bitIdentical(out, dirty));
}

TEST(outlier_detectors_find_spikes_and_leave_a_pure_tone_alone) {
    const double fs = 48000.0;
    auto x = sines(48000, fs, {{150.0, 0.5}});
    declick::OutlierConfig oc;
    CHECK(declick::detectHampel(x, 0, oc).empty());
    CHECK(declick::detectDerivativeMad(x, 0, oc).empty());
    auto y = x;
    const std::size_t at[3] = {5000, 20000, 41000};
    for (auto p : at) { y[p] += 0.3; y[p + 1] -= 0.2; }
    for (int which = 0; which < 2; ++which) {
        auto ev = which == 0 ? declick::detectHampel(y, 0, oc) : declick::detectDerivativeMad(y, 0, oc);
        std::size_t hits = 0;
        for (auto p : at)
            for (const auto& e : ev)
                if (e.start <= p && e.start + e.length > p + 1 && e.kind == "click") ++hits;
        INFO("%s: %zu events, %zu of 3 spikes covered", which == 0 ? "hampel" : "derivative-mad", ev.size(), hits);
        CHECK(hits == 3);
        CHECK(ev.size() == 3);
    }
}

TEST(competition_lab_quick_run_is_complete_and_deterministic) {
    auto cfg = compete::quickConfig();
    cfg.trialsPerCell = 4;
    int resets = 0;
    cfg.memory.resetPeak = [&] { ++resets; };
    cfg.memory.peakBytes = [] { return std::uint64_t{1234}; };
    const auto a = compete::runGapContest(cfg);
    const auto b = compete::runGapContest(cfg);
    // 1 rate x 2 materials x 2 lengths x 4 trials x 8 contenders
    CHECK(a.trials.size() == 1u * 2u * 2u * 4u * 8u);
    CHECK(resets == 2 * static_cast<int>(a.trials.size()));
    CHECK(a.trials.size() == b.trials.size());
    bool same = true;
    for (std::size_t i = 0; i < a.trials.size() && i < b.trials.size(); ++i)
        same = same && a.trials[i].snrDb == b.trials[i].snrDb && a.trials[i].start == b.trials[i].start &&
               a.trials[i].chosen == b.trials[i].chosen;
    CHECK(same);
    CHECK(a.contenders.size() == 8);
    for (const auto& s : a.contenders) {
        INFO("%-18s pooled %.1f dB gain %.1f dB worse %zu fail %zu %s", s.id.c_str(), s.pooledSnrDb, s.pooledImprovementDb,
             s.worseThanLeaving, s.failures, s.qualified ? "QUALIFIED" : "");
        CHECK(s.memoryMeasured && s.peakBytes == 1234);
        if (s.id == "do-nothing") {
            CHECK_NEAR(s.pooledImprovementDb, 0.0, 1e-9);
            CHECK(!s.qualified); // doing nothing never meets the restoration objective
            CHECK(s.medianFalseAlarmDamageDb <= -399.0);
        }
        if (s.id == "linear-baseline") { CHECK(!s.eligible); CHECK(!s.qualified); }
    }
    CHECK(a.verdict.objectives.size() == 5);
    CHECK(!a.verdict.text.empty());
    CHECK(a.verdict.winnerId != "linear-baseline" && a.verdict.winnerId != "do-nothing");
    CHECK(a.cells.size() == 4);

    const auto d = compete::runDetectContest(cfg);
    CHECK(d.rows.size() == 1u * 2u * 3u);
    CHECK(d.contenders.size() == 3);
    for (const auto& s : d.contenders)
        INFO("%-15s recall %.2f clean FA/min %.1f %s", s.id.c_str(), s.recall, s.falseAlarmsPerMinuteClean, s.qualified ? "QUALIFIED" : "");

    const auto info = compete::collectRunInfo("test");
    CHECK(!info.compiler.empty() && info.hardwareThreads > 0);
    const auto json = compete::toJson(info, cfg, a, d);
    CHECK(std::count(json.begin(), json.end(), '{') == std::count(json.begin(), json.end(), '}'));
    CHECK(std::count(json.begin(), json.end(), '[') == std::count(json.begin(), json.end(), ']'));
    CHECK(json.find("\"sha256_float64\"") != std::string::npos);
    CHECK(json.find(": nan") == std::string::npos && json.find(": inf") == std::string::npos && json.find(": -inf") == std::string::npos);
    const auto md = compete::toMarkdown(info, cfg, a, d);
    CHECK(md.find("**Verdict:**") != std::string::npos);
    CHECK(compete::gapTrialsCsv(a).size() > 100);
}
