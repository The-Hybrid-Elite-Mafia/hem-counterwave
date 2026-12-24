// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Harmonic Integrity (repair list item 6): the harmonic lock (HarmonicLock.h), alone, in the engine and in Continuum.
// Every signal is made here, so the voice's true pitch line is known. The wobble is read with a lock-in against that
// true line (never with the engine's own meter), so a repair that flattens the vibrato shows up as error too.
// Marks sit below the values measured when the tests were written (printed by INFO); they are floors, not targets.
#include "core/continuum/Continuum.h"
#include "engines/warble/HarmonicLock.h"
#include "engines/warble/Warble.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;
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
    double f0 = 196.0, seconds = 6.0;
    double vibratoCents = 12.0, vibratoHz = 5.2;
    double sharedJitterCents = 0.0; // natural: every harmonic alike
    double warbleCents = 0.0;       // the defect: every harmonic on its own, 20 Hz wide
    double slideSemitones = 0.0;    // up and back once a second
    double breath = 0.0;
    double levelDb = 0.0;           // natural: the level of every harmonic drifts by this much (rms)
    std::uint64_t seed = 1;
};
struct Sung {
    Vec x;
    Vec phase; // true shared phase of the fundamental
};
Sung sing(const Voice& v) {
    const auto n = static_cast<std::size_t>(v.seconds * kFs);
    Sung s{Vec(n), Vec(n)};
    Rand r{v.seed};
    const int H = static_cast<int>(6000.0 / v.f0);
    Vec ph(static_cast<std::size_t>(H) + 1, 0.0), fm(static_cast<std::size_t>(H) + 1, 0.0), am(static_cast<std::size_t>(H) + 1, 0.0);
    const double a = std::exp(-kTau * 20.0 / kFs), g = std::sqrt(1.0 - a * a), start = 1.7 * static_cast<double>(v.seed % 4);
    double jit = 0.0, shared = 0.0, air = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / kFs, q = std::fmod(t, 1.0);
        jit = a * jit + g * r.gauss();
        double cents = v.vibratoCents * std::sin(kTau * v.vibratoHz * t + start) + v.sharedJitterCents * jit;
        cents += 100.0 * v.slideSemitones * (q < 0.2 ? q / 0.2 : q < 0.7 ? 1.0 : (1.0 - q) / 0.3);
        const double w = kTau * v.f0 * std::pow(2.0, cents / 1200.0) / kFs;
        shared += w;
        s.phase[i] = shared;
        double y = 0.0;
        for (int h = 1; h <= H; ++h) {
            const auto k = static_cast<std::size_t>(h);
            if (v.warbleCents > 0.0) fm[k] = a * fm[k] + g * r.gauss();
            ph[k] += static_cast<double>(h) * w * (v.warbleCents > 0.0 ? std::pow(2.0, v.warbleCents * fm[k] / 1200.0) : 1.0);
            if (v.levelDb > 0.0) am[k] = a * am[k] + g * r.gauss();
            y += (v.levelDb > 0.0 ? std::pow(10.0, v.levelDb * am[k] / 20.0) : 1.0) * std::sin(ph[k]) / std::pow(static_cast<double>(h), 0.9);
        }
        air = 0.6 * air + r.gauss();
        s.x[i] = 0.1 * std::min({1.0, t / 0.05, (v.seconds - t) / 0.05}) * (y + v.breath * air);
    }
    return s;
}

Vec add(Vec a, const Vec& b, double g = 1.0) {
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) a[i] += g * b[i];
    return a;
}

// Plucked strings, one note every 1.5 s; the partials of a stiff string are a little sharp (inharmonic).
Vec strings(double seconds, double f0) {
    Vec x(static_cast<std::size_t>(seconds * kFs), 0.0);
    for (double t0 = 0.0; t0 < seconds; t0 += 1.5)
        for (int h = 1; h * f0 < 7000.0; ++h) {
            const double f = f0 * h * std::sqrt(1.0 + 0.0004 * h * h);
            const auto from = static_cast<std::size_t>(t0 * kFs), to = std::min(x.size(), from + static_cast<std::size_t>(1.45 * kFs));
            for (std::size_t i = from; i < to; ++i) {
                const double t = static_cast<double>(i - from) / kFs;
                x[i] += 0.1 / h * std::min({1.0, t / 0.004, (1.45 - t) / 0.03}) * std::exp(-t * 1.2 * (1.0 + 0.15 * h)) * std::sin(kTau * f * t + 0.7 * h);
            }
        }
    return x;
}

// Lock-in: harmonics 2..16 of x are turned to 0 Hz along the TRUE phase; what is left of their turning, in cents (rms
// over time, median over harmonics).
double lockInCents(const Vec& x, const Sung& truth, double f0) {
    const auto hop = static_cast<std::size_t>(0.002 * kFs);
    const auto R = static_cast<std::ptrdiff_t>(kFs / f0);
    Vec out;
    for (int h = 2; h <= 16; ++h) {
        std::vector<std::complex<double>> z;
        for (std::size_t c = static_cast<std::size_t>(0.3 * kFs); c + static_cast<std::size_t>(0.3 * kFs) < x.size(); c += hop) {
            std::complex<double> q = 0.0;
            for (std::ptrdiff_t i = -R; i <= R; ++i) {
                const auto j = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(c) + i);
                q += (0.5 + 0.5 * std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(R))) * x[j] * std::polar(1.0, -h * truth.phase[j]);
            }
            z.push_back(q);
        }
        double e = 0.0;
        for (std::size_t t = 2; t + 2 < z.size(); ++t) {
            const double hz = std::arg(z[t + 2] * std::conj(z[t - 2])) / (kTau * 4.0 * static_cast<double>(hop) / kFs);
            const double cents = 1200.0 * hz / (std::numbers::ln2 * h * f0);
            e += cents * cents;
        }
        out.push_back(std::sqrt(e / static_cast<double>(z.size() - 4)));
    }
    std::nth_element(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(out.size() / 2), out.end());
    return out[out.size() / 2];
}

double energy(const Vec& x) {
    double e = 1e-30;
    for (double v : x) e += v * v;
    return e;
}
double ratioDb(const Vec& a, const Vec& b) { return 10.0 * std::log10(energy(a) / energy(b)); }
Vec minus(Vec a, const Vec& b) { return add(std::move(a), b, -1.0); }
AudioBuffer stereo(const Vec& l, const Vec& r) {
    AudioBuffer b(2, l.size(), kFs);
    b.channel(0) = l;
    b.channel(1) = r;
    return b;
}
AudioBuffer repaired(const AudioBuffer& x, const DetectionResult& det, double strength = 100.0) {
    warble::WarbleEngine e;
    CHECK(e.configure(x.sampleRate(), x.channels()).has_value());
    e.setBypassed(false);
    CHECK(e.setParameter("strength", strength).has_value());
    AudioBuffer y;
    CHECK(e.process(x, det, y).has_value());
    return y;
}
DetectionResult found(const AudioBuffer& x) {
    warble::WarbleEngine e;
    CHECK(e.configure(x.sampleRate(), x.channels()).has_value());
    return e.detect(x);
}
} // namespace

TEST(harmonic_lock_finds_warbled_notes_and_nothing_else) {
    const warble::LockConfig cfg;
    for (double cents : {5.0, 10.0, 20.0}) {
        const auto notes = warble::findNotes(sing({.warbleCents = cents}).x, kFs, cfg);
        double sec = 0.0, worst = 0.0;
        for (const auto& n : notes)
            if (warble::isWarbled(n, cfg)) { sec += static_cast<double>(n.length) / kFs; worst = std::max(worst, n.wobbleCents); }
        INFO("held voice, %.0f cents of warble: %.1f of 6 s found, reads %.1f cents", cents, sec, worst);
        CHECK(sec > 5.0);
    }
    struct Clean { std::string name; Vec x; };
    std::vector<Clean> clean;
    clean.push_back({"held voice", sing({}).x});
    clean.push_back({"wide fast vibrato", sing({.f0 = 330.0, .vibratoCents = 100.0, .vibratoHz = 7.0, .sharedJitterCents = 3.0, .seed = 2}).x});
    clean.push_back({"slides", sing({.f0 = 262.0, .sharedJitterCents = 3.0, .slideSemitones = 4.0, .seed = 3}).x});
    clean.push_back({"breathy voice", sing({.f0 = 220.0, .vibratoCents = 30.0, .sharedJitterCents = 8.0, .breath = 0.25, .seed = 4}).x});
    clean.push_back({"two singers in unison", add(sing({.f0 = 220.0, .vibratoCents = 30.0, .sharedJitterCents = 8.0, .seed = 5}).x,
                                                  sing({.f0 = 220.7, .vibratoCents = 35.0, .vibratoHz = 5.9, .sharedJitterCents = 8.0, .seed = 6}).x, 0.8)});
    clean.push_back({"lead and a quiet double", add(sing({.f0 = 220.0, .vibratoCents = 30.0, .sharedJitterCents = 8.0, .seed = 5}).x,
                                                    sing({.f0 = 220.5, .vibratoCents = 35.0, .vibratoHz = 5.9, .sharedJitterCents = 8.0, .seed = 6}).x, 0.25)});
    clean.push_back({"detuned synth", add(sing({.f0 = 220.0, .vibratoCents = 0.0}).x, sing({.f0 = 221.3, .vibratoCents = 0.0, .seed = 2}).x)});
    clean.push_back({"octave double", add(sing({.f0 = 220.0, .vibratoCents = 30.0, .seed = 5}).x, sing({.f0 = 440.9, .vibratoCents = 30.0, .vibratoHz = 5.6, .seed = 6}).x, 0.7)});
    clean.push_back({"stiff strings", strings(6.0, 220.0)});
    clean.push_back({"voice over strings", add(sing({.sharedJitterCents = 3.0}).x, strings(6.0, 146.8), 0.5)});
    for (const auto& c : clean) {
        const auto notes = warble::findNotes(c.x, kFs, cfg);
        std::size_t flagged = 0;
        for (const auto& n : notes) flagged += warble::isWarbled(n, cfg);
        INFO("clean, %s: %zu notes, %zu called warbled", c.name.c_str(), notes.size(), flagged);
        CHECK(flagged == 0);
    }
}

TEST(harmonic_lock_takes_the_wobble_out_and_keeps_the_vibrato) {
    const warble::LockConfig cfg;
    for (double cents : {5.0, 10.0, 20.0}) {
        const auto s = sing({.warbleCents = cents});
        auto y = s.x;
        for (const auto& n : warble::findNotes(s.x, kFs, cfg)) {
            if (!warble::isWarbled(n, cfg)) continue;
            const auto d = warble::lockChange(s.x, kFs, n, cfg);
            for (std::size_t i = 0; i < d.size(); ++i) y[n.start + i] += d[i];
        }
        // against the true pitch line, vibrato included
        const double before = lockInCents(s.x, s, 196.0), after = lockInCents(y, s, 196.0);
        INFO("%.0f cents of warble: pitch error of the harmonics %.2f -> %.2f cents (%.1f dB less)", cents, before, after, 20.0 * std::log10(before / after));
        CHECK(20.0 * std::log10(before / after) > 5.0);
    }
}

TEST(harmonic_lock_leaves_bass_and_sides_alone) {
    const auto s = sing({.warbleCents = 10.0});
    // bass notes under the voice, and an instrument that is only in the sides
    Vec bass(s.x.size()), side = strings(6.0, 293.7);
    for (std::size_t i = 0; i < bass.size(); ++i) {
        const double t = static_cast<double>(i) / kFs, q = std::fmod(t, 0.5);
        bass[i] = 0.25 * std::min(1.0, q / 0.005) * std::exp(-4.0 * q) * std::sin(kTau * (std::fmod(t, 2.0) < 1.0 ? 82.4 : 98.0) * t);
    }
    const Vec mid = add(s.x, bass);
    const auto x = stereo(add(mid, side, 0.3), add(mid, side, -0.3));
    const auto det = found(x);
    const auto y = repaired(x, det);
    Vec change(mid.size()), sideChange(mid.size()), voice(mid.size());
    for (std::size_t i = 0; i < mid.size(); ++i) {
        const double l = y.channel(0)[i] - x.channel(0)[i], r = y.channel(1)[i] - x.channel(1)[i];
        change[i] = 0.5 * (l + r);
        sideChange[i] = 0.5 * (l - r);
        voice[i] = s.x[i] + change[i];
    }
    // the change at the bass notes: 1/3-second Hann lock-ins at both pitches
    const auto level = [&](const Vec& v, double f) {
        double best = 0.0;
        const auto L = static_cast<std::size_t>(kFs / 3.0);
        for (std::size_t at = 0; at + L <= v.size(); at += L / 2) {
            std::complex<double> q = 0.0;
            for (std::size_t i = 0; i < L; ++i)
                q += (0.5 - 0.5 * std::cos(kTau * static_cast<double>(i) / static_cast<double>(L))) * v[at + i] * std::polar(1.0, -kTau * f * static_cast<double>(at + i) / kFs);
            best = std::max(best, std::norm(q));
        }
        return 10.0 * std::log10(best + 1e-30);
    };
    const double before = lockInCents(s.x, s, 196.0), after = lockInCents(voice, s, 196.0), sides = ratioDb(sideChange, side) + 20.0 * std::log10(1.0 / 0.3);
    const double low = std::max(level(change, 82.4) - level(bass, 82.4), level(change, 98.0) - level(bass, 98.0));
    INFO("10 cents of warble over bass and side strings: voice %.2f -> %.2f cents; change at the bass notes %.1f dB, of the sides %.1f dB (re what is there)",
         before, after, low, sides);
    CHECK(20.0 * std::log10(before / after) > 4.5);
    CHECK(low < -50.0);
    CHECK(sides < -30.0);
}

TEST(harmonic_lock_engine_turns_both_channels_together) {
    const auto s = sing({.warbleCents = 10.0});
    Vec half = s.x;
    for (double& v : half) v *= 0.5;
    const auto x = stereo(s.x, half);
    const auto det = found(x);
    CHECK(det.events.size() == 2);
    if (det.events.size() != 2) return;
    CHECK(det.events[0].channel != det.events[1].channel);
    CHECK(!det.events[0].pitchHz.empty() && det.events[0].pitchHz == det.events[1].pitchHz);
    const auto y = repaired(x, det);
    Vec twice = y.channel(1);
    for (double& v : twice) v *= 2.0;
    const double image = ratioDb(minus(twice, y.channel(0)), y.channel(0)), change = ratioDb(minus(y.channel(0), s.x), s.x);
    INFO("one voice, 6 dB quieter on the right: the repair changes it by %.1f dB, the balance between left and right by %.1f dB", change, image);
    CHECK(change > -20.0);
    CHECK(image < -80.0);
    // half strength: half the turn; strength 0, nothing approved, a clean song: bit for bit
    const double b0 = lockInCents(s.x, s, 196.0), b50 = lockInCents(repaired(x, det, 50.0).channel(0), s, 196.0), b100 = lockInCents(y.channel(0), s, 196.0);
    INFO("strength 0 / 50 / 100%%: %.2f / %.2f / %.2f cents", b0, b50, b100);
    CHECK(b100 < b50 && b50 < b0);
    const auto same = [](const AudioBuffer& a, const AudioBuffer& b) { return a.channel(0) == b.channel(0) && a.channel(1) == b.channel(1); };
    CHECK(same(repaired(x, det, 0.0), x));
    CHECK(same(repaired(x, DetectionResult{}), x));
    DetectionResult left = det;
    left.events.erase(std::remove_if(left.events.begin(), left.events.end(), [](const DetectedEvent& e) { return e.channel != 0; }), left.events.end());
    const auto onlyLeft = repaired(x, left);
    CHECK(onlyLeft.channel(1) == x.channel(1));
    CHECK(onlyLeft.channel(0) != x.channel(0));
    const auto c = sing({}).x;
    const auto clean = stereo(c, c);
    const auto none = found(clean);
    CHECK(none.events.empty());
    CHECK(same(repaired(clean, none), clean));
}

TEST(harmonic_lock_survives_the_safety_checks_at_full_strength) {
    for (double cents : {5.0, 10.0}) {
        const auto s = sing({.warbleCents = cents, .levelDb = 0.5});
        const auto x = stereo(s.x, s.x);
        const auto alone = repaired(x, found(x));
        continuum::Settings set;
        for (const char* k : continuum::kSlots)
            if (std::string(k) != "warble") set.skip.insert(k);
        auto p = continuum::analyze(x, set);
        CHECK(p.has_value());
        if (!p) return;
        CHECK(continuum::approve(*p, "warble").has_value());
        const auto r = continuum::execute(x, *p, set);
        CHECK(r.has_value());
        if (!r) return;
        const double b = lockInCents(s.x, s, 196.0), e = 20.0 * std::log10(b / lockInCents(alone.channel(0), s, 196.0)),
                     g = 20.0 * std::log10(b / lockInCents(r->restored.channel(0), s, 196.0));
        std::string status;
        for (const auto& st : r->stages)
            if (st.id == "warble") status = st.status;
        INFO("%.0f cents: engine alone %.1f dB, behind the safety checks %.1f dB; %s", cents, e, g, status.substr(0, 160).c_str());
        CHECK(e > 5.0);
        CHECK(g > 0.9 * e);
        CHECK(r->finalVerdict.pass);
    }
}
