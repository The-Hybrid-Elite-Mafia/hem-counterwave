// COMB GUARD (cw.comb) ground truth. A comb x[n] + a x[n - D] is planted into lab material with a known delay and
// strength; the guard must find it (delay within 1 sample, strength within 0.04) and its inverse must take the
// error back down. Clean lab material, including held harmonic notes whose pitch period sits inside the search
// range (the false alarm the one-press Auto Restore test caught), must not be offered. Default = bit-identical.
#include "core/lab/DegradationLab.h"
#include "engines/comb/CombGuard.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;

std::vector<double> plant(const std::vector<double>& x, double delayMs, double a) {
    const auto d = static_cast<std::size_t>(std::llround(delayMs * 1e-3 * kFs));
    std::vector<double> y = x;
    for (std::size_t i = d; i < y.size(); ++i) y[i] += a * x[i - d];
    return y;
}

double errDb(const std::vector<double>& ref, const std::vector<double>& y, std::size_t skip) {
    double e = 0.0, s = 0.0;
    for (std::size_t i = skip; i < ref.size(); ++i) { e += (y[i] - ref[i]) * (y[i] - ref[i]); s += ref[i] * ref[i]; }
    return 10.0 * std::log10(std::max(e, 1e-300) / std::max(s, 1e-300));
}
} // namespace

TEST(comb_guard_finds_and_undoes_planted_combs) {
    const auto clean = lab::makeClean(lab::Material::Mix, kFs, 12.0, 11);
    const auto cfg = comb::configForRate(kFs);
    struct P { double ms, a; };
    for (const P p : {P{0.8, 0.3}, P{2.3, 0.2}, P{4.0, 0.35}, P{6.0, -0.3}, P{9.0, 0.25}}) {
        const auto y = plant(clean, p.ms, p.a);
        const auto e = comb::estimateComb(y, kFs, cfg);
        INFO("planted %.1f ms / %+.2f: found %.3f ms, a %+.3f, z %.1f, persistence %.0f %%, rahmonic %+.2f -> %s", p.ms, p.a, e.delayMs,
             e.gain, e.z, 100.0 * e.persistence, e.rahmonicRatio, e.found ? "OFFERED" : "not offered");
        CHECK(e.found);
        CHECK(std::fabs(e.delaySamples - p.ms * 1e-3 * kFs) <= 1.0);
        CHECK(std::fabs(e.gain - p.a) <= 0.04);
        const auto fixed = comb::removeComb(y, e.delaySamples, e.gain, 1.0);
        const std::size_t skip = static_cast<std::size_t>(0.05 * kFs);
        INFO("   error vs clean: %.1f dB before, %.1f dB after the inverse", errDb(clean, y, skip), errDb(clean, fixed, skip));
        CHECK(errDb(clean, fixed, skip) < errDb(clean, y, skip) - 12.0);
    }
}

TEST(comb_guard_leaves_clean_material_and_held_notes_alone) {
    const auto cfg = comb::configForRate(kFs);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        for (std::uint64_t seed : {3u, 11u, 101u}) {
            const auto x = lab::makeClean(m, kFs, 10.0, seed);
            const auto e = comb::estimateComb(x, kFs, cfg);
            INFO("%s seed %llu: peak %.3f ms, a %+.3f, z %.1f, persistence %.0f %%, rahmonic %+.2f -> %s", lab::toString(m),
                 static_cast<unsigned long long>(seed), e.delayMs, e.gain, e.z, 100.0 * e.persistence, e.rahmonicRatio,
                 e.found ? "OFFERED" : "not offered");
            CHECK(!e.found);
        }
    }
}

TEST(comb_guard_default_is_bit_identical) {
    const auto x = lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 5);
    comb::CombEngine e;
    CHECK(e.configure(kFs, 2).has_value());
    auto det = e.detect(x);
    AudioBuffer y;
    CHECK(e.process(x, det, y).has_value());
    CHECK(y.channel(0) == x.channel(0) && y.channel(1) == x.channel(1));
    // a planted comb on the LEFT only: offered on the left, the right untouched after repair
    AudioBuffer p = x;
    p.channel(0) = plant(x.channel(0), 2.3, 0.35);
    det = e.detect(p);
    bool left = false, right = false;
    for (const auto& ev : det.events) {
        left |= ev.channel == 0 && ev.kind == "comb-filter";
        right |= ev.channel == 1 && ev.kind == "comb-filter";
    }
    CHECK(left && !right);
    e.setBypassed(false);
    CHECK(e.setParameter("strength", 100.0).has_value());
    auto r = e.process(p, det, y);
    CHECK(r.has_value());
    CHECK(y.channel(1) == p.channel(1));
    CHECK(errDb(x.channel(0), y.channel(0), 2400) < errDb(x.channel(0), p.channel(0), 2400) - 12.0);
}
