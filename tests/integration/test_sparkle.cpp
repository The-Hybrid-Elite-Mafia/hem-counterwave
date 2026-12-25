// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Metallic shimmer as single sparkles (Sparkle.h, repair list item 4): alone, in the clean chain and behind the safety checks.
// Everything is made here, so the clean song is known. The marks sit below the values measured when the tests were written
// (printed by INFO); they are floors, not targets.
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "engines/clean/AutoChain.h"
#include "engines/clean/Sparkle.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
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
using Shape = std::function<double(double)>; // level over the tone's length, 0..1

void addTone(AudioBuffer& b, double start, double len, double hz, double level, double pan, double phase, const Shape& e) {
    const double fs = b.sampleRate();
    const auto a = static_cast<std::size_t>(start * fs), n = static_cast<std::size_t>(len * fs);
    for (std::size_t i = 0; i < n && a + i < b.frames(); ++i) {
        const double v = level * e((static_cast<double>(i) + 0.5) / static_cast<double>(n)) * std::sin(2.0 * kPi * hz * static_cast<double>(i) / fs + phase);
        b.channel(0)[a + i] += 2.0 * pan * v;
        if (b.channels() > 1) b.channel(1)[a + i] += 2.0 * (1.0 - pan) * v;
    }
}

// A sung line with vibrato (harmonics up to 5 kHz; a bright voice: to 9 kHz) and a noisy hat twice a second.
AudioBuffer song(double fs, double seconds, std::uint64_t seed, int channels = 2, int harmonics = 24) {
    AudioBuffer b(channels, static_cast<std::size_t>(seconds * fs), fs);
    Rand r{seed};
    double ph = 0.0, hat = 0.0, last = 0.0;
    for (std::size_t i = 0; i < b.frames(); ++i) {
        const double t = static_cast<double>(i) / fs;
        ph += 2.0 * kPi * 220.0 * std::exp2(30.0 / 1200.0 * std::sin(2.0 * kPi * 5.5 * t)) / fs;
        double v = 0.0;
        for (int h = 1; h <= harmonics; ++h) v += std::sin(h * ph) / h;
        const double beat = std::fmod(t, 0.5);
        hat = beat < 0.06 ? std::exp(-beat / 0.012) : 0.0;
        const double n = r(-1.0, 1.0), bright = n - last;
        last = n;
        for (int c = 0; c < channels; ++c) b.channel(c)[i] = 0.08 * v + 0.10 * hat * bright;
    }
    return b;
}

double rms(const AudioBuffer& b) {
    double e = 0.0;
    for (int c = 0; c < b.channels(); ++c)
        for (double v : b.channel(c)) e += v * v;
    return std::sqrt(e / static_cast<double>(b.frames() * static_cast<std::size_t>(b.channels())));
}

// `perSec` sparkles a second at random pitches, together levelDb re the song.
AudioBuffer withSparkles(const AudioBuffer& clean, double levelDb, double perSec, const Shape& e, std::uint64_t seed) {
    AudioBuffer d(clean.channels(), clean.frames(), clean.sampleRate());
    Rand r{seed};
    const double sec = static_cast<double>(clean.frames()) / clean.sampleRate();
    for (int g = 0; g < static_cast<int>(perSec * sec); ++g) {
        const double hz = r(5000.0, 14000.0), len = r(0.02, 0.06), start = r(0.0, sec - 0.07), pan = r(0.3, 0.7), ph = r(0.0, 2.0 * kPi);
        addTone(d, start, len, hz, 1.0, clean.channels() > 1 ? pan : 0.5, ph, e);
    }
    const double g = rms(clean) * std::pow(10.0, levelDb / 20.0) / rms(d);
    AudioBuffer x = clean;
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) x.channel(c)[i] += g * d.channel(c)[i];
    return x;
}

AudioBuffer minus(const AudioBuffer& a, const AudioBuffer& b) {
    AudioBuffer d = a;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) d.channel(c)[i] -= b.channel(c)[i];
    return d;
}
double removedDb(const AudioBuffer& clean, const AudioBuffer& dirty, const AudioBuffer& repaired) {
    return 20.0 * std::log10(rms(minus(dirty, clean)) / (rms(minus(repaired, clean)) + 1e-30));
}
bool same(const AudioBuffer& a, const AudioBuffer& b) {
    for (int c = 0; c < a.channels(); ++c)
        if (a.channel(c) != b.channel(c)) return false;
    return true;
}

const Shape kArch = [](double u) { return std::sin(kPi * u); };
const Shape kBell = [](double u) { return 0.5 - 0.5 * std::cos(2.0 * kPi * u); };
const Shape kLate = [](double u) { return u < 0.25 ? std::sin(0.5 * kPi * u / 0.25) : std::cos(0.5 * kPi * (u - 0.25) / 0.75); };
} // namespace

TEST(sparkle_takes_shimmer_out_whatever_its_exact_shape_and_rate) {
    // Under a bright voice the sparkles between its harmonics cannot be told from it and stay: that case has a lower mark.
    struct Case { const char* name; double fs; int channels; double levelDb, perSec; const Shape* shape; int harmonics; double mark; };
    for (const Case& k : {Case{"arch", 48000.0, 2, -36.0, 40.0, &kArch, 24, 4.0}, Case{"arch, loud", 44100.0, 2, -26.0, 40.0, &kArch, 24, 5.0}, Case{"bell", 48000.0, 2, -32.0, 40.0, &kBell, 24, 4.0},
                          Case{"early top, slow fall", 48000.0, 2, -32.0, 40.0, &kLate, 24, 4.0}, Case{"arch, few", 96000.0, 2, -38.0, 6.0, &kArch, 24, 4.0}, Case{"arch, mono", 48000.0, 1, -32.0, 20.0, &kArch, 24, 4.0}, Case{"arch, bright voice", 48000.0, 2, -32.0, 40.0, &kArch, 40, 2.0}}) {
        const auto clean = song(k.fs, 6.0, 5, k.channels, k.harmonics);
        const auto x = withSparkles(clean, k.levelDb, k.perSec, *k.shape, 11);
        const auto f = clean::findSparkles(x);
        auto y = x;
        clean::removeSparkles(y, f.sparkles);
        const double db = removedDb(clean, x, y);
        INFO("%-22s %5.0f Hz, %d ch, %.0f dB, %2.0f a second: %zu beyond doubt, %zu taken, shimmer down %.2f dB", k.name, k.fs, k.channels, k.levelDb, k.perSec, f.sure,
             f.sparkles.size(), db);
        CHECK(f.found);
        CHECK(db > k.mark);
        // half of each: the error left must be the half that was not asked for, not more
        auto half = x;
        clean::removeSparkles(half, f.sparkles, 0.5);
        CHECK(removedDb(clean, x, half) > 0.0 && removedDb(clean, x, half) < db);
    }
}

TEST(sparkle_leaves_music_that_sounds_a_little_like_it_alone) {
    const double fs = 48000.0, T = 10.0;
    const auto n = static_cast<std::size_t>(T * fs);
    const auto quiet = [&](const char* name, const AudioBuffer& b) {
        const auto f = clean::findSparkles(b);
        INFO("%-34s %3zu like a sparkle, %3zu struck, taken %zu", name, f.sure, f.struck, f.sparkles.size());
        CHECK(!f.found && f.sparkles.empty());
    };
    quiet("song without shimmer", song(fs, T, 5));
    quiet("bright voice without shimmer", song(fs, T, 5, 2, 40));
    quiet("lab mix", lab::makeCleanStereo(lab::Material::Mix, fs, T, 7));
    quiet("plucked strings", lab::makeCleanStereo(lab::Material::PluckedString, fs, T, 7));
    quiet("hi-hats", lab::makeCleanStereo(lab::Material::HiHats, fs, T, 7));
    {
        AudioBuffer b(2, n, fs);
        Rand r{3};
        for (double t = 0.1; t < T - 0.4; t += 0.25)
            for (int k = 0; k < 18; ++k) {
                const double ring = r(0.01, 0.06), at = t + r(0.0, 0.03), hz = r(4000.0, 15000.0), ph = r(0.0, 6.28);
                addTone(b, at, 0.3, hz, 0.02, 0.5, ph, [=](double u) { return std::exp(-0.3 * u / ring); });
            }
        quiet("tambourine (jingles are struck)", b);
    }
    {
        AudioBuffer b(2, n, fs);
        Rand r{4};
        for (double t = 0.1; t < T - 0.1; t += 0.125) addTone(b, t, 0.05, 4186.0 * std::exp2(std::floor(r(0.0, 15.0)) / 12.0), 0.05, 0.5, r(0.0, 6.28), kArch);
        quiet("a tune of short pure tones", b);
    }
    {
        AudioBuffer b(2, n, fs);
        Rand r{6};
        for (double t = 0.1; t < T - 1.0; t += 0.25) {
            const double f = 1000.0 * std::exp2(std::floor(r(0.0, 24.0)) / 12.0);
            int k = 0;
            for (double ratio : {1.0, 2.756, 5.404, 8.933}) {
                const double rate = 3.0 + 6.0 * k++;
                if (f * ratio < 20000.0) addTone(b, t, 1.0, f * ratio, 0.1 / k, 0.5, r(0.0, 6.28), [=](double u) { return std::exp(-u * rate); });
            }
        }
        quiet("glockenspiel", b);
    }
}

TEST(sparkle_is_quick_on_a_silent_song) {
    // every bin of a silent song is as loud as the next one: none of them may count as a peak (it took minutes before)
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(clean::findSparkles(AudioBuffer(2, 48000 * 3, 48000.0)).sparkles.empty());
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    INFO("3 s of silence looked through in %.2f s", seconds);
    CHECK(seconds < 60.0); // well under a second on any computer; far more on one running a thread checker
}

TEST(sparkle_in_the_clean_chain_is_booked_and_switchable) {
    const auto clean = song(48000.0, 6.0, 9);
    const auto x = withSparkles(clean, -30.0, 40.0, kArch, 21);
    auto s = clean::presetSettings(clean::Preset::GentleClean);
    AudioBuffer on, off, booked;
    const auto a = clean::runAutoChain(x, s, on);
    residual::CorrectionLedger ledger(x);
    const auto c = clean::runAutoChain(x, s, booked, &ledger);
    s.sparkles = false;
    const auto b = clean::runAutoChain(x, s, off);
    CHECK(a.has_value() && b.has_value() && c.has_value());
    if (!a || !b || !c) return;
    INFO("chain: shimmer down %.2f dB with the sparkle part, %.2f dB without; %zu subtracted", removedDb(clean, x, on), removedDb(clean, x, off), a->shimmer.count);
    CHECK(a->shimmer.count > 0 && a->shimmer.share == 1.0 && a->shimmer.sparkles && a->shimmer.sparkles->size() == a->shimmer.count);
    CHECK(b->shimmer.count == 0 && !b->shimmer.sparkles);
    CHECK(removedDb(clean, x, on) > removedDb(clean, x, off) + 3.0);
    CHECK(same(on, booked)); // the ledger changes nothing ...
    CHECK(same(ledger.current(), booked)); // ... and ends on the result
    // a song without shimmer comes out exactly as with the part switched off
    auto t = clean::presetSettings(clean::Preset::GentleClean);
    AudioBuffer p, q;
    const auto d = clean::runAutoChain(clean, t, p);
    t.sparkles = false;
    const auto e = clean::runAutoChain(clean, t, q);
    CHECK(d.has_value() && e.has_value() && same(p, q));
}

TEST(sparkle_survives_the_safety_checks) {
    for (double level : {-36.0, -26.0}) {
        const auto clean = song(48000.0, 8.0, 13);
        const auto x = withSparkles(clean, level, 40.0, kArch, 31);
        AudioBuffer alone;
        const auto chain = clean::runAutoChain(x, clean::presetSettings(clean::Preset::GentleClean), alone);
        CHECK(chain.has_value());
        continuum::Settings set;
        for (const char* k : continuum::kSlots)
            if (std::string(k) != "spectral") set.skip.insert(k);
        auto p = continuum::analyze(x, set);
        CHECK(p.has_value());
        if (!chain || !p) continue;
        CHECK(continuum::approve(*p, "spectral").has_value());
        const auto r = continuum::execute(x, *p, set);
        CHECK(r.has_value());
        if (!r) continue;
        const AudioBuffer& y = r->restored;
        const double e = removedDb(clean, x, alone), g = removedDb(clean, x, y);
        INFO("shimmer at %.0f dB: engine alone %.2f dB, behind the safety checks %.2f dB", level, e, g);
        CHECK(e > 4.0);
        CHECK(g > 0.9 * e);
    }
}
