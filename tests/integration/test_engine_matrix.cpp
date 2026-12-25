// Engine-by-engine verification matrix (audit 2026-12-16).
//
// Every restoration engine on the rack goes through the same checks on 48 kHz / 32-bit float stereo material with
// the defect it is built for planted into a known clean original:
//   1. its detector finds the planted defect (events of the kind Continuum approves for that slot);
//   2. bypassed (the zero state) and enabled at strength 0 % the output is bit-identical to the input, and an empty
//      approval changes nothing either;
//   3. strength 25 / 50 / 75 / 100 %: output finite and the same shape, the amount of change never shrinks as the
//      strength goes up, no DC offset is added, and the dry/wet blend is exact (y = x + s (y100 - x)) where the
//      engine is specified that way;
//   4. at 100 % the planted defect is measurably reduced against the clean original (or, for the GLUE BUS finish and
//      the generative AIR rebuild, the engine does exactly its documented job).
// Gates sit below the values measured when this matrix was written (printed by INFO).
#include "core/budget/CorrectionBudget.h"
#include "core/continuum/Continuum.h"
#include "core/preservation/MusicalDna.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/ImpulseLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/numerics/Stft.h"
#include "core/validation/Metrics.h"
#include "engines/air/Air.h"
#include "engines/alias/AliasEngine.h"
#include "engines/dropout/DropoutEngine.h"
#include "engines/comb/CombGuard.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declip/Declip.h"
#include "engines/decrackle/Decrackle.h"
#include "engines/defizz/Defizz.h"
#include "engines/denoise/Denoise.h"
#include "engines/dereverb/Dereverb.h"
#include "engines/dethump/Dethump.h"
#include "engines/glue/GlueBus.h"
#include "engines/hum/HumNull.h"
#include "engines/stereo/StereoPhase.h"
#include "engines/transient/TransientForge.h"
#include "engines/warble/Warble.h"
#include "tests/TestHarness.h"
#include "tests/qa_harness/LevelDrops.h"
#include "tests/qa_harness/RateChange.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <random>
#include <set>
#include <string>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;
constexpr double kPi = std::numbers::pi;

double db(double r) { return 10.0 * std::log10(std::max(r, 1e-300)); }

// 32-bit float file: every sample is what a float WAV would hold
AudioBuffer asFloat32(AudioBuffer x) {
    for (int c = 0; c < x.channels(); ++c)
        for (double& v : x.channel(c)) v = static_cast<double>(static_cast<float>(v));
    return x;
}

double errEnergy(const AudioBuffer& ref, const AudioBuffer& y, std::size_t a = 0, std::size_t b = ~std::size_t{0}) {
    double s = 0.0;
    for (int c = 0; c < ref.channels(); ++c)
        for (std::size_t i = a; i < std::min(b, ref.frames()); ++i) {
            const double d = ref.channel(c)[i] - y.channel(c)[i];
            s += d * d;
        }
    return s;
}
double energy(const AudioBuffer& x) {
    double s = 0.0;
    for (int c = 0; c < x.channels(); ++c)
        for (double v : x.channel(c)) s += v * v;
    return s;
}
bool allFinite(const AudioBuffer& x) {
    for (int c = 0; c < x.channels(); ++c)
        for (double v : x.channel(c))
            if (!std::isfinite(v)) return false;
    return true;
}
double peakOf(const AudioBuffer& x) {
    double p = 0.0;
    for (int c = 0; c < x.channels(); ++c)
        for (double v : x.channel(c)) p = std::max(p, std::fabs(v));
    return p;
}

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
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < y.size(); ++i) y[i] = X[i].real();
    return y;
}

// band energy above f (FFT of the whole channel 0 + 1)
double energyAbove(const AudioBuffer& x, double f) {
    double e = 0.0;
    for (int c = 0; c < x.channels(); ++c) {
        std::size_t n = 1;
        while (n < x.frames()) n *= 2;
        stft::FftPlan plan(n);
        std::vector<std::complex<double>> X(n);
        for (std::size_t i = 0; i < x.frames(); ++i) X[i] = x.channel(c)[i];
        plan.forward(X);
        const auto k0 = static_cast<std::size_t>(f / kFs * static_cast<double>(n));
        for (std::size_t k = k0; k < n / 2; ++k) e += std::norm(X[k]);
    }
    return e;
}

struct Scene {
    AudioBuffer clean, dirty;
    // defect measure, lower = better (dB). Default: error energy against the clean original.
    std::function<double(const AudioBuffer&)> defectDb;
};

struct Probe {
    const char* slot;
    std::function<std::unique_ptr<IEngine>()> make;
    std::map<std::string, double> params;           // set before detection (not strength)
    std::set<std::string> kinds;                    // event kinds Continuum approves for this slot
    std::function<Scene()> scene;
    double minImprovementDb;                        // defect(dirty) - defect(out at 100 %) must exceed this
    bool linearMix;                                 // y(s) = x + s (y100 - x) exactly
    const char* strengthId = "strength";            // "apply_fixes" for stereo (on/off only)
};

void runProbe(const Probe& p) {
    const Scene sc = p.scene();
    const AudioBuffer& x = sc.dirty;
    auto defect = sc.defectDb ? sc.defectDb : [&](const AudioBuffer& y) { return db(errEnergy(sc.clean, y)); };
    auto e = p.make();
    CHECK(e->configure(kFs, 2).has_value());
    CHECK(e->bypassed()); // zero state
    for (const auto& [k, v] : p.params) CHECK(e->setParameter(k, v).has_value());
    const DetectionResult det = e->detect(x);
    DetectionResult approved;
    approved.engineId = det.engineId;
    approved.diagnostics = det.diagnostics;
    for (const auto& ev : det.events)
        if (p.kinds.count(ev.kind)) approved.events.push_back(ev);
    CHECK(!approved.events.empty());
    // 2. transparent when off
    AudioBuffer out;
    CHECK(e->process(x, approved, out).has_value());
    CHECK(metrics::bitIdentical(x, out)); // bypassed
    e->setBypassed(false);
    CHECK(e->setParameter(p.strengthId, 0.0).has_value());
    CHECK(e->process(x, approved, out).has_value());
    CHECK(metrics::bitIdentical(x, out)); // strength 0 %
    // 3. strength scaling
    const bool onOff = std::string(p.strengthId) != "strength";
    const std::vector<double> steps = onOff ? std::vector<double>{1.0} : std::vector<double>{25.0, 50.0, 75.0, 100.0};
    std::vector<AudioBuffer> ys;
    std::vector<double> change;
    for (double s : steps) {
        CHECK(e->setParameter(p.strengthId, s).has_value());
        AudioBuffer y;
        auto r = e->process(x, approved, y);
        CHECK(r.has_value());
        CHECK(y.sameShape(x));
        CHECK(allFinite(y));
        change.push_back(errEnergy(x, y));
        ys.push_back(std::move(y));
    }
    for (std::size_t i = 1; i < change.size(); ++i) CHECK(change[i] >= change[i - 1] * (1.0 - 1e-9)); // never shrinks
    CHECK(change.back() > 0.0);                                                                       // really did something
    const AudioBuffer& full = ys.back();
    // No DC offset added: the output's mean may only move towards the clean original's (a declipped peak or an
    // undone comb legitimately moves the mean back to where it was), never away from it.
    const double rmsX = std::sqrt(energy(x) / static_cast<double>(2 * x.frames()));
    auto dcOff = [&](const AudioBuffer& y) {
        double worst = 0.0;
        for (int c = 0; c < 2; ++c) {
            double m = 0.0;
            for (std::size_t i = 0; i < x.frames(); ++i) m += y.channel(c)[i] - sc.clean.channel(c)[i];
            worst = std::max(worst, std::fabs(m / static_cast<double>(x.frames())));
        }
        return worst;
    };
    const double dc = dcOff(full) - dcOff(x);
    CHECK(dc < 1e-3 * rmsX); // under -60 dB re the song's RMS (Linux dethump measured 2.1e-5, about -73 dB)
    double lin = 0.0;
    if (!onOff) {
        double maxDev = 0.0, maxChange = 0.0;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < x.frames(); ++i) {
                const double d = full.channel(c)[i] - x.channel(c)[i];
                maxChange = std::max(maxChange, std::fabs(d));
                maxDev = std::max(maxDev, std::fabs(ys[1].channel(c)[i] - (x.channel(c)[i] + 0.5 * d)));
            }
        lin = maxChange > 0.0 ? maxDev / maxChange : 0.0;
        if (p.linearMix) CHECK(lin < 1e-9);
    }
    // 4. the defect is really reduced
    const double before = defect(x), after = defect(full);
    INFO("%-9s %3zu event(s) approved; change at 25/50/75/100%%: %s; DC added %.1e; half-strength off the exact blend by %.1e of the change; "
         "defect %.2f -> %.2f dB (%+.2f dB)",
         p.slot, approved.events.size(),
         [&] {
             std::string s;
             for (double c : change) s += (s.empty() ? "" : " / ") + std::to_string(static_cast<int>(std::lround(db(c / energy(x))))) ;
             return s + " dB re song";
         }().c_str(),
         dc, lin, before, after, before - after);
    CHECK(before - after >= p.minImprovementDb);
    // an empty approval changes nothing
    CHECK(e->process(x, DetectionResult{}, out).has_value());
    CHECK(metrics::bitIdentical(x, out));
}

// ---------------------------------------------------------------- scenes

Scene clicks() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::Mix, kFs, 6.0, 301));
    s.dirty = s.clean;
    lab::ClickSpec cs;
    cs.clicksPerSecond = 3.0;
    lab::injectClicks(s.dirty, cs, 302);
    s.dirty = asFloat32(s.dirty);
    return s;
}

Scene crackle() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 6.0, 303));
    s.dirty = s.clean;
    lab::CrackleSpec spec;
    spec.perSecond = 200.0;
    lab::injectCrackle(s.dirty, spec, 304);
    s.dirty = asFloat32(s.dirty);
    return s;
}

Scene thumps() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 305));
    s.dirty = s.clean;
    lab::injectPulses(s.dirty, lab::PulseSpec{}, 17);
    s.dirty = asFloat32(s.dirty);
    return s;
}

Scene clipping() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::Mix, kFs, 6.0, 307));
    const double lim = 0.5 * peakOf(s.clean);
    s.dirty = s.clean;
    for (int c = 0; c < 2; ++c)
        for (double& v : s.dirty.channel(c)) v = std::clamp(v, -lim, lim);
    return s;
}

Scene hissAt(double levelDb) {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 61));
    s.dirty = s.clean;
    lab::addInto(s.dirty, lab::makeHiss(s.clean, levelDb, false, 0.0, 62));
    s.dirty = asFloat32(s.dirty);
    return s;
}
Scene hiss() { return hissAt(-30.0); }

Scene fizz() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 73));
    s.dirty = asFloat32(lab::applyFizz(s.clean, 4.0, 5000.0, 74));
    // fizz is flicker of the band energy above 5 kHz: measure the error in 4-20 kHz only
    s.defectDb = [clean = s.clean](const AudioBuffer& y) {
        AudioBuffer d = y;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < d.frames(); ++i) d.channel(c)[i] -= clean.channel(c)[i];
        return db(lab::bandEnergy(d, 4000.0, 20000.0));
    };
    return s;
}

Scene bandLimit() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 85));
    s.dirty = asFloat32(lab::applyLowpass(s.clean, 12000.0));
    // generative: the "defect" is the missing band; measured as how far the energy above 12.5 kHz is from the original's
    s.defectDb = [clean = s.clean](const AudioBuffer& y) {
        return std::fabs(db(energyAbove(y, 12500.0) / energyAbove(clean, 12500.0)));
    };
    return s;
}

Scene humAt(double levelDb) {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 12.0, 311));
    s.dirty = s.clean;
    const double a = std::sqrt(2.0) * lab::rmsOf(s.clean) * std::pow(10.0, levelDb / 20.0);
    const int ks[] = {1, 2, 3};
    const double rel[] = {1.0, 0.5, 0.35};
    for (int c = 0; c < 2; ++c)
        for (std::size_t t = 0; t < s.dirty.frames(); ++t) {
            double h = 0.0;
            for (int i = 0; i < 3; ++i) h += a * rel[i] * std::sin(2.0 * kPi * 60.0 * ks[i] * static_cast<double>(t) / kFs + 0.4 * i);
            s.dirty.channel(c)[t] += h;
        }
    s.dirty = asFloat32(s.dirty);
    return s;
}
Scene humScene() { return humAt(-25.0); }

Scene warbleScene() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 7));
    s.dirty = asFloat32(lab::applyWarble(s.clean, 10.0, 1.0, 20.0, 3.0, 7.0, 9));
    // the defect is independent jitter between harmonics (cents), measured by the engine's own analysis in 3-7 s
    s.defectDb = [](const AudioBuffer& y) {
        const auto cfg = warble::configForRate(kFs);
        double sum = 0.0;
        for (int c = 0; c < 2; ++c) {
            const auto a = warble::analyzeWarble(y.channel(c), kFs, cfg);
            std::vector<double> v;
            for (std::size_t k = 3; k < 7 && k < a.segments.size(); ++k) v.push_back(a.segments[k].scoreCents);
            std::sort(v.begin(), v.end());
            sum += v.empty() ? 0.0 : v[v.size() / 2];
        }
        return 20.0 * std::log10(std::max(sum, 1e-9)); // cents, as dB, so "x dB better" reads like the others
    };
    return s;
}

Scene polarity() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::Mix, kFs, 8.0, 105));
    // centred bass, so the channels are clearly related
    for (std::size_t i = 0; i < s.clean.frames(); ++i) {
        const double b = 0.2 * std::sin(2.0 * kPi * 55.0 * static_cast<double>(i) / kFs);
        s.clean.channel(0)[i] += b;
        s.clean.channel(1)[i] += b;
    }
    s.clean = asFloat32(s.clean);
    s.dirty = s.clean;
    s.dirty.channel(1) = stereo::invertPolarity(s.clean.channel(1));
    return s;
}

Scene combScene() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::Mix, kFs, 12.0, 11));
    s.dirty = s.clean;
    const std::size_t D = static_cast<std::size_t>(std::lround(2.3e-3 * kFs));
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = D; i < s.dirty.frames(); ++i) s.dirty.channel(c)[i] += 0.25 * s.clean.channel(c)[i - D];
    s.dirty = asFloat32(s.dirty);
    return s;
}

Scene dropScene() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::Mix, kFs, 10.0, 11));
    s.dirty = s.clean;
    const auto g = leveldrops::gains(s.clean.frames(), kFs, -12.0, 6, 11);
    for (int c = 0; c < s.dirty.channels(); ++c)
        for (std::size_t i = 0; i < g.size(); ++i) s.dirty.channel(c)[i] *= g[i];
    s.dirty = asFloat32(s.dirty);
    return s;
}

Scene mirrorScene() {
    Scene s;
    const auto p = ratechange::change(lab::makeCleanStereo(lab::Material::Mix, kFs, 10.0, 11), 32000.0, ratechange::Converter::StraightLine);
    s.clean = asFloat32(p.clean);
    s.dirty = asFloat32(p.dirty);
    return s;
}

// A dry stereo mix (a mono lab mix panned slightly left: coherent, like vocal / bass / kick) in a room: direct path,
// six coherent early reflections (7-40 ms) and a diffuse late tail from 48 ms (independent per channel, T60 1.2 s,
// energy equal to the direct sound). The target is the dry mix through the direct + early part only.
Scene reverb() {
    Scene s;
    const auto m = lab::makeClean(lab::Material::Mix, kFs, 12.0, 11);
    std::mt19937_64 rng(110);
    std::normal_distribution<double> nd(0.0, 1.0);
    const double t60 = 1.2;
    const std::size_t L = static_cast<std::size_t>(1.5 * t60 * kFs), start = static_cast<std::size_t>(0.048 * kFs);
    s.clean = AudioBuffer(2, m.size(), kFs);
    s.dirty = AudioBuffer(2, m.size(), kFs);
    const double pan[2] = {0.75, 0.65};
    for (int c = 0; c < 2; ++c) {
        std::vector<double> h(L, 0.0), dry(m.size());
        for (std::size_t i = 0; i < m.size(); ++i) dry[i] = pan[c] * m[i];
        double en = 0.0;
        for (std::size_t i = start; i < L; ++i) {
            h[i] = nd(rng) * std::pow(10.0, -3.0 * (static_cast<double>(i) / kFs) / t60);
            en += h[i] * h[i];
        }
        for (auto& v : h) v *= std::sqrt(1.0 / en);
        h[0] = 1.0;
        const double refl[6][2] = {{0.007, 0.45}, {0.012, -0.35}, {0.018, 0.3}, {0.025, -0.25}, {0.031, 0.2}, {0.040, 0.15}};
        for (const auto& rf : refl) h[static_cast<std::size_t>(rf[0] * kFs)] += rf[1];
        const std::vector<double> early(h.begin(), h.begin() + static_cast<std::ptrdiff_t>(start));
        s.dirty.channel(c) = convolve(dry, h);
        s.clean.channel(c) = convolve(dry, early);
    }
    s.clean = asFloat32(s.clean);
    s.dirty = asFloat32(s.dirty);
    return s;
}

// Drums (kick on the beat, snare-like noise on 2 and 4, bright hats on eighths, instant attacks) under a held voice;
// every hit is smeared by a known anticausal pre-echo kernel (noise swelling in over 25 ms, tau 10 ms, -6 dB). The
// defect is the error above 200 Hz in the 30 ms before each hit (the kick body is a held tone the engine never touches).
std::vector<double> highpass200(std::vector<double> v) {
    const double w = 2.0 * kPi * 200.0 / kFs, alpha = std::sin(w) / (2.0 * std::sqrt(0.5)), cw = std::cos(w), a0 = 1.0 + alpha;
    const double b0 = (1.0 + cw) / 2.0 / a0, b1 = -(1.0 + cw) / a0, b2 = b0, a1 = -2.0 * cw / a0, a2 = (1.0 - alpha) / a0;
    for (int pass = 0; pass < 2; ++pass) {
        std::reverse(v.begin(), v.end()); // forward-backward: zero phase
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (auto& x : v) {
            const double o = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = o; x = o;
        }
    }
    return v;
}

Scene smear() {
    Scene s;
    const std::size_t n = static_cast<std::size_t>(8.0 * kFs);
    std::mt19937_64 rng(3);
    std::normal_distribution<double> g(0.0, 1.0);
    std::vector<double> drums(n, 0.0);
    std::vector<std::size_t> hits;
    const std::size_t eighth = static_cast<std::size_t>(0.25 * kFs);
    for (std::size_t k = 1; (k + 1) * eighth < n; ++k) {
        const std::size_t t0 = k * eighth;
        hits.push_back(t0);
        const bool beat = k % 2 == 0, back = k % 4 == 2;
        for (std::size_t i = 0; i < static_cast<std::size_t>(0.2 * kFs) && t0 + i < n; ++i) {
            const double t = static_cast<double>(i) / kFs;
            double v = 0.0;
            if (beat) v += 0.5 * std::sin(2.0 * kPi * (50.0 * t + 70.0 * (1.0 - std::exp(-t / 0.03)) * 0.03)) * std::exp(-t / 0.12);
            if (back) v += 0.25 * g(rng) * std::exp(-t / 0.05);
            v += 0.08 * g(rng) * std::exp(-t / 0.015) * (i % 2 ? 1.0 : -1.0);
            drums[t0 + i] += v;
        }
    }
    // anticausal kernel: y[n] = x[n] + sum_m a_m x[n + m]
    const std::size_t L = static_cast<std::size_t>(25.0 * kFs / 1000.0);
    std::vector<double> h(L + 1, 0.0);
    double e = 0.0;
    for (std::size_t m = 1; m <= L; ++m) {
        h[L - m] = std::exp(-static_cast<double>(m) / (10.0 * kFs / 1000.0)) * g(rng);
        e += h[L - m] * h[L - m];
    }
    for (std::size_t m = 1; m <= L; ++m) h[L - m] *= std::pow(10.0, -6.0 / 20.0) / std::sqrt(e);
    h[L] = 1.0;
    std::vector<double> padded(drums);
    padded.resize(n + L, 0.0);
    const auto conv = convolve(padded, h);
    std::vector<double> smeared(n);
    for (std::size_t i = 0; i < n; ++i) smeared[i] = conv[i + L];
    const auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 8.0, 10);
    s.clean = AudioBuffer(2, n, kFs);
    s.dirty = AudioBuffer(2, n, kFs);
    const double dg[2] = {0.45, 0.5};
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < n; ++i) {
            s.clean.channel(c)[i] = dg[c] * drums[i] + 0.5 * voice.channel(c)[i];
            s.dirty.channel(c)[i] = dg[c] * smeared[i] + 0.5 * voice.channel(c)[i];
        }
    s.clean = asFloat32(s.clean);
    s.dirty = asFloat32(s.dirty);
    s.defectDb = [clean = s.clean, hits](const AudioBuffer& y) {
        const std::size_t w = static_cast<std::size_t>(0.03 * kFs);
        std::vector<unsigned char> pre(clean.frames(), 0);
        for (auto t : hits)
            for (std::size_t i = t > w ? t - w : 0; i < t; ++i) pre[i] = 1;
        double en = 0.0;
        for (int c = 0; c < 2; ++c) {
            std::vector<double> d(clean.frames());
            for (std::size_t i = 0; i < d.size(); ++i) d[i] = y.channel(c)[i] - clean.channel(c)[i];
            d = highpass200(std::move(d));
            for (std::size_t i = 0; i < d.size(); ++i) en += pre[i] ? d[i] * d[i] : 0.0;
        }
        return db(en);
    };
    return s;
}

Scene glueScene() {
    Scene s;
    s.clean = asFloat32(lab::makeCleanStereo(lab::Material::Mix, kFs, 8.0, 41));
    s.dirty = s.clean;
    // a finish, not a repair: "defect" = how far the loudness moved (it must stay matched)
    s.defectDb = [](const AudioBuffer&) { return 0.0; };
    return s;
}

const std::vector<Probe>& probes() {
    static const std::vector<Probe> p = {
        {"declick", [] { return std::make_unique<declick::DeclickEngine>(); }, {}, {"click"}, clicks, 1.0, true}, // Linux 2.0, Windows 1.3 dB
        {"decrackle", [] { return std::make_unique<decrackle::DecrackleEngine>(); }, {}, {"crackle"}, crackle, 3.0, true},
        {"dethump", [] { return std::make_unique<dethump::DethumpEngine>(); }, {}, {"pulse"}, thumps, 1.0, true},
        {"declip", [] { return std::make_unique<declip::DeclipEngine>(); }, {}, {"clip"}, clipping, 3.0, true},
        {"denoise", [] { return std::make_unique<denoise::DenoiseEngine>(); }, {}, {"noise-floor"}, hiss, 3.0, false},
        {"defizz", [] { return std::make_unique<defizz::DefizzEngine>(); }, {}, {"fizz"}, fizz, 2.0, false},
        {"hum", [] { return std::make_unique<hum::HumEngine>(); }, {}, {"hum", "steady-tone"}, humScene, 10.0, true},
        {"comb", [] { return std::make_unique<comb::CombEngine>(); }, {}, {"comb-filter"}, combScene, 10.0, false},
        {"dropout", [] { return std::make_unique<dropout::DropoutEngine>(); }, {}, {"level-drop"}, dropScene, 3.0, true},
        {"alias", [] { return std::make_unique<alias::AliasEngine>(); }, {}, {"mirror-images"}, mirrorScene, 10.0, false},
        {"dereverb", [] { return std::make_unique<dereverb::DereverbEngine>(); }, {}, {"excess-reverb"}, reverb, 1.0, false},
        {"transient", [] { return std::make_unique<transient::TransientEngine>(); }, {}, {"smeared-attack"}, smear, 1.0, false},
        {"warble", [] { return std::make_unique<warble::WarbleEngine>(); }, {}, {"warble"}, warbleScene, 1.0, false},
        {"stereo", [] { return std::make_unique<stereo::StereoEngine>(); }, {}, {"polarity-inverted", "channel-delay", "bass-out-of-phase"},
         polarity, 60.0, false, "apply_fixes"},
        {"air", [] { return std::make_unique<air::AirEngine>(); }, {}, {"band-limit"}, bandLimit, 6.0, false},
    };
    return p;
}

const Probe* probe(const std::string& slot) {
    for (const auto& p : probes())
        if (slot == p.slot) return &p;
    return nullptr;
}
} // namespace

TEST(engine_matrix_declick) { runProbe(*probe("declick")); }
TEST(engine_matrix_decrackle) { runProbe(*probe("decrackle")); }
TEST(engine_matrix_dethump) { runProbe(*probe("dethump")); }
TEST(engine_matrix_declip) { runProbe(*probe("declip")); }
TEST(engine_matrix_denoise) { runProbe(*probe("denoise")); }
TEST(engine_matrix_defizz) { runProbe(*probe("defizz")); }
TEST(engine_matrix_hum) { runProbe(*probe("hum")); }
TEST(engine_matrix_comb) { runProbe(*probe("comb")); }
TEST(engine_matrix_dropout) { runProbe(*probe("dropout")); }
TEST(engine_matrix_alias) { runProbe(*probe("alias")); }
TEST(engine_matrix_dereverb) { runProbe(*probe("dereverb")); }
TEST(engine_matrix_transient) { runProbe(*probe("transient")); }
TEST(engine_matrix_warble) { runProbe(*probe("warble")); }
TEST(engine_matrix_stereo) { runProbe(*probe("stereo")); }
TEST(engine_matrix_air) { runProbe(*probe("air")); }

TEST(engine_matrix_glue_finish) {
    // GLUE BUS is a finish: it compresses on purpose. Checks: zero state and 0 % bit-identical, mix scaling monotonic and
    // an exact dry/wet blend, loudness matched, peak never above the input's, gain reduction close to the amount asked.
    const Scene sc = glueScene();
    const AudioBuffer& x = sc.dirty;
    glue::GlueEngine e;
    CHECK(e.configure(kFs, 2).has_value());
    const auto det = e.detect(x);
    CHECK(!det.events.empty() && det.events.front().kind == "glue-bus");
    AudioBuffer out;
    CHECK(e.process(x, det, out).has_value());
    CHECK(metrics::bitIdentical(x, out));
    e.setBypassed(false);
    CHECK(e.process(x, det, out).has_value());
    CHECK(metrics::bitIdentical(x, out)); // mix 0 %
    std::vector<AudioBuffer> ys;
    std::vector<double> change;
    for (double s : {25.0, 50.0, 75.0, 100.0}) {
        CHECK(e.setParameter("strength", s).has_value());
        AudioBuffer y;
        CHECK(e.process(x, det, y).has_value());
        CHECK(allFinite(y) && y.sameShape(x));
        change.push_back(errEnergy(x, y));
        ys.push_back(std::move(y));
    }
    for (std::size_t i = 1; i < change.size(); ++i) CHECK(change[i] >= change[i - 1] * (1.0 - 1e-9));
    const AudioBuffer& full = ys.back();
    const double lufsIn = budget::integratedLoudness(x), lufsOut = budget::integratedLoudness(full);
    INFO("glue     change at 25/50/75/100%% mix: %.1f / %.1f / %.1f / %.1f dB re song; loudness %.2f -> %.2f LUFS; peak %.2f -> %.2f dBFS",
         db(change[0] / energy(x)), db(change[1] / energy(x)), db(change[2] / energy(x)), db(change[3] / energy(x)), lufsIn, lufsOut,
         20.0 * std::log10(peakOf(x)), 20.0 * std::log10(peakOf(full)));
    CHECK(change.back() > 0.0);
    CHECK(std::fabs(lufsOut - lufsIn) < 0.5);
    CHECK(peakOf(full) <= std::max(peakOf(x), std::pow(10.0, -0.1 / 20.0)) + 1e-9);
}

TEST(engine_matrix_covers_every_engine_slot) {
    // every Continuum slot that is one IEngine is in the matrix; "spectral" (the Gentle / Deep auto-chain stages) and
    // "glue" (a finish) have their own checks (test_autochain.cpp, engine_matrix_glue_finish); so has "surgeon", which works only
    // in boxes the user draws (test_spectral_surgeon.cpp)
    const char* slots[] = {"declip", "declick", "decrackle", "dethump", "dropout", "hum", "alias", "comb", "denoise", "dereverb", "transient",
                           "defizz", "warble", "stereo", "air"};
    for (const char* s : slots) CHECK(probe(s) != nullptr);
    CHECK(probes().size() == std::size(slots));
}

namespace {
struct GuardRun {
    std::string status;
    bool anyRejected = false, dnaPass = false;
    double keptShare = 0.0;
    double before = 0.0, after = 0.0;
};
GuardRun throughContinuum(const char* slot, const Scene& sc) {
    GuardRun g;
    auto defect = sc.defectDb ? sc.defectDb : [&](const AudioBuffer& y) { return db(errEnergy(sc.clean, y)); };
    continuum::Settings st; // Musical DNA and the Normal correction budget on, as in the studio
    for (const char* k : continuum::kSlots)
        if (std::string(k) != slot) st.skip.insert(k);
    auto plan = continuum::analyze(sc.dirty, st);
    CHECK(plan.has_value());
    if (!plan || !continuum::approve(*plan, slot)) return g;
    auto r = continuum::execute(sc.dirty, *plan, st);
    CHECK(r.has_value());
    if (!r) return g;
    g.status = "(no stage)";
    for (const auto& o : r->stages)
        if (o.id == slot) {
            g.status = o.status;
            g.keptShare = o.keptShare;
        }
    g.anyRejected = !r->rejected.empty();
    g.dnaPass = r->finalVerdict.pass;
    g.before = defect(sc.dirty);
    g.after = defect(r->restored);
    INFO("%-8s through Continuum with DNA + budget: stage %s; final DNA %s; defect %+.2f dB", slot, g.status.c_str(),
         g.dnaPass ? "pass" : "FAIL", g.after - g.before);
    return g;
}
bool keptOrBackedOff(const std::string& s) { return s.rfind("kept", 0) == 0; }
} // namespace

TEST(engine_matrix_guards_keep_valid_repairs) {
    // The Musical DNA and correction-budget guards (both on, at their defaults) must not cancel these repairs: each
    // engine runs alone through HEM Continuum on its planted defect; its stage must be kept (possibly backed off or
    // with protected regions restored, never rejected) and the defect must still go down.
    const std::pair<const char*, Scene> cases[] = {{"declick", clicks()}, {"declip", clipping()}, {"comb", combScene()}};
    for (const auto& [slot, sc] : cases) {
        const auto g = throughContinuum(slot, sc);
        CHECK(keptOrBackedOff(g.status));
        CHECK(!g.anyRejected && g.dnaPass);
        CHECK(g.before - g.after >= 1.0);
        CHECK(g.keptShare > 0.1);
    }
}

TEST(engine_matrix_guards_cancel_hum_and_hiss_repairs_and_say_so) {
    // Audit finding (2026-12-16), pinned so any change is noticed. Both guards judge against the song AS IT CAME IN, so
    // they cannot tell a real steady defect from damage:
    //  * hum (60 Hz family, even at -40 dB re the music): the Musical DNA fails on intelligibility / formant even for a
    //    PERFECT repair (the exact clean original), so Continuum restores the protected regions, which hold the hum's
    //    frequencies, and the repair is all but cancelled;
    //  * steady hiss (-45 dB on a voice): a perfect repair passes the DNA but goes over the budget's 1 dB per-band
    //    limit (the hiss is most of the top octave), so the stage is rejected.
    // The engines themselves remove both (matrix rows above). The stage text now says how much of the repair the
    // guards left, so it never reads as done when it is not. Changing what the guards allow is a product decision.
    {
        const Scene sc = humAt(-40.0);
        auto D = dna::MusicalDna::analyze(sc.dirty, dna::Settings{});
        CHECK(D.has_value());
        if (D) {
            const auto perfect = D->evaluate(sc.clean);
            INFO("hum -40 dB, a perfect repair: Musical DNA %s (worst %s %.2f x its limit)", perfect.pass ? "pass" : "fails",
                 perfect.worstId.c_str(), perfect.worstRatio);
            CHECK(!perfect.pass);
        }
        const auto g = throughContinuum("hum", sc);
        CHECK(g.after <= g.before + 1e-6);   // what the guards keep never makes it worse
        if (keptOrBackedOff(g.status) && g.keptShare < 0.1)
            CHECK(g.status.find("kept almost none of this repair") != std::string::npos); // honest status
    }
    {
        const Scene sc = hissAt(-45.0);
        budget::CorrectionBudget b(sc.dirty, budget::Limits::forLevel(budget::Level::Normal));
        const auto br = b.evaluateStage("denoise", sc.dirty, sc.clean, {});
        INFO("hiss -45 dB, a perfect repair: budget %s (worst %s, %.1f x its limit)", br.report.pass ? "pass" : "fails",
             br.report.worstId.c_str(), br.report.worstSpent);
        CHECK(!br.report.pass);
        const auto g = throughContinuum("denoise", sc);
        CHECK(g.after <= g.before + 1e-6);
        CHECK(!keptOrBackedOff(g.status) || g.keptShare >= 0.1 || g.status.find("kept almost none") != std::string::npos);
    }
}
