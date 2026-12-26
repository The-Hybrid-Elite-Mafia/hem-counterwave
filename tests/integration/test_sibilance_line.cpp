// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Sibilance Zero (repair list items 5 and 18): the "line" rule of chain stage 3 (CleanStages.h). An S sound is
// compared with the level of the voice below 4 kHz; only an S that stands over the line is turned down, and only
// down to the line. Every S is made here at a known level, so each claim is scored against a known original: the
// same voice with the same S sounds at their natural level. Marks sit below the values measured when the tests
// were written (printed by INFO); they are floors against regression, not targets.
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/numerics/Stft.h"
#include "engines/clean/AutoChain.h"
#include "engines/clean/HatSibilance.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <complex>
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

double closer(const MixSong& s, const AudioBuffer& out) {
    return db(lab::bandEnergy(diff(s.loud, s.natural), 4000.0, 13000.0) / lab::bandEnergy(diff(out, s.natural), 4000.0, 13000.0));
}
} // namespace

TEST(sibilance_line_finds_a_loud_s_beside_the_hats_of_a_mix) {
    for (double fs : {44100.0, 48000.0, 96000.0})
        for (double boost : {10.0, 14.0}) {
            const auto s = mixSong(5, boost, fs);
            clean::ChainReport rep;
            const auto out = run(s.loud, clean::Preset::GentleClean, &rep);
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
        const auto out = run(s.natural, clean::Preset::DeepClean, &rep);
        INFO("clean mix with hats and natural S, seed %u: %zu turned down, change %.1f dB re song", seed, rep.sibilants.size(), changeDb(out, s.natural));
        CHECK(rep.sibilants.empty());
        CHECK(changeDb(out, s.natural) < -200.0);
    }
}

TEST(sibilance_line_keeps_the_hats_level_beside_a_loud_s) {
    // What the repair takes out is the S: where there is no S, the hats come back bit for bit but for rounding, and the
    // top end (13-16 kHz), where the hats are and an S is not, keeps its level over the whole song.
    const auto s = mixSong(5, 14.0);
    const auto out = run(s.loud, clean::Preset::DeepClean);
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
        const auto out = run(s.loud, clean::Preset::GentleClean);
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
        const auto out = run(s.loud, clean::Preset::DeepClean);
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

namespace {
// Noise from 4 to 11 kHz in the middle, where the singer is: attack (straight up), hold, decay (time to 1/e), in ms.
struct Noise { const char* name; double attack, hold, decay, every; };
AudioBuffer strokes(const Noise& k, std::size_t frames, double level, unsigned seed) {
    std::uint64_t s = seed * 2654435761u + 777u;
    const std::size_t n = std::size_t{1} << 20;
    std::vector<std::complex<double>> v(n);
    for (auto& q : v) {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        q = static_cast<double>(s >> 40) / 8388608.0 - 1.0;
    }
    const stft::FftPlan plan(n);
    plan.forward(v);
    for (std::size_t i = 0; i < n; ++i) {
        const double hz = static_cast<double>(std::min(i, n - i)) * kFs / static_cast<double>(n);
        if (hz < 4000.0 || hz > 11000.0) v[i] = 0.0;
    }
    plan.inverse(v);
    double power = 0.0;
    for (const auto& q : v) power += q.real() * q.real() / static_cast<double>(n);
    AudioBuffer x(2, frames, kFs);
    for (double t = 0.45; t + 1.0 < static_cast<double>(frames) / kFs; t += k.every) {
        const auto at = static_cast<std::size_t>(t * kFs), len = static_cast<std::size_t>((k.attack + k.hold + 6.0 * k.decay) * kFs / 1000.0);
        for (std::size_t i = 0; i < len && at + i < std::min(frames, n); ++i) {
            const double ms = 1000.0 * static_cast<double>(i) / kFs;
            const double env = ms < k.attack ? ms / k.attack : ms < k.attack + k.hold ? 1.0 : std::exp(-(ms - k.attack - k.hold) / k.decay);
            for (int c = 0; c < 2; ++c) x.channel(c)[at + i] = level / std::sqrt(power) * env * v[at + i].real();
        }
    }
    return x;
}
} // namespace

// Where the hats stand to one side, the singer's own part is taken out of the mix by its place (AutoChain.cpp, from the
// owner's zip). A shaker, a riser or a crash in the middle has the same place, so only its shape can tell it from an S.
TEST(sibilance_line_leaves_noise_in_the_singers_place_alone) {
    const Noise kinds[] = {{"shaker", 25.0, 10.0, 25.0, 0.91}, {"riser", 330.0, 0.0, 5.0, 0.91}, {"crash", 2.0, 20.0, 600.0, 1.82}};
    for (const Noise& k : kinds)
        for (unsigned seed : {5u, 6u}) {
            auto song = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 12.0, seed);
            const double body = std::sqrt(lab::bandEnergy(song, 20.0, 20000.0) / static_cast<double>(2 * song.frames()));
            lab::addInto(song, hats(song.frames(), kFs, 2.0 * body, seed));
            lab::addInto(song, strokes(k, song.frames(), body, seed));
            clean::ChainReport rep;
            const auto out = run(song, clean::Preset::DeepClean, &rep);
            INFO("%s, seed %u: %zu taken for an S, change %.1f dB re song", k.name, seed, rep.sibilants.size(), changeDb(out, song));
            CHECK(rep.sibilants.empty());
            CHECK(changeDb(out, song) < -120.0);
        }
}

// ---- drum hits in a full mix (strikesLikeADrum in HatSibilance.h; the owner's go of 2026-12-25) ----

namespace {
// A voice with every S 14 dB too loud, and between them drum hits of the same noise: struck in 6 ms, then dying away (32 ms to
// a third), over a faint steady hiss for the rest of the band, which buries their tails as in the owner's songs. `bass`: with a
// held 50 Hz bass under it, which makes it a full mix.
struct DrumSong {
    Song voice;
    AudioBuffer mix;                // what the app gets
    std::vector<double> hits;       // seconds
};
DrumSong drumSong(unsigned seed, bool bass) {
    DrumSong d{sung(seed, 14.0), {}, {}};
    const std::size_t N = d.voice.loud.frames();
    const double body = std::sqrt(lab::bandEnergy(d.voice.natural, 20.0, 20000.0) / static_cast<double>(2 * N));
    const auto drum = strokes({"drum", 6.0, 0.0, 32.0, 0.9}, N, 1.4 * body, seed); // at 0.45 s + 0.9 s x k; the S sounds: 0.4 + 0.9 x k
    d.mix = d.voice.loud;
    lab::addInto(d.mix, strokes({"band", 1.0, 1e6, 1.0, 1e9}, N, 0.15 * body, seed + 90));
    const auto later = static_cast<std::size_t>(0.45 * kFs);
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = later; i < N; ++i) {
            d.mix.channel(c)[i] += drum.channel(c)[i - later];
            if (bass) d.mix.channel(c)[i] += body * std::sin(2.0 * 3.14159265358979 * 50.0 * static_cast<double>(i) / kFs);
        }
    for (double t = 0.45; t + 1.0 < static_cast<double>(N) / kFs; t += 0.9) d.hits.push_back(t + 0.45);
    return d;
}
std::size_t near(const clean::ChainReport& r, const std::vector<double>& at) { // how many of these moments were turned down
    std::size_t n = 0;
    for (double t : at)
        n += std::any_of(r.sibilants.begin(), r.sibilants.end(), [&](const auto& s) { return s.startSec < t + 0.03 && s.endSec > t; });
    return n;
}
} // namespace

TEST(sibilance_line_leaves_drum_hits_in_a_full_mix_alone) {
    std::size_t hits = 0, wasTaken = 0;
    for (unsigned seed : {5u, 6u, 7u}) {
        const auto d = drumSong(seed, true);
        std::vector<double> ess;
        for (auto [st, len] : d.voice.where) ess.push_back((static_cast<double>(st) + 0.5 * static_cast<double>(len)) / kFs);
        auto s = stage3(clean::Preset::GentleClean);
        clean::ChainReport before, after;
        AudioBuffer a, b;
        s.sibilanceSparesDrums = false;
        if (auto r = clean::runAutoChain(d.mix, s, a)) before = *r;
        s.sibilanceSparesDrums = true;
        if (auto r = clean::runAutoChain(d.mix, s, b)) after = *r;
        // what a run does to the hits that were taken for an S: 60 ms from the start of each
        auto change = [&](const AudioBuffer& out) {
            double ch = 0.0, ref = 0.0;
            for (double t : d.hits) {
                if (near(before, {t}) == 0) continue;
                for (int c = 0; c < 2; ++c)
                    for (auto i = static_cast<std::size_t>(t * kFs); i < std::min(out.frames(), static_cast<std::size_t>((t + 0.06) * kFs)); ++i) {
                        ch += std::pow(out.channel(c)[i] - d.mix.channel(c)[i], 2.0);
                        ref += std::pow(d.mix.channel(c)[i], 2.0);
                    }
            }
            return db(ch / ref);
        };
        INFO("full mix, seed %u: %zu S sounds, %zu drum hits. Turned down without the rule: %zu S, %zu hits (changed by %.1f dB); with it: %zu S, %zu hits (%.1f dB)",
             seed, ess.size(), d.hits.size(), near(before, ess), near(before, d.hits), change(a), near(after, ess), near(after, d.hits), change(b));
        hits += d.hits.size();
        wasTaken += near(before, d.hits);
        CHECK(near(after, d.hits) == 0);
        CHECK(near(after, ess) == near(before, ess));
        CHECK(near(after, ess) * 10 >= ess.size() * 9);
        CHECK(change(a) > -20.0);
        CHECK(change(b) < -60.0);
    }
    CHECK(wasTaken * 3 >= hits); // the test bites: without the rule at least every third hit is taken for an S
}

TEST(sibilance_line_never_asks_about_drums_in_a_vocal_stem) {
    // The same song without its bass is not a full mix (a voice by itself has next to nothing under 70 Hz): bit for bit what it was.
    for (unsigned seed : {5u, 6u}) {
        const auto d = drumSong(seed, false);
        CHECK(!clean::soundsLikeAFullMix(d.mix));
        CHECK(!clean::soundsLikeAFullMix(d.voice.loud));
        CHECK(clean::soundsLikeAFullMix(drumSong(seed, true).mix));
        auto s = stage3(clean::Preset::GentleClean);
        AudioBuffer a, b;
        s.sibilanceSparesDrums = false;
        CHECK(clean::runAutoChain(d.mix, s, a).has_value());
        s.sibilanceSparesDrums = true;
        CHECK(clean::runAutoChain(d.mix, s, b).has_value());
        bool same = a.frames() == b.frames();
        for (int c = 0; c < 2 && same; ++c)
            for (std::size_t i = 0; i < a.frames() && same; ++i) same = a.channel(c)[i] == b.channel(c)[i];
        CHECK(same);
        CHECK(changeDb(a, d.mix) > -90.0); // the stage is at work in both
    }
}

// The shape by itself, on made-up envelopes of 1 ms steps (4.5-12 kHz power): what counts as a hit and what does not.
TEST(sibilance_line_tells_a_struck_sound_from_a_held_one) {
    auto shape = [](double holdMs, double fallDb) { // holds holdMs, falling evenly by fallDb over that time; then gone
        std::vector<double> p(400, 1e-6);
        for (std::size_t i = 0; i < static_cast<std::size_t>(holdMs); ++i) p[150 + i] = std::pow(10.0, -fallDb * static_cast<double>(i) / holdMs / 10.0);
        return clean::strikesLikeADrum(p, 0.001, 0.12, 0.28);
    };
    CHECK(shape(30.0, 5.0));   // struck: short, the first half 2.5 dB louder than the second
    CHECK(shape(50.0, 5.9));   // the same a little longer: 2.9 dB
    CHECK(!shape(50.0, 4.0));  // as long, but it falls too little (2 dB)
    CHECK(!shape(30.0, 2.0));  // short, but it keeps its level
    CHECK(!shape(60.0, 5.9));  // held too long for a hit
    CHECK(!shape(120.0, 5.9)); // an S that dies away
    CHECK(!clean::strikesLikeADrum({}, 0.001, 0.0, 0.1));
    CHECK(!clean::strikesLikeADrum(std::vector<double>(100, 0.0), 0.001, 0.0, 0.1));
}
