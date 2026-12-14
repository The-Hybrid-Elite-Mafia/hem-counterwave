// SPACE RECLAIM (cw.dereverb) ground truth. A dry lab mix is convolved with a known synthetic room: a direct path plus
// a diffuse tail (independent decaying noise per channel, exact T60). The target is the dry mix through the first
// 48 ms of that room only (direct + early part), so every bit of late tail is a known defect. Gates sit below the
// values measured when the engine was built (printed by INFO).
#include "core/lab/DegradationLab.h"
#include "core/numerics/Stft.h"
#include "engines/dereverb/Dereverb.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <random>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;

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
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < y.size(); ++i) y[i] = X[i].real();
    return y;
}

struct Room {
    std::vector<double> full[2], early[2];
};

// Direct path 1.0 on both channels; six discrete early reflections between 7 and 40 ms (the same in both channels,
// so coherent, like first-order wall reflections); a diffuse late tail from 48 ms, independent per channel, energy
// 'tailEnergy' re direct.
Room makeRoom(double t60, double tailEnergy, std::uint64_t seed) {
    Room r;
    const std::size_t L = static_cast<std::size_t>(1.5 * t60 * kFs);
    const std::size_t start = static_cast<std::size_t>(0.048 * kFs), early = start;
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> nd(0.0, 1.0);
    for (int c = 0; c < 2; ++c) {
        std::vector<double> h(L, 0.0);
        double e = 0.0;
        for (std::size_t i = start; i < L; ++i) {
            const double t = static_cast<double>(i) / kFs;
            h[i] = nd(rng) * std::pow(10.0, -3.0 * t / t60);
            e += h[i] * h[i];
        }
        const double g = std::sqrt(tailEnergy / e);
        for (auto& v : h) v *= g;
        h[0] = 1.0;
        const double refl[6][2] = {{0.007, 0.45}, {0.012, -0.35}, {0.018, 0.3}, {0.025, -0.25}, {0.031, 0.2}, {0.040, 0.15}};
        for (const auto& rf : refl) h[static_cast<std::size_t>(rf[0] * kFs)] += rf[1];
        r.full[c] = h;
        r.early[c].assign(h.begin(), h.begin() + static_cast<std::ptrdiff_t>(early));
    }
    return r;
}

struct Scene {
    AudioBuffer dry, wet, target;
};

// The dry mix: a mono lab mix panned slightly left (coherent, like a lead vocal / bass / kick) plus, with
// 'wide' > 0, that share of a second, independent lab mix spread hard left/right (like double-tracked guitars).
AudioBuffer dryMix(double seconds, std::uint64_t seed, double wide) {
    const auto m = lab::makeClean(lab::Material::Mix, kFs, seconds, seed);
    const auto w = lab::makeClean(lab::Material::Mix, kFs, seconds, seed ^ 0x5A5A5A5Aull);
    AudioBuffer b(2, m.size(), kFs);
    for (std::size_t i = 0; i < m.size(); ++i) {
        b.channel(0)[i] = 0.75 * m[i] + wide * w[i];
        b.channel(1)[i] = 0.65 * m[i] - wide * 0.8 * w[i];
    }
    return b;
}

Scene makeScene(double t60, double tailEnergy, std::uint64_t seed, double seconds = 12.0, double wide = 0.0) {
    Scene s;
    s.dry = dryMix(seconds, seed, wide);
    const Room room = makeRoom(t60, tailEnergy, seed + 99);
    s.wet = AudioBuffer(2, s.dry.frames(), kFs);
    s.target = AudioBuffer(2, s.dry.frames(), kFs);
    for (int c = 0; c < 2; ++c) {
        s.wet.channel(c) = convolve(s.dry.channel(c), room.full[c]);
        s.target.channel(c) = convolve(s.dry.channel(c), room.early[c]);
    }
    return s;
}

double errDb(const AudioBuffer& y, const AudioBuffer& target) {
    double e = 0.0, t = 0.0;
    for (int c = 0; c < y.channels(); ++c)
        for (std::size_t i = 0; i < y.frames(); ++i) {
            const double d = y.channel(c)[i] - target.channel(c)[i];
            e += d * d;
            t += target.channel(c)[i] * target.channel(c)[i];
        }
    return db(e / t);
}

double changeDb(const AudioBuffer& y, const AudioBuffer& x) {
    double e = 0.0, t = 0.0;
    for (int c = 0; c < y.channels(); ++c)
        for (std::size_t i = 0; i < y.frames(); ++i) {
            const double d = y.channel(c)[i] - x.channel(c)[i];
            e += d * d;
            t += x.channel(c)[i] * x.channel(c)[i];
        }
    return db(e / t);
}

std::string kindOf(const DetectionResult& d) { return d.events.empty() ? std::string("none") : d.events.front().kind; }

bool identical(const AudioBuffer& a, const AudioBuffer& b) {
    if (!a.sameShape(b)) return false;
    for (int c = 0; c < a.channels(); ++c)
        if (a.channel(c) != b.channel(c)) return false;
    return true;
}
} // namespace

TEST(space_reclaim_measures_room_decay) {
    // The blind T60 is ROUGH inside a busy mix (documented): it must be plausible, or the flagged 1.0 s fallback.
    // What the decision rests on is diffuseness: tails must read clearly less coherent than onsets.
    for (double t60 : {0.8, 1.6}) {
        const auto s = makeScene(t60, 1.0, 11);
        const auto p = dereverb::analyzeReverb(s.wet, dereverb::configForRate(kFs));
        INFO("true T60 %.2f s: used %.2f s (%s; bands 250..4k: %.2f %.2f %.2f %.2f %.2f); coherence tails %.2f, onsets %.2f; late %.1f dB",
             t60, p.t60, p.t60Measured ? "measured" : "fallback", p.bandT60[0], p.bandT60[1], p.bandT60[2], p.bandT60[3], p.bandT60[4],
             p.tailCoherence, p.onsetCoherence, p.lateEnergyDbReSong);
        CHECK(p.t60Measured ? (p.t60 > 0.3 && p.t60 < 3.0) : p.t60 == 1.0);
        CHECK(p.tailCoherence <= 0.6);
        CHECK(p.onsetCoherence - p.tailCoherence >= 0.1);
        CHECK(p.lateEnergyDbReSong > -20.0);
    }
    // With a known T60 (parameter t60_ms) the measurement is skipped and that value is used.
    const auto s = makeScene(1.2, 1.0, 11, 6.0);
    const auto p = dereverb::analyzeReverb(s.wet, dereverb::configForRate(kFs), 1.2);
    CHECK(p.t60 == 1.2);
}

TEST(space_reclaim_shortens_tails_and_offers_repair) {
    for (std::uint64_t seed : {11ull, 23ull}) {
        const auto s = makeScene(1.2, 1.0, seed);
        dereverb::DereverbEngine e;
        CHECK(e.configure(kFs, 2).has_value());
        const auto d = e.detect(s.wet);
        CHECK(kindOf(d) == "excess-reverb");
        CHECK(e.setParameter("strength", 100.0).has_value());
        e.setBypassed(false);
        AudioBuffer out;
        auto rep = e.process(s.wet, d, out);
        CHECK(rep.has_value());
        const double before = errDb(s.wet, s.target), after = errDb(out, s.target);
        // Upper bound for any magnitude-only method: the ideal per-cell gain |target| / |wet| (knows the answer).
        AudioBuffer oracle(2, s.wet.frames(), kFs);
        for (int c = 0; c < 2; ++c) {
            auto Y = stft::analyze(s.wet.channel(c), kFs, 2048, 512);
            const auto T = stft::analyze(s.target.channel(c), kFs, 2048, 512);
            for (std::size_t i = 0; i < Y.X.size(); ++i) Y.X[i] *= std::min(1.0, std::abs(T.X[i]) / std::max(std::abs(Y.X[i]), 1e-12));
            oracle.channel(c) = stft::synthesize(Y);
        }
        INFO("seed %llu: ideal (oracle) mask would reach %.2f dB", static_cast<unsigned long long>(seed), errDb(oracle, s.target));
        INFO("seed %llu: late-tail error %.2f dB -> %.2f dB (improvement %.2f dB); %s", static_cast<unsigned long long>(seed), before,
             after, before - after, rep && !rep->notes.empty() ? rep->notes.back().c_str() : "");
        CHECK(before - after > 1.0);
        // Nothing is added: no output sample of the processed song is louder than the loudest input sample.
        double pin = 0.0, pout = 0.0;
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < out.frames(); ++i) {
                pin = std::max(pin, std::fabs(s.wet.channel(c)[i]));
                pout = std::max(pout, std::fabs(out.channel(c)[i]));
            }
        CHECK(pout <= pin * 1.05);
    }
}

TEST(space_reclaim_leaves_dry_music_alone) {
    // A dry, coherent stereo mix: never offered, and even forced at full strength it barely changes.
    const auto dry = dryMix(12.0, 31, 0.0);
    dereverb::DereverbEngine e;
    CHECK(e.configure(kFs, 2).has_value());
    const auto d = e.detect(dry);
    INFO("dry mix: kind %s, T60 %.2f s, tails %.2f vs onsets %.2f coherence", kindOf(d).c_str(), d.diagnostics.at("t60_s"),
         d.diagnostics.at("tail_coherence"), d.diagnostics.at("onset_coherence"));
    CHECK(kindOf(d) != "excess-reverb");
    CHECK(e.setParameter("force", 1.0).has_value());
    CHECK(e.setParameter("strength", 100.0).has_value());
    e.setBypassed(false);
    const auto forced = e.detect(dry);
    AudioBuffer out;
    CHECK(e.process(dry, forced, out).has_value());
    const double ch = changeDb(out, dry);
    INFO("dry mix forced at 100%%: change %.1f dB re song", ch);
    CHECK(ch < -30.0);
}

TEST(space_reclaim_mono_is_report_only) {
    const auto s = makeScene(1.2, 1.0, 11);
    AudioBuffer mono(1, s.wet.frames(), kFs);
    mono.channel(0) = s.wet.channel(0);
    dereverb::DereverbEngine e;
    CHECK(e.configure(kFs, 1).has_value());
    const auto d = e.detect(mono);
    INFO("mono reverberant: kind %s, T60 %.2f s", kindOf(d).c_str(), d.diagnostics.at("t60_s"));
    CHECK(kindOf(d) != "excess-reverb");
}

TEST(space_reclaim_engine_contract) {
    const auto s = makeScene(1.2, 1.0, 11, 6.0);
    dereverb::DereverbEngine e;
    const auto cap = e.capabilities();
    CHECK(cap.id == "cw.dereverb");
    CHECK(cap.modifiesAudio && !cap.generative && !cap.realtimeCapable && !cap.estimatesMissingData);
    CHECK(e.bypassed());                       // zero-state rule
    CHECK(e.parameter("strength").value() == 0.0);
    CHECK(!e.setParameter("strength", 101.0).has_value());
    CHECK(!e.setParameter("force", 0.5).has_value());
    CHECK(!e.setParameter("t60_ms", 50.0).has_value());
    CHECK(e.setParameter("t60_ms", 0.0).has_value());
    CHECK(e.configure(kFs, 2).has_value());
    const auto d = e.detect(s.wet);
    AudioBuffer out;
    CHECK(e.process(s.wet, d, out).has_value()); // bypassed
    CHECK(identical(out, s.wet));
    e.setBypassed(false);                        // strength still 0
    CHECK(e.process(s.wet, d, out).has_value());
    CHECK(identical(out, s.wet));
    CHECK(e.setParameter("strength", 100.0).has_value());
    DetectionResult none;                        // nothing approved
    CHECK(e.process(s.wet, none, out).has_value());
    CHECK(identical(out, s.wet));
    const auto state = e.serialize();
    dereverb::DereverbEngine e2;
    CHECK(e2.deserialize(state).has_value());
    CHECK(e2.parameter("strength").value() == 100.0);
    e.reset();
    CHECK(e.bypassed() && e.parameter("strength").value() == 0.0);
}


TEST(space_reclaim_wide_dry_parts_are_its_limit) {
    // Known limit, measured and printed: deliberately wide, uncorrelated parts (double-tracked guitars) look like
    // reverb to a coherence method. Here 40% of the mix is such a part, with no reverb at all.
    const auto dry = dryMix(12.0, 41, 0.4);
    dereverb::DereverbEngine e;
    CHECK(e.configure(kFs, 2).has_value());
    const auto d = e.detect(dry);
    CHECK(e.setParameter("force", 1.0).has_value());
    CHECK(e.setParameter("strength", 100.0).has_value());
    e.setBypassed(false);
    AudioBuffer out;
    CHECK(e.process(dry, e.detect(dry), out).has_value());
    const double ch = changeDb(out, dry);
    INFO("dry mix with a 40%% wide part: kind %s (tails %.2f vs onsets %.2f); forced at 100%% it changes the mix by %.1f dB re song",
         kindOf(d).c_str(), d.diagnostics.at("tail_coherence"), d.diagnostics.at("onset_coherence"), ch);
    CHECK(ch < -3.0); // it does change it: this is why the module is opt-in and the DNA / budget guards stay on
}
