// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// What the reports say about a restored song (1.3.3): the restoration report and the validation report must agree on the correction budget,
// a change that is longer than usual must be named with its time, and whatever the repair made must be told with the times to listen at.
#include "core/budget/CorrectionBudget.h"
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/ImpulseLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/validation/RealSong.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

using namespace cw;

namespace {

constexpr double kFs = 48000.0;

// Steady noise between about 5 and 12 kHz with soft ends: an S sound of any length.
std::vector<double> hissSound(std::size_t n, double level, std::uint64_t seed) {
    std::vector<double> v(n);
    std::uint64_t s = seed;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0; // one resonance at 8 kHz
    const double w = 2.0 * std::numbers::pi * 8000.0 / kFs, r = 0.75;
    for (std::size_t i = 0; i < n; ++i) {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        const double x = static_cast<double>(s >> 40) / 8388608.0 - 1.0, y = x - x2 + 2.0 * r * std::cos(w) * y1 - r * r * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        const double edge = std::min({1.0, static_cast<double>(i) / (0.012 * kFs), static_cast<double>(n - 1 - i) / (0.012 * kFs)});
        v[i] = level * edge * y;
    }
    return v;
}

struct Sung { AudioBuffer song; std::size_t at = 0, len = 0; };
Sung sungWithLongS(double seconds) {
    Sung s;
    s.song = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 12.0, 7);
    lab::addInto(s.song, lab::makeSibilance(s.song, -26.0, 28, nullptr));
    s.at = static_cast<std::size_t>(5.0 * kFs);
    s.len = static_cast<std::size_t>(seconds * kFs);
    const auto h = hissSound(s.len, 0.10, 99);
    for (std::size_t i = 0; i < s.len; ++i)
        for (int c = 0; c < 2; ++c) s.song.channel(c)[s.at + i] += h[i];
    return s;
}

const budget::Item* longest(const budget::Report& r) {
    for (const auto& it : r.items)
        if (it.id == "longest_event") return &it;
    return nullptr;
}

} // namespace

TEST(reports_agree_on_the_budget_when_a_long_s_sound_is_turned_down) {
    // The case from Steve's song: an S sound of 170 ms is turned down on purpose. Restoration left that out of its limits, validation
    // counted it: "kept, 99%" beside "1 limit exceeded, 108%". Now both use budget::spend with the same basis.
    const auto s = sungWithLongS(0.170);
    AudioBuffer fixed = s.song, purpose(2, s.song.frames(), kFs);
    const auto h = hissSound(s.len, 0.10, 99);
    for (std::size_t i = 0; i < s.len; ++i)
        for (int c = 0; c < 2; ++c) {
            purpose.channel(c)[s.at + i] = -0.4 * h[i]; // -4.4 dB
            fixed.channel(c)[s.at + i] += purpose.channel(c)[s.at + i];
        }
    budget::Basis b;
    b.limits = budget::Limits::forLevel(budget::Level::Normal);
    b.onPurpose = purpose;
    b.sSounds = {{s.at, s.at + s.len}};
    const auto spent = budget::spend(s.song, fixed, b);
    const auto v = validation::validateRealSong(s.song, fixed, &b);
    CHECK(v.has_value());
    if (!v) return;
    std::size_t over = 0;
    for (const auto& it : spent.counted.items) over += it.applicable && !it.pass;
    const auto* lc = longest(spent.counted);
    const auto* lw = longest(spent.whole);
    CHECK(lc && lw);
    if (!lc || !lw) return;
    INFO("side effects only: %.0f%% of the longest-change limit; with the S sound: %.0f ms at %.3f s (%s), %.0f%%", 100.0 * lc->spent, spent.whole.longestMs, spent.whole.longestSec,
         spent.whole.longestWhat.c_str(), 100.0 * lw->spent);
    INFO("note: %s", spent.note.c_str());
    INFO("validation: %s", validation::warningText(*v).c_str());
    // the same verdict in both
    CHECK(spent.credited && v->budgetCredited);
    CHECK(v->budgetPass == spent.counted.pass && v->budgetOver == over && v->budgetNote == spent.note);
    CHECK(spent.counted.pass);
    CHECK(!lw->pass && spent.whole.longestMs > 120.0 && spent.whole.longestMs < 200.0);
    // the limit is still 120 ms, and both say what the long change is and where
    CHECK(b.limits.longestEventMs == 120.0);
    CHECK(std::fabs(spent.whole.longestSec - 5.0) < 0.03);
    CHECK(spent.whole.longestWhat.rfind("an S sound turned down", 0) == 0);
    CHECK(spent.note.find("an S sound turned down") != std::string::npos && spent.note.find("5.0") != std::string::npos);
    CHECK(v->longChange.find("an S sound turned down") != std::string::npos);
    CHECK(validation::warningText(*v).find("Listen closely at 0:0") == 0);
    CHECK(validation::toPlainText(*v).find("WARNING: Listen closely") != std::string::npos);
    CHECK(std::any_of(v->spots.begin(), v->spots.end(), [](const validation::Spot& p) { return p.what == "long change" && std::fabs(p.sec - 5.0) < 0.03; }));
    // two files alone: everything counts, and the report says so instead of contradicting the other one silently
    const auto alone = validation::validateRealSong(s.song, fixed);
    CHECK(alone.has_value());
    if (!alone) return;
    CHECK(!alone->budgetPass && !alone->budgetCredited);
    CHECK(validation::toPlainText(*alone).find("saw only the two files") != std::string::npos);
}

TEST(reports_agree_on_the_song_character_when_s_sounds_are_turned_down) {
    // Seen on a real song with 1.3.3's first build: 24 S sounds turned down on purpose read as softened treble attacks. Restoration left them out
    // ("kept"), validation counted them ("1 check fails"). Now both use dna::judge. And a repair that really dulls the drums still fails in both.
    const std::size_t n = static_cast<std::size_t>(20.0 * kFs), len = static_cast<std::size_t>(0.10 * kFs);
    AudioBuffer song(2, n, kFs);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / kFs;
        double v = 0.0;
        for (int h = 1; h <= 8; ++h) v += 0.05 / h * std::sin(2.0 * std::numbers::pi * 150.0 * h * t);
        song.channel(0)[i] = song.channel(1)[i] = v;
    }
    AudioBuffer sSounds(2, n, kFs), hits(2, n, kFs);
    int k = 0;
    for (double t = 0.5; t + 0.3 < 20.0; t += 0.5, ++k) { // an S and a drum hit in turn
        const auto at = static_cast<std::size_t>(t * kFs);
        const auto h = hissSound(len, 0.12, 500 + static_cast<std::uint64_t>(k));
        for (std::size_t i = 0; i < len; ++i)
            for (int c = 0; c < 2; ++c) (k % 2 ? hits : sSounds).channel(c)[at + i] = k % 2 ? h[i] * std::exp(-static_cast<double>(i) / (0.012 * kFs)) : h[i];
    }
    const auto mixed = [&](double s, double d) {
        AudioBuffer y = song;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < n; ++i) y.channel(c)[i] += s * sSounds.channel(c)[i] + d * hits.channel(c)[i];
        return y;
    };
    const auto x = mixed(1.0, 1.0);
    budget::Basis b;
    b.limits = budget::Limits::forLevel(budget::Level::Normal);
    b.onPurpose = AudioBuffer(2, n, kFs);
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < n; ++i) b.onPurpose.channel(c)[i] = -0.45 * sSounds.channel(c)[i]; // -5.2 dB
    const auto d = dna::MusicalDna::analyze(x, {});
    CHECK(d.has_value());
    if (!d) return;
    const auto passed = [](const dna::Verdict& v) { std::size_t m = 0; for (const auto& c : v.criteria) m += c.applicable && c.pass; return m; };
    for (const double drums : {1.0, 0.55}) {
        const auto y = mixed(0.55, drums);
        const auto one = dna::judge(*d, y, b.onPurpose);
        const auto two = validation::validateRealSong(x, y, &b);
        const auto alone = validation::validateRealSong(x, y);
        CHECK(two.has_value() && alone.has_value());
        if (!two || !alone) return;
        INFO("drums at %.0f%%: both reports %s (%zu of %zu), counting everything: %s | %s", 100.0 * drums, two->dnaPass ? "kept" : "damaged", two->dnaPassed, two->dnaApplicable,
             one.whole.pass ? "kept" : "damaged", one.note.empty() ? "no note" : one.note.c_str());
        CHECK(two->dnaPass == one.counted.pass && two->dnaPassed == passed(one.counted) && two->dnaNote == one.note);
        CHECK(!one.whole.pass && !alone->dnaPass); // the limit itself did not move
        CHECK(two->dnaPass == (drums == 1.0));
        if (drums == 1.0) {
            CHECK(one.note.find("Drum transients (top end)") != std::string::npos && validation::toPlainText(*two).find(one.note) != std::string::npos);
            CHECK(validation::toPlainText(*alone).find("saw only the two files") != std::string::npos);
        } else {
            CHECK(std::any_of(one.counted.criteria.begin(), one.counted.criteria.end(), [](const dna::CriterionResult& c) { return c.id == "attack_high" && c.applicable && !c.pass; }));
            CHECK(validation::warningText(*two).find("character of the song") != std::string::npos);
        }
    }
    // a check the user switched off: not counted in either report, but named
    dna::Settings off;
    off.overrides.disabled = {"attack_high"};
    const auto y = mixed(0.55, 0.55);
    const auto e = dna::MusicalDna::analyze(x, off);
    CHECK(e.has_value());
    if (!e) return;
    const auto one = dna::judge(*e, y, b.onPurpose);
    const auto two = validation::validateRealSong(x, y, &b, off);
    CHECK(two.has_value());
    if (!two) return;
    CHECK(two->dnaPass == one.counted.pass && two->dnaPassed == passed(one.counted) && two->dnaNote == one.note);
    CHECK(one.note.find("checks you switched off") != std::string::npos && one.note.find("Drum transients (top end)") != std::string::npos);
}

TEST(reports_agree_after_a_real_restoration) {
    // The same through the whole chain, as AUTO RESTORE runs it, on a song with crackle, clicks and hum: every report line about the budget
    // has to be the same in both reports.
    auto song = lab::makeCleanStereo(lab::Material::Mix, kFs, 8.0, 5);
    lab::CrackleSpec cr;
    cr.perSecond = 30.0;
    (void)lab::injectCrackle(song, cr, 6);
    for (std::size_t i = 0; i < song.frames(); ++i) {
        const double v = 0.01 * std::sin(2.0 * std::numbers::pi * 60.0 * static_cast<double>(i) / kFs);
        for (int c = 0; c < 2; ++c) song.channel(c)[i] += v;
    }
    continuum::Settings st;
    auto plan = continuum::analyze(song, st);
    CHECK(plan.has_value());
    if (!plan) return;
    std::string approve;
    for (const auto& a : plan->actions)
        if (a.proposed && !a.generative) approve += (approve.empty() ? "" : ",") + a.id;
    INFO("approved: %s", approve.c_str());
    CHECK(!approve.empty());
    if (approve.empty()) return;
    CHECK(continuum::approve(*plan, approve).has_value());
    const auto r = continuum::execute(song, *plan, st);
    CHECK(r.has_value());
    if (!r) return;
    const auto v = validation::validateRealSong(song, r->restored, &r->budgetBasis, r->dnaSettings);
    CHECK(v.has_value());
    if (!v) return;
    std::size_t over = 0;
    double most = -1.0;
    std::string worst;
    for (const auto& it : r->finalBudget.items) {
        over += !it.pass;
        if (it.spent > most) { most = it.spent; worst = it.name; }
    }
    INFO("restoration: %s, most spent %s %.0f%%; validation: %s, most spent %s", r->finalBudget.pass ? "kept" : "over", worst.c_str(), 100.0 * most, v->budgetPass ? "kept" : "over", v->budgetWorst.c_str());
    INFO("both: %s", r->budgetNote.c_str());
    CHECK(v->budgetPass == r->finalBudget.pass);
    CHECK(v->budgetOver == over);
    CHECK(v->budgetWorst.rfind(worst, 0) == 0);
    CHECK(v->budgetNote == r->budgetNote);
    std::size_t checks = 0, passed = 0;
    for (const auto& c : r->finalVerdict.criteria) { checks += c.applicable; passed += c.applicable && c.pass; }
    CHECK(v->dnaPass == r->finalVerdict.pass && v->dnaApplicable == checks && v->dnaPassed == passed && v->dnaNote == r->dnaNote);
    CHECK(!r->budgetNote.empty() && r->budgetNote.find("()") == std::string::npos); // something was repaired on purpose, and it is named
    if (!r->budgetNote.empty()) {
        CHECK(continuum::toPlainText(*r).find(r->budgetNote) != std::string::npos);
        CHECK(validation::toPlainText(*v).find(r->budgetNote) != std::string::npos);
    }
}

TEST(report_names_what_the_repair_made_and_when) {
    // A repair that leaves a click behind at two places, and one place where a click was in the song before.
    const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 7);
    auto before = clean, after = clean;
    const auto put = [](AudioBuffer& x, double sec, int ch) {
        const auto n = static_cast<std::size_t>(sec * kFs);
        for (std::size_t i = 0; i < 4; ++i) x.channel(ch)[n + i] += i % 2 ? -0.5 : 0.6;
    };
    put(before, 7.5, 0);
    put(after, 7.5, 0);
    put(after, 3.2, 1);
    put(after, 6.7, 0);
    const auto v = validation::validateRealSong(before, after);
    CHECK(v.has_value());
    if (!v) return;
    std::size_t made = 0;
    for (const auto& d : v->detectors)
        if (d.kind == "click") { made = d.made; CHECK(d.before >= 1); }
    const auto text = validation::toPlainText(*v);
    INFO("made %zu; %s", made, validation::warningText(*v).c_str());
    CHECK(made == 2);
    const auto times = validation::spotsBySecond(v->spots);
    CHECK(times.size() == 2);
    CHECK(!times.empty() && validation::clockText(times.front().sec) == "0:03" && validation::clockText(times.back().sec) == "0:06");
    CHECK(validation::warningText(*v).rfind("Listen closely at 0:03 and 0:06. The app's own check hears 2 new clicks", 0) == 0);
    CHECK(text.find("0:03.2") != std::string::npos && text.find("0:06.7") != std::string::npos); // every one in the report, to the millisecond
    CHECK(validation::warningReason(*v).find("0:03") == std::string::npos);                     // the screen shows the times as buttons
    // nothing changed: nothing to say
    const auto same = validation::validateRealSong(before, before);
    CHECK(same.has_value());
    if (same) CHECK(validation::warningText(*same).empty() && same->spots.empty());
}
