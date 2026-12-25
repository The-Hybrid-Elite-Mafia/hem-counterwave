// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Fizz Eraser (repair list item 1): steady harmonics (SteadyHarmonics.h), alone, in the engine and in Continuum.
// The flicker planted here is not the QA harness's: the voice is built harmonic by harmonic and every band's harmonics get
// their gain directly, at a random moment every 5 to 20 ms, so nothing here depends on the harness's filters or its clock.
// Error is measured against the voice that was never damaged. Marks sit below the values measured when the tests were
// written (printed by INFO); they are floors, not targets.
#include "core/continuum/Continuum.h"
#include "engines/defizz/Defizz.h"
#include "engines/defizz/SteadyHarmonics.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

using namespace cw;

namespace {
constexpr double kTau = 2.0 * std::numbers::pi;
using Vec = std::vector<double>;

// The same numbers on every compiler.
struct Rand {
    std::uint64_t s;
    double uniform() { // 0..1
        s += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
    }
    double gauss() {
        double v = -6.0;
        for (int i = 0; i < 12; ++i) v += uniform();
        return v;
    }
};

struct Voice {
    double fs = 48000.0, f0 = 196.0, seconds = 4.0;
    double vibratoCents = 20.0, vibratoHz = 5.2;
    double slideSemitones = 0.0; // up and back once a second
    double breath = 0.0;
    double driftDb = 0.0;        // natural: the level of every harmonic drifts by this much (rms), each on its own
    double tremoloDb = 0.0;      // the whole voice, 7 Hz
    double sweepDb = 0.0;        // a phaser: a dip that runs up and down the top end 6 times a second
    double fizzDb = 0.0;         // the defect
    std::uint64_t seed = 1;
};
Vec sing(const Voice& v) {
    const auto n = static_cast<std::size_t>(v.seconds * v.fs);
    Vec x(n);
    Rand air{v.seed}, drift{v.seed + 100}, flick{v.seed + 200};
    const auto H = static_cast<std::size_t>(16000.0 / v.f0);
    constexpr std::size_t kBands = 6; // a third of an octave each, from 5 kHz
    std::vector<std::size_t> band(H + 1, kBands);
    for (std::size_t h = 1; h <= H; ++h) {
        const double u = 3.0 * std::log2(static_cast<double>(h) * v.f0 / 5000.0);
        if (u >= 0.0) band[h] = std::min(kBands - 1, static_cast<std::size_t>(u));
    }
    Vec am(H + 1, 0.0), want(kBands + 1, 0.0), gain(kBands + 1, 0.0);
    std::vector<std::size_t> next(kBands, 0);
    const double a = std::exp(-kTau * 6.0 / v.fs), g = std::sqrt(1.0 - a * a), ease = 1.0 - std::exp(-1.0 / (0.0005 * v.fs));
    double phase = 0.0, breath = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / v.fs, q = std::fmod(t, 1.0);
        double cents = v.vibratoCents * std::sin(kTau * v.vibratoHz * t);
        cents += 100.0 * v.slideSemitones * (q < 0.2 ? q / 0.2 : q < 0.7 ? 1.0 : (1.0 - q) / 0.3);
        const double f = v.f0 * std::pow(2.0, cents / 1200.0);
        phase += kTau * f / v.fs;
        if (v.fizzDb > 0.0)
            for (std::size_t b = 0; b < kBands; ++b) {
                if (i >= next[b]) {
                    want[b] = v.fizzDb * flick.gauss();
                    next[b] = i + static_cast<std::size_t>((0.005 + 0.015 * flick.uniform()) * v.fs);
                }
                gain[b] += ease * (want[b] - gain[b]);
            }
        double y = 0.0;
        const double c1 = std::cos(phase), s1 = std::sin(phase), centre = 7000.0 * std::pow(2.0, 0.8 * std::sin(kTau * 6.0 * t));
        double c = 1.0, s = 0.0;
        for (std::size_t h = 1; h <= H; ++h) {
            const double r = c * c1 - s * s1;
            s = c * s1 + s * c1;
            c = r;
            double db = gain[band[h]];
            if (v.driftDb > 0.0) db += v.driftDb * (am[h] = a * am[h] + g * drift.gauss());
            if (v.sweepDb > 0.0) {
                const double o = 3.0 * std::log2(static_cast<double>(h) * f / centre);
                db -= v.sweepDb * std::exp(-o * o);
            }
            y += (db != 0.0 ? std::pow(10.0, db / 20.0) : 1.0) * s / std::pow(static_cast<double>(h), 0.9);
        }
        breath = 0.6 * breath + air.gauss();
        const double env = std::min({1.0, t / 0.05, (v.seconds - t) / 0.05});
        x[i] = 0.08 * env * (y + v.breath * breath) * std::pow(10.0, v.tremoloDb * std::sin(kTau * 7.0 * t) / 20.0);
    }
    return x;
}
// Hi-hats: 8 a second, bright noise that dies away in 30 ms.
Vec hats(double fs, double seconds, double level) {
    const auto n = static_cast<std::size_t>(seconds * fs), step = static_cast<std::size_t>(fs / 8.0);
    Vec x(n);
    Rand r{77};
    double z = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double v = r.gauss(), hi = v - z;
        z += 0.6 * (v - z);
        x[i] = level * hi * std::exp(-static_cast<double>(i % step) / (0.03 * fs));
    }
    return x;
}
AudioBuffer stereo(const Vec& l, const Vec& r, double fs) {
    AudioBuffer b(2, l.size(), fs);
    b.channel(0) = l;
    b.channel(1) = r;
    return b;
}
DetectionResult found(const AudioBuffer& x) {
    defizz::DefizzEngine e;
    CHECK(e.configure(x.sampleRate(), x.channels()).has_value());
    return e.detect(x);
}
AudioBuffer repaired(const AudioBuffer& x, const DetectionResult& d, double strength = 100.0) {
    defizz::DefizzEngine e;
    CHECK(e.configure(x.sampleRate(), x.channels()).has_value());
    CHECK(e.setParameter("strength", strength).has_value());
    e.setBypassed(false);
    AudioBuffer y;
    CHECK(e.process(x, d, y).has_value());
    return y;
}
double errorDb(const Vec& a, const Vec& b) {
    double e = 1e-30, p = 1e-30;
    for (std::size_t i = 0; i < a.size(); ++i) {
        e += (a[i] - b[i]) * (a[i] - b[i]);
        p += b[i] * b[i];
    }
    return 10.0 * std::log10(e / p);
}
Vec add(Vec a, const Vec& b) {
    for (std::size_t i = 0; i < a.size(); ++i) a[i] += b[i];
    return a;
}
bool same(const AudioBuffer& a, const AudioBuffer& b) {
    for (int c = 0; c < a.channels(); ++c)
        if (a.channel(c) != b.channel(c)) return false;
    return true;
}
std::size_t notesIn(const DetectionResult& d) {
    std::size_t n = 0;
    for (const auto& e : d.events) n += !e.pitchHz.empty();
    return n;
}
} // namespace

TEST(steady_harmonics_take_the_flicker_out_of_a_held_voice) {
    for (double fs : {44100.0, 48000.0, 96000.0})
        for (double db : {2.0, 4.0, 8.0}) {
            if (fs == 96000.0 && db != 4.0) continue;
            Voice v{.fs = fs, .seconds = 3.0};
            const auto clean = sing(v);
            v.fizzDb = db;
            const auto bad = sing(v);
            const auto x = stereo(bad, bad, fs);
            const auto d = found(x);
            const auto y = repaired(x, d);
            const double before = errorDb(bad, clean), after = errorDb(y.channel(0), clean);
            INFO("%.0f Hz, flicker %.0f dB: %zu notes found, error %.1f -> %.1f dB", fs, db, notesIn(d), before, after);
            CHECK(notesIn(d) == 2);
            CHECK(after < before - 4.0);
            CHECK(y.channel(0) == y.channel(1));
        }
}

TEST(steady_harmonics_leave_a_natural_top_end_alone) {
    const struct { const char* name; Voice v; } natural[] = {
        {"held", {}},
        {"wide vibrato", {.vibratoCents = 80.0, .vibratoHz = 6.5}},
        {"slides", {.slideSemitones = 4.0}},
        {"breathy", {.breath = 0.4}},
        {"every harmonic drifts by 1 dB", {.driftDb = 1.0}},
        {"tremolo", {.tremoloDb = 3.0}},
        {"phaser", {.sweepDb = 8.0}},
        {"low voice", {.f0 = 110.0}},
        {"high voice", {.f0 = 440.0, .breath = 0.1}},
    };
    for (const auto& [name, v] : natural) {
        const auto s = sing(v), h = hats(v.fs, v.seconds, 0.05);
        const auto a = notesIn(found(stereo(s, s, v.fs))), b = notesIn(found(stereo(add(s, h), add(s, h), v.fs)));
        INFO("%s: %zu notes called fizzy alone, %zu with hi-hats", name, a, b);
        CHECK(a == 0);
        CHECK(b == 0);
    }
}

TEST(steady_harmonics_do_not_touch_the_hats_or_the_low_end) {
    Voice v;
    const auto clean = sing(v);
    for (double db : {2.0, 4.0}) {
        v.fizzDb = db;
        const auto bad = sing(v);
        for (double level : {0.0, 0.03, 0.1}) {
            const auto h = hats(v.fs, v.seconds, level), x = add(bad, h);
            const auto notes = warble::findNotes(x, v.fs, {});
            CHECK(notes.size() == 1);
            if (notes.empty()) return;
            const auto change = defizz::steadyChange(x, v.fs, notes[0], {});
            Vec y = x, low(change.size());
            for (std::size_t i = 0; i < change.size(); ++i) y[notes[0].start + i] += change[i];
            // the change under 3.5 kHz: two passes of a fourth-order low-pass, made of four one-pole smoothers each way
            low = change;
            const double k = 1.0 - std::exp(-kTau * 1500.0 / v.fs);
            for (int pass = 0; pass < 6; ++pass) {
                double z = 0.0;
                for (auto& q : low) q = z += k * (q - z);
                z = 0.0;
                for (auto it = low.rbegin(); it != low.rend(); ++it) *it = z += k * (*it - z);
            }
            double lowE = 1e-30, all = 1e-30;
            for (std::size_t i = 0; i < low.size(); ++i) lowE += low[i] * low[i];
            for (double q : x) all += q * q;
            const auto truth = add(clean, h);
            const double before = errorDb(x, truth), after = errorDb(y, truth), under = 10.0 * std::log10(lowE / all);
            INFO("flicker %.0f dB, hats at %.2f: error %.1f -> %.1f dB, change in the low end %.0f dB re song", db, level, before, after, under);
            // loud hats hide the voice's top end: little can be taken out then, but it must never come out worse
            CHECK(after < before - (level == 0.0 ? 4.0 : level < 0.05 ? 1.0 : 0.0));
            CHECK(under < -60.0);
        }
    }
}

TEST(steady_harmonics_engine_contract) {
    Voice v{.seconds = 3.0};
    const auto clean = sing(v);
    v.fizzDb = 4.0;
    const auto bad = sing(v);
    Vec quiet = bad;
    for (auto& q : quiet) q *= 0.7;
    const auto x = stereo(bad, quiet, v.fs);
    const auto d = found(x);
    CHECK(notesIn(d) == 2);
    CHECK(same(repaired(x, d, 0.0), x)); // 0 %: bit for bit the input
    DetectionResult none = d;
    none.events.clear();
    CHECK(same(repaired(x, none), x));
    const auto half = repaired(x, d, 50.0), full = repaired(x, d);
    const double e0 = errorDb(bad, clean), e1 = errorDb(half.channel(0), clean), e2 = errorDb(full.channel(0), clean);
    double side = 0.0;
    for (std::size_t i = 0; i < quiet.size(); ++i) side = std::max(side, std::fabs(full.channel(1)[i] - 0.7 * full.channel(0)[i]));
    INFO("error %.1f dB, half strength %.1f, full %.1f; largest side error %.1e", e0, e1, e2, side);
    CHECK(e1 < e0 - 2.0);
    CHECK(e2 < e1 - 1.0);
    CHECK(side < 1e-6); // the voice keeps its place
}

TEST(steady_harmonics_survive_the_safety_checks) {
    if (const auto* off = continuum::offModule("defizz")) { // nothing to check: the safety checks never see it
        INFO("NOT RUN: %s is off in this version. %s", off->name, off->why);
        return;
    }
    for (double db : {2.0, 4.0, 8.0}) {
        Voice v{.seconds = 6.0};
        const auto clean = sing(v);
        v.fizzDb = db;
        const auto bad = sing(v);
        const auto x = stereo(bad, bad, v.fs);
        const auto alone = repaired(x, found(x));
        continuum::Settings set;
        for (const char* k : continuum::kSlots)
            if (std::string(k) != "defizz") set.skip.insert(k);
        auto p = continuum::analyze(x, set);
        CHECK(p.has_value());
        if (!p) return;
        CHECK(continuum::approve(*p, "defizz").has_value());
        const auto r = continuum::execute(x, *p, set);
        CHECK(r.has_value());
        if (!r) return;
        const double b = errorDb(bad, clean), e = b - errorDb(alone.channel(0), clean), g = b - errorDb(r->restored.channel(0), clean);
        std::string status;
        for (const auto& st : r->stages)
            if (st.id == "defizz") status = st.status;
        INFO("flicker %.0f dB: engine alone %.1f dB better, behind the safety checks %.1f; %s", db, e, g, status.substr(0, 150).c_str());
        CHECK(e > 4.0);
        CHECK(g > 0.7 * e);
        CHECK(r->finalVerdict.pass);
    }
}
