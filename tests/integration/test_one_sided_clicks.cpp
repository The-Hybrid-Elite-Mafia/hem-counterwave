// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Clicks in one channel of a stereo song (OneSidedClicks.h, repair list item 11). Everything is made here, so the clean song
// and every click are known. The marks sit below the values measured when the tests were written (printed by INFO); they are
// floors, not targets.
#include "core/continuum/Continuum.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declick/OneSidedClicks.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>

using namespace cw;

namespace {
constexpr double kPi = std::numbers::pi;

// The same numbers on every compiler.
struct Rand {
    std::uint64_t s;
    double operator()(double a, double b) {
        s += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return a + (b - a) * (static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1.0p-53);
    }
};

// Centre-panned drums and synth, with a quiet stereo bed that is different left and right.
AudioBuffer song(double fs, double seconds, std::uint64_t seed) {
    AudioBuffer b(2, static_cast<std::size_t>(seconds * fs), fs);
    Rand r{seed};
    double ph = 0.0, l = 0.0, q = 0.0, duller = 0.0;
    for (std::size_t i = 0; i < b.frames(); ++i) {
        const double t = static_cast<double>(i) / fs, beat = std::fmod(t, 0.25);
        ph += 2.0 * kPi * 110.0 / fs;
        double v = 0.0;
        for (int h = 1; h <= 12; ++h) v += std::sin(h * ph) / h;
        const double noise = r(-1.0, 1.0);
        duller = 0.5 * duller + 0.5 * noise;
        const double crack = 0.25 * std::exp(-beat / 0.012) * duller + 0.4 * std::exp(-beat / 0.05) * std::sin(2.0 * kPi * 180.0 * beat);
        l = 0.6 * l + 0.004 * r(-1.0, 1.0);
        q = 0.6 * q + 0.004 * r(-1.0, 1.0);
        b.channel(0)[i] = 0.06 * v + crack + l;
        b.channel(1)[i] = 0.06 * v + crack + q;
    }
    return b;
}

struct Planted { int ch; std::size_t at, len; };
// One click after every drum hit, 6 to 26 ms behind it, 1 to 6 samples long.
std::vector<Planted> addClicks(AudioBuffer& x, std::uint64_t seed, double loud) {
    std::vector<Planted> v;
    Rand r{seed};
    const double fs = x.sampleRate(), sec = static_cast<double>(x.frames()) / fs;
    for (double t = 0.25; t < sec - 0.3; t += 0.25) {
        const int c = r(0.0, 1.0) < 0.5 ? 0 : 1;
        const std::size_t n = static_cast<std::size_t>((t + r(0.006, 0.026)) * fs), w = 1 + static_cast<std::size_t>(r(0.0, 5.99));
        const double a = loud * r(0.7, 1.3) * (r(0.0, 1.0) < 0.5 ? -1.0 : 1.0);
        for (std::size_t i = 0; i < w; ++i) x.channel(c)[n + i] += a * (i % 2 ? -0.6 : 1.0);
        v.push_back({c, n, w});
    }
    return v;
}

double error(const AudioBuffer& a, const AudioBuffer& b) {
    double e = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) e += (a.channel(c)[i] - b.channel(c)[i]) * (a.channel(c)[i] - b.channel(c)[i]);
    return e;
}
double gainDb(const AudioBuffer& clean, const AudioBuffer& dirty, const AudioBuffer& y) { return 10.0 * std::log10(error(dirty, clean) / (error(y, clean) + 1e-30)); }

declick::DeclickEngine engine(double fs, int channels, double strength) {
    declick::DeclickEngine e;
    (void)e.configure(fs, channels);
    e.setBypassed(false);
    (void)e.setParameter("strength", strength);
    return e;
}
double found(const DetectionResult& r) { return r.diagnostics.at("one_channel_clicks"); }
} // namespace

TEST(one_sided_clicks_under_drum_hits_are_found_and_subtracted) {
    for (double fs : {44100.0, 48000.0, 96000.0}) {
        const auto clean = song(fs, 5.0, 3);
        auto x = clean;
        const auto planted = addClicks(x, 17, 0.15);
        const auto e = engine(fs, 2, 100.0);
        const auto d = e.detect(x);
        AudioBuffer y;
        CHECK(e.process(x, d, y).has_value());
        std::size_t hit = 0, inPlace = 0;
        for (const auto& p : planted)
            for (const auto& ev : d.events)
                if (ev.kind == "click" && ev.channel == p.ch && ev.start < p.at + p.len && p.at < ev.start + ev.length) {
                    ++hit;
                    if (ev.start == p.at && ev.length == p.len) ++inPlace;
                    break;
                }
        const double db = gainDb(clean, x, y);
        INFO("%.0f Hz: %zu clicks planted under drum hits, %zu found (%zu to the sample), %.0f by the side signal, error down %.1f dB", fs, planted.size(), hit, inPlace, found(d), db);
        CHECK(hit * 10 >= planted.size() * 9);
        CHECK(db > 12.0);
        // half strength takes half of each click out, and only the reported samples change
        AudioBuffer h;
        CHECK(engine(fs, 2, 50.0).process(x, d, h).has_value());
        CHECK(gainDb(clean, x, h) > 4.0 && gainDb(clean, x, h) < db);
        std::vector<unsigned char> touched[2] = {std::vector<unsigned char>(x.frames(), 0), std::vector<unsigned char>(x.frames(), 0)};
        for (const auto& ev : d.events)
            for (std::size_t i = ev.start; i < ev.start + ev.length; ++i) touched[ev.channel][i] = 1;
        std::size_t outside = 0;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < x.frames(); ++i) outside += y.channel(c)[i] != x.channel(c)[i] && !touched[c][i];
        CHECK(outside == 0);
    }
}

TEST(one_sided_clicks_only_approved_ones_are_taken_out) {
    auto x = song(48000.0, 4.0, 5);
    (void)addClicks(x, 23, 0.15);
    const auto e = engine(48000.0, 2, 100.0);
    auto d = e.detect(x);
    std::erase_if(d.events, [](const DetectedEvent& v) { return v.kind != "click"; });
    CHECK(d.events.size() > 4);
    if (d.events.size() <= 4) return;
    const auto one = d.events[2];
    d.events = {one};
    AudioBuffer y;
    CHECK(e.process(x, d, y).has_value());
    std::size_t changed = 0, elsewhere = 0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < x.frames(); ++i)
            if (y.channel(c)[i] != x.channel(c)[i]) (c == one.channel && i >= one.start && i < one.start + one.length ? changed : elsewhere) += 1;
    CHECK(changed > 0 && elsewhere == 0);
    d.events.clear();
    CHECK(e.process(x, d, y).has_value() && error(x, y) == 0.0);
}

TEST(one_sided_clicks_music_is_left_alone) {
    const double fs = 48000.0;
    const auto n = static_cast<std::size_t>(6.0 * fs);
    const auto none = [&](const char* name, const AudioBuffer& b) {
        const auto v = declick::findOneSidedClicks(b, {});
        INFO("%-44s %zu", name, v.size());
        CHECK(v.empty());
    };
    none("drums, synth and a wide bed", song(fs, 6.0, 7));
    const auto panned = [&](double share, auto&& f) { // f(time, seconds since the last hit), `share` of it on the right
        AudioBuffer b = song(fs, 6.0, 9);
        for (std::size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / fs, v = f(t, std::fmod(t + 0.1, 0.375));
            b.channel(0)[i] += (1.0 - share) * v;
            b.channel(1)[i] += share * v;
        }
        return b;
    };
    Rand r{4};
    for (double share : {0.0, 1.0, 0.2}) {
        none(share == 0.0 ? "hats, hard left" : share == 1.0 ? "hats, hard right" : "hats, part left", panned(share, [&](double, double u) { return 0.4 * r(-1.0, 1.0) * std::exp(-u / 0.008); }));
        none(share == 0.0 ? "rim shots, hard left" : share == 1.0 ? "rim shots, hard right" : "rim shots, part left",
             panned(share, [&](double, double u) { return 0.5 * (std::sin(2.0 * kPi * 1800.0 * u) + 0.6 * std::sin(2.0 * kPi * 4860.0 * u)) * std::exp(-u / 0.004); }));
        none(share == 0.0 ? "raw saw bass, hard left" : share == 1.0 ? "raw saw bass, hard right" : "raw saw bass, part left",
             panned(share, [&](double t, double) { return 0.3 * (2.0 * std::fmod(t * 82.4, 1.0) - 1.0); }));
    }
    // a narrow pulse wave (chip tune): each pulse alone would pass for a click, a row of them is a note
    AudioBuffer chip(2, n, fs);
    for (std::size_t i = 0; i < n; ++i) chip.channel(0)[i] = std::fmod(static_cast<double>(i) / fs * 196.0, 1.0) < 0.02 ? 0.3 : 0.0;
    none("narrow pulse wave, hard left", chip);
    // a wide one: its edges can be "explained" by a click that turns the jump into a slope, but the music stays up there
    for (double hz : {110.0, 164.8}) {
        Rand hiss{5};
        AudioBuffer wide(2, n, fs);
        for (std::size_t i = 0; i < n; ++i) {
            wide.channel(0)[i] = (std::fmod(static_cast<double>(i) / fs * hz, 1.0) < 0.125 ? 0.2 : 0.0) + 0.001 * hiss(-1.0, 1.0);
            wide.channel(1)[i] = 0.001 * hiss(-1.0, 1.0);
        }
        none(hz < 120.0 ? "wide pulse wave 110 Hz, hard left" : "wide pulse wave 165 Hz, hard left", wide);
    }
    // the same click in both channels is not a one-channel click
    AudioBuffer both = song(fs, 6.0, 11);
    for (std::size_t i = 9000; i < n - 9000; i += 23456)
        for (int c = 0; c < 2; ++c) both.channel(c)[i] += 0.3;
    none("clicks in both channels", both);
    // mono and dual mono
    AudioBuffer mono(1, n, fs);
    mono.channel(0) = both.channel(0);
    none("mono", mono);
}

TEST(one_sided_clicks_survive_the_safety_checks) {
    const auto clean = song(48000.0, 6.0, 13);
    auto x = clean;
    (void)addClicks(x, 29, 0.15);
    continuum::Settings set;
    for (const char* k : continuum::kSlots)
        if (std::string(k) != "declick") set.skip.insert(k);
    auto p = continuum::analyze(x, set);
    CHECK(p.has_value());
    if (!p) return;
    CHECK(continuum::approve(*p, "declick").has_value());
    const auto r = continuum::execute(x, *p, set);
    CHECK(r.has_value());
    if (!r) return;
    const auto e = engine(48000.0, 2, 100.0);
    AudioBuffer alone;
    CHECK(e.process(x, e.detect(x), alone).has_value());
    const double a = gainDb(clean, x, alone), g = gainDb(clean, x, r->restored);
    INFO("engine alone %.1f dB, behind the safety checks %.1f dB", a, g);
    CHECK(a > 12.0);
    CHECK(g > 0.9 * a);
    CHECK(r->finalVerdict.pass);
}
