// Phase Q: HEM Continuum full-song coordination (spec Section 9).
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/validation/Metrics.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <numbers>

using namespace cw;

namespace {

constexpr double kFs = 48000.0;

struct Case {
    AudioBuffer clean, damaged;
};

// Lab mix with clicks everywhere, a steady 50 Hz hum family at -35 dB re music and digital haze only in the second half.
// The hum is exact to the sample clock and the clip is 10 s long. Since 2026-12-23 Hum Null reports that and leaves it
// alone: an exact tone is the same signal as a held synth bass, and real mains drift cannot be seen in 10 s at -35 dB
// (engines/hum/MainsHum.h). Hum that is proven and removed through the chain: continuum_removes_proven_mains_hum below.
const Case& damagedCase() {
    static const Case c = [] {
        Case k;
        k.clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 10, 5);
        k.damaged = k.clean;
        lab::ClickSpec cs;
        cs.clicksPerSecond = 2;
        lab::injectClicks(k.damaged, cs, 3);
        const double r = lab::rmsOf(k.clean) * std::pow(10.0, -35.0 / 20.0);
        for (int ch = 0; ch < 2; ++ch)
            for (std::size_t i = 0; i < k.damaged.frames(); ++i) {
                const double t = static_cast<double>(i) / kFs;
                k.damaged.channel(ch)[i] += r * (std::sin(2 * std::numbers::pi * 50 * t) + 0.5 * std::sin(2 * std::numbers::pi * 100 * t + 0.3) +
                                                 0.3 * std::sin(2 * std::numbers::pi * 150 * t + 1.0));
            }
        auto hz = lab::makeHaze(k.clean, -30.0, 9);
        for (int ch = 0; ch < 2; ++ch)
            for (std::size_t i = 0; i < hz.frames() / 2; ++i) hz.channel(ch)[i] = 0.0;
        lab::addInto(k.damaged, hz);
        return k;
    }();
    return c;
}

const continuum::Plan& damagedPlan() {
    static const continuum::Plan p = [] {
        auto r = continuum::analyze(damagedCase().damaged, continuum::Settings{});
        return r ? *r : continuum::Plan{};
    }();
    return p;
}

const continuum::Action* actionFor(const continuum::Plan& p, const std::string& id) {
    for (const auto& a : p.actions)
        if (a.id == id) return &a;
    return nullptr;
}

const continuum::StageOutcome* stageFor(const continuum::Result& r, const std::string& id) {
    for (const auto& s : r.stages)
        if (s.id == id) return &s;
    return nullptr;
}

} // namespace

TEST(continuum_trajectory_values) {
    // one event [1000, 1100), margin 50, ramp 100: flat 950..1149, raised-cosine ramps 850..949 and 1150..1249
    const auto w = continuum::trajectory({{1000, 1100}}, 2000, 50, 100, 1.0);
    CHECK(w.size() == 2000);
    CHECK_NEAR(w[849], 0.0, 1e-12);
    CHECK_NEAR(w[850], 0.0, 1e-12);
    CHECK_NEAR(w[900], 0.5, 1e-12);
    CHECK_NEAR(w[950], 1.0, 1e-12);
    CHECK_NEAR(w[1149], 1.0, 1e-12);
    CHECK_NEAR(w[1200], 0.5, 1e-12);
    CHECK_NEAR(w[1250], 0.0, 1e-12);
    CHECK_NEAR(w[1500], 0.0, 1e-12);
    // overlapping events take the maximum (never add up), strength scales everything
    const auto w2 = continuum::trajectory({{100, 200}, {180, 300}, {0, 10}}, 500, 0, 20, 0.6);
    double mx = 0.0;
    for (double v : w2) mx = std::max(mx, v);
    CHECK_NEAR(mx, 0.6, 1e-12);
    CHECK_NEAR(w2[0], 0.6, 1e-12);
    CHECK_NEAR(w2[250], 0.6, 1e-12);
    // ramps clipped at the file edges stay in range
    const auto w3 = continuum::trajectory({{0, 5}, {495, 500}}, 500, 10, 40, 1.0);
    for (double v : w3) CHECK(v >= 0.0 && v <= 1.0);
    CHECK(continuum::trajectory({}, 100, 5, 5, 1.0) == std::vector<double>(100, 0.0));
}

TEST(continuum_analysis_changes_nothing_and_needs_approval) {
    const auto& c = damagedCase();
    const AudioBuffer before = c.damaged;
    const auto& p = damagedPlan();
    CHECK(!p.actions.empty());
    CHECK(c.damaged.channel(0) == before.channel(0) && c.damaged.channel(1) == before.channel(1));
    CHECK(p.sourceFingerprint == continuum::sampleFingerprint(c.damaged));
    CHECK(p.corruption.frames > 0 && p.protection.frames == p.corruption.frames && p.confidence.frames == p.corruption.frames);
    for (const auto& a : p.actions) INFO("%-10s proposed=%d events=%zu coverage=%.1f%%", a.id.c_str(), a.proposed ? 1 : 0, a.actionable, 100.0 * a.coverage);
    // the defects that are really there are proposed
    const auto* dc = actionFor(p, "declick");
    const auto* hm = actionFor(p, "hum");
    const auto* sp = actionFor(p, "spectral");
    CHECK(dc && dc->proposed && dc->actionable >= 10);
    CHECK(hm && !hm->proposed); // reported, not proposed (see damagedCase)
    CHECK(sp && sp->proposed);
    // nothing approved -> refused, the song is never changed silently
    auto none = continuum::execute(c.damaged, p, continuum::Settings{});
    CHECK(!none.has_value());
    // approving an unknown action fails
    auto p2 = p;
    CHECK(!continuum::approve(p2, "nonsense").has_value());
    // a plan made for different audio is refused
    auto p3 = p;
    CHECK(continuum::approve(p3, "declick").has_value());
    AudioBuffer other = c.damaged;
    other.channel(0)[123] += 1e-6;
    CHECK(!continuum::execute(other, p3, continuum::Settings{}).has_value());
    // bad strength refused
    continuum::Settings bad;
    bad.strength = 1.5;
    CHECK(!continuum::analyze(c.damaged, bad).has_value());
}

TEST(continuum_full_restore_improves_and_keeps_dna) {
    const auto& c = damagedCase();
    auto p = damagedPlan();
    CHECK(continuum::approve(p, "all").has_value());
    continuum::Settings s;
    auto r = continuum::execute(c.damaged, p, s);
    CHECK(r.has_value());
    if (!r) return;
    const double before = metrics::snrDb(c.clean.channel(0), c.damaged.channel(0));
    const double after = metrics::snrDb(c.clean.channel(0), r->restored.channel(0));
    INFO("SNR before %.2f dB after %.2f dB", before, after);
    for (const auto& st : r->stages) INFO("%-10s %s (%zu events, change %.1f dB)", st.id.c_str(), st.status.c_str(), st.eventsAtRun, st.changeDbReSong);
    CHECK(after > before + 0.5);
    CHECK(r->rejected.empty());
    CHECK(r->finalVerdict.pass);
    CHECK(r->ledger.has_value());
    CHECK(r->verification.pass);
    const auto* dc = stageFor(*r, "declick");
    const auto* hm = stageFor(*r, "hum");
    CHECK(dc && dc->status.rfind("kept", 0) == 0);
    CHECK(hm && hm->status.rfind("not proposed", 0) == 0); // see damagedCase
    // the ledger reproduces the restored song exactly
    CHECK(r->ledger->current().channel(0) == r->restored.channel(0));
    // Time-varying strength: the spectral stage is applied with a curve that is zero away from its findings, and where
    // the curve is zero (with 4 frames of margin, beyond any STFT spread of the protection gate) the song is untouched.
    // How much more it removes in the hazy half is reported only: the Gentle haze/sibilance stages themselves barely
    // tell this lab haze from clean music (Linux about 2 dB, Windows 0 dB: last-bit libm differences in the lab
    // material decide it), so that is an engine limit documented in the Phase Q report, not a coordinator property.
    const auto* spSt = stageFor(*r, "spectral");
    CHECK(spSt != nullptr);
    for (const auto& rec : r->ledger->stages()) {
        if (rec.id != "spectral" || !spSt) continue;
        const auto res = r->ledger->stageResidual(rec.index);
        const std::size_t half = res.frames() / 2;
        double early = 0.0, late = 0.0;
        for (int ch = 0; ch < res.channels(); ++ch)
            for (std::size_t i = 0; i < res.frames(); ++i) (i < half ? early : late) += res.channel(ch)[i] * res.channel(ch)[i];
        INFO("spectral stage removed %.1f dB more in the hazy second half than in the clean first half",
             10.0 * std::log10((late + 1e-30) / (early + 1e-30)));
        const auto& fw = spSt->frameWeight;
        const std::size_t frames = fw.size();
        CHECK(frames > 8);
        if (frames <= 8) break;
        const std::size_t hop = (res.frames() - 1) / (frames - 1) + ((res.frames() - 1) % (frames - 1) ? 1 : 0);
        std::size_t quiet = 0;
        double quietE = 0.0, totalE = early + late;
        for (std::size_t t = 4; t + 4 < frames; ++t) {
            bool zero = true;
            for (std::size_t k = t - 4; k <= t + 4; ++k) zero = zero && fw[k] == 0.0f;
            if (!zero) continue;
            ++quiet;
            const std::size_t a = t * hop - hop / 2, b = std::min(res.frames(), t * hop + hop / 2);
            for (int ch = 0; ch < res.channels(); ++ch)
                for (std::size_t i = a; i < b; ++i) quietE += res.channel(ch)[i] * res.channel(ch)[i];
        }
        INFO("spectral weight curve: %zu of %zu frames well away from any finding; change there %.1f dB re the stage's change",
             quiet, frames, 10.0 * std::log10((quietE + 1e-300) / (totalE + 1e-300)));
        CHECK(quiet > frames / 20);
        CHECK(quietE <= 1e-12 * totalE);
    }
}

TEST(continuum_weights_change_smoothly) {
    const std::size_t ramp = 2400; // 50 ms
    const auto w = continuum::trajectory({{10000, 10050}, {30000, 90000}, {91000, 91010}}, 120000, 2400, ramp, 0.85);
    double maxSlope = 0.0;
    for (std::size_t i = 1; i < w.size(); ++i) maxSlope = std::max(maxSlope, std::fabs(w[i] - w[i - 1]));
    const double bound = 0.85 * std::numbers::pi / (2.0 * static_cast<double>(ramp)) * 1.01;
    INFO("max per-sample weight step %.3e (bound %.3e)", maxSlope, bound);
    CHECK(maxSlope <= bound);
}

TEST(continuum_removes_proven_mains_hum) {
    // Hum the engine can prove (30 s, -22 dB re the music, pitch wandering as the grid's does) is proposed, runs through
    // the chain with the guards on, and is taken out.
    const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 30, 12);
    AudioBuffer damaged = clean;
    const double a = lab::rmsOf(clean) * std::sqrt(2.0) * std::pow(10.0, -22.0 / 20.0);
    const double period[] = {97.0, 41.0, 17.0, 7.0}, dev[] = {0.012, 0.008, 0.004, 0.002}, first[] = {0.3, 1.1, 2.9, 4.2};
    std::vector<double> hum(damaged.frames());
    double ph = 0.0;
    for (std::size_t i = 0; i < hum.size(); ++i) {
        double df = 0.0;
        for (int k = 0; k < 4; ++k) df += dev[k] * std::sin(2 * std::numbers::pi * static_cast<double>(i) / (period[k] * kFs) + first[k]);
        ph += 2 * std::numbers::pi * (60.0 + df) / kFs;
        hum[i] = a * (std::sin(ph) + 0.5 * std::sin(2 * ph + 0.3) + 0.35 * std::sin(3 * ph + 1.0));
    }
    for (int ch = 0; ch < 2; ++ch)
        for (std::size_t i = 0; i < hum.size(); ++i) damaged.channel(ch)[i] += hum[i];
    continuum::Settings s;
    s.skip = {"declip", "declick", "decrackle", "dethump", "comb", "denoise", "defizz", "spectral", "warble", "stereo", "air"};
    auto p = continuum::analyze(damaged, s);
    CHECK(p.has_value());
    if (!p) return;
    const auto* hm = actionFor(*p, "hum");
    CHECK(hm && hm->proposed);
    CHECK(continuum::approve(*p, "all").has_value());
    auto r = continuum::execute(damaged, *p, s);
    CHECK(r.has_value());
    if (!r) return;
    const auto* st = stageFor(*r, "hum");
    double left = 0.0, was = 0.0;
    for (std::size_t i = 0; i < hum.size(); ++i) {
        const double d = r->restored.channel(0)[i] - clean.channel(0)[i];
        left += d * d;
        was += hum[i] * hum[i];
    }
    INFO("hum      %s; hum left %.1f dB", st ? st->status.c_str() : "(no stage)", 10.0 * std::log10(std::max(left, 1e-300) / was));
    CHECK(st && st->status.rfind("kept", 0) == 0);
    CHECK(left < 0.1 * was); // 10 dB at the least with the guards on (the engine alone: 20 dB and more, test_mains_hum.cpp)
}

TEST(continuum_skips_a_stage_that_breaks_the_dna_and_runs_the_rest) {
    const auto& c = damagedCase();
    continuum::Settings s;
    // an impossible timbre limit: any audible spectral change fails, even after masking and back-off
    s.dna.overrides.limits["timbre"] = 1e-6;
    s.dna.overrides.limits["balance"] = 1e-6;
    s.skip = {"decrackle", "dethump", "warble", "stereo", "declip", "denoise", "defizz"};
    // GLUE BUS runs last, so there is a stage after the rejected spectral one (the hum stage, which used to be the second
    // judged stage here, no longer runs on this clip: see damagedCase).
    s.allowGlue = true;
    auto p = continuum::analyze(c.damaged, s);
    CHECK(p.has_value());
    if (!p) return;
    CHECK(continuum::approve(*p, "all").has_value());
    auto r = continuum::execute(c.damaged, *p, s);
    CHECK(r.has_value());
    if (!r) return;
    for (const auto& st : r->stages) INFO("%-10s %s", st.id.c_str(), st.status.c_str());
    INFO("rejected and skipped: %zu", r->rejected.size());
    CHECK(!r->rejected.empty());
    // a rejected stage no longer stops the chain: every approved stage after it is still run and judged
    bool rejected = false, judgedAfter = false, notRun = false;
    for (const auto& st : r->stages) {
        if (st.status.rfind("rejected and skipped", 0) == 0) {
            if (rejected) judgedAfter = true;
            rejected = true;
        } else if (rejected && st.judged) judgedAfter = true;
        if (st.status.rfind("not run", 0) == 0) notRun = true;
    }
    CHECK(rejected);
    CHECK(judgedAfter);
    CHECK(!notRun);
    // the rejected stage left no trace: the result is what the ledger says and the ledger verifies
    CHECK(r->ledger.has_value() && r->verification.pass);
    CHECK(r->ledger->current().channel(0) == r->restored.channel(0));
    // skipped slots are never proposed
    const auto* dk = actionFor(*p, "decrackle");
    CHECK(dk && !dk->proposed);
}

TEST(continuum_never_proposes_generative_air_unless_allowed) {
    const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 6, 11);
    const auto limited = lab::applyLowpass(clean, 12000.0);
    continuum::Settings s;
    s.skip = {"decrackle", "dethump", "warble", "spectral", "declick", "hum", "denoise", "defizz", "declip", "stereo"};
    auto p = continuum::analyze(limited, s);
    CHECK(p.has_value());
    if (!p) return;
    const auto* air = actionFor(*p, "air");
    CHECK(air != nullptr);
    if (!air) return;
    INFO("air without permission: proposed=%d events=%zu reason: %s", air->proposed ? 1 : 0, air->actionable, air->abstainReason.c_str());
    CHECK(air->generative);
    CHECK(!air->proposed);
    CHECK(air->actionable > 0); // it was found and reported, just not proposed
    CHECK(!continuum::approve(*p, "air").has_value());
    s.allowGenerative = true;
    auto p2 = continuum::analyze(limited, s);
    CHECK(p2.has_value());
    if (!p2) return;
    const auto* air2 = actionFor(*p2, "air");
    CHECK(air2 && air2->proposed);
}

TEST(continuum_correction_budget_backs_off_or_rejects) {
    const auto& c = damagedCase();
    continuum::Settings s;
    s.skip = {"declip", "decrackle", "dethump", "denoise", "defizz", "warble", "stereo", "air", "declick", "hum"};
    // a top-end budget the spectral cleanup cannot meet at any strength
    budget::Limits L;
    L.trebleCutDb = 1e-4;
    L.bandDb = 1e-4;
    s.budgetLimits = L;
    auto p = continuum::analyze(c.damaged, s);
    CHECK(p.has_value());
    if (!p) return;
    CHECK(continuum::approve(*p, "all").has_value());
    auto r = continuum::execute(c.damaged, *p, s);
    CHECK(r.has_value());
    if (!r) return;
    const auto* sp = stageFor(*r, "spectral");
    CHECK(sp != nullptr);
    if (!sp) return;
    INFO("spectral with an impossible top-end budget: %s", sp->status.c_str());
    CHECK(sp->status.find("correction budget") != std::string::npos);
    CHECK(sp->budgetJudged && !sp->budget.report.pass);
    CHECK(!r->rejected.empty());
    CHECK(r->budgetOn && r->finalBudget.pass); // nothing was kept, so nothing was spent
    // budget off: the same plan runs on the Musical DNA alone
    continuum::Settings off = s;
    off.budget = budget::Level::Off;
    off.budgetLimits.reset();
    auto r2 = continuum::execute(c.damaged, *p, off);
    CHECK(r2.has_value());
    if (!r2) return;
    const auto* sp2 = stageFor(*r2, "spectral");
    CHECK(sp2 && sp2->status.rfind("kept", 0) == 0 && !sp2->budgetJudged);
    CHECK(!r2->budgetOn);
    CHECK(continuum::toJson(*r).find("\"budget\"") != std::string::npos);
}

TEST(continuum_per_slot_strength_scales_and_validates) {
    const auto& c = damagedCase();
    auto p = damagedPlan();
    CHECK(continuum::approve(p, "declick").has_value());
    continuum::Settings full;
    full.budget = budget::Level::Off;
    auto rFull = continuum::execute(c.damaged, p, full);
    continuum::Settings off = full;
    off.slotStrength["declick"] = 0.0; // the studio rack at 0% for this module: nothing may change
    auto rOff = continuum::execute(c.damaged, p, off);
    continuum::Settings other = full;
    other.slotStrength["hum"] = 0.0; // another slot at 0% does not affect declick
    auto rOther = continuum::execute(c.damaged, p, other);
    CHECK(rFull.has_value() && rOff.has_value() && rOther.has_value());
    if (!rFull || !rOff || !rOther) return;
    for (int ch = 0; ch < 2; ++ch) {
        CHECK(rOff->restored.channel(ch) == c.damaged.channel(ch));
        CHECK(rOther->restored.channel(ch) == rFull->restored.channel(ch));
    }
    CHECK(rFull->restored.channel(0) != c.damaged.channel(0));
    continuum::Settings bad = full;
    bad.slotStrength["nonsense"] = 0.5;
    CHECK(!continuum::analyze(c.damaged, bad).has_value());
    bad = full;
    bad.slotStrength["declick"] = 1.5;
    CHECK(!continuum::execute(c.damaged, p, bad).has_value());
}
