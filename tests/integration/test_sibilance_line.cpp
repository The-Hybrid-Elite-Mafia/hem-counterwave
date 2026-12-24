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
