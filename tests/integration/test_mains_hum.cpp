// Copyright (c) 2026 Steven Reliford / The Hybrid Elite Mafia. All rights reserved.
//
// HEM Hum Null, songs of 10 s and more: mains hum or a bass note on the same pitch (engines/hum/MainsHum.h), through the
// whole engine (detect, then process at 100%).
//
// Two marks, fixed before the first run and never lowered to make a case pass:
//   bass kept   a bass on the mains grid ends within 1.0 dB of its own level, as a part and in the 40-150 Hz band;
//   hum removed real (wandering) hum ends 20 dB or more below where it started.
// Where the engine cannot meet the hum mark it must do nothing and say so ("hum-suspected" / "held-note"); those cases are
// listed as limits below with what was measured, not hidden. Every sound is synthetic and known exactly.
#include "core/lab/DegradationLab.h"
#include "core/numerics/Fft.h"
#include "engines/hum/HumNull.h"
#include "engines/hum/MainsHum.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

using namespace cw;

namespace {
constexpr double kTwoPi = 2.0 * std::numbers::pi;
using Sound = std::vector<double>;

double energyOf(const Sound& v) {
    double s = 0.0;
    for (double x : v) s += x * x;
    return s;
}
double rmsOf(const Sound& v) { return std::sqrt(energyOf(v) / static_cast<double>(std::max<std::size_t>(1, v.size()))); }
double db(double powerRatio) { return 10.0 * std::log10(std::max(powerRatio, 1e-300)); }
Sound sum(Sound a, const Sound& b) {
    for (std::size_t i = 0; i < a.size(); ++i) a[i] += b[i];
    return a;
}
// Energy between lo and hi Hz.
double bandEnergy(const Sound& x, double fs, double lo, double hi) {
    std::size_t n = 1;
    while (n < x.size()) n <<= 1;
    std::vector<std::complex<double>> X(n, 0.0);
    for (std::size_t i = 0; i < x.size(); ++i) X[i] = x[i];
    (void)fft::forward(X);
    double e = 0.0;
    for (auto k = static_cast<std::size_t>(lo * static_cast<double>(n) / fs); k <= static_cast<std::size_t>(hi * static_cast<double>(n) / fs); ++k) e += std::norm(X[k]);
    return e;
}
// Level change of a known part inside the song, dB: the change (out - in) projected onto the part.
double partChangeDb(const Sound& in, const Sound& out, const Sound& part) {
    double num = 0.0;
    for (std::size_t i = 0; i < in.size(); ++i) num += (out[i] - in[i]) * part[i];
    return 20.0 * std::log10(std::max(std::fabs(1.0 + num / std::max(energyOf(part), 1e-300)), 1e-6));
}

// A bass: harmonics 1 to 4 (level / h). `same` = every note restarts at the same phase, as a part locked to the tempo does.
struct Notes {
    double note = 1e9, gap = 0.0, decay = 0.0, from = 0.0, to = 1e9;
    bool same = true;
};
Sound bass(std::size_t n, double fs, double f0, double level, const Notes& b, std::uint64_t seed) {
    Sound y(n, 0.0);
    lab::Rng rng(seed);
    const double end = std::min(b.to, static_cast<double>(n) / fs);
    for (double a = b.from; a < end - 0.1; a += b.note + b.gap) {
        const double z = std::min(a + b.note, end), ph = b.same ? 0.4 : rng.uniform(0.0, kTwoPi);
        for (auto i = static_cast<std::size_t>(a * fs); i < std::min(n, static_cast<std::size_t>(z * fs)); ++i) {
            const double t = static_cast<double>(i) / fs, u = t - a;
            const double env = std::clamp(std::min(u / 0.005, (z - a - u) / 0.01), 0.0, 1.0) * (b.decay > 0.0 ? std::exp(-u / b.decay) : 1.0);
            for (int h = 1; h <= 4; ++h) y[i] += level * env / h * std::sin(kTwoPi * f0 * h * t + ph * h);
        }
    }
    return y;
}

// Mains hum, harmonics 1, 2, 3 and 5. `wander`: the pitch moves as the grid's does, a few slow swings of about 0.01 Hz in
// all (six real power-line recordings sat between 49.965 and 50.034 Hz, 2026-12-23). Without it the hum is exact to the
// sample clock, which only a computer-made hum is.
Sound mainsHum(std::size_t n, double fs, double f0, double level, std::uint64_t seed, bool wander = true) {
    lab::Rng rng(seed);
    const double period[] = {97.0, 41.0, 17.0, 7.0}, dev[] = {0.012, 0.008, 0.004, 0.002};
    const int ks[] = {1, 2, 3, 5};
    const double rel[] = {1.0, 0.5, 0.35, 0.2};
    double p0[4], start[4];
    for (int i = 0; i < 4; ++i) { p0[i] = rng.uniform(0.0, kTwoPi); start[i] = rng.uniform(0.0, kTwoPi); }
    Sound y(n);
    double ph = 0.0;
    for (std::size_t t = 0; t < n; ++t) {
        double df = 0.0;
        for (int i = 0; wander && i < 4; ++i) df += dev[i] * std::sin(kTwoPi * static_cast<double>(t) / (period[i] * fs) + p0[i]);
        ph += kTwoPi * (f0 + df) / fs;
        double v = 0.0;
        for (int i = 0; i < 4; ++i) v += rel[i] * std::sin(ks[i] * ph + start[i]);
        y[t] = level * v;
    }
    return y;
}
// Silence from a to b seconds, 5 ms fades.
void mute(Sound& y, double fs, double a, double b) {
    for (std::size_t i = 0; i < y.size(); ++i) {
        const double t = static_cast<double>(i) / fs;
        y[i] *= std::clamp(std::max((a - t) / 0.005, (t - b) / 0.005), 0.0, 1.0);
    }
}

struct Run {
    Sound out;
    std::size_t hum = 0, held = 0, suspected = 0, other = 0;
};
Run runEngine(const Sound& x, double fs) {
    AudioBuffer in(1, x.size(), fs);
    in.channel(0) = x;
    hum::HumEngine e;
    CHECK(e.configure(fs, 1).has_value());
    const auto det = e.detect(in);
    Run r;
    for (const auto& ev : det.events) {
        if (ev.kind == "hum") ++r.hum;
        else if (ev.kind == "held-note") ++r.held;
        else if (ev.kind == "hum-suspected") ++r.suspected;
        else ++r.other;
    }
    e.setBypassed(false);
    CHECK(e.setParameter("strength", 100.0).has_value());
    AudioBuffer out;
    CHECK(e.process(in, det, out).has_value());
    r.out = out.channel(0);
    return r;
}
// The level the hum's fundamental has for a hum `levelDb` re the music.
double humLevel(const Sound& music, double levelDb) { return rmsOf(music) * std::sqrt(2.0) * std::pow(10.0, levelDb / 20.0); }
} // namespace

TEST(mains_hum_keeps_bass_on_the_mains_grid) {
    // The fault of 2026-12-22: bass notes on 60, 100 and 120 Hz that restart at the same phase, with gaps too short to see,
    // were taken for hum and removed (down to -65 dB). Nothing here is hum, so nothing may change.
    const double fs = 48000.0;
    const std::size_t n = static_cast<std::size_t>(30.0 * fs);
    const Sound music = lab::makeClean(lab::Material::Mix, fs, 30.0, 71);
    struct Style { const char* name; Notes b; };
    const std::vector<Style> styles{
        {"held all song", {}},
        {"held, 1 s rest at both ends", {1e9, 0.0, 0.0, 1.0, 29.0, true}},
        {"8 s notes, 0.2 s gaps", {8.0, 0.2, 0.0, 0.0, 1e9, true}},
        {"3 s notes, 0.05 s gaps", {3.0, 0.05, 0.0, 0.0, 1e9, true}},
        {"2 s notes, 0.1 s gaps", {2.0, 0.1, 0.0, 0.0, 1e9, true}},
        {"1 s notes, 0.05 s gaps", {1.0, 0.05, 0.0, 0.0, 1e9, true}},
        {"one 0.1 s gap", {14.9, 0.1, 0.0, 0.0, 1e9, true}},
        {"808 every 2 s, ringing into the next", {2.0, 0.0, 0.9, 0.0, 1e9, true}},
        {"8 s notes, 0.1 s gaps, each at its own phase", {8.0, 0.1, 0.0, 0.0, 1e9, false}}};
    double worstPart = 0.0, worstBand = 0.0;
    int cases = 0, kept = 0;
    for (double f0 : {60.0, 100.0, 120.0})
        for (double level : {0.1, 0.008})
            for (const auto& s : styles) {
                const Sound part = bass(n, fs, f0, level, s.b, 9), x = sum(music, part);
                const Run r = runEngine(x, fs);
                const double dPart = partChangeDb(x, r.out, part), dBand = 0.5 * db(bandEnergy(r.out, fs, 40.0, 150.0) / bandEnergy(x, fs, 40.0, 150.0));
                const bool ok = std::fabs(dPart) <= 1.0 && std::fabs(dBand) <= 1.0;
                ++cases;
                kept += ok;
                if (!ok || r.hum > 0)
                    INFO("%s at %.0f Hz, level %.3f: bass %+.2f dB, 40-150 Hz %+.2f dB, %zu taken as hum", s.name, f0, level, dPart, dBand, r.hum);
                worstPart = std::fabs(dPart) > std::fabs(worstPart) ? dPart : worstPart;
                worstBand = std::fabs(dBand) > std::fabs(worstBand) ? dBand : worstBand;
                CHECK(std::fabs(dPart) <= 1.0);
                CHECK(std::fabs(dBand) <= 1.0);
                CHECK(r.hum == 0);
            }
    INFO("bass kept within 1 dB: %d of %d (worst: bass %+.3f dB, 40-150 Hz %+.3f dB)", kept, cases, worstPart, worstBand);
    CHECK(kept == cases);
}

TEST(mains_hum_removes_wandering_hum) {
    // Real hum wanders. At -22 dB re the music it must go by 20 dB or more, also when it drops out for a moment, comes in
    // late or stops early. Under the lab mix the music itself hides the 5th harmonic, which caps the whole-hum figure.
    const double fs = 48000.0;
    const std::size_t n = static_cast<std::size_t>(30.0 * fs);
    struct Shape { const char* name; double muteFrom, muteTo; };
    const std::vector<Shape> shapes{{"steady", -1.0, -1.0}, {"one 0.1 s dropout", 12.0, 12.1}, {"one 0.5 s dropout", 12.0, 12.5}, {"comes in at 5 s", -1.0, 5.0}, {"stops at 25 s", 25.0, 31.0}};
    int cases = 0, gone = 0;
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::Mix})
        for (double f0 : {50.0, 60.0}) {
            const Sound music = lab::makeClean(m, fs, 30.0, f0 == 50.0 ? 11 : 12);
            for (const auto& s : shapes) {
                Sound h = mainsHum(n, fs, f0, humLevel(music, -22.0), 5);
                if (s.muteTo > 0.0) mute(h, fs, s.muteFrom, s.muteTo);
                const Sound x = sum(music, h);
                const Run r = runEngine(x, fs);
                Sound left(n);
                for (std::size_t i = 0; i < n; ++i) left[i] = r.out[i] - music[i];
                const double leftDb = db(energyOf(left) / energyOf(h));
                ++cases;
                gone += leftDb <= -20.0;
                INFO("%s + %.0f Hz hum, %s: hum left %.1f dB (%zu harmonics removed, %zu suspected, %zu held-note)", lab::toString(m), f0, s.name, leftDb, r.hum, r.suspected, r.held);
                CHECK(leftDb <= -20.0); // measured 2026-12-23 (Linux): -20.2 to -32.3 dB
            }
        }
    INFO("hum down 20 dB or more: %d of %d", gone, cases);
    CHECK(gone == cases);
}

TEST(mains_hum_other_sample_rates) {
    // The measuring copy is always 2 kHz; 44.1 and 96 kHz take a different resampling path than 48 kHz.
    for (double fs : {44100.0, 96000.0}) {
        const std::size_t n = static_cast<std::size_t>(30.0 * fs);
        const Sound music = lab::makeClean(lab::Material::HarmonicVoice, fs, 30.0, 12);
        const Sound h = mainsHum(n, fs, 60.0, humLevel(music, -22.0), 5);
        const Run r = runEngine(sum(music, h), fs);
        Sound left(n);
        for (std::size_t i = 0; i < n; ++i) left[i] = r.out[i] - music[i];
        const double leftDb = db(energyOf(left) / energyOf(h));
        const Sound part = bass(n, fs, 60.0, 0.1, {3.0, 0.05, 0.0, 0.0, 1e9, true}, 9), x = sum(music, part);
        const Run k = runEngine(x, fs);
        const double dPart = partChangeDb(x, k.out, part);
        INFO("%.0f Hz: hum left %.1f dB (%zu harmonics removed); bass with 0.05 s gaps %+.2f dB (%zu taken as hum)", fs, leftDb, r.hum, dPart, k.hum);
        CHECK(leftDb <= -20.0);
        CHECK(std::fabs(dPart) <= 1.0);
        CHECK(k.hum == 0);
    }
}

TEST(mains_hum_limits_are_reported_and_nothing_is_removed) {
    const double fs = 48000.0;
    const std::size_t n = static_cast<std::size_t>(30.0 * fs);
    const Sound music = lab::makeClean(lab::Material::Mix, fs, 30.0, 71);
    auto changeDb = [&](const Sound& x, const Sound& y) {
        Sound d(n);
        for (std::size_t i = 0; i < n; ++i) d[i] = y[i] - x[i];
        return db(energyOf(d) / energyOf(x));
    };
    { // hum that is exact to the sample clock (computer-made) is the same signal as a held synth bass: left alone
        const Sound x = sum(music, mainsHum(n, fs, 60.0, humLevel(music, -22.0), 5, false));
        const Run r = runEngine(x, fs);
        INFO("exact-clock 60 Hz hum at -22 dB: %zu removed, %zu held-note, %zu suspected; song changed by %.1f dB", r.hum, r.held, r.suspected, changeDb(x, r.out));
        CHECK(r.hum == 0);
        CHECK(r.held + r.suspected > 0);
        CHECK(changeDb(x, r.out) < -60.0);
    }
    { // real hum far under a full mix cannot be told from a quiet bass: reported, left alone
        const Sound x = sum(music, mainsHum(n, fs, 50.0, humLevel(music, -40.0), 5));
        const Run r = runEngine(x, fs);
        INFO("wandering 50 Hz hum at -40 dB under the full mix: %zu removed, %zu held-note, %zu suspected; song changed by %.1f dB", r.hum, r.held, r.suspected, changeDb(x, r.out));
    }
    { // real hum under a bass on the same pitch: the bass stays whole; the hum stays too
        const Sound part = bass(n, fs, 60.0, 0.1, {3.0, 0.05, 0.0, 0.0, 1e9, true}, 9), h = mainsHum(n, fs, 60.0, humLevel(music, -22.0), 5);
        const Sound x = sum(sum(music, part), h);
        const Run r = runEngine(x, fs);
        const double dPart = partChangeDb(x, r.out, part);
        INFO("60 Hz bass (3 s notes, 0.05 s gaps) with real 60 Hz hum under it: bass %+.2f dB, %zu harmonics removed", dPart, r.hum);
        CHECK(std::fabs(dPart) <= 1.0);
    }
    { // music with nothing on the grid: no family at all
        const auto fams = hum::findMainsHum(music, fs);
        for (const auto& f : fams) INFO("clean mix: %.0f Hz family judged %s (%s)", f.nominal, hum::mainsVerdictName(f.verdict), f.why.c_str());
        CHECK(std::none_of(fams.begin(), fams.end(), [](const hum::MainsFamily& f) { return f.verdict == hum::MainsVerdict::Hum; }));
        const Run r = runEngine(music, fs);
        CHECK(r.hum == 0);
        CHECK(changeDb(music, r.out) < -60.0);
    }
}

TEST(mains_hum_removal_follows_the_approved_harmonics) {
    const double fs = 48000.0;
    const std::size_t n = static_cast<std::size_t>(30.0 * fs);
    const Sound music = lab::makeClean(lab::Material::HarmonicVoice, fs, 30.0, 12);
    const Sound x = sum(music, mainsHum(n, fs, 60.0, humLevel(music, -22.0), 5));
    const auto fams = hum::findMainsHum(x, fs);
    CHECK(!fams.empty());
    if (fams.empty()) return;
    const auto& f = fams.front();
    INFO("60 Hz hum: judged %s (%s), fundamental %.4f Hz, drift %.3f rad, noise %.3f rad", hum::mainsVerdictName(f.verdict), f.why.c_str(), f.f0, f.driftRad, f.noiseRad);
    CHECK(f.verdict == hum::MainsVerdict::Hum);
    const auto all = f.removed();
    CHECK(all.size() >= 3);
    const std::vector<int> one{1};
    const Sound whole = hum::renderMainsHum(f, n, fs), first = hum::renderMainsHum(f, n, fs, &one);
    CHECK(energyOf(first) > 0.0);
    CHECK(energyOf(first) < energyOf(whole));
    const double share = energyOf(first) / energyOf(whole); // the fundamental holds 1 / (1 + 0.5^2 + 0.35^2 + 0.2^2) = 0.71 of this hum
    INFO("  harmonics removed: %zu; the fundamental alone is %.2f of the removed energy", all.size(), share);
    CHECK(share > 0.6 && share < 0.8);
}
