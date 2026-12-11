#include "core/lab/DegradationLab.h"
#include "core/validation/Metrics.h"
#include "engines/declick/DeclickEngine.h"
#include "tests/TestHarness.h"

#include <limits>

using namespace cw;

TEST(engine_zero_state_on_creation) {
    declick::DeclickEngine e;
    CHECK(e.bypassed());
    CHECK(*e.parameter("strength") == 0.0);
    auto caps = e.capabilities();
    CHECK(caps.modifiesAudio);
    CHECK(!caps.realtimeCapable); // honest: offline-only
    CHECK(!caps.generative);
    CHECK(caps.estimatesMissingData);
    for (const auto& p : caps.parameters) {
        CHECK(p.neutral >= p.min && p.neutral <= p.max); // no invalid DSP state at start-up
        CHECK(*e.parameter(p.id) == p.neutral);
    }
}

TEST(engine_rejects_invalid_parameters) {
    declick::DeclickEngine e;
    CHECK(!e.setParameter("strength", 101.0).has_value());
    CHECK(!e.setParameter("strength", -1.0).has_value());
    CHECK(!e.setParameter("strength", std::numeric_limits<double>::quiet_NaN()).has_value());
    CHECK(!e.setParameter("ar_order", 32.5).has_value());
    CHECK(!e.setParameter("no_such_param", 1.0).has_value());
    CHECK(!e.configure(0.0, 2).has_value());
    CHECK(!e.configure(44100.0, 0).has_value());
    CHECK(*e.parameter("strength") == 0.0); // failed sets changed nothing
}

TEST(engine_state_serialisation_round_trip) {
    declick::DeclickEngine a;
    (void)a.setParameter("strength", 63.0);
    (void)a.setParameter("ar_order", 40.0);
    a.setBypassed(false);
    declick::DeclickEngine b;
    CHECK(b.deserialize(a.serialize()).has_value());
    CHECK(b.serialize() == a.serialize());
    CHECK(!b.bypassed());
    CHECK(!b.deserialize("strength=500\n").has_value());
    CHECK(*b.parameter("strength") == 63.0); // rejected state leaves previous values intact
    b.reset();
    CHECK(b.bypassed() && *b.parameter("strength") == 0.0);
}

TEST(bypass_and_zero_strength_are_bit_identical) {
    auto audio = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 3.0, 11);
    lab::injectClicks(audio, {}, 12);
    declick::DeclickEngine e;
    (void)e.configure(48000.0, 2);
    auto det = e.detect(audio);
    CHECK(!det.events.empty());
    AudioBuffer out;
    (void)e.process(audio, det, out); // bypassed
    CHECK(metrics::bitIdentical(audio, out));
    e.setBypassed(false);             // enabled, but strength still 0%
    (void)e.process(audio, det, out);
    CHECK(metrics::bitIdentical(audio, out));
    (void)e.setParameter("strength", 100.0);
    (void)e.process(audio, det, out);
    CHECK(!metrics::bitIdentical(audio, out));
}

TEST(bounded_correction_scales_linearly_with_strength) {
    auto audio = lab::makeCleanStereo(lab::Material::HarmonicVoice, 44100.0, 2.0, 3);
    lab::injectClicks(audio, {}, 4);
    declick::DeclickEngine e;
    (void)e.configure(44100.0, 2);
    e.setBypassed(false);
    auto det = e.detect(audio);
    AudioBuffer full, half;
    (void)e.setParameter("strength", 100.0);
    (void)e.process(audio, det, full);
    (void)e.setParameter("strength", 50.0);
    (void)e.process(audio, det, half);
    double maxDev = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < audio.frames(); ++i) {
            const double expect = audio.channel(c)[i] + 0.5 * (full.channel(c)[i] - audio.channel(c)[i]);
            maxDev = std::max(maxDev, std::fabs(half.channel(c)[i] - expect));
        }
    CHECK(maxDev < 1e-12); // y = x + w (s_hat - x)
}
