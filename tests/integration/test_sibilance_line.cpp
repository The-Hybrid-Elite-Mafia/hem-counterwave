// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Sibilance Zero (repair list items 5 and 18): the "line" rule of chain stage 3 (CleanStages.h). An S sound is
// compared with the level of the voice below 4 kHz; only an S that stands over the line is turned down, and only
// down to the line. Every S is made here at a known level, so each claim is scored against a known original: the
// same voice with the same S sounds at their natural level. Marks sit below the values measured when the tests
// were written (printed by INFO); they are floors against regression, not targets.
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "engines/clean/AutoChain.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;
constexpr double kNaturalDb = -13.0; // S level re the voice: under the line, as a normal S is

double db(double r) { return 10.0 * std::log10(std::max(r, 1e-30)); }

AudioBuffer diff(const AudioBuffer& a, const AudioBuffer& b) {
    AudioBuffer d(a.channels(), a.frames(), a.sampleRate());
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) d.channel(c)[i] = a.channel(c)[i] - b.channel(c)[i];
    return d;
}

double changeDb(const AudioBuffer& out, const AudioBuffer& in) {
    return db(lab::bandEnergy(diff(out, in), 20.0, 20000.0) / lab::bandEnergy(in, 20.0, 20000.0));
}

// Stage 3 alone, with the line rule switched on (as the presets ship).
clean::ChainSettings stage3(clean::Preset p) {
    auto s = clean::presetSettings(p);
    for (int k = 1; k <= 5; ++k) s.enableStage[k] = (k == 3);
    s.sibilanceLineDb = clean::kSibilanceLineDb;
    return s;
}

AudioBuffer run(const AudioBuffer& in, clean::Preset p, clean::ChainReport* rep = nullptr) {
    AudioBuffer out;
    auto r = clean::runAutoChain(in, stage3(p), out);
    CHECK(r.has_value());
    if (r && rep) *rep = *r;
    return out;
}

struct Song {
    AudioBuffer natural;                                    // the voice with every S at its natural level
    AudioBuffer loud;                                       // the same, every S boostDb louder
    std::vector<std::pair<std::size_t, std::size_t>> where; // (start, length) of each S, in samples
};

Song sung(unsigned seed, double boostDb, double seconds = 12.0) {
    Song s;
    const auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, seconds, seed);
    const auto ess = lab::makeSibilance(voice, kNaturalDb, seed + 21, &s.where);
    s.natural = voice;
    lab::addInto(s.natural, ess);
    s.loud = voice;
    lab::addInto(s.loud, ess, std::pow(10.0, boostDb / 20.0));
    return s;
}

// How much closer to the natural song the repair is than the loud one was, 4-13 kHz (the gate 7 measure).
double repairDb(const Song& s, const AudioBuffer& out) {
    return db(lab::bandEnergy(diff(s.loud, s.natural), 4000.0, 13000.0) / lab::bandEnergy(diff(out, s.natural), 4000.0, 13000.0));
}

// Change outside the S sounds, re the song. 80 ms either side is left out: the stage works on 43 ms frames and lets
// its cut go over about 50 ms, so that much of the edge belongs to the S.
double outsideDb(const Song& s, const AudioBuffer& out) {
    const auto pad = static_cast<std::size_t>(0.08 * kFs);
    std::vector<unsigned char> in(out.frames(), 0);
    for (auto [st, len] : s.where)
        for (std::size_t i = st > pad ? st - pad : 0; i < std::min(out.frames(), st + len + pad); ++i) in[i] = 1;
    double ch = 0.0, ref = 0.0;
    for (int c = 0; c < out.channels(); ++c)
        for (std::size_t i = 0; i < out.frames(); ++i) {
            const double d = out.channel(c)[i] - s.loud.channel(c)[i];
            if (!in[i]) ch += d * d;
            ref += s.loud.channel(c)[i] * s.loud.channel(c)[i];
        }
    return db(ch / ref);
}
} // namespace

// An S at its natural level is under the line: stage 3 must hand the song back untouched (item 18).
TEST(sibilance_line_leaves_a_natural_s_alone) {
    for (unsigned seed : {2026u, 7u, 61u}) {
        const auto s = sung(seed, 0.0);
        for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
            clean::ChainReport rep;
            const auto out = run(s.natural, p, &rep);
            const double ch = changeDb(out, s.natural);
            INFO("seed %u %-12s natural S: %zu turned down, change %.1f dB re song", seed, clean::presetSettings(p).presetName.c_str(), rep.sibilants.size(), ch);
            CHECK(rep.sibilants.empty());
            CHECK(ch < -120.0);
        }
    }
}

// An S that stands over the line comes down to it: found, turned down by what it stood over (up to the preset's
// limit), and the song moves towards the natural one (item 5).
TEST(sibilance_line_turns_a_loud_s_down_to_the_line) {
    for (unsigned seed : {2026u, 7u, 61u}) {
        for (double boost : {6.0, 10.0, 14.0}) {
            const auto s = sung(seed, boost);
            double gentle = 0.0;
            for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
                const bool deep = p == clean::Preset::DeepClean;
                clean::ChainReport rep;
                const auto out = run(s.loud, p, &rep);
                const double rem = repairDb(s, out), outside = outsideDb(s, out);
                double largest = 0.0, leastOver = 1e9, mostOver = 0.0;
                std::size_t inPlace = 0;
                for (const auto& e : rep.sibilants) {
                    largest = std::max(largest, e.cutDb);
                    leastOver = std::min(leastOver, e.overLineDb);
                    mostOver = std::max(mostOver, e.overLineDb);
                    bool hit = false;
                    for (auto [st, len] : s.where)
                        hit = hit || (e.endSec * kFs > static_cast<double>(st) && e.startSec * kFs < static_cast<double>(st + len));
                    inPlace += hit ? 1 : 0;
                    CHECK(e.cutDb <= e.overLineDb + 1e-9);                                // never under the line
                    CHECK(e.cutDb <= clean::presetSettings(p).sibilanceLineMaxCutDb + 1e-9); // never past the preset's limit
                }
                INFO("seed %u S +%2.0f dB %-12s: %zu of %zu S turned down (%.1f to %.1f dB over the line, largest cut %.1f dB); "
                     "error 4-13 kHz down %.1f dB; change outside the S sounds %.1f dB re song",
                     seed, boost, clean::presetSettings(p).presetName.c_str(), rep.sibilants.size(), s.where.size(), rep.sibilants.empty() ? 0.0 : leastOver, mostOver,
                     largest, rem, outside);
                CHECK(inPlace == rep.sibilants.size());             // nothing but the S sounds
                CHECK(rep.sibilants.size() * 10 >= s.where.size() * 9); // at least nine in ten found
                CHECK(rem > (boost < 8.0 ? 5.0 : 7.0));
                CHECK(outside < -60.0);
                if (deep) CHECK(rem >= gentle - 0.5); // Deep never repairs clearly less than Gentle
                gentle = rem;
            }
        }
    }
}

// Struck and plucked sounds are bright bursts too. With no loud S in them, clean songs must come back untouched.
TEST(sibilance_line_spares_hats_plucks_and_clean_mixes) {
    for (auto m : {lab::Material::Mix, lab::Material::HiHats, lab::Material::PluckedString, lab::Material::HarmonicVoice})
        for (unsigned seed : {2026u, 7u, 99u}) {
            const auto x = lab::makeCleanStereo(m, kFs, 12.0, seed);
            clean::ChainReport rep;
            const auto out = run(x, clean::Preset::DeepClean, &rep);
            const double ch = changeDb(out, x);
            INFO("clean %-15s seed %4u Deep Clean: %zu S turned down, change %.1f dB re song", lab::toString(m), seed, rep.sibilants.size(), ch);
            CHECK(rep.sibilants.empty());
            CHECK(ch < -60.0);
        }
}

// A file with nothing above 13 kHz cannot show whether a bright burst is an S or a cymbal (the hiss of an S falls
// away up there, a cymbal does not). There every S is left alone, and the report says so.
TEST(sibilance_line_leaves_a_file_with_no_top_end_alone) {
    const auto s = sung(2026, 10.0);
    const auto dull = lab::applyLowpass(s.loud, 11000.0);
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        clean::ChainReport rep;
        const auto out = run(dull, p, &rep);
        bool said = false;
        for (const auto& n : rep.notes) said = said || n.find("nothing above 13 kHz") != std::string::npos;
        INFO("%-12s 11 kHz low-passed song with loud S: %zu turned down, change %.1f dB re song, note %s", clean::presetSettings(p).presetName.c_str(),
             rep.sibilants.size(), changeDb(out, dull), said ? "given" : "MISSING");
        CHECK(rep.sibilants.empty());
        CHECK(changeDb(out, dull) < -120.0);
        CHECK(said);
    }
}

// The presets ship with the line switched on (the owner's go, 2026-12-24). With it switched off
// (sibilanceLineDb = 0) stage 3 is still the v1.3.1 rule.
TEST(sibilance_line_off_is_the_old_rule) {
    const auto s = sung(2026, 10.0, 8.0);
    CHECK(clean::presetSettings(clean::Preset::GentleClean).sibilanceLineDb == clean::kSibilanceLineDb);
    CHECK(clean::presetSettings(clean::Preset::DeepClean).sibilanceLineDb == clean::kSibilanceLineDb);
    auto st = stage3(clean::Preset::DeepClean);
    st.sibilanceLineDb = 0.0;
    AudioBuffer a, b;
    const auto ra = clean::runAutoChain(s.loud, st, a);
    const auto rb = clean::runAutoChain(s.loud, st, b);
    CHECK(ra.has_value() && rb.has_value());
    if (ra && rb) {
        CHECK(ra->sibilants.empty());
        CHECK(changeDb(a, b) < -290.0);
        INFO("line off: old rule change %.1f dB re song", changeDb(a, s.loud));
        CHECK(changeDb(a, s.loud) > -90.0); // the old rule still acts
    }
}

// ---- the same rule in a full mix with hats (HatSibilance.h) ----
// Dropped from this version by the owner, not fixed: nothing in the app sets hatSibilance. The tests below set it and keep the
// parked code honest; sibilance_line_leaves_a_full_mix_alone checks what ships.

namespace {
struct MixSong {
    AudioBuffer natural, loud;
    std::size_t sounds = 0; // S sounds in it
};

// The lab voice over plucked strings, with closed hats every 230 ms: at least half of the S sounds share their moment
// with one. The hats are noise above 7 kHz that dies away in 20 ms, a little to the right.
AudioBuffer hats(std::size_t frames, double fs, double level, unsigned seed) {
    AudioBuffer h(2, frames, fs);
    std::uint64_t s = seed * 2654435761u + 12345u;
    auto uniform = [&] {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>(s >> 40) / 8388608.0 - 1.0;
    };
    const double a = std::exp(-2.0 * 3.14159265358979 * 7000.0 / fs);
    for (double t = 0.1; t + 0.2 < static_cast<double>(frames) / fs; t += 0.23) {
        const auto at = static_cast<std::size_t>(t * fs);
        double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
        for (std::size_t i = 0; i < static_cast<std::size_t>(0.09 * fs) && at + i < frames; ++i) {
            const double x = uniform();
            const double y = a * (y1 + x - x1), z = a * (y2 + y - x2); // two one-pole high-passes
            x1 = x; y1 = y; x2 = y; y2 = z;
            const double v = level * z * std::exp(-static_cast<double>(i) / (0.02 * fs));
            h.channel(0)[at + i] += 0.6 * v;
            h.channel(1)[at + i] += v;
        }
    }
    return h;
}

MixSong mixSong(unsigned seed, double boostDb, double fs = kFs) {
    MixSong m;
    const auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, fs, 12.0, seed);
    std::vector<std::pair<std::size_t, std::size_t>> where;
    const auto ess = lab::makeSibilance(voice, kNaturalDb, seed + 21, &where);
    const double body = std::sqrt(lab::bandEnergy(voice, 20.0, 20000.0) / static_cast<double>(2 * voice.frames()));
    m.sounds = where.size();
    m.natural = voice;
    lab::addInto(m.natural, hats(voice.frames(), fs, 2.0 * body, seed));
    m.loud = m.natural;
    lab::addInto(m.natural, ess);
    lab::addInto(m.loud, ess, std::pow(10.0, boostDb / 20.0));
    return m;
}

AudioBuffer runHats(const AudioBuffer& in, clean::Preset p, clean::ChainReport* rep = nullptr) {
    auto s = stage3(p);
    s.hatSibilance = true;
    AudioBuffer out;
    auto r = clean::runAutoChain(in, s, out);
    CHECK(r.has_value());
    if (rep && r) *rep = *r;
    return out;
}

double closer(const MixSong& s, const AudioBuffer& out) {
    return db(lab::bandEnergy(diff(s.loud, s.natural), 4000.0, 13000.0) / lab::bandEnergy(diff(out, s.natural), 4000.0, 13000.0));
}
} // namespace

TEST(sibilance_line_leaves_a_full_mix_alone) {
    // What ships: the same loud S sounds are turned down in the vocal stem, and left alone, bit for bit, once bass and kick are in the file.
    // Mains hum under the stem does not make it a mix.
    for (double fs : {44100.0, 48000.0, 96000.0})
        for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
            const auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, fs, 12.0, 5);
            std::vector<std::pair<std::size_t, std::size_t>> where;
            const auto ess = lab::makeSibilance(voice, kNaturalDb, 26, &where);
            AudioBuffer stem = voice;
            lab::addInto(stem, ess, std::pow(10.0, 14.0 / 20.0));
            const double body = std::sqrt(lab::bandEnergy(voice, 200.0, 4000.0) / static_cast<double>(2 * voice.frames()));
            AudioBuffer hummy = stem, mix = stem;
            for (int c = 0; c < 2; ++c)
                for (std::size_t i = 0; i < stem.frames(); ++i) {
                    const double t = static_cast<double>(i) / fs, beat = std::fmod(t, 0.5);
                    hummy.channel(c)[i] += 0.5 * body * std::sin(2.0 * 3.14159265358979 * 50.0 * t);
                    mix.channel(c)[i] += 4.0 * body * std::exp(-beat / 0.12) * std::sin(2.0 * 3.14159265358979 * 55.0 * beat); // a kick every half second
                }
            clean::ChainReport a, b, h;
            const auto onStem = run(stem, p, &a), onMix = run(mix, p, &b);
            (void)run(hummy, p, &h);
            INFO("%.0f Hz: stem: %zu S turned down; with hum: %zu; with a kick in it: %zu, left alone %d", fs, a.sibilants.size(), h.sibilants.size(), b.sibilants.size(), b.sibilanceLeftMixAlone ? 1 : 0);
            CHECK(!a.sibilanceLeftMixAlone && !a.sibilants.empty());
            CHECK(!h.sibilanceLeftMixAlone && !h.sibilants.empty());
            CHECK(b.sibilanceLeftMixAlone && b.sibilants.empty());
            bool same = true;
            for (int c = 0; c < 2; ++c) same = same && onMix.channel(c) == mix.channel(c);
            CHECK(same);
            CHECK(std::any_of(b.notes.begin(), b.notes.end(), [](const std::string& n) { return n.find("full mix") != std::string::npos; }));
        }
}

TEST(sibilance_line_finds_a_loud_s_beside_the_hats_of_a_mix) {
    for (double fs : {44100.0, 48000.0, 96000.0})
        for (double boost : {10.0, 14.0}) {
            const auto s = mixSong(5, boost, fs);
            clean::ChainReport rep;
            const auto out = runHats(s.loud, clean::Preset::GentleClean, &rep);
            INFO("mix with hats, %.0f Hz, S +%.0f dB: %zu of %zu S turned down, error 4-13 kHz down %.1f dB", fs, boost, rep.sibilants.size(), s.sounds, closer(s, out));
            CHECK(rep.sibilants.size() * 10 >= s.sounds * 7);
            CHECK(rep.sibilants.size() <= s.sounds);
            CHECK(closer(s, out) >= 3.0);
        }
}

TEST(sibilance_line_leaves_a_clean_mix_with_hats_alone) {
    for (unsigned seed : {5u, 6u, 7u}) {
        const auto s = mixSong(seed, 0.0);
        clean::ChainReport rep;
        const auto out = runHats(s.natural, clean::Preset::DeepClean, &rep);
        INFO("clean mix with hats and natural S, seed %u: %zu turned down, change %.1f dB re song", seed, rep.sibilants.size(), changeDb(out, s.natural));
        CHECK(rep.sibilants.empty());
        CHECK(changeDb(out, s.natural) < -200.0);
    }
}

TEST(sibilance_line_keeps_the_hats_level_beside_a_loud_s) {
    // What the repair takes out is the S: where there is no S, the hats come back bit for bit but for rounding, and the
    // top end (13-16 kHz), where the hats are and an S is not, keeps its level over the whole song.
    const auto s = mixSong(5, 14.0);
    const auto out = runHats(s.loud, clean::Preset::DeepClean);
    const double top = db(lab::bandEnergy(out, 13500.0, 16000.0) / lab::bandEnergy(s.loud, 13500.0, 16000.0));
    INFO("13.5-16 kHz changes by %.3f dB", top);
    CHECK(std::fabs(top) < 0.05);
}

namespace {
// The voice of a mixSong falls silent for 0.75 s around some of its S sounds (fades of 50 ms); the hats go on.
MixSong brokenVoice(unsigned seed, double boostDb, const std::function<bool(std::size_t)>& aloneAt, std::vector<std::pair<std::size_t, std::size_t>>& where) { // where: start and length of every S
    MixSong m;
    auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 12.0, seed);
    const auto ess = lab::makeSibilance(voice, kNaturalDb, seed + 21, &where);
    const double body = std::sqrt(lab::bandEnergy(voice, 20.0, 20000.0) / static_cast<double>(2 * voice.frames()));
    m.sounds = where.size();
    for (std::size_t k = 0; k < where.size(); ++k) {
        if (!aloneAt(k)) continue;
        const double mid = static_cast<double>(where[k].first) + 0.5 * static_cast<double>(where[k].second), half = 0.375 * kFs, fade = 0.05 * kFs;
        for (int c = 0; c < voice.channels(); ++c)
            for (std::size_t i = 0; i < voice.frames(); ++i) {
                const double out = std::fabs(static_cast<double>(i) - mid) - half; // samples past the edge of the break
                voice.channel(c)[i] *= std::clamp(out / fade, 0.0, 1.0);
            }
    }
    m.natural = voice;
    lab::addInto(m.natural, hats(voice.frames(), kFs, 2.0 * body, seed));
    m.loud = m.natural;
    lab::addInto(m.natural, ess);
    lab::addInto(m.loud, ess, std::pow(10.0, boostDb / 20.0));
    return m;
}
} // namespace

TEST(sibilance_line_finds_an_s_that_stands_alone) {
    // Every fourth S falls into a break of the voice. The song has the same S at the voice many times, so it counts.
    std::size_t alone = 0, turned = 0;
    for (unsigned seed : {5u, 6u, 7u}) {
        std::vector<std::pair<std::size_t, std::size_t>> where;
        const auto s = brokenVoice(seed, 14.0, [](std::size_t k) { return k % 4 == 1; }, where);
        const auto out = runHats(s.loud, clean::Preset::GentleClean);
        for (std::size_t k = 1; k < where.size(); k += 4) {
            double before = 0.0, after = 0.0;
            for (int c = 0; c < 2; ++c)
                for (std::size_t i = where[k].first; i < where[k].first + where[k].second; ++i) {
                    before += s.loud.channel(c)[i] * s.loud.channel(c)[i];
                    after += out.channel(c)[i] * out.channel(c)[i];
                }
            ++alone;
            if (db(after / before) < -2.0) ++turned;
        }
    }
    INFO("%zu S sounds in a break of the voice, %zu turned down", alone, turned);
    CHECK(alone >= 6);
    CHECK(turned * 10 >= alone * 6);
}

TEST(sibilance_line_leaves_noise_shots_away_from_the_voice) {
    // The other way round: the same sound falls mostly where nobody sings. That is a noise shot of the track, not a singer.
    std::size_t alone = 0, changed = 0;
    for (unsigned seed : {5u, 6u, 7u}) {
        std::vector<std::pair<std::size_t, std::size_t>> where;
        const auto s = brokenVoice(seed, 14.0, [](std::size_t k) { return k % 4 != 1; }, where);
        const auto out = runHats(s.loud, clean::Preset::DeepClean);
        for (std::size_t k = 0; k < where.size(); ++k) {
            if (k % 4 == 1) continue;
            double before = 0.0, after = 0.0;
            for (int c = 0; c < 2; ++c)
                for (std::size_t i = where[k].first; i < where[k].first + where[k].second; ++i) {
                    before += s.loud.channel(c)[i] * s.loud.channel(c)[i];
                    after += out.channel(c)[i] * out.channel(c)[i];
                }
            ++alone;
            if (db(after / before) < -2.0) ++changed;
        }
    }
    INFO("%zu noise shots with no voice at them, %zu turned down", alone, changed);
    CHECK(alone >= 12);
    CHECK(changed * 10 <= alone);
}
