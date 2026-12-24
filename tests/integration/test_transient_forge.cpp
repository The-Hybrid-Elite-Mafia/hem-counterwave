// TRANSIENT FORGE (cw.transient) ground truth. A clean drum track (kick, snare-like noise hits, hi-hats) is built
// with known hit times and laid under a held harmonic voice. The defect is smear: every drum hit is convolved with a
// known anticausal pre-echo kernel (noise that swells over 25 ms before the hit, as codec pre-echo and diffusion blur
// do), so the clean original is known exactly. Gates sit below the values measured when the engine was built
// (printed by INFO).
#include "core/lab/DegradationLab.h"
#include "core/numerics/Stft.h"
#include "engines/transient/TransientForge.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <random>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;
constexpr double kPi = 3.14159265358979323846;

double db(double r) { return 10.0 * std::log10(std::max(r, 1e-300)); }

std::vector<double> convolve(const std::vector<double>& x, const std::vector<double>& h) {
    std::size_t n = 4;
    while (n < x.size() + h.size()) n *= 2;
    stft::FftPlan plan(n);
    std::vector<std::complex<double>> X(n), H(n);
    for (std::size_t i = 0; i < x.size(); ++i) X[i] = x[i];
    for (std::size_t i = 0; i < h.size(); ++i) H[i] = h[i];
    plan.forward(X);
    plan.forward(H);
    for (std::size_t i = 0; i < n; ++i) X[i] *= H[i];
    plan.inverse(X);
    std::vector<double> y(x.size() + h.size() - 1);
    for (std::size_t i = 0; i < y.size(); ++i) y[i] = X[i].real();
    return y;
}

struct Drums {
    std::vector<double> mono;
    std::vector<std::size_t> hits; // sample of every hit start
};

// 120 BPM: kick on every beat, snare-like noise on 2 and 4, closed hats on eighths. Attacks are instant (< 0.1 ms).
Drums makeDrums(double seconds, std::uint64_t seed) {
    Drums d;
    const std::size_t n = static_cast<std::size_t>(seconds * kFs);
    d.mono.assign(n, 0.0);
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> g(0.0, 1.0);
    const std::size_t eighth = static_cast<std::size_t>(0.25 * kFs);
    for (std::size_t k = 1; (k + 1) * eighth < n; ++k) {
        const std::size_t t0 = k * eighth;
        d.hits.push_back(t0);
        const bool beat = k % 2 == 0, back = k % 4 == 2;
        for (std::size_t i = 0; i < static_cast<std::size_t>(0.2 * kFs) && t0 + i < n; ++i) {
            const double t = static_cast<double>(i) / kFs;
            double v = 0.0;
            if (beat) v += 0.5 * std::sin(2.0 * kPi * (50.0 * t + 70.0 * (1.0 - std::exp(-t / 0.03)) * 0.03)) * std::exp(-t / 0.12);
            if (back) v += 0.25 * g(rng) * std::exp(-t / 0.05);
            v += 0.08 * g(rng) * std::exp(-t / 0.015) * (i % 2 ? 1.0 : -1.0); // hat: bright noise
            d.mono[t0 + i] += v;
        }
    }
    return d;
}

// Anticausal smear: y = x + sum_{m=1..L} a_m x[n + m]; a_m = A exp(-m / tau) noise_m.
std::vector<double> smear(const std::vector<double>& x, double lenMs, double tauMs, double levelDb, std::uint64_t seed) {
    const std::size_t L = static_cast<std::size_t>(lenMs * kFs / 1000.0);
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> g(0.0, 1.0);
    std::vector<double> h(L + 1, 0.0); // h[L - m] holds a_m, h[L] = 1 (the hit itself), so y[n] = conv[n + L]
    double e = 0.0;
    for (std::size_t m = 1; m <= L; ++m) {
        const double a = std::exp(-static_cast<double>(m) / (tauMs * kFs / 1000.0)) * g(rng);
        h[L - m] = a;
        e += a * a;
    }
    const double scale = std::pow(10.0, levelDb / 20.0) / std::sqrt(e);
    for (std::size_t m = 1; m <= L; ++m) h[L - m] *= scale;
    h[L] = 1.0;
    const auto c = convolve(x, h);
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < y.size(); ++i) y[i] = c[i + L];
    return y;
}

AudioBuffer stereoOf(const std::vector<double>& drums, const std::vector<double>& voiceL, const std::vector<double>& voiceR) {
    AudioBuffer b(2, drums.size(), kFs);
    for (std::size_t i = 0; i < drums.size(); ++i) {
        b.channel(0)[i] = 0.45 * drums[i] + (i < voiceL.size() ? voiceL[i] : 0.0);
        b.channel(1)[i] = 0.5 * drums[i] + (i < voiceR.size() ? voiceR[i] : 0.0);
    }
    return b;
}

// Zero-phase 2nd-order Butterworth high-pass at 200 Hz (the kick's low body is a held tone to the percussive split: the
// engine never touches it, so the error is judged above 200 Hz, where pre-echo is heard).
std::vector<double> highpass200(const std::vector<double>& x) {
    const double w = 2.0 * kPi * 200.0 / kFs, alpha = std::sin(w) / (2.0 * std::sqrt(0.5)), cw = std::cos(w), a0 = 1.0 + alpha;
    const double b0 = (1.0 + cw) / 2.0 / a0, b1 = -(1.0 + cw) / a0, b2 = b0, a1 = -2.0 * cw / a0, a2 = (1.0 - alpha) / a0;
    auto pass = [&](std::vector<double> v, bool rev) {
        if (rev) std::reverse(v.begin(), v.end());
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (auto& s : v) {
            const double o = b0 * s + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = s; y2 = y1; y1 = o; s = o;
        }
        if (rev) std::reverse(v.begin(), v.end());
        return v;
    };
    return pass(pass(x, false), true);
}

// Error energy (above 200 Hz) re the clean original inside the 30 ms before every hit (where smear lives) and elsewhere.
struct Err { double pre = 0.0, rest = 0.0; };
Err errorOf(const AudioBuffer& clean, const AudioBuffer& y, const std::vector<std::size_t>& hits) {
    std::vector<unsigned char> pre(clean.frames(), 0);
    const std::size_t w = static_cast<std::size_t>(0.03 * kFs);
    for (auto h : hits)
        for (std::size_t i = h > w ? h - w : 0; i < h; ++i) pre[i] = 1;
    Err e;
    for (int c = 0; c < 2; ++c) {
        std::vector<double> d(clean.frames());
        for (std::size_t i = 0; i < d.size(); ++i) d[i] = y.channel(c)[i] - clean.channel(c)[i];
        d = highpass200(d);
        for (std::size_t i = 0; i < d.size(); ++i) (pre[i] ? e.pre : e.rest) += d[i] * d[i];
    }
    return e;
}

double energy(const AudioBuffer& a) {
    double e = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (double v : a.channel(c)) e += v * v;
    return e;
}

AudioBuffer runEngine(const AudioBuffer& in, double strength, double enhanceDb = 0.0, DetectionResult* det = nullptr,
                      ProcessReport* rep = nullptr) {
    transient::TransientEngine e;
    CHECK(e.configure(in.sampleRate(), in.channels()).has_value());
    CHECK(e.setParameter("strength", strength).has_value());
    CHECK(e.setParameter("enhance_db", enhanceDb).has_value());
    e.setBypassed(false);
    const auto d = e.detect(in);
    AudioBuffer out;
    auto r = e.process(in, d, out);
    CHECK(r.has_value());
    if (det) *det = d;
    if (rep && r) *rep = *r;
    return out;
}

struct Scene {
    AudioBuffer clean, dirty;
    std::vector<std::size_t> hits;
};
Scene makeScene(std::uint64_t seed) {
    Scene s;
    const auto d = makeDrums(8.0, seed);
    const auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 8.0, seed + 7);
    std::vector<double> vl = voice.channel(0), vr = voice.channel(1);
    for (auto& v : vl) v *= 0.5;
    for (auto& v : vr) v *= 0.5;
    s.clean = stereoOf(d.mono, vl, vr);
    s.dirty = stereoOf(smear(d.mono, 25.0, 10.0, -6.0, seed + 99), vl, vr);
    s.hits = d.hits;
    return s;
}
// The same scene with the smear at a chosen level, on every hit or only on every `nth` hit (the hits do not overlap:
// each lasts 0.2 s and they are 0.25 s apart, so a hit can be lifted out, smeared and put back).
Scene makeSceneAt(std::uint64_t seed, double levelDb, std::size_t nth, double voiceGain = 0.5) {
    Scene s;
    const auto d = makeDrums(8.0, seed);
    const auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 8.0, seed + 7);
    std::vector<double> vl = voice.channel(0), vr = voice.channel(1);
    for (auto& v : vl) v *= voiceGain;
    for (auto& v : vr) v *= voiceGain;
    std::vector<double> some(d.mono.size(), 0.0), rest = d.mono;
    const std::size_t len = static_cast<std::size_t>(0.2 * kFs);
    for (std::size_t k = 0; k < d.hits.size(); k += nth)
        for (std::size_t i = d.hits[k]; i < std::min(d.mono.size(), d.hits[k] + len); ++i) {
            some[i] = d.mono[i];
            rest[i] = 0.0;
        }
    const auto smeared = smear(some, 25.0, 10.0, levelDb, seed + 99);
    std::vector<double> dirty(d.mono.size());
    for (std::size_t i = 0; i < dirty.size(); ++i) dirty[i] = rest[i] + smeared[i];
    s.clean = stereoOf(d.mono, vl, vr);
    s.dirty = stereoOf(dirty, vl, vr);
    s.hits = d.hits;
    return s;
}
} // namespace

// Repair list item 12: a LIGHT smear (-12 dB re the hit) was not found at all by v1.3.1, which followed a rise back
// only to 20 dB under its peak and so saw the last few ms of it. Here on a drum stem (no voice over it).
TEST(transient_forge_finds_a_light_smear_on_a_drum_stem) {
    for (std::uint64_t seed : {11u, 23u}) {
        auto s = makeSceneAt(seed, -12.0, 1, 0.0);
        DetectionResult det;
        const auto out = runEngine(s.dirty, 100.0, 0.0, &det);
        const auto before = errorOf(s.clean, s.dirty, s.hits), after = errorOf(s.clean, out, s.hits);
        const double songE = energy(s.clean);
        std::size_t hitsFound = 0;
        for (auto h : s.hits) {
            bool f = false;
            for (const auto& e : det.events)
                if (e.channel == 0 && e.start <= h + static_cast<std::size_t>(0.002 * kFs) && e.start + static_cast<std::size_t>(0.04 * kFs) >= h) f = true;
            hitsFound += f ? 1 : 0;
        }
        INFO("light smear, seed %llu: %zu of %zu smeared hits found; pre-hit error %.1f -> %.1f dB re song (%.2f dB); error elsewhere %.1f -> %.1f dB re song",
             static_cast<unsigned long long>(seed), hitsFound, s.hits.size(), db(before.pre / songE), db(after.pre / songE),
             db(after.pre / before.pre), db(before.rest / songE), db(after.rest / songE));
        // measured: 23 / 23 of 30 found, -3.30 / -4.73 dB on Linux, -3.51 / -4.53 dB with the Windows compiler's random
        // numbers (v1.3.1: 0 of 30 found, 0.00 dB)
        CHECK(hitsFound * 2 >= s.hits.size());                           // at least half of the smeared hits are found
        CHECK(db(after.pre / before.pre) < -0.5);                        // the smear before the hits is reduced
        CHECK(db(after.rest / songE) < db(before.rest / songE) + 0.05);  // nothing else gets worse (the hits keep their first ms)
        CHECK(energy(out) <= energy(s.dirty));                           // nothing is added
    }
}

// Smear is a property of the song. When only a few hits have a slow swell before them (here every 6th hit: the
// swell could as well be a flam, a ghost note or a breath), they are what was played and nothing is touched.
TEST(transient_forge_leaves_a_few_slow_attacks_alone) {
    for (std::uint64_t seed : {11u, 23u}) {
        auto s = makeSceneAt(seed, -6.0, 6);
        DetectionResult det;
        const auto out = runEngine(s.dirty, 100.0, 0.0, &det);
        double change = 0.0;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < out.frames(); ++i) change += (out.channel(c)[i] - s.dirty.channel(c)[i]) * (out.channel(c)[i] - s.dirty.channel(c)[i]);
        INFO("every 6th hit swells in, seed %llu: %.0f onsets, %.0f called smeared, %zu events, change %.1f dB re song",
             static_cast<unsigned long long>(seed), det.diagnostics["onsets"], det.diagnostics["smeared_onsets"], det.events.size(),
             db(change / energy(s.dirty) + 1e-300));
        CHECK(det.events.empty());
        CHECK(change == 0.0);
    }
}

// A voice, no drums: bright noise bursts that swell in (sung S and SH sounds), each with its own swell time, length
// and level, over a held harmonic voice. One by one many of them read like a smeared hit. Together they do not: they
// are all different, and a codec smears every hit alike. v1.3.1 turned them down; the engine must leave them alone.
// Now and then they do happen to swell in alike (seed 5 with the Windows compiler's random numbers, seeds 2 and 47 with
// the Linux ones): there only the rule that a hit must jump out of its smear and die away tells them from drums.
TEST(transient_forge_leaves_sung_consonants_alone) {
    for (std::uint64_t seed : {2u, 5u, 17u, 29u, 47u}) {
        const std::size_t n = static_cast<std::size_t>(10.0 * kFs);
        const auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, seed + 3);
        std::mt19937_64 rng(seed);
        std::uniform_real_distribution<double> u(0.0, 1.0);
        std::normal_distribution<double> g(0.0, 1.0);
        std::vector<double> ess(n, 0.0);
        std::size_t t0 = static_cast<std::size_t>(0.3 * kFs);
        int bursts = 0;
        while (t0 + static_cast<std::size_t>(0.4 * kFs) < n) {
            const double swellMs = 8.0 + 30.0 * u(rng), holdMs = 40.0 + 80.0 * u(rng), level = 0.08 * std::pow(10.0, (12.0 * u(rng) - 6.0) / 20.0);
            const std::size_t a = static_cast<std::size_t>(swellMs * kFs / 1000.0), h = static_cast<std::size_t>(holdMs * kFs / 1000.0);
            const std::size_t r = static_cast<std::size_t>(0.02 * kFs);
            double prev = 0.0;
            for (std::size_t i = 0; i < a + h + r; ++i) {
                // swell: -30 dB up to the plateau, straight in dB; hold; 20 ms release
                const double env = i < a ? std::pow(10.0, -1.5 * (1.0 - static_cast<double>(i) / static_cast<double>(a)))
                                         : (i < a + h ? 1.0 : 1.0 - static_cast<double>(i - a - h) / static_cast<double>(r));
                const double w = g(rng);
                ess[t0 + i] += level * env * (w - prev); // first difference: bright noise
                prev = w;
            }
            ++bursts;
            t0 += a + h + r + static_cast<std::size_t>((0.12 + 0.3 * u(rng)) * kFs);
        }
        AudioBuffer in(2, n, kFs);
        for (std::size_t i = 0; i < n; ++i) {
            in.channel(0)[i] = 0.5 * voice.channel(0)[i] + ess[i];
            in.channel(1)[i] = 0.5 * voice.channel(1)[i] + ess[i];
        }
        // one by one (the song-level rules switched off): how many would read smeared
        auto loose = transient::configForRate(kFs);
        loose.minSongShare = 0.0;
        loose.minSongCount = 0;
        loose.maxPreSpreadDb = 1e9;
        loose.minStandOutDb = -1e9;
        const auto oneByOne = transient::analyzeTransients(in, transient::measureEnvelopes(in, loose), loose);
        std::size_t single = 0;
        for (auto v : oneByOne.smeared) single += v;
        DetectionResult det;
        const auto out = runEngine(in, 100.0, 0.0, &det);
        double change = 0.0;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < n; ++i) change += (out.channel(c)[i] - in.channel(c)[i]) * (out.channel(c)[i] - in.channel(c)[i]);
        INFO("voice with %d swelling S sounds, seed %llu: one by one %zu onsets read smeared; the engine finds %zu, change %.1f dB re song",
             bursts, static_cast<unsigned long long>(seed), single, det.events.size(), db(change / energy(in) + 1e-300));
        CHECK(single >= 6);          // the test bites: without the song-level rules these would be turned down
        CHECK(det.events.empty());
        CHECK(change == 0.0);
    }
}

TEST(transient_forge_reference_rise_is_short) {
    const auto cfg = transient::configForRate(kFs);
    AudioBuffer silence(1, static_cast<std::size_t>(kFs), kFs);
    const auto env = transient::measureEnvelopes(silence, cfg);
    const auto p = transient::analyzeTransients(silence, env, cfg);
    for (std::size_t b = 0; b < transient::kBands; ++b) {
        INFO("band %zu: reference rise of a perfect click %.1f ms", b, p.referenceRiseMs[b]);
        CHECK(p.referenceRiseMs[b] > 0.0 && p.referenceRiseMs[b] < 15.0);
    }
    CHECK(p.list.empty()); // silence has no onsets
}

TEST(transient_forge_bands_add_back_exactly) {
    const auto s = makeScene(3);
    const auto cfg = transient::configForRate(kFs);
    const auto bands = transient::splitBands(s.dirty.channel(0), kFs, cfg);
    double err = 0.0;
    for (std::size_t i = 0; i < s.dirty.frames(); ++i) {
        double v = 0.0;
        for (const auto& b : bands) v += b[i];
        err = std::max(err, std::abs(v - s.dirty.channel(0)[i]));
    }
    INFO("largest band-sum error %.3g", err);
    CHECK(err < 1e-12);
    const auto env = transient::measureEnvelopes(s.dirty, cfg);
    INFO("percussive part %.1f dB re song", env.percussiveDbReSong);
    CHECK(env.percussiveDbReSong > -20.0 && env.percussiveDbReSong < 0.5);
}

TEST(transient_forge_repairs_known_smear) {
    for (std::uint64_t seed : {11u, 23u}) {
        auto s = makeScene(seed);
        DetectionResult det;
        ProcessReport rep;
        const auto out = runEngine(s.dirty, 100.0, 0.0, &det, &rep);
        const auto before = errorOf(s.clean, s.dirty, s.hits), after = errorOf(s.clean, out, s.hits);
        const double songE = energy(s.clean);
        std::size_t hitsFound = 0;
        for (auto h : s.hits) {
            bool f = false;
            for (const auto& e : det.events)
                if (e.channel == 0 && e.start <= h + static_cast<std::size_t>(0.002 * kFs) && e.start + static_cast<std::size_t>(0.04 * kFs) >= h) f = true;
            hitsFound += f ? 1 : 0;
        }
        INFO("seed %llu: %zu of %zu smeared hits found (%.0f smeared onsets in all bands); pre-hit error %.1f -> %.1f dB re song; "
             "error elsewhere %.1f -> %.1f dB re song",
             static_cast<unsigned long long>(seed), hitsFound, s.hits.size(), det.diagnostics["smeared_onsets"],
             db(before.pre / songE), db(after.pre / songE), db(before.rest / songE), db(after.rest / songE));
        // measured when built: 19 / 17 of 30 found, -2.6 / -1.8 dB (the engine stops short of every hit on purpose)
        CHECK(hitsFound * 2 >= s.hits.size());                 // at least half of the smeared hits are found
        CHECK(db(after.pre / before.pre) < -1.2);              // the smear before the hits is reduced
        CHECK(db(after.rest / songE) < db(before.rest / songE) + 0.05); // nothing else gets worse
        CHECK(energy(out) <= energy(s.dirty));                 // nothing is added
    }
}

TEST(transient_forge_leaves_clean_attacks_and_notes_alone) {
    const auto s = makeScene(5);
    DetectionResult det;
    const auto out = runEngine(s.clean, 100.0, 0.0, &det);
    double d = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < s.clean.frames(); ++i) d += std::pow(out.channel(c)[i] - s.clean.channel(c)[i], 2.0);
    INFO("clean drums + voice: %.0f onsets, %.0f called smeared, change %.1f dB re song", det.diagnostics["onsets"],
         det.diagnostics["smeared_onsets"], db(d / energy(s.clean)));
    CHECK(det.diagnostics["onsets"] > 20.0);
    CHECK(db(d / energy(s.clean)) < -40.0);
    for (auto m : {lab::Material::Mix, lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats}) {
        const auto c = lab::makeCleanStereo(m, kFs, 8.0, 2026);
        DetectionResult dm;
        const auto o = runEngine(c, 100.0, 0.0, &dm);
        double ch = 0.0;
        for (int k = 0; k < 2; ++k)
            for (std::size_t i = 0; i < c.frames(); ++i) ch += std::pow(o.channel(k)[i] - c.channel(k)[i], 2.0);
        INFO("clean lab %-15s: %.0f onsets, %.0f called smeared, change %.1f dB re song", lab::toString(m), dm.diagnostics["onsets"],
             dm.diagnostics["smeared_onsets"], db(ch / energy(c)));
        CHECK(db(ch / energy(c)) < -40.0);
    }
}

TEST(transient_forge_keeps_timing_and_hit_bodies) {
    auto s = makeScene(11);
    const auto out = runEngine(s.dirty, 100.0);
    // From each hit onwards (hit to 100 ms after) the output must equal the input: the repair only works before peaks.
    double bodyChange = 0.0, bodyE = 0.0;
    const std::size_t a = static_cast<std::size_t>(0.003 * kFs), w = static_cast<std::size_t>(0.1 * kFs);
    for (auto h : s.hits)
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = h + a; i < std::min(s.dirty.frames(), h + w); ++i) {
                bodyChange += std::pow(out.channel(c)[i] - s.dirty.channel(c)[i], 2.0);
                bodyE += s.dirty.channel(c)[i] * s.dirty.channel(c)[i];
            }
    INFO("hit bodies (3-100 ms after each hit) changed by %.1f dB", db(bodyChange / bodyE));
    CHECK(db(bodyChange / bodyE) < -30.0);
    // The first 3 ms of every hit (its attack) are never made worse.
    double atkBefore = 0.0, atkAfter = 0.0;
    for (auto h : s.hits)
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = h; i < std::min(s.dirty.frames(), h + a); ++i) {
                atkBefore += std::pow(s.dirty.channel(c)[i] - s.clean.channel(c)[i], 2.0);
                atkAfter += std::pow(out.channel(c)[i] - s.clean.channel(c)[i], 2.0);
            }
    INFO("attack error (first 3 ms of each hit) %+.2f dB", db(atkAfter / atkBefore));
    CHECK(db(atkAfter / atkBefore) < 0.2);
    // Peak positions unchanged: the loudest sample within +-10 ms of each hit stays where it was.
    std::size_t moved = 0;
    const std::size_t r = static_cast<std::size_t>(0.01 * kFs);
    for (auto h : s.hits) {
        std::size_t pi = h, po = h;
        double mi = 0.0, mo = 0.0;
        for (std::size_t i = h > r ? h - r : 0; i < std::min(s.dirty.frames(), h + r); ++i) {
            if (std::abs(s.dirty.channel(1)[i]) > mi) { mi = std::abs(s.dirty.channel(1)[i]); pi = i; }
            if (std::abs(out.channel(1)[i]) > mo) { mo = std::abs(out.channel(1)[i]); po = i; }
        }
        moved += pi != po ? 1 : 0;
    }
    INFO("hit peaks that moved: %zu of %zu", moved, s.hits.size());
    CHECK(moved * 20 <= s.hits.size());
}

TEST(transient_forge_enhancement_is_separate_and_peak_safe) {
    const auto s = makeScene(17);
    ProcessReport rep;
    const auto out = runEngine(s.clean, 0.0, 3.0, nullptr, &rep);
    double inPeak = 0.0, outPeak = 0.0, lifted = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < s.clean.frames(); ++i) {
            inPeak = std::max(inPeak, std::abs(s.clean.channel(c)[i]));
            outPeak = std::max(outPeak, std::abs(out.channel(c)[i]));
            lifted += std::pow(out.channel(c)[i] - s.clean.channel(c)[i], 2.0);
        }
    bool labelled = false;
    for (const auto& n : rep.notes) labelled |= n.rfind("ENHANCEMENT", 0) == 0;
    INFO("enhance 3 dB: change %.1f dB re song, peak %.4f -> %.4f", db(lifted / energy(s.clean)), inPeak, outPeak);
    CHECK(labelled);
    CHECK(lifted > 0.0);
    CHECK(outPeak <= inPeak * (1.0 + 1e-9));
    CHECK(rep.eventsRepaired == 0); // enhancement repairs nothing
}

TEST(transient_forge_engine_contract) {
    const auto s = makeScene(29);
    transient::TransientEngine e;
    CHECK(e.bypassed());
    CHECK(e.configure(kFs, 2).has_value());
    CHECK(!e.configure(1000.0, 2).has_value());
    CHECK(!e.setParameter("strength", 120.0).has_value());
    CHECK(!e.setParameter("enhance_db", 9.0).has_value());
    CHECK(!e.setParameter("nonsense", 1.0).has_value());
    AudioBuffer out;
    const auto d = e.detect(s.dirty);
    auto r = e.process(s.dirty, d, out); // bypassed by default
    CHECK(r.has_value() && out.channel(0) == s.dirty.channel(0) && out.channel(1) == s.dirty.channel(1));
    e.setBypassed(false);
    r = e.process(s.dirty, d, out); // strength 0 = neutral
    CHECK(r.has_value() && out.channel(0) == s.dirty.channel(0) && out.channel(1) == s.dirty.channel(1));
    CHECK(e.setParameter("strength", 100.0).has_value());
    r = e.process(s.dirty, DetectionResult{}, out); // nothing approved = nothing changed
    CHECK(r.has_value() && out.channel(0) == s.dirty.channel(0));
    const auto state = e.serialize();
    transient::TransientEngine e2;
    CHECK(e2.deserialize(state).has_value());
    CHECK(e2.parameter("strength").value_or(0.0) == 100.0);
    CHECK(e.capabilities().id == "cw.transient" && !e.capabilities().realtimeCapable && !e.capabilities().generative);
}
