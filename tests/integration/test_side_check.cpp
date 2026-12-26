// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Repairs in ONE channel of a stereo song (SideCheck.h, 1.3.3). Both halves have to hold:
//   * a real click, crackle or pop that sits in one channel only is still repaired;
//   * a sound both channels carry is left alone: smoothing it on one side only would make a click that was not in the song.
// Everything is made here, so the clean song and every defect are known. The marks sit below the values measured when the tests were
// written (printed by INFO); they are floors, not targets.
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/ImpulseLab.h"
#include "core/validation/RealSong.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declick/SideCheck.h"
#include "engines/decrackle/Decrackle.h"
#include "engines/dethump/Dethump.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

using namespace cw;

namespace {

constexpr double kFs = 48000.0, kPi = std::numbers::pi;

struct Rand { // the same numbers on every compiler
    std::uint64_t s;
    double operator()(double a, double b) {
        s += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return a + (b - a) * (static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1.0p-53);
    }
};

// Drums, bass and a synth in the centre, over a stereo bed that is different left and right.
AudioBuffer song(double seconds, std::uint64_t seed) {
    AudioBuffer b(2, static_cast<std::size_t>(seconds * kFs), kFs);
    Rand r{seed};
    double ph = 0.0, l = 0.0, q = 0.0, dull = 0.0;
    for (std::size_t i = 0; i < b.frames(); ++i) {
        const double t = static_cast<double>(i) / kFs, beat = std::fmod(t, 0.25);
        ph += 2.0 * kPi * 110.0 / kFs;
        double v = 0.0;
        for (int h = 1; h <= 12; ++h) v += std::sin(h * ph) / h;
        dull = 0.5 * dull + 0.5 * r(-1.0, 1.0);
        const double drum = 0.25 * std::exp(-beat / 0.012) * dull + 0.4 * std::exp(-beat / 0.05) * std::sin(2.0 * kPi * 180.0 * beat);
        l = 0.6 * l + 0.004 * r(-1.0, 1.0);
        q = 0.6 * q + 0.004 * r(-1.0, 1.0);
        b.channel(0)[i] = 0.06 * v + drum + l;
        b.channel(1)[i] = 0.06 * v + drum + q;
    }
    return b;
}

struct Place { std::size_t at, len; int ch; };

// Something short every quarter second, between the drum hits: in one channel (ch 0 or 1) or in both (shared).
std::vector<Place> plant(AudioBuffer& x, std::uint64_t seed, double loud, std::size_t len, bool shared, bool smooth) {
    std::vector<Place> v;
    Rand r{seed};
    for (double t = 0.35; t + 0.2 < x.durationSeconds(); t += 0.25) {
        const auto at = static_cast<std::size_t>((t + r(0.0, 0.03)) * kFs);
        const int ch = r(0.0, 1.0) < 0.5 ? 0 : 1;
        const double a = loud * r(0.7, 1.3) * (r(0.0, 1.0) < 0.5 ? -1.0 : 1.0);
        for (std::size_t i = 0; i < len; ++i) {
            const double u = (static_cast<double>(i) + 0.5) / static_cast<double>(len);
            const double w = smooth ? a * std::sin(kPi * u) * std::exp(-2.5 * u) : a * (i % 2 ? -0.6 : 1.0);
            for (int c = 0; c < 2; ++c)
                if (shared || c == ch) x.channel(c)[at + i] += w;
        }
        v.push_back({at, len, ch});
    }
    return v;
}

template <class E> E engine() {
    E e;
    (void)e.configure(kFs, 2);
    (void)e.setParameter("strength", 100.0);
    e.setBypassed(false);
    return e;
}

double errorIn(const AudioBuffer& a, const AudioBuffer& b, const std::vector<Place>& at) {
    double e = 0.0;
    for (const auto& p : at)
        for (std::size_t i = p.at; i < p.at + p.len; ++i) {
            const double d = a.channel(p.ch)[i] - b.channel(p.ch)[i];
            e += d * d;
        }
    return e + 1e-30;
}

std::vector<DetectedEvent> events(const std::vector<Place>& at) {
    std::vector<DetectedEvent> v;
    for (const auto& p : at) {
        DetectedEvent e;
        e.start = p.at;
        e.length = p.len;
        e.channel = p.ch;
        e.confidence = 1.0;
        v.push_back(e);
    }
    return v;
}

} // namespace

TEST(side_check_keeps_repairs_of_real_one_sided_defects_and_takes_back_the_others) {
    // The rule by itself, with perfect repairs: the clean samples put back into one channel. Where the defect was in that channel only, the
    // repair must stay. Where both channels had the same thing, the other one still has it: the repair must be taken back.
    for (const std::size_t len : {std::size_t{2}, std::size_t{5}, std::size_t{12}, std::size_t{60}, std::size_t{240}}) {
        const auto clean = song(10.0, 11);
        for (const bool shared : {false, true}) {
            auto dirty = clean;
            const auto at = plant(dirty, 12 + len, 0.12, len, shared, len > 12);
            auto fixed = dirty;
            for (const auto& p : at)
                for (std::size_t i = p.at; i < p.at + p.len; ++i) fixed.channel(p.ch)[i] = clean.channel(p.ch)[i];
            const auto share = declick::sideShares(dirty, fixed, events(at), 1.0, 32);
            auto out = fixed;
            const auto undone = declick::undoShared(dirty, out, events(at), 1.0, 32);
            const auto n = std::count(undone.begin(), undone.end(), static_cast<unsigned char>(1));
            double lo = 9.0, hi = -9.0;
            for (const double s : share) { lo = std::min(lo, s); hi = std::max(hi, s); }
            INFO("%3zu samples, in %s: %td of %zu repairs taken back, share %.2f to %.2f", len, shared ? "both channels" : "one channel  ", n, at.size(), lo, hi);
            CHECK(static_cast<std::size_t>(n) == (shared ? at.size() : 0u));
            for (std::size_t k = 0; k < at.size(); ++k)
                for (std::size_t i = at[k].at; i < at[k].at + at[k].len; ++i)
                    CHECK(out.channel(at[k].ch)[i] == (undone[k] ? dirty : fixed).channel(at[k].ch)[i]); // taken back means exactly as it was
        }
    }
}

TEST(side_check_decides_the_same_at_every_strength) {
    // Many repairs close together, some in one channel, some in both. At 25, 50 or 75% the same ones must be taken back as at 100%, so that half
    // the strength is exactly half of the change.
    const auto clean = song(6.0, 41);
    auto dirty = clean;
    Rand r{42};
    std::vector<Place> at;
    for (std::size_t n = 2000; n + 2000 < dirty.frames(); n += 90 + static_cast<std::size_t>(r(0.0, 120.0))) {
        const std::size_t len = 2 + static_cast<std::size_t>(r(0.0, 5.0));
        const int ch = r(0.0, 1.0) < 0.5 ? 0 : 1;
        const double loud = r(0.005, 0.12), other = r(0.0, 1.0); // how much of it the other channel has
        for (std::size_t i = 0; i < len; ++i) {
            const double w = loud * (i % 2 ? -0.6 : 1.0);
            dirty.channel(ch)[n + i] += w;
            dirty.channel(1 - ch)[n + i] += other * w;
        }
        at.push_back({n, len, ch});
    }
    std::vector<unsigned char> whole;
    AudioBuffer all;
    for (const double strength : {1.0, 0.75, 0.5, 0.25}) {
        auto out = dirty;
        for (const auto& p : at)
            for (std::size_t i = p.at; i < p.at + p.len; ++i) {
                const double x = dirty.channel(p.ch)[i];
                out.channel(p.ch)[i] = x + strength * (clean.channel(p.ch)[i] - x);
            }
        const auto undone = declick::undoShared(dirty, out, events(at), strength, 32);
        if (strength == 1.0) { whole = undone; all = out; }
        std::size_t different = 0;
        for (std::size_t k = 0; k < at.size(); ++k) different += undone[k] != whole[k];
        double off = 0.0;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < dirty.frames(); ++i) {
                const double x = dirty.channel(c)[i];
                off = std::max(off, std::fabs(out.channel(c)[i] - (x + strength * (all.channel(c)[i] - x))));
            }
        INFO("%3.0f%%: %td of %zu taken back, %zu decided otherwise than at 100%%, off the exact share by %.1e", 100.0 * strength,
             std::count(undone.begin(), undone.end(), static_cast<unsigned char>(1)), at.size(), different, off);
        CHECK(different == 0);
        CHECK(off < 1e-12);
    }
    const auto n = std::count(whole.begin(), whole.end(), static_cast<unsigned char>(1));
    CHECK(n > 0 && static_cast<std::size_t>(n) < at.size()); // both kinds are there
}

TEST(side_check_real_one_sided_crackles_clicks_and_pops_are_still_repaired) {
    // The engines as the app runs them, on defects that sit in one channel only.
    const auto clean = song(12.0, 21);
    const auto report = [&](const char* what, const AudioBuffer& dirty, const AudioBuffer& out, const std::vector<Place>& at, double needShare, double needDb) {
        std::size_t touched = 0;
        std::vector<Place> hit;
        for (const auto& p : at) {
            bool t = false;
            for (std::size_t i = p.at; i < p.at + p.len; ++i) t = t || out.channel(p.ch)[i] != dirty.channel(p.ch)[i];
            touched += t;
            if (t) hit.push_back(p);
        }
        const double share = static_cast<double>(touched) / static_cast<double>(at.size()), db = 10.0 * std::log10(errorIn(dirty, clean, hit) / errorIn(out, clean, hit));
        INFO("%-9s in one channel: %zu of %zu repaired, error there down %.1f dB", what, touched, at.size(), db);
        CHECK(share >= needShare);
        CHECK(db >= needDb);
    };
    {
        auto dirty = clean;
        const auto at = plant(dirty, 22, 0.10, 2, false, false);
        auto e = engine<decrackle::DecrackleEngine>();
        AudioBuffer out;
        (void)e.process(dirty, e.detect(dirty), out);
        report("crackles", dirty, out, at, 0.80, 10.0);
    }
    {
        auto dirty = clean;
        const auto at = plant(dirty, 23, 0.25, 5, false, false);
        auto e = engine<declick::DeclickEngine>();
        AudioBuffer out;
        (void)e.process(dirty, e.detect(dirty), out);
        report("clicks", dirty, out, at, 0.80, 10.0);
    }
    // Pops: half-sine bumps of 6 to 64 samples in one channel of a voice, as in the pulse engine's own test (in the song above
    // its detector sees next to nothing: 1 event for 46 pops, so there is nothing for the side check to keep or take back).
    const auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 51);
    for (const std::uint64_t seed : {17u, 27u, 37u}) {
        auto dirty = voice;
        std::vector<Place> at;
        for (const auto& d : lab::injectPulses(dirty, lab::PulseSpec{}, seed)) at.push_back({d.start, d.length, d.channel});
        auto e = engine<dethump::DethumpEngine>();
        AudioBuffer out;
        (void)e.process(dirty, e.detect(dirty), out);
        std::size_t touched = 0;
        std::vector<Place> hit;
        for (const auto& q : at) {
            const std::size_t mid = q.at + q.len / 2;
            if (out.channel(q.ch)[mid] == dirty.channel(q.ch)[mid]) continue;
            ++touched;
            hit.push_back(q);
        }
        const double share = static_cast<double>(touched) / static_cast<double>(at.size()), down = 10.0 * std::log10(errorIn(dirty, voice, hit) / errorIn(out, voice, hit));
        INFO("pops      in one channel: %zu of %zu repaired, error there down %.1f dB", touched, at.size(), down);
        CHECK(share > 0.45); // the pulse engine's own mark
        CHECK(down > 3.0);
    }
}

TEST(side_check_a_corner_both_channels_share_is_not_smoothed_on_one_side) {
    // A sharp corner in a centre-panned wave, with a bed that is different left and right: one channel can just pass the crackle bar and
    // the other just miss it. Whatever an engine does there, it must do in both channels or not at all.
    const auto clean = song(20.0, 31);
    for (const double loud : {0.02, 0.03, 0.045, 0.07}) {
        auto x = clean;
        const auto at = plant(x, 32, loud, 3, true, false);
        const auto oneSided = [&](const AudioBuffer& out) {
            std::size_t n = 0;
            for (const auto& p : at) {
                bool c[2] = {false, false};
                for (int ch = 0; ch < 2; ++ch)
                    for (std::size_t i = p.at; i < p.at + p.len; ++i) c[ch] = c[ch] || out.channel(ch)[i] != x.channel(ch)[i];
                n += c[0] != c[1];
            }
            return n;
        };
        AudioBuffer a, b, c;
        auto e1 = engine<decrackle::DecrackleEngine>();
        (void)e1.process(x, e1.detect(x), a);
        auto e2 = engine<declick::DeclickEngine>();
        (void)e2.process(x, e2.detect(x), b);
        auto e3 = engine<dethump::DethumpEngine>();
        (void)e3.process(x, e3.detect(x), c);
        INFO("corner %.3f in both channels, %zu places: smoothed on one side only by crackle %zu, click %zu, pulse %zu", loud, at.size(), oneSided(a), oneSided(b), oneSided(c));
        CHECK(oneSided(a) + oneSided(b) + oneSided(c) == 0);
    }
}

TEST(side_check_a_whole_restoration_makes_no_new_clicks_or_crackles) {
    // The order of Steve's check, on a song with real one-sided clicks AND corners both channels share: counted by time, not by the total.
    auto x = song(12.0, 41);
    (void)plant(x, 42, 0.035, 3, true, false);
    auto shifted = plant(x, 43, 0.22, 4, false, false);
    continuum::Settings s;
    auto plan = continuum::analyze(x, s);
    CHECK(plan.has_value());
    if (!plan) return;
    std::string approve;
    for (const auto& a : plan->actions)
        if (a.proposed && !a.generative) approve += (approve.empty() ? "" : ",") + a.id;
    CHECK(!approve.empty());
    if (approve.empty()) return;
    CHECK(continuum::approve(*plan, approve).has_value());
    auto r = continuum::execute(x, *plan, s);
    CHECK(r.has_value());
    if (!r) return;
    auto v = validation::validateRealSong(x, r->restored, &r->budgetBasis);
    CHECK(v.has_value());
    if (!v) return;
    for (const auto& d : v->detectors) {
        INFO("%-10s before %zu, after %zu, at new places %zu, made by the restoration %zu", d.kind.c_str(), d.before, d.after, d.fresh, d.made);
        if (d.kind == "click" || d.kind == "crackle") CHECK(d.made == 0);
    }
}
