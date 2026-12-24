// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Musical DNA, tempo check (repair list item 20). A held note has no beat, so no repair of it can move the beat; music with
// a beat keeps its check, and a file whose speed changed still fails it.
#include "core/lab/DegradationLab.h"
#include "core/preservation/MusicalDna.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;

// The same numbers on every compiler.
struct Rand {
    std::uint64_t s;
    double uniform() {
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

// One held note, 10 s, 20 harmonics, vibrato; every harmonic wobbles by `cents` on its own (20 Hz wide).
AudioBuffer heldNote(double cents, std::uint64_t seed) {
    const auto n = static_cast<std::size_t>(10.0 * kFs);
    AudioBuffer b(2, n, kFs);
    Rand r{seed};
    const double a = std::exp(-2.0 * std::numbers::pi * 20.0 / kFs), g = std::sqrt((1.0 + a) / (1.0 - a)) * (1.0 - a);
    for (int h = 1; h <= 20; ++h) {
        double w = 0.0, ph = 2.0 * std::numbers::pi * r.uniform();
        const double amp = 0.15 / h;
        for (std::size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / kFs;
            w = a * w + g * r.gauss();
            const double c = 12.0 * std::sin(2.0 * std::numbers::pi * 5.2 * t) + cents * w;
            ph += 2.0 * std::numbers::pi * 196.0 * h * std::exp2(c / 1200.0) / kFs;
            const double fade = std::min({1.0, t / 0.05, (10.0 - t) / 0.05});
            const double v = amp * fade * std::sin(ph);
            b.channel(0)[i] += v;
            b.channel(1)[i] += v;
        }
    }
    return b;
}

// Played `ratio` times as fast (straight lines between samples), same length, silence where it runs out.
AudioBuffer speed(const AudioBuffer& x, double ratio) {
    AudioBuffer y(x.channels(), x.frames(), x.sampleRate());
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double p = static_cast<double>(i) * ratio;
            const auto k = static_cast<std::size_t>(p);
            if (k + 1 >= x.frames()) break;
            const double u = p - static_cast<double>(k);
            y.channel(c)[i] = (1.0 - u) * x.channel(c)[k] + u * x.channel(c)[k + 1];
        }
    return y;
}

const dna::CriterionResult* find(const dna::Verdict& v, const std::string& id) {
    for (const auto& c : v.criteria)
        if (c.id == id) return &c;
    return nullptr;
}
} // namespace

TEST(dna_tempo_hears_no_beat_in_a_held_note) {
    int beats = 0, notes = 0;
    for (double cents : {0.0, 5.0, 10.0})
        for (std::uint64_t seed = 1; seed <= 8; ++seed) {
            const auto d = dna::MusicalDna::analyze(heldNote(cents, seed), {});
            CHECK(d.has_value());
            if (!d) continue;
            ++notes;
            beats += d->summary().tempoBpm > 0.0 ? 1 : 0;
        }
    INFO("held notes said to have a beat: %d of %d", beats, notes);
    CHECK(beats == 0);
}

TEST(dna_tempo_still_guards_music_with_a_beat) {
    for (auto mat : {lab::Material::Mix, lab::Material::PluckedString, lab::Material::HiHats}) {
        const auto x = lab::makeCleanStereo(mat, kFs, 12.0, 7);
        const auto d = dna::MusicalDna::analyze(x, {});
        CHECK(d.has_value());
        if (!d) continue;
        CHECK(d->summary().tempoBpm > 40.0);
        for (double ratio : {0.96, 1.04}) {
            const auto v = d->evaluate(speed(x, ratio));
            const auto* c = find(v, "tempo");
            CHECK(c != nullptr);
            if (!c) continue;
            INFO("%s at %.2fx speed: %.1f BPM, beat moved %.2f%% (limit %.2f)", lab::toString(mat), ratio, d->summary().tempoBpm, c->measured, c->limit);
            CHECK(c->applicable && !c->pass);
            CHECK(!v.pass);
        }
    }
}
