// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Atmos Air Clean, haze (repair list item 4): the haze floor finder of chain stage 2 (engines/clean/HazeFloor.h).
// Haze is added here at a known level to a song that is kept, so each claim is scored against the known original.
// The song is a held voice with a hi-hat every half second: the hats are what switched the 1.3.1 haze rule off.
// Marks sit below the values measured when the tests were written (printed by INFO); they are floors against
// regression, not targets.
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/numerics/Stft.h"
#include "engines/clean/AutoChain.h"
#include "engines/clean/HazeFloor.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <utility>
#include <vector>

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

// A hi-hat every 'everySec': a burst of bright noise that dies away in about 60 ms, the same in both channels,
// 20 dB under the voice. Returns where each hit starts (samples).
std::vector<std::size_t> addHats(AudioBuffer& song, double everySec, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    double rms = 0.0;
    for (int c = 0; c < song.channels(); ++c)
        for (double v : song.channel(c)) rms += v * v;
    rms = std::sqrt(rms / static_cast<double>(song.channels() * song.frames()));
    std::vector<std::size_t> hits;
    const auto step = static_cast<std::size_t>(everySec * kFs), len = static_cast<std::size_t>(0.12 * kFs);
    for (std::size_t at = step / 2; at + len < song.frames(); at += step) {
        hits.push_back(at);
        double prev = 0.0;
        for (std::size_t i = 0; i < len; ++i) {
            const double u = static_cast<double>(rng() >> 11) * (1.0 / 9007199254740992.0) - 0.5;
            const double v = (u - prev) * std::exp(-static_cast<double>(i) / (0.02 * kFs)) * rms * 1.4; // first difference: bright
            prev = u;
            for (int c = 0; c < song.channels(); ++c) song.channel(c)[at + i] += v;
        }
    }
    return hits;
}

struct Song {
    AudioBuffer clean, hazy;
    AudioBuffer hats; // the hits alone
    std::vector<std::size_t> hits;
};

Song hazySong(unsigned seed, double hazeDb, double seconds = 12.0, bool hats = true) {
    Song s;
    s.clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, seconds, seed);
    const AudioBuffer voice = s.clean;
    if (hats) s.hits = addHats(s.clean, 0.5, seed + 5);
    s.hats = diff(s.clean, voice);
    s.hazy = s.clean;
    lab::addInto(s.hazy, lab::makeHaze(s.clean, hazeDb, seed + 3));
    return s;
}

// Stage 2 alone.
clean::ChainSettings stage2(clean::Preset p, bool hazeFloor = true) {
    auto s = clean::presetSettings(p);
    for (int k = 1; k <= 5; ++k) s.enableStage[k] = (k == 2);
    s.hazeFloor = hazeFloor;
    return s;
}

AudioBuffer run(const AudioBuffer& in, const clean::ChainSettings& st, clean::ChainReport* rep = nullptr) {
    AudioBuffer out;
    auto r = clean::runAutoChain(in, st, out);
    CHECK(r.has_value());
    if (r && rep) *rep = *r;
    return out;
}

// How much closer to the clean song the repair is than the hazy one was, 2-18 kHz (the gate 7 measure).
double repairDb(const Song& s, const AudioBuffer& out) {
    return db(lab::bandEnergy(diff(s.hazy, s.clean), 2000.0, 18000.0) / lab::bandEnergy(diff(out, s.clean), 2000.0, 18000.0));
}

bool same(const AudioBuffer& a, const AudioBuffer& b) {
    if (a.channels() != b.channels() || a.frames() != b.frames()) return false;
    for (int c = 0; c < a.channels(); ++c)
        if (a.channel(c) != b.channel(c)) return false;
    return true;
}
} // namespace

// Haze under a voice with hi-hats: found at its true level, and the song moves towards the clean one.
TEST(haze_floor_is_found_and_turned_down_in_a_song_with_hats) {
    for (unsigned seed : {2026u, 7u})
        for (double level : {-36.0, -30.0, -24.0}) {
            const auto s = hazySong(seed, level);
            for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
                if (p == clean::Preset::DeepClean && seed != 2026u) continue; // the finder is the same; Deep only cuts deeper
                clean::ChainReport rep, old;
                const auto out = run(s.hazy, stage2(p), &rep);
                const auto was = run(s.hazy, stage2(p, false), &old);
                const double got = repairDb(s, out), before = repairDb(s, was);
                const double low = db(lab::bandEnergy(diff(out, s.hazy), 20.0, 1500.0) / lab::bandEnergy(s.hazy, 20.0, 20000.0));
                INFO("seed %u haze %.0f dB %-12s: found %d, %.0f-%.0f Hz, level %.1f dB re song, cut %.1f dB; error 2-18 kHz down %.2f dB (old stage %.2f); change below 1.5 kHz %.1f dB re song",
                     seed, level, clean::presetSettings(p).presetName.c_str(), rep.haze.found ? 1 : 0, rep.haze.loHz, rep.haze.hiHz, rep.haze.levelDb, rep.haze.maxCutDb, got,
                     before, low);
                CHECK(rep.haze.found);
                CHECK(!old.haze.found);
                CHECK(std::fabs(rep.haze.levelDb - level) < 2.5); // the haze fills 3-16 kHz; most of it is in the found band (measured: within 1.9 dB)
                CHECK(rep.haze.loHz < 6000.0);
                CHECK(rep.haze.hiHz > 14000.0);
                CHECK(got > 3.0);
                CHECK(got > before + 2.0);
                CHECK(low < -80.0); // below the haze band: only what the 43 ms frames themselves leak
            }
        }
}

// The hits must keep their level. These hats are weak ones: 20 dB under the voice and only about 10 dB over the
// haze. In the 30 ms after each hit, what the repair took away is laid against the hit itself: the share of the
// hit that went is its loss of level.
TEST(haze_floor_does_not_dull_the_hits) {
    for (unsigned seed : {2026u, 7u}) {
        const auto s = hazySong(seed, -30.0);
        for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
            const auto out = run(s.hazy, stage2(p));
            const auto len = static_cast<std::size_t>(0.03 * kFs);
            double taken = 0.0, hit = 0.0, errOut = 0.0, errIn = 0.0;
            for (int c = 0; c < out.channels(); ++c)
                for (std::size_t at : s.hits)
                    for (std::size_t i = at; i < std::min(out.frames(), at + len); ++i) {
                        const double h = s.hats.channel(c)[i];
                        taken += (s.hazy.channel(c)[i] - out.channel(c)[i]) * h;
                        hit += h * h;
                        const double a = out.channel(c)[i] - s.clean.channel(c)[i], b = s.hazy.channel(c)[i] - s.clean.channel(c)[i];
                        errOut += a * a;
                        errIn += b * b;
                    }
            const double levelDb = 20.0 * std::log10(std::max(1e-6, 1.0 - taken / hit));
            INFO("seed %u %-12s: the hits keep their level within %.2f dB; error inside the hits %+.2f dB re the hazy song", seed, clean::presetSettings(p).presetName.c_str(), levelDb,
                 db(errOut / errIn));
            CHECK(levelDb > -0.25);
            CHECK(errOut < errIn * 1.12); // no more than half a dB further from the clean song inside the hits
        }
    }
}

// No haze, no change: on clean songs no floor is found and stage 2 gives exactly what it gave before this rule.
TEST(haze_floor_leaves_clean_songs_alone) {
    for (unsigned seed : {2026u, 7u}) {
        std::vector<std::pair<std::string, AudioBuffer>> songs;
        for (auto m : {lab::Material::Mix, lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats})
            songs.push_back({lab::toString(m), lab::makeCleanStereo(m, kFs, 12.0, seed)});
        auto withHats = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 12.0, seed);
        addHats(withHats, 0.5, seed + 5);
        songs.push_back({"voice with hats", withHats});
        for (const auto& [name, song] : songs)
            for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
                if (p == clean::Preset::DeepClean && seed != 2026u) continue; // the finder is the same; Deep only cuts deeper
                clean::ChainReport rep;
                const auto out = run(song, stage2(p), &rep);
                const auto old = run(song, stage2(p, false));
                if (rep.haze.found) INFO("seed %u %s %s: a haze floor was FOUND at %.0f-%.0f Hz, %.1f dB re song", seed, name.c_str(), clean::presetSettings(p).presetName.c_str(), rep.haze.loHz, rep.haze.hiHz, rep.haze.levelDb);
                CHECK(!rep.haze.found);
                CHECK(same(out, old));
            }
    }
}

// A floor must always be there and plainly there: noise that stops after a third of the song, and haze 50 dB under
// the song, are left alone. So is a file that is mostly noise (a noise or effects stem): that is the sound itself.
TEST(haze_floor_needs_a_floor_that_stays_and_can_be_heard) {
    for (unsigned seed : {2026u, 7u}) {
        const auto s = hazySong(seed, -30.0);
        // the same haze, but only in the first third of the song
        AudioBuffer part = s.clean;
        const std::size_t stop = part.frames() / 3, fade = static_cast<std::size_t>(0.05 * kFs);
        for (int c = 0; c < part.channels(); ++c)
            for (std::size_t i = 0; i < stop + fade; ++i) {
                const double w = i < stop ? 1.0 : 1.0 - static_cast<double>(i - stop) / static_cast<double>(fade);
                part.channel(c)[i] += w * (s.hazy.channel(c)[i] - s.clean.channel(c)[i]);
            }
        const auto faint = hazySong(seed, -50.0);
        // the haze alone with the song 30 dB under it
        AudioBuffer noise = diff(s.hazy, s.clean);
        lab::addInto(noise, s.clean, std::pow(10.0, -60.0 / 20.0));
        for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
            if (p == clean::Preset::DeepClean && seed != 2026u) continue;
            clean::ChainReport a, b;
            const auto outA = run(part, stage2(p), &a);
            const auto outB = run(faint.hazy, stage2(p), &b);
            INFO("seed %u %-12s: noise for a third of the song: found %d (%.0f-%.0f Hz, level %.1f, open %.0f%%); haze at -50 dB: found %d (level %.1f)", seed,
                 clean::presetSettings(p).presetName.c_str(), a.haze.found ? 1 : 0, a.haze.loHz, a.haze.hiHz, a.haze.levelDb, 100.0 * a.haze.openShare, b.haze.found ? 1 : 0, b.haze.levelDb);
            CHECK(!a.haze.found);
            CHECK(same(outA, run(part, stage2(p, false))));
            CHECK(!b.haze.found);
            CHECK(same(outB, run(faint.hazy, stage2(p, false))));
            clean::ChainReport c;
            const auto outC = run(noise, stage2(p), &c);
            INFO("seed %u %-12s: a file that is mostly noise: found %d", seed, clean::presetSettings(p).presetName.c_str(), c.haze.found ? 1 : 0);
            CHECK(!c.haze.found);
            CHECK(same(outC, run(noise, stage2(p, false))));
        }
    }
}

// The finder itself: the floor it hands back follows the slow breathing of the haze (it is not one fixed level).
TEST(haze_floor_follows_the_breathing) {
    for (unsigned seed : {2026u, 7u}) {
        const auto s = hazySong(seed, -30.0);
        const std::size_t n = 2048;
        std::vector<stft::Spectrogram> X, H;
        const auto haze = diff(s.hazy, s.clean);
        for (int c = 0; c < s.hazy.channels(); ++c) {
            X.push_back(stft::analyze(s.hazy.channel(c), kFs, n, n / 4));
            H.push_back(stft::analyze(haze.channel(c), kFs, n, n / 4));
        }
        clean::Field mag(X[0].frames, X[0].bins, 0.0), hmag(X[0].frames, X[0].bins, 0.0);
        for (std::size_t c = 0; c < X.size(); ++c)
            for (std::size_t i = 0; i < mag.v.size(); ++i) {
                mag.v[i] += std::abs(X[c].X[i]) / static_cast<double>(X.size());
                hmag.v[i] += std::abs(H[c].X[i]) / static_cast<double>(X.size());
            }
        const auto fl = clean::findHazeFloor(mag, kFs, n);
        CHECK(fl.found);
        if (!fl.found) continue;
        // per frame: the floor the finder gives against the haze that is really there (its power over +-12 frames)
        std::vector<float> lam;
        std::vector<double> truth(mag.frames, 0.0), got(mag.frames, 0.0);
        for (std::size_t f = 0; f < mag.frames; ++f) {
            fl.frame(f, lam);
            for (std::size_t k = fl.binLo; k < fl.binHi; ++k) {
                got[f] += static_cast<double>(lam[k]);
                truth[f] += hmag.at(f, k) * hmag.at(f, k);
            }
        }
        double err = 0.0, bias = 0.0, lo = 1e300, hi = 0.0;
        std::size_t cnt = 0;
        for (std::size_t f = 24; f + 24 < mag.frames; ++f) {
            if (got[f] <= 0.0) continue;
            double t = 0.0;
            for (std::size_t j = f - 12; j <= f + 12; ++j) t += truth[j] / 25.0;
            err += std::fabs(db(got[f] / t));
            bias += db(got[f] / t);
            lo = std::min(lo, t);
            hi = std::max(hi, t);
            ++cnt;
        }
        const double share = static_cast<double>(cnt) / static_cast<double>(mag.frames - 48);
        INFO("seed %u: floor known in %.0f%% of the frames, bins %zu-%zu; mean error %.2f dB (mean signed %.2f dB) while the haze itself moves over %.1f dB", seed, 100.0 * share, fl.binLo, fl.binHi,
             err / static_cast<double>(std::max<std::size_t>(1, cnt)), bias / static_cast<double>(std::max<std::size_t>(1, cnt)), db(hi / lo));
        CHECK(share > 0.8);
        CHECK(db(hi / lo) > 3.0);                                             // the haze really breathes
        CHECK(err / static_cast<double>(std::max<std::size_t>(1, cnt)) < 1.0); // and the floor stays with it
    }
}

// Repair list items 4 and 19: the shimmer rule of stage 2 cuts short sparkles. A harmonic of a sung note with vibrato,
// or of a slide, crosses a bin just as fast; 1.3.1 took it for a sparkle and changed clean sung notes by -31 to -41 dB.
// Here clean voices go through stage 2 alone. Real shimmer on the same voice must still come off.
TEST(shimmer_rule_leaves_sung_vibrato_and_slides_alone) {
    struct Voice { const char* what; double f0, cents, rate, slide; };
    const Voice voices[] = {{"light vibrato, A3", 220.0, 15.0, 5.0, 0.0}, {"light fast vibrato, A3", 220.0, 15.0, 7.0, 0.0},
                            {"light vibrato, A4", 440.0, 15.0, 5.0, 0.0}, {"half-semitone vibrato, A4", 440.0, 50.0, 5.0, 0.0},
                            {"slides of 4 semitones, A3", 220.0, 15.0, 5.5, 4.0}, {"slides of 4 semitones, A4", 440.0, 15.0, 5.5, 4.0}};
    auto sing = [](const Voice& v, double seconds) {
        AudioBuffer a(2, static_cast<std::size_t>(seconds * kFs), kFs);
        const double top = 14000.0, pi2 = 6.283185307179586;
        double phase = 0.0;
        for (std::size_t i = 0; i < a.frames(); ++i) {
            const double t = static_cast<double>(i) / kFs, phrase = std::fmod(t, 2.0), q = std::fmod(t, 1.0);
            double st = v.cents / 100.0 * std::sin(pi2 * v.rate * t);
            st += v.slide * (q < 0.2 ? q / 0.2 : q < 0.7 ? 1.0 : (1.0 - q) / 0.3);
            const double f = v.f0 * std::pow(2.0, st / 12.0);
            phase += pi2 * f / kFs;
            if (phrase > 1.6) continue;
            double y = 0.0;
            for (int h = 1; h * v.f0 < top; ++h) // the top harmonic fades instead of switching
                y += std::clamp((top - h * f) / 500.0, 0.0, 1.0) / std::pow(h, 1.2) * std::sin(h * phase + h * h);
            a.channel(0)[i] = a.channel(1)[i] = 0.1 * std::min({1.0, phrase / 0.06, (1.6 - phrase) / 0.08}) * y;
        }
        return a;
    };
    auto s = clean::presetSettings(clean::Preset::GentleClean);
    for (int k = 1; k <= 5; ++k) s.enableStage[static_cast<std::size_t>(k)] = k == 2;
    auto energy = [](const AudioBuffer& a) {
        double e = 0.0;
        for (int c = 0; c < a.channels(); ++c)
            for (double v : a.channel(c)) e += v * v;
        return e;
    };
    for (const auto& v : voices) {
        const auto x = sing(v, 6.0);
        AudioBuffer y;
        (void)clean::runCleanupStages(x, s, y, true, nullptr);
        const double change = db(energy(diff(y, x)) / energy(x));
        INFO("%s: clean voice changed by %.1f dB", v.what, change);
        CHECK(change < -60.0);
    }
    const auto x = sing(voices[0], 8.0);
    for (const auto& [level, floor] : {std::pair{-30.0, 0.25}, std::pair{-24.0, 0.6}}) { // measured 0.37 and 0.83 dB; 1.3.1: 0.27 and 0.89
        const auto sparkle = lab::makeShimmer(x, level, 43);
        auto dirty = x;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < x.frames(); ++i) dirty.channel(c)[i] += sparkle.channel(c)[i];
        AudioBuffer y;
        (void)clean::runCleanupStages(dirty, s, y, true, nullptr);
        const double drop = db(energy(diff(dirty, x)) / energy(diff(y, x)));
        INFO("shimmer at %.0f dB on that voice: error down by %.2f dB", level, drop);
        CHECK(drop > floor);
    }
}
