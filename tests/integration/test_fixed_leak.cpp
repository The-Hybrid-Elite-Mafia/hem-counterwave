// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Stem bleed removal (repair list items 15 and 19): the fixed-leak step of chain stage 1 (FixedLeak.h). Every stem set
// is made here, so the clean stem and the exact leak are known. Two things are judged: that a real leak is taken out,
// and that stems which only look alike (locked synth layers, a doubled part) come out bit for bit as they went in.
// Marks sit below the values measured when the tests were written (printed by INFO); they are floors, not targets.
#include "core/lab/DegradationLab.h"
#include "engines/clean/AutoChain.h"
#include "engines/clean/FixedLeak.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;
constexpr std::size_t kFft = 2048;

double errDb(const AudioBuffer& clean, const AudioBuffer& y) {
    double d = 0.0, e = 0.0;
    for (int c = 0; c < clean.channels(); ++c)
        for (std::size_t i = 0; i < clean.frames(); ++i) {
            const double x = y.channel(c)[i] - clean.channel(c)[i];
            d += x * x;
            e += clean.channel(c)[i] * clean.channel(c)[i];
        }
    return d > 0.0 ? 10.0 * std::log10(d / e) : -400.0;
}

bool sameBits(const AudioBuffer& a, const AudioBuffer& b) {
    for (int c = 0; c < a.channels(); ++c)
        if (a.channel(c) != b.channel(c)) return false;
    return true;
}

void add(AudioBuffer& to, const AudioBuffer& from, double gain) {
    for (int c = 0; c < to.channels(); ++c)
        for (std::size_t i = 0; i < to.frames(); ++i) to.channel(c)[i] += gain * from.channel(c)[i];
}

double dbGain(double db) { return std::pow(10.0, db / 20.0); }

// A sung part: the lab voice, 1.5 s on and 0.5 s off (a breath), faded over 20 ms.
AudioBuffer phrasedVoice(double seconds, std::uint64_t seed) {
    auto v = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, seconds, seed);
    for (int c = 0; c < v.channels(); ++c)
        for (std::size_t i = 0; i < v.frames(); ++i) {
            const double t = std::fmod(static_cast<double>(i) / kFs, 2.0);
            v.channel(c)[i] *= std::clamp(std::min(t, 1.5 - t) / 0.02, 0.0, 1.0);
        }
    return v;
}

// 0 voice, 1 plucked strings, 2 hi-hats
std::vector<AudioBuffer> band(double seconds, std::uint64_t seed) {
    std::vector<AudioBuffer> s;
    s.push_back(phrasedVoice(seconds, seed));
    s.push_back(lab::makeCleanStereo(lab::Material::PluckedString, kFs, seconds, seed + 1));
    s.push_back(lab::makeCleanStereo(lab::Material::HiHats, kFs, seconds, seed + 2));
    return s;
}

clean::ChainSettings bleedOnly(clean::Preset p, bool fixedLeak) {
    auto s = clean::presetSettings(p);
    s.fixedLeak = fixedLeak;
    return s;
}

std::vector<AudioBuffer> stage1(std::vector<AudioBuffer> stems, clean::Preset p, bool fixedLeak) {
    const auto r = clean::applyStemBleed(stems, std::vector<bool>(stems.size(), true), bleedOnly(p, fixedLeak));
    CHECK(r.has_value());
    return stems;
}

clean::FixedLeaks find(const std::vector<AudioBuffer>& stems, int channel = 0) {
    std::vector<const std::vector<double>*> x;
    for (const auto& s : stems) x.push_back(&s.channel(channel));
    return clean::findFixedLeaks(x, std::vector<bool>(stems.size(), true), kFs, kFft);
}

// Harmonics of f0 with a phase of their own each, never stopping, or gated on and off together with 'gate'.
AudioBuffer layer(double seconds, double f0, double level, double phaseSeed, bool gate) {
    AudioBuffer a(2, static_cast<std::size_t>(seconds * kFs), kFs);
    for (std::size_t i = 0; i < a.frames(); ++i) {
        const double t = static_cast<double>(i) / kFs;
        double v = 0.0;
        for (int h = 1; h <= 24; ++h) v += std::sin(2.0 * std::numbers::pi * f0 * h * t + phaseSeed * h * h) / h;
        if (gate) {
            const double in = std::fmod(t, 0.5);
            v *= std::clamp(std::min(in / 0.005, (0.3 - in) / 0.03), 0.0, 1.0);
        }
        a.channel(0)[i] = a.channel(1)[i] = level * v;
    }
    return a;
}
} // namespace

// Strings and hats leak into the vocal stem at three levels. The leak goes; the stems it came from are not touched by
// this step; and the reading of how much leaked is right.
TEST(fixed_leak_is_taken_out_of_a_vocal_stem) {
    for (std::uint64_t seed : {3u, 40u}) {
        const auto clean = band(10.0, seed);
        for (double level : {-24.0, -18.0, -12.0}) {
            auto dirty = clean;
            add(dirty[0], clean[1], dbGain(level));
            add(dirty[0], clean[2], dbGain(level));
            const auto leaks = find(dirty);
            const double before = errDb(clean[0], dirty[0]);
            const double old = errDb(clean[0], stage1(dirty, clean::Preset::GentleClean, false)[0]);
            const double gentle = errDb(clean[0], stage1(dirty, clean::Preset::GentleClean, true)[0]);
            const double deep = errDb(clean[0], stage1(dirty, clean::Preset::DeepClean, true)[0]);
            INFO("leak %.0f dB, seed %llu: error re the clean voice %.1f dB; level rule alone %.1f; with the fixed-leak step Gentle %.1f, Deep %.1f; %zu sources found",
                 level, static_cast<unsigned long long>(seed), before, old, gentle, deep, leaks.into[0].size());
            CHECK(leaks.into[0].size() == 2);
            CHECK(leaks.into[1].empty() && leaks.into[2].empty()); // nothing leaked into these
            for (const auto& l : leaks.into[0]) CHECK_NEAR(l.worstDb, level, 1.0);
            CHECK(gentle < before - 6.0); // Gentle takes 60% out: -8 dB at the very best
            CHECK(gentle < old - 2.0);
            CHECK(deep < before - 12.0);
        }
    }
}

// A leak with its polarity flipped is still a fixed leak.
TEST(fixed_leak_finds_flipped_polarity) {
    const auto clean = band(10.0, 8);
    auto dirty = clean;
    add(dirty[0], clean[1], -dbGain(-18.0));
    const auto leaks = find(dirty);
    CHECK(leaks.into[0].size() == 1);
    if (leaks.into[0].size() != 1) return;
    double worstReal = -1.0;
    for (const auto& c : leaks.into[0][0].band)
        if (std::abs(c) > 0.0) worstReal = std::max(worstReal, c.real());
    const double before = errDb(clean[0], dirty[0]), after = errDb(clean[0], stage1(dirty, clean::Preset::DeepClean, true)[0]);
    INFO("flipped -18 dB leak: error %.1f -> %.1f dB re the clean voice; every band's factor has a real part of %.3f or less", before, after, worstReal);
    CHECK(worstReal < 0.0);
    CHECK(after < before - 12.0);
}

// Item 19: stems that do not bleed. Nothing is found and the step changes not one bit.
TEST(fixed_leak_leaves_clean_stems_alone) {
    for (std::uint64_t seed : {3u, 40u, 77u}) {
        const auto clean = band(10.0, seed);
        for (int c = 0; c < 2; ++c) CHECK(!find(clean, c).any());
        for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
            const auto with = stage1(clean, p, true), without = stage1(clean, p, false);
            for (std::size_t i = 0; i < clean.size(); ++i) CHECK(sameBits(with[i], without[i]));
        }
    }
}

// Stems that share sound without any bleed. Two synth layers locked an octave apart hold each other's partials in a
// fixed ratio, as a leak would; the first version of this step took them out of the lower layer (-7 to -8 dB of harm).
TEST(fixed_leak_leaves_locked_layers_and_doubles_alone) {
    const auto rest = band(10.0, 21);
    struct Case { const char* what; std::vector<AudioBuffer> stems; };
    std::vector<Case> cases;
    cases.push_back({"two locked drones an octave apart", {layer(10.0, 110.0, 0.03, 0.7, false), layer(10.0, 220.0, 0.08, 1.9, false), rest[0], rest[2]}});
    cases.push_back({"the same, as stabs that stop together", {layer(10.0, 110.0, 0.03, 0.7, true), layer(10.0, 220.0, 0.08, 1.9, true), rest[0], rest[2]}});
    cases.push_back({"two layers in unison, 5 cents apart", {layer(10.0, 220.0, 0.03, 0.0, false), layer(10.0, 220.0 * 1.0029, 0.08, 0.0, false), rest[0], rest[2]}});
    {
        auto quiet = rest[1];
        for (int c = 0; c < 2; ++c)
            for (double& v : quiet.channel(c)) v *= dbGain(-10.0);
        cases.push_back({"a stem that is a quiet copy of another", {quiet, rest[1], rest[0], rest[2]}});
    }
    for (const auto& k : cases) {
        const auto leaks = find(k.stems);
        std::size_t found = 0;
        for (const auto& v : leaks.into) found += v.size();
        INFO("%s: %zu leaks found", k.what, found);
        CHECK(found == 0);
        const auto with = stage1(k.stems, clean::Preset::GentleClean, true), without = stage1(k.stems, clean::Preset::GentleClean, false);
        for (std::size_t i = 0; i < k.stems.size(); ++i) CHECK(sameBits(with[i], without[i]));
    }
}

// Too short to prove anything; a silent stem left out; strength 0 is an exact bypass.
TEST(fixed_leak_edges) {
    auto dirty = band(3.5, 5);
    const auto src = dirty;
    add(dirty[0], src[1], dbGain(-18.0));
    CHECK(!find(dirty).any());

    auto longer = band(8.0, 5);
    const auto src2 = longer;
    add(longer[0], src2[1], dbGain(-18.0));
    CHECK(find(longer).any());
    std::vector<const std::vector<double>*> x;
    for (const auto& s : longer) x.push_back(&s.channel(0));
    const auto without = clean::findFixedLeaks(x, {true, false, true}, kFs, kFft);
    CHECK(!without.any()); // the source is switched off: nothing to subtract
    auto s = bleedOnly(clean::Preset::GentleClean, true);
    s.strength = 0.0;
    auto bypass = longer;
    CHECK(clean::applyStemBleed(bypass, {true, true, true}, s).has_value());
    for (std::size_t i = 0; i < longer.size(); ++i) CHECK(sameBits(bypass[i], longer[i]));
}
