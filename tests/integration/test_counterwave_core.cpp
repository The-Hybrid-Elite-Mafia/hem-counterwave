// Phase O: HEM CounterWave Core (spec Module 25, Sections 3, 19, 20).
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/residual/CounterWave.h"
#include "core/validation/Metrics.h"
#include "engines/clean/AutoChain.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <numbers>

using namespace cw;
using residual::CorrectionLedger;
using residual::Provenance;

namespace {

AudioBuffer tone(double fs, std::size_t n, double hz, double amp, int ch = 2) {
    AudioBuffer a(ch, n, fs);
    for (int c = 0; c < ch; ++c)
        for (std::size_t i = 0; i < n; ++i) a.channel(c)[i] = amp * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / fs + 0.3 * c);
    return a;
}

AudioBuffer plus(const AudioBuffer& a, const AudioBuffer& b, double gb) {
    AudioBuffer r = a;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) r.channel(c)[i] += gb * b.channel(c)[i];
    return r;
}

bool identical(const AudioBuffer& a, const AudioBuffer& b) { return metrics::bitIdentical(a, b); }

} // namespace

TEST(ledger_records_residuals_and_verifies_the_sum) {
    const double fs = 48000.0;
    auto x = tone(fs, 48000, 220.0, 0.4);
    auto noise = tone(fs, 48000, 3100.0, 0.05);
    CorrectionLedger L(x);
    auto y1 = plus(x, noise, -0.5);
    AudioBuffer y2 = y1;
    y2.channel(0)[1000] += 0.2; // a single-sample change: stored as one short run
    CHECK(L.addStage("a", "stage A", "test", "1", Provenance::Deterministic, {{"g", 0.5}}, x, y1).has_value());
    CHECK(L.addStage("b", "stage B", "test", "1", Provenance::Statistical, {}, y1, y2).has_value());
    // A stage whose input is not the previous output is refused.
    CHECK(!L.addStage("c", "stage C", "test", "1", Provenance::ModelBased, {}, x, y2).has_value());
    CHECK(L.stages().size() == 2);
    CHECK(L.stages()[1].samplesChanged == 1);
    CHECK(L.stages()[1].regions.size() == 1);
    const auto v = L.verify();
    INFO("%s", v.text.c_str());
    CHECK(v.pass);
    CHECK(v.maxAbsError <= v.tolerance);
    // Stage residual as audio equals after - before exactly.
    const auto r2 = L.stageResidual(2);
    CHECK_NEAR(r2.channel(0)[1000], y2.channel(0)[1000] - y1.channel(0)[1000], 0.0);
    CHECK(r2.channel(1)[1000] == 0.0);
    // ADDED + REMOVED are exact negatives; ADDED = y - x.
    const auto add = L.addedCorrection(), rem = L.removedDifference();
    double worst = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) worst = std::max(worst, std::fabs(add.channel(c)[i] + rem.channel(c)[i]));
    CHECK(worst == 0.0);
}

TEST(rollback_rejects_stages_and_provenance_classes) {
    const double fs = 48000.0;
    auto x = tone(fs, 24000, 440.0, 0.3);
    auto d = tone(fs, 24000, 5000.0, 0.02);
    CorrectionLedger L(x);
    auto y1 = plus(x, d, 1.0), y2 = plus(y1, d, 1.0), y3 = plus(y2, d, -0.5);
    (void)L.addStage("a", "A", "t", "1", Provenance::Deterministic, {}, x, y1);
    (void)L.addStage("b", "B", "t", "1", Provenance::Generative, {}, y1, y2);
    (void)L.addStage("c", "C", "t", "1", Provenance::Statistical, {}, y2, y3);
    auto none = L.rollback({});
    CHECK(none.rejected.empty() && !none.approximate);
    CHECK(metrics::maxAbsDiff(none.audio, y3) <= L.verify().tolerance);
    auto all = L.rollback({1, 2, 3});
    CHECK(identical(all.audio, x)); // nothing kept: exactly the original
    auto last = L.rollback({3});
    CHECK(!last.approximate); // rejecting the last stage equals not running it
    CHECK(metrics::maxAbsDiff(last.audio, y2) <= 1e-15);
    auto gen = L.rollback({}, {'d'}); // conservative mode: drop generative changes
    CHECK(gen.rejected.size() == 1 && gen.rejected[0] == 2);
    CHECK(gen.approximate); // stage 3 ran on audio that contained stage 2's change
    INFO("%s", gen.text.c_str());
}

TEST(conflict_check_finds_undo_and_repeat) {
    const double fs = 48000.0;
    auto x = plus(tone(fs, 96000, 200.0, 0.4), tone(fs, 96000, 1000.0, 0.1), 1.0);
    auto t1k = tone(fs, 96000, 1000.0, 0.1);
    {
        CorrectionLedger L(x);
        auto y1 = plus(x, t1k, -0.8); // stage 1 removes most of the 1 kHz tone
        auto y2 = plus(y1, t1k, 0.6); // stage 2 puts most of it back
        (void)L.addStage("cut", "Tone cut", "t", "1", Provenance::Deterministic, {}, x, y1);
        (void)L.addStage("boost", "Tone restore", "t", "1", Provenance::Deterministic, {}, y1, y2);
        auto cf = L.conflicts();
        CHECK(cf.size() == 1);
        if (!cf.empty()) {
            INFO("%s", cf[0].text.c_str());
            CHECK(cf[0].kind == residual::ConflictKind::Undo);
            CHECK(cf[0].stageA == 1 && cf[0].stageB == 2);
            CHECK(cf[0].sharedTileFraction > 0.5);
        }
    }
    {
        CorrectionLedger L(x);
        auto y1 = plus(x, t1k, -0.4);
        auto y2 = plus(y1, t1k, -0.4); // stage 2 cuts the same tone again
        (void)L.addStage("cut1", "First cut", "t", "1", Provenance::Deterministic, {}, x, y1);
        (void)L.addStage("cut2", "Second cut", "t", "1", Provenance::Deterministic, {}, y1, y2);
        auto cf = L.conflicts();
        CHECK(cf.size() == 1 && cf[0].kind == residual::ConflictKind::Repeat);
    }
    {
        // Stages in separate frequency regions do not conflict.
        CorrectionLedger L(x);
        auto y1 = plus(x, t1k, -0.4);
        auto y2 = plus(y1, tone(fs, 96000, 9000.0, 0.01), 1.0);
        (void)L.addStage("cut", "Cut", "t", "1", Provenance::Deterministic, {}, x, y1);
        (void)L.addStage("air", "Air", "t", "1", Provenance::Generative, {}, y1, y2);
        for (const auto& c : L.conflicts()) INFO("unexpected: %s", c.text.c_str());
        CHECK(L.conflicts().empty());
        // Band report: stage 2 acts only in the 8-16 kHz octave.
        const auto bands = L.bandChanges();
        // Bands holding the music (200 Hz and 1 kHz tones) are untouched by stage 2.
        for (const auto& b : bands)
            if (b.loHz >= 8000.0 && b.hiHz <= 16000.0) CHECK(b.stageDb[1] > -40.0);
            else if ((b.loHz <= 200.0 && b.hiHz > 200.0) || (b.loHz <= 1000.0 && b.hiHz > 1000.0)) CHECK(b.stageDb[1] < -80.0);
    }
}

TEST(bounded_correction_weights_masks_and_stereo_link) {
    const double fs = 48000.0;
    auto x = tone(fs, 48000, 300.0, 0.3);
    auto cand = plus(x, tone(fs, 48000, 6000.0, 0.05), 1.0);
    // w = 0 everywhere: exact original; w = 1: exact candidate.
    auto y0 = residual::applyBounded(x, cand, {std::vector<double>(48000, 0.0)});
    auto y1 = residual::applyBounded(x, cand, {std::vector<double>(48000, 1.0)});
    CHECK(y0 && identical(*y0, x));
    CHECK(y1 && identical(*y1, cand));
    auto yh = residual::applyBounded(x, cand, {std::vector<double>(48000, 0.5)});
    CHECK(yh && std::fabs(yh->channel(0)[123] - (x.channel(0)[123] + 0.5 * (cand.channel(0)[123] - x.channel(0)[123]))) < 1e-15);
    CHECK(!residual::applyBounded(x, cand, {std::vector<double>(10, 1.0)}).has_value());
    // Stereo link: both channels get the mean weight.
    auto linked = residual::linkWeights({std::vector<double>(4, 1.0), std::vector<double>(4, 0.0)});
    CHECK(linked.size() == 2 && linked[0][0] == 0.5 && linked[1][3] == 0.5);
    // Frequency mask that blocks everything above 2 kHz: the 6 kHz correction is removed.
    auto ym = residual::applyFrequencyMasked(x, cand, {{1000.0, 1.0}, {2000.0, 0.0}});
    CHECK(ym.has_value());
    if (ym) {
        double e = 0.0, ec = 0.0;
        for (std::size_t i = 4096; i + 4096 < 48000; ++i) {
            e += std::pow(ym->channel(0)[i] - x.channel(0)[i], 2);
            ec += std::pow(cand.channel(0)[i] - x.channel(0)[i], 2);
        }
        INFO("masked correction left %.1f dB of the 6 kHz correction", 10.0 * std::log10(e / ec + 1e-300));
        CHECK(10.0 * std::log10(e / ec + 1e-300) < -60.0);
    }
    // A mask of 1 everywhere returns the candidate (to STFT rounding).
    auto yall = residual::applyFrequencyMasked(x, cand, {{0.0, 1.0}});
    CHECK(yall && metrics::maxAbsDiff(*yall, cand) < 1e-12);
}

TEST(candidate_comparison_measures_change_and_correlation) {
    const double fs = 48000.0;
    auto x = tone(fs, 48000, 300.0, 0.3);
    auto d = tone(fs, 48000, 3000.0, 0.03);
    auto c1 = plus(x, d, 1.0), c2 = plus(x, d, -1.0), c3 = plus(x, d, 0.1);
    auto cmp = residual::compareCandidates(x, {c1, c2, c3}, {"plus", "minus", "small"});
    CHECK(cmp.has_value());
    if (cmp) {
        CHECK_NEAR(cmp->residualCorrelation[0][1], -1.0, 1e-9);
        CHECK_NEAR(cmp->residualCorrelation[0][2], 1.0, 1e-9);
        CHECK_NEAR(cmp->candidates[0].changeDbReInput - cmp->candidates[2].changeDbReInput, 20.0, 1e-6);
        CHECK_NEAR(cmp->candidates[0].changeDbReInput, 20.0 * std::log10(0.03 / 0.3), 0.05);
    }
    CHECK(!residual::compareCandidates(x, {c1}, {}).has_value());
}

TEST(autochain_with_ledger_is_bit_identical_and_accounts_for_every_change) {
    for (auto preset : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        auto clean = lab::makeCleanStereo(lab::Material::Mix, 44100.0, 6.0, 2026);
        auto dirty = clean;
        (void)lab::injectClicks(dirty, lab::ClickSpec{}, 5);
        lab::addInto(dirty, lab::makeHaze(dirty, -30.0, 11));
        lab::addInto(dirty, lab::makeShimmer(dirty, -30.0, 12));
        lab::addInto(dirty, lab::makeSibilance(dirty, -18.0, 13, nullptr));
        const auto s = clean::presetSettings(preset);
        AudioBuffer plain, withLedger;
        auto r1 = clean::runAutoChain(dirty, s, plain);
        CorrectionLedger L(dirty);
        auto r2 = clean::runAutoChain(dirty, s, withLedger, &L);
        CHECK(r1 && r2);
        CHECK(identical(plain, withLedger)); // recording never changes the result
        CHECK(identical(L.current(), withLedger));
        CHECK(L.stages().size() == 5);
        const auto v = L.verify();
        INFO("%s: %s", s.presetName.c_str(), v.text.c_str());
        CHECK(v.pass);
        std::size_t declickChanged = 0;
        for (const auto& st : L.stages()) {
            INFO("  %d %-45s %c %7.1f dB  %zu samples, %zu regions", st.index, st.name.c_str(), residual::toLetter(st.provenance),
                 st.residualDbReInput, st.samplesChanged, st.regions.size());
            if (st.id == "declick") declickChanged = st.samplesChanged;
        }
        CHECK(declickChanged > 0); // the injected clicks were repaired and recorded
        for (const auto& c : L.conflicts()) INFO("  overlap: %s", c.text.c_str());
        // Rejecting the statistical (declick/declip) class removes exactly those stages, the rest stays.
        auto rb = L.rollback({}, {'B'});
        CHECK(!rb.approximate); // they are the last stages
        CHECK(rb.rejected.size() == 2);
        const auto json = residual::toJson(L);
        CHECK(json.find("\"verification\": {\"pass\": true") != std::string::npos);
    }
}

TEST(autochain_ledger_at_strength_zero_records_nothing) {
    auto x = lab::makeCleanStereo(lab::Material::HarmonicVoice, 48000.0, 1.0, 3);
    auto s = clean::presetSettings(clean::Preset::GentleClean);
    s.strength = 0.0;
    CorrectionLedger L(x);
    AudioBuffer y;
    CHECK(clean::runAutoChain(x, s, y, &L).has_value());
    CHECK(identical(x, y));
    CHECK(L.stages().size() == 5);
    for (const auto& st : L.stages()) CHECK(st.samplesChanged == 0 && st.regions.empty());
    CHECK(L.verify().pass && L.verify().maxAbsError == 0.0);
    // A ledger built from different audio is not used (and cannot corrupt the bookkeeping).
    auto other = lab::makeCleanStereo(lab::Material::HarmonicVoice, 48000.0, 1.0, 4);
    CorrectionLedger L2(other);
    s.strength = 0.6;
    auto r = clean::runAutoChain(x, s, y, &L2);
    CHECK(r && L2.stages().empty());
}
