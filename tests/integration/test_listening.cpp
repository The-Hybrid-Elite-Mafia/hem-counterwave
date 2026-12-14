// Phase W: listening laboratory (blind ABX / preference / MUSHRA). The statistics are checked against exact values.
#include "core/listening/ListeningTest.h"
#include "core/budget/CorrectionBudget.h"
#include "core/lab/DegradationLab.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <set>

using namespace cw;
using namespace cw::listening;

namespace {
Config abxConfig(std::uint64_t seed) {
    Config c;
    c.kind = Kind::Abx;
    c.stimuli = {{"original", true, false, 0.0}, {"restored", false, false, 0.0}};
    c.excerpts = {{10, 20}, {50, 60}, {90, 100}};
    c.repeats = 4;
    c.seed = seed;
    return c;
}
} // namespace

TEST(listening_binomial_tail_exact_values) {
    CHECK_NEAR(binomialTailP(0, 10), 1.0, 1e-12);
    CHECK_NEAR(binomialTailP(10, 10), 1.0 / 1024.0, 1e-12);
    CHECK_NEAR(binomialTailP(9, 10), 11.0 / 1024.0, 1e-12);
    CHECK_NEAR(binomialTailP(6, 12), 2510.0 / 4096.0, 1e-12); // sum C(12,6..12) = 924+792+495+220+66+12+1
    CHECK_NEAR(binomialTailP(12, 12), 1.0 / 4096.0, 1e-12);
    CHECK(binomialTailP(13, 12) == 0.0);
}

TEST(listening_abx_is_random_deterministic_and_final) {
    auto a = Session::create(abxConfig(42));
    auto b = Session::create(abxConfig(42));
    auto c = Session::create(abxConfig(43));
    CHECK(a && b && c);
    if (!a || !b || !c) return;
    CHECK(a->trials().size() == 12u);
    bool same = true, differs = false;
    int xIsFirst = 0;
    std::set<int> excerptOrder;
    for (std::size_t i = 0; i < 12; ++i) {
        same = same && a->trials()[i].x == b->trials()[i].x && a->trials()[i].order == b->trials()[i].order && a->trials()[i].excerpt == b->trials()[i].excerpt;
        differs = differs || a->trials()[i].x != c->trials()[i].x || a->trials()[i].order != c->trials()[i].order;
        xIsFirst += a->trials()[i].x == a->trials()[i].order[0];
    }
    CHECK(same);    // the seed fixes the hidden assignments (reproducible, auditable)
    CHECK(differs); // another seed gives other assignments
    CHECK(xIsFirst > 0 && xIsFirst < 12);
    // a listener who really hears it: answers from the true mapping
    Session s = *a;
    CHECK(s.buttons().size() == 3u);
    while (!s.finished()) {
        const auto& t = s.trials()[static_cast<std::size_t>(s.current())];
        CHECK(s.stimulusFor("X").value() == t.x);
        CHECK(s.answerAbx(t.x == t.order[0] ? 0 : 1).has_value());
    }
    CHECK(!s.answerAbx(0).has_value()); // nothing after the end, no edits
    auto r = s.results();
    CHECK(r.complete && r.abxCorrect == 12);
    CHECK_NEAR(r.abxPValue, 1.0 / 4096.0, 1e-12);
    // a guesser who always says "A"
    Session g = *a;
    while (!g.finished()) CHECK(g.answerAbx(0).has_value());
    const auto rg = g.results();
    CHECK(rg.abxCorrect == xIsFirst);
    CHECK(rg.abxPValue > 0.01 || xIsFirst >= 10);
    // invalid input
    CHECK(!Session::create(Config{}).has_value());
    auto bad = abxConfig(1);
    bad.stimuli.pop_back();
    CHECK(!Session::create(bad).has_value());
}

TEST(listening_preference_and_mushra_post_screening) {
    Config p = abxConfig(7);
    p.kind = Kind::Preference;
    auto s = Session::create(p);
    CHECK(s.has_value());
    if (!s) return;
    while (!s->finished()) {
        const auto& t = s->trials()[static_cast<std::size_t>(s->current())];
        CHECK(s->answerPreference(t.order[0] == 1 ? 0 : 1, "less harsh").has_value()); // always prefers "restored"
    }
    auto r = s->results();
    CHECK(r.preferred["restored"] == 12 && r.preferred["original"] == 0 && r.noDifference == 0);
    CHECK_NEAR(r.preferencePValue, 2.0 / 4096.0, 1e-12);
    CHECK(r.findings.back().find("No clean original") != std::string::npos);

    Config m;
    m.kind = Kind::Mushra;
    m.stimuli = {{"original", true, false, 0.0}, {"restored", false, false, 0.0}, {"anchor_3k5", false, true, 0.0}};
    m.excerpts = {{0, 10}, {20, 30}};
    m.repeats = 5;
    m.seed = 9;
    auto ms = Session::create(m);
    CHECK(ms.has_value());
    if (!ms) return;
    int k = 0;
    while (!ms->finished()) {
        const auto& t = ms->trials()[static_cast<std::size_t>(ms->current())];
        std::vector<double> sc(3);
        for (std::size_t pos = 0; pos < 3; ++pos) {
            const int stim = t.order[pos];
            sc[pos] = stim == 0 ? (k < 2 ? 80.0 : 100.0) : stim == 1 ? 70.0 + (k % 2) * 10.0 : 20.0; // reference low in 2 of 10
        }
        CHECK(!ms->answerMushra({50.0}).has_value()); // every slider must be rated
        CHECK(ms->answerMushra(sc).has_value());
        ++k;
    }
    const auto mr = ms->results();
    CHECK(mr.mushra.size() == 3u);
    CHECK_NEAR(mr.mushra[1].mean, 75.0, 1e-9);
    // sd of five 70s and five 80s = 5.27, t(9) = 2.262 -> 3.77
    CHECK_NEAR(mr.mushra[1].ci95, 2.262 * std::sqrt(250.0 / 9.0) / std::sqrt(10.0), 1e-3);
    CHECK_NEAR(mr.mushra[2].mean, 20.0, 1e-9);
    CHECK(mr.listenerExcluded); // 2 of 10 = 20% > 15%
}

TEST(listening_level_match_and_excerpts) {
    const AudioBuffer a = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 6.0, 3);
    AudioBuffer b = a;
    for (int c = 0; c < 2; ++c)
        for (double& v : b.channel(c)) v *= 0.5;
    const auto g = levelMatchGainsDb({&a, &b}, {{1.0, 5.0}});
    CHECK(g.size() == 2u && g[0] == 0.0);
    CHECK_NEAR(g[1], 20.0 * std::log10(2.0), 0.05);
    const auto anchor = makeAnchor(a);
    CHECK(anchor.sameShape(a));
    // the anchor keeps the body and loses the top end: first-difference energy (a high-frequency proxy) drops sharply
    auto diffEnergy = [](const AudioBuffer& x) {
        double e = 0.0;
        for (int c = 0; c < x.channels(); ++c) {
            const auto& v = x.channel(c);
            for (std::size_t n = 1; n < v.size(); ++n) e += (v[n] - v[n - 1]) * (v[n] - v[n - 1]);
        }
        return e;
    };
    const double ratio = diffEnergy(anchor) / diffEnergy(a);
    if (!(ratio < 0.5)) INFO("anchor first-difference energy ratio %.3f", ratio);
    CHECK(ratio < 0.5);
    const auto ex = autoExcerpts(200.0, 3, 10.0);
    CHECK(ex.size() == 3u);
    CHECK(ex.front().start >= 10.0 - 1e-9 && ex.back().end <= 190.0 + 1e-9);
    CHECK(autoExcerpts(5.0, 3, 10.0).size() == 1u);
}
