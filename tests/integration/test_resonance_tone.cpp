// Resonance Guard (repair list item 7): the fixed-resonance finder and its exact inverse (ResonanceFit.h) and the
// steady-tone finder and remover (SteadyTone.h). Every defect is made here and known exactly, so each claim is
// scored against the clean original. Marks sit below the values measured when the tests were written (printed by
// INFO); they are floors against regression, not targets.
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "engines/clean/AutoChain.h"
#include "engines/clean/ResonanceFit.h"
#include "engines/clean/SteadyTone.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;

double db(double r) { return 10.0 * std::log10(std::max(r, 1e-30)); }

AudioBuffer diff(const AudioBuffer& a, const AudioBuffer& b) {
    AudioBuffer d(a.channels(), a.frames(), a.sampleRate());
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) d.channel(c)[i] = a.channel(c)[i] - b.channel(c)[i];
    return d;
}

double removalDb(const AudioBuffer& clean, const AudioBuffer& dirty, const AudioBuffer& out, double lo, double hi) {
    return db(lab::bandEnergy(diff(dirty, clean), lo, hi) / lab::bandEnergy(diff(out, clean), lo, hi));
}

double changeDb(const AudioBuffer& out, const AudioBuffer& in) {
    return db(lab::bandEnergy(diff(out, in), 20.0, 20000.0) / lab::bandEnergy(in, 20.0, 20000.0));
}

// A ringing resonance: y = x + g * BP(x), BP the textbook band-pass of unit peak gain. Boost at the centre: peakDb.
AudioBuffer ring(const AudioBuffer& x, double hz, double q, double peakDb) {
    AudioBuffer y = x;
    const double w = 2.0 * std::numbers::pi * hz / x.sampleRate(), al = std::sin(w) / (2.0 * q), a0 = 1.0 + al;
    const double b0 = al / a0, b2 = -al / a0, a1 = -2.0 * std::cos(w) / a0, a2 = (1.0 - al) / a0;
    const double g = std::pow(10.0, peakDb / 20.0) - 1.0;
    for (int c = 0; c < x.channels(); ++c) {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double v = x.channel(c)[i];
            const double bp = b0 * v + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = v; y2 = y1; y1 = bp;
            y.channel(c)[i] = v + g * bp;
        }
    }
    return y;
}

// One held note: partials of f0 up to topHz, each 1/h, with a little vibrato. Same in both channels.
AudioBuffer heldNote(double f0, double topHz, double seconds, bool oddOnly) {
    AudioBuffer b(2, static_cast<std::size_t>(seconds * kFs), kFs);
    for (int h = 1; f0 * h <= topHz; h += oddOnly ? 2 : 1) {
        double ph = 0.0;
        for (std::size_t i = 0; i < b.frames(); ++i) {
            const double t = static_cast<double>(i) / kFs;
            ph += 2.0 * std::numbers::pi * f0 * h * (1.0 + 0.003 * std::sin(2.0 * std::numbers::pi * 5.0 * t)) / kFs;
            const double env = std::min({1.0, t / 0.05, (seconds - t) / 0.05});
            const double v = 0.2 * env * std::sin(ph) / h;
            b.channel(0)[i] += v;
            b.channel(1)[i] += v;
        }
    }
    return b;
}

clean::ChainSettings stage4(clean::Preset p) {
    auto s = clean::presetSettings(p);
    for (int k = 1; k <= 5; ++k) s.enableStage[k] = (k == 4);
    return s;
}
} // namespace

TEST(resonance_fixed_ringing_is_found_fitted_and_undone) {
    for (unsigned seed : {2026u, 7u}) {
        const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 12.0, seed);
        for (double peak : {12.0, 18.0, 24.0}) {
            const auto dirty = ring(clean, 3150.0, 60.0, peak);
            const auto found = clean::findStaticResonances(dirty);
            INFO("lab mix seed %u, 3150 Hz Q 60 +%.0f dB: %zu found%s", seed, peak, found.size(), found.empty() ? "" : ":");
            CHECK(found.size() == 1);
            if (found.empty()) continue;
            INFO("   fitted %.1f Hz, Q %.0f, +%.1f dB, fit error %.2f dB", found[0].hz, found[0].q, found[0].peakDb, found[0].fitErrorDb);
            CHECK(std::fabs(found[0].hz - 3150.0) < 20.0);
            CHECK(found[0].peakDb > peak - 6.0); // measured: -3.7 to +4.0 dB from the true boost
            CHECK(found[0].peakDb < peak + 5.0);
            AudioBuffer out = dirty;
            clean::removeStaticResonances(out, found);
            const double full = removalDb(clean, dirty, out, 2000.0, 5000.0);
            // through the chain: Gentle takes out 60% of the boost (in dB), Deep all of it
            AudioBuffer g, d;
            const auto rg = clean::runAutoChain(dirty, stage4(clean::Preset::GentleClean), g);
            const auto rd = clean::runAutoChain(dirty, stage4(clean::Preset::DeepClean), d);
            CHECK(rg.has_value());
            CHECK(rd.has_value());
            const double gentle = removalDb(clean, dirty, g, 2000.0, 5000.0), deep = removalDb(clean, dirty, d, 2000.0, 5000.0);
            INFO("   error 2-5 kHz down by: exact inverse %.1f dB | chain stage 4 Gentle %.1f dB, Deep %.1f dB", full, gentle, deep);
            CHECK(full > 12.0);  // measured 16.5 to 21.2 dB
            CHECK(gentle > 6.0); // measured 7.8 to 9.2 dB
            CHECK(deep > 12.0);  // measured 16.1 to 19.4 dB
            if (rd) CHECK(rd->staticResonances.size() == 1);
        }
    }
}

TEST(resonance_exact_inverse_undoes_a_known_resonance_to_rounding) {
    // The inverse filter itself, given the true numbers: the song comes back.
    const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 6.0, 2026);
    AudioBuffer out = ring(clean, 3150.0, 60.0, 18.0);
    clean::removeStaticResonances(out, {{3150.0, 60.0, 18.0, 0.0}});
    const double left = changeDb(out, clean);
    INFO("true resonance undone with its exact inverse: what is left is %.1f dB re the song", left);
    CHECK(left < -200.0);
}

TEST(resonance_bare_voice_is_left_alone) {
    // A resonance on a bare voice cannot be told from the voice's own colour: the sound around it comes and goes
    // with the notes. Nothing is judged there, and nothing is changed.
    const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 12.0, 2026);
    const auto dirty = ring(clean, 3150.0, 60.0, 24.0);
    const auto found = clean::findStaticResonances(dirty);
    INFO("bare voice, 3150 Hz Q 60 +24 dB: %zu found (left alone by design)", found.size());
    CHECK(found.empty());
}

TEST(resonance_nothing_found_on_clean_music) {
    for (auto m : {lab::Material::Mix, lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats})
        for (unsigned seed : {2026u, 7u}) {
            const auto c = lab::makeCleanStereo(m, kFs, 12.0, seed);
            const auto r = clean::findStaticResonances(c);
            const auto t = clean::findSteadyTones(c);
            INFO("clean %-15s seed %u: %zu fixed resonance(s), %zu steady tone(s)", lab::toString(m), seed, r.size(), t.size());
            CHECK(r.empty());
            CHECK(t.empty());
        }
    // one note held for the whole clip, with vibrato: a row of partials, not a resonance and not a whistle
    for (bool odd : {false, true}) {
        const auto n = heldNote(196.0, 6000.0, 12.0, odd);
        const auto r = clean::findStaticResonances(n);
        const auto t = clean::findSteadyTones(n);
        INFO("held note 196 Hz (%s partials) for 12 s: %zu fixed resonance(s), %zu steady tone(s)", odd ? "odd" : "all", r.size(), t.size());
        CHECK(r.empty());
        CHECK(t.empty());
    }
    // too short to judge: nothing is guessed
    CHECK(clean::findStaticResonances(lab::makeCleanStereo(lab::Material::Mix, kFs, 3.0, 2026)).empty());
    CHECK(clean::findSteadyTones(lab::makeCleanStereo(lab::Material::Mix, kFs, 0.5, 2026)).empty());
}

TEST(steady_tone_whistle_is_found_and_removed) {
    for (unsigned seed : {2026u, 7u}) {
        const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 12.0, seed);
        for (double level : {-26.0, -20.0, -14.0}) {
            AudioBuffer dirty = clean;
            lab::addInto(dirty, lab::makeWhistle(clean, 3150.0, level, 2.0, 6.0));
            const auto found = clean::findSteadyTones(dirty);
            INFO("lab mix seed %u, whistle 3150 Hz at %.0f dB, 2.0-8.0 s: %zu found%s", seed, level, found.size(), found.empty() ? "" : ":");
            CHECK(found.size() == 1);
            if (found.empty()) continue;
            INFO("   %.1f Hz, %.2f-%.2f s, %.0f dB above the sound around it", found[0].hz, found[0].startSec, found[0].endSec, found[0].excessDb);
            CHECK(std::fabs(found[0].hz - 3150.0) < 5.0);
            CHECK(std::fabs(found[0].startSec - 2.0) < 0.25);
            CHECK(std::fabs(found[0].endSec - 8.0) < 0.35);
            AudioBuffer out = dirty;
            clean::removeStaticResonances(out, {}); // no-op on an empty list
            clean::removeSteadyTones(out, found, 1.0);
            const double full = removalDb(clean, dirty, out, 2000.0, 5000.0);
            AudioBuffer g;
            const auto rg = clean::runAutoChain(dirty, stage4(clean::Preset::GentleClean), g);
            CHECK(rg.has_value());
            const double gentle = removalDb(clean, dirty, g, 2000.0, 5000.0);
            INFO("   error 2-5 kHz down by: full cut %.1f dB | chain stage 4 Gentle %.1f dB", full, gentle);
            // What is left after the cut is the music that shared the whistle's few bins, so a quieter whistle
            // gains less. Measured: 5.1-5.8 / 10.9-11.6 / 17.4-17.9 dB (full), 5.5-5.9 / 10.4-10.9 / 16.0-16.3 dB (Gentle).
            const double floorDb = level < -23.0 ? 4.0 : level < -17.0 ? 9.0 : 15.0;
            CHECK(full > floorDb);
            CHECK(gentle > floorDb - 0.5);
            if (rg) CHECK(rg->steadyTones.size() == 1);
        }
    }
}

TEST(steady_tone_leaves_notes_and_faint_lines_alone) {
    const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 12.0, 2026);
    {
        // a tune played on a pure sine: the pitch moves every half second
        AudioBuffer tune = clean;
        const double notes[] = {2093.0, 2349.3, 2637.0, 2349.3, 2093.0, 1975.5, 2093.0, 2637.0};
        for (int i = 0; i < 8; ++i) lab::addInto(tune, lab::makeWhistle(clean, notes[i], -18.0, 2.0 + 0.5 * i, 0.5));
        const auto t = clean::findSteadyTones(tune);
        INFO("a pure-sine tune (8 notes of 0.5 s): %zu steady tone(s) found", t.size());
        CHECK(t.empty());
    }
    {
        // a whistle too short to be sure about
        for (double sec : {0.6, 2.0}) {
            AudioBuffer brief = clean;
            lab::addInto(brief, lab::makeWhistle(clean, 3150.0, -18.0, 3.0, sec));
            const auto t = clean::findSteadyTones(brief);
            INFO("a %.1f s whistle: %zu steady tone(s) found (under 3 s is left alone)", sec, t.size());
            CHECK(t.empty());
        }
    }
    {
        // a line 45 dB under the song: left alone
        AudioBuffer faint = clean;
        lab::addInto(faint, lab::makeWhistle(clean, 3150.0, -45.0, 2.0, 6.0));
        const auto t = clean::findSteadyTones(faint);
        INFO("a whistle at -45 dB: %zu steady tone(s) found (under -34 dB is left alone)", t.size());
        CHECK(t.empty());
    }
    {
        // a held note with partials, laid over the mix for 4 seconds: its partials are steady lines too
        AudioBuffer withNote = clean;
        AudioBuffer note(2, clean.frames(), kFs);
        const auto n = heldNote(523.25, 6000.0, 4.0, false);
        for (int c = 0; c < 2; ++c) std::copy(n.channel(c).begin(), n.channel(c).end(), note.channel(c).begin() + static_cast<std::ptrdiff_t>(3.0 * kFs));
        lab::addInto(withNote, note);
        const auto t = clean::findSteadyTones(withNote);
        INFO("a held 523 Hz note with partials to 6 kHz, 4 s, over the mix: %zu steady tone(s) found", t.size());
        CHECK(t.empty());
    }
}

// A held chord is not a whistle, not even its top overtone, which has nothing above it. The levels are those of a real song (a held A sharp whose 7th overtone was turned down by 17 dB, found
// 2026-12-25); the others are a filtered saw and a filtered square. Struck again every 0.75 s, or held without a break.
TEST(steady_tone_leaves_the_overtones_of_a_held_chord_alone) {
    const double song[] = {-30.0, 6.0, 10.0, 3.0, 4.0, -4.0, 0.0, -3.0, -12.0, -14.0};
    const char* names[] = {"the real song's chord", "saw", "square"};
    struct Held { int kind; int overtones; double f0, every; };
    const Held cases[] = {{0, 10, 234.6, 0.75}, {0, 10, 234.6, 9.0}, {0, 8, 234.6, 9.0}, {1, 3, 880.0, 9.0}, {1, 4, 523.25, 0.75}, {1, 4, 523.25, 9.0},
                          {1, 8, 234.6, 9.0}, {1, 10, 523.25, 0.75}, {2, 4, 880.0, 9.0}, {2, 6, 523.25, 9.0}, {2, 8, 234.6, 9.0}, {2, 10, 523.25, 9.0}};
    for (unsigned seed : {2026u, 7u}) {
        const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 12.0, seed);
        for (const auto& k : cases) {
            AudioBuffer y = clean;
            const double seconds = 5.0;
            for (int h = 1; h <= k.overtones; ++h) {
                if (k.kind == 2 && h % 2 == 0) continue;
                const double level = 0.03 * (k.kind == 0 ? std::pow(10.0, song[h - 1] / 20.0) : 3.0 / h);
                for (std::size_t i = 0; i < static_cast<std::size_t>(seconds * kFs); ++i) {
                    const double t = static_cast<double>(i) / kFs, gap = k.every < seconds && std::fmod(t, k.every) < 0.1 ? 0.1 : 1.0;
                    const double v = level * gap * std::min({1.0, t / 0.05, (seconds - t) / 0.05}) * std::sin(2.0 * std::numbers::pi * k.f0 * h * t + h * h);
                    for (int c = 0; c < 2; ++c) y.channel(c)[static_cast<std::size_t>(3.0 * kFs) + i] += v;
                }
            }
            const auto t = clean::findSteadyTones(y);
            INFO("seed %u, %s, %d overtones of %.1f Hz%s: %zu taken for a whistle%s", seed, names[k.kind], k.overtones, k.f0, k.every < seconds ? ", struck again and again" : "", t.size(),
                 t.empty() ? "" : (" (" + std::to_string(static_cast<int>(t[0].hz)) + " Hz)").c_str());
            CHECK(t.empty());
        }
    }
}

TEST(resonance_stage4_leaves_clean_music_as_before) {
    // With nothing to find, the two new steps do not touch the audio: stage 4 gives the same output with them
    // switched off.
    for (auto m : {lab::Material::Mix, lab::Material::HarmonicVoice}) {
        const auto c = lab::makeCleanStereo(m, kFs, 12.0, 2026);
        auto on = stage4(clean::Preset::DeepClean), off = on;
        off.staticResonance = false;
        off.steadyTone = false;
        AudioBuffer a, b;
        const auto ra = clean::runAutoChain(c, on, a);
        const auto rb = clean::runAutoChain(c, off, b);
        CHECK(ra.has_value());
        CHECK(rb.has_value());
        bool same = a.frames() == b.frames();
        for (int ch = 0; same && ch < a.channels(); ++ch) same = a.channel(ch) == b.channel(ch);
        INFO("clean %-15s Deep stage 4, new steps on vs off: %s", lab::toString(m), same ? "bit-identical" : "DIFFERENT");
        CHECK(same);
    }
}
