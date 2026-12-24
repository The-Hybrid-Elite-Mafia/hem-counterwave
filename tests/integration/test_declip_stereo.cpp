// Phase J ground truth: declipper (cw.declip).
// Every defect is synthetic and known exactly; gates sit below the values measured on 2026-12-12 (printed by INFO).
#include "core/lab/DegradationLab.h"
#include "engines/clean/CleanStages.h"
#include "engines/declip/Declip.h"
#include "engines/stereo/StereoPhase.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <chrono>
#include <cmath>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;
double db(double r) { return 10.0 * std::log10(std::max(r, 1e-300)); }
double sdr(const std::vector<double>& ref, const std::vector<double>& est) {
    double s = 0.0, e = 0.0;
    for (std::size_t i = 0; i < ref.size(); ++i) { s += ref[i] * ref[i]; e += (ref[i] - est[i]) * (ref[i] - est[i]); }
    return db(s / std::max(e, 1e-300));
}
std::vector<double> clipAt(const std::vector<double>& x, double t) {
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) y[i] = std::clamp(x[i], -t, t);
    return y;
}
const char* name(lab::Material m) { return lab::toString(m); }
} // namespace

TEST(declip_detects_hard_clipping_only) {
    const auto cfg = declip::configForRate(kFs);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeClean(m, kFs, 6.0, 91);
        const auto a0 = declip::analyzeClipping(clean, cfg);
        CHECK(!a0.clipped());
        double peak = 0.0;
        for (double v : clean) peak = std::max(peak, std::fabs(v));
        const auto y = clipAt(clean, 0.5 * peak);
        const auto a1 = declip::analyzeClipping(y, cfg);
        std::size_t truth = 0;
        for (double v : clean) truth += std::fabs(v) >= 0.5 * peak ? 1 : 0;
        INFO("%-15s clipped at -6 dB re peak: %zu clipped samples found (truth %zu), %zu runs, longest %zu", name(m), a1.clippedSamples,
             truth, a1.runs, a1.longestRun);
        CHECK(a1.clipped());
        CHECK(a1.clippedSamples >= truth * 99 / 100 && a1.clippedSamples <= truth);
    }
    // a pure low sine (an 808-like sub) touches its peak without a plateau: not clipping
    std::vector<double> sub(static_cast<std::size_t>(kFs * 2));
    for (std::size_t i = 0; i < sub.size(); ++i) sub[i] = 0.9 * std::sin(2.0 * 3.141592653589793 * 44.0 * static_cast<double>(i) / kFs);
    CHECK(!declip::analyzeClipping(sub, cfg).clipped());
    // v1.3.1 (QA harness): a 19 + 20 kHz twin tone at 48 kHz repeats exactly every 48 samples, so its extreme sample
    // value recurs 3000 times; that is repetition, not clipping (6000 single peaks used to be "repaired")
    std::vector<double> tt(static_cast<std::size_t>(kFs * 3));
    for (std::size_t i = 0; i < tt.size(); ++i) {
        const double t = static_cast<double>(i) / kFs;
        tt[i] = static_cast<double>(static_cast<float>(0.25 * (std::sin(2.0 * 3.141592653589793 * 19000.0 * t) + std::sin(2.0 * 3.141592653589793 * 20000.0 * t))));
    }
    CHECK(!declip::analyzeClipping(tt, cfg).clipped());
    // ... while the same tone really clipped is still found
    double ttPeak = 0.0;
    for (double v : tt) ttPeak = std::max(ttPeak, std::fabs(v));
    CHECK(declip::analyzeClipping(clipAt(tt, 0.7 * ttPeak), cfg).clipped());
}

TEST(declip_finds_clipping_hidden_by_louder_clicks) {
    // v1.3.1 QA harness finding: clicks louder than the clip level used to hide the clipping completely (the rules
    // only looked at the song's extreme). With 1 or 10 clicks above it, every clipped sample is still found; clean
    // material with clicks stays unflagged.
    const auto cfg = declip::configForRate(kFs);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::Mix}) {
        const auto clean = lab::makeClean(m, kFs, 6.0, 93);
        double peak = 0.0;
        for (double v : clean) peak = std::max(peak, std::fabs(v));
        const auto y0 = clipAt(clean, 0.5 * peak);
        std::size_t truth = 0;
        for (double v : clean) truth += std::fabs(v) >= 0.5 * peak ? 1 : 0;
        for (int clicks : {1, 10}) {
            auto y = y0;
            auto c = clean;
            for (int k = 0; k < clicks; ++k) {
                const std::size_t at = y.size() / 11 * static_cast<std::size_t>(k + 1) / 1 % (y.size() - 4) + 1;
                const double v = (k % 2 ? -1.0 : 1.0) * 0.9 * peak;
                y[at] = v;
                y[at + 1] = -0.6 * v;
                c[at] = v;
                c[at + 1] = -0.6 * v;
            }
            const auto a = declip::analyzeClipping(y, cfg);
            INFO("%-15s %2d click(s): %zu clipped samples found (truth about %zu)", name(m), clicks, a.clippedSamples, truth);
            CHECK(a.clipped());
            CHECK(a.clippedSamples >= truth * 97 / 100 && a.clippedSamples <= truth + 4);
            CHECK(!declip::analyzeClipping(c, cfg).clipped());
        }
    }
}

TEST(declip_spade_beats_lsar_baseline) {
    const auto cfg = declip::configForRate(kFs);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::Mix}) {
        for (double clipDb : {-3.0, -6.0}) {
            auto clean = lab::makeClean(m, kFs, 4.0, 93);
            double peak = 0.0;
            for (double v : clean) peak = std::max(peak, std::fabs(v));
            const double t = 0.99;
            const double g = t / (peak * std::pow(10.0, clipDb / 20.0)); // clip level lands at 0.99 full scale
            for (auto& v : clean) v *= g;
            const auto y = clipAt(clean, t);
            const auto a = declip::analyzeClipping(y, cfg);
            const auto t0 = std::chrono::steady_clock::now();
            declip::DeclipStats st;
            const auto s = declip::spadeDeclip(y, a, cfg, &st);
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            auto base = y;
            (void)clean::declipRuns(base, 1u << 20, 1.0);
            // consistency: unclipped samples untouched, clipped samples at or beyond the clip level
            bool consistent = true;
            for (std::size_t i = 0; i < y.size(); ++i) {
                if (a.mask[i] == 0) consistent &= s[i] == y[i];
                else consistent &= (a.mask[i] > 0 ? s[i] >= a.posLevel : s[i] <= a.negLevel);
            }
            const double in = sdr(clean, y), outS = sdr(clean, s), outB = sdr(clean, base);
            INFO("%-15s clip %+.0f dB re peak (%.1f%% samples): SDR %.1f dB -> A-SPADE %.1f dB (+%.1f), LSAR baseline %.1f dB (+%.1f); "
                 "%zu blocks, %.0f it/block, %zu not converged, %.1f s",
                 name(m), clipDb, 100.0 * static_cast<double>(a.clippedSamples) / static_cast<double>(y.size()), in, outS, outS - in, outB,
                 outB - in, st.blocks, st.blocks ? static_cast<double>(st.iterationsTotal) / static_cast<double>(st.blocks) : 0.0,
                 st.blocksNotConverged, secs);
            CHECK(consistent);
            // Measured 2026-12-12 (SDR gain): voice +9.5 / +7.1 dB, mix +1.7 / +5.0 dB, plucks -0.8 / +2.1 dB.
            // Known weakness: when only a few noisy pluck attacks clip (0.1% of samples) the sparse model fits
            // them badly and SDR drops slightly (35.8 -> 35.0 dB).
            if (m == lab::Material::PluckedString && clipDb > -4.0) {
                CHECK(outS > in - 1.5);
            } else {
                CHECK(outS > in + (m == lab::Material::HarmonicVoice ? 5.0 : (clipDb > -4.0 ? 1.0 : 1.5)));
                CHECK(outS > outB);
            }
        }
    }
}

TEST(declip_single_peaks_use_the_ar_model_where_the_music_is_not_tonal) {
    // Repair list item 10. A clipped run of 1-2 samples is the tip of a sharp peak, where A-SPADE gains little.
    // refineShortRuns() must: leave every unclipped sample and every longer run exactly as A-SPADE left them; keep
    // each rebuilt sample between the clip value and 1.5x it; leave a held voice alone (tonal: A-SPADE is the better
    // model there); improve plucks, hi-hats and the mix; and do nothing when switched off.
    // Gates sit at about half of the gain measured on 2026-12-24 (printed by INFO).
    const auto cfg = declip::configForRate(kFs);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        for (double clipDb : {-3.0, -6.0}) {
            const auto clean = lab::makeClean(m, kFs, 6.0, 92);
            double peak = 0.0;
            for (double v : clean) peak = std::max(peak, std::fabs(v));
            const auto y = clipAt(clean, peak * std::pow(10.0, clipDb / 20.0));
            const auto a = declip::analyzeClipping(y, cfg);
            const auto s = declip::spadeDeclip(y, a, cfg);
            auto r = s;
            declip::DeclipStats st;
            declip::refineShortRuns(y, a, cfg, r, &st);
            bool consistent = true, restUntouched = true;
            std::size_t changed = 0;
            for (std::size_t i = 0; i < y.size();) {
                if (!a.mask[i]) { restUntouched &= r[i] == y[i]; ++i; continue; }
                std::size_t j = i;
                while (j < y.size() && a.mask[j] == a.mask[i]) ++j;
                for (std::size_t k = i; k < j; ++k) {
                    if (r[k] != s[k]) { ++changed; restUntouched &= j - i <= cfg.arMaxRun; }
                    consistent &= a.mask[k] > 0 ? (r[k] >= y[k] && r[k] <= cfg.maxOvershoot * y[k]) : (r[k] <= y[k] && r[k] >= cfg.maxOvershoot * y[k]);
                }
                i = j;
            }
            const double gS = sdr(clean, s) - sdr(clean, y), gR = sdr(clean, r) - sdr(clean, y);
            INFO("%-15s clip %+.0f dB re peak: A-SPADE %+.2f dB, with the AR step %+.2f dB (%+.2f); %zu single peaks, %zu samples rebuilt, "
                 "%zu changed of %zu clipped",
                 name(m), clipDb, gS, gR, gR - gS, st.shortRuns, st.shortRunSamples, changed, a.clippedSamples);
            CHECK(consistent);
            CHECK(restUntouched);
            CHECK(changed <= st.shortRunSamples);
            CHECK(gR > gS - 0.05); // never worse than 1.3.1
            // Measured: voice +0.00 / +0.00 (nothing rebuilt), plucks +3.17 / +0.83, hi-hats +0.04 / +1.28, mix +0.52 / +0.52 dB.
            if (m == lab::Material::HarmonicVoice) CHECK(changed * 100 <= a.clippedSamples);
            if (m == lab::Material::PluckedString) CHECK(gR > gS + (clipDb > -4.0 ? 1.5 : 0.4));
            if (m == lab::Material::HiHats && clipDb < -4.0) CHECK(gR > gS + 0.6);
            if (m == lab::Material::Mix) CHECK(gR > gS + 0.25);
            auto off = cfg;
            off.arMaxRun = 0;
            auto r0 = s;
            declip::refineShortRuns(y, a, off, r0);
            CHECK(r0 == s);
        }
    }
}

TEST(declip_engine_contract) {
    declip::DeclipEngine e;
    CHECK(e.bypassed() && *e.parameter("strength") == 0.0);
    CHECK(!e.setParameter("max_iterations", 10.0).has_value());
    CHECK(!e.setParameter("max_iterations", 100.5).has_value());
    CHECK(e.configure(kFs, 2).has_value());
    const auto caps = e.capabilities();
    CHECK(caps.id == "cw.declip" && caps.estimatesMissingData && !caps.generative);
    auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 2.0, 95);
    AudioBuffer y = clean;
    for (int c = 0; c < 2; ++c) y.channel(c) = clipAt(clean.channel(c), 0.3);
    const auto det = e.detect(y);
    CHECK(det.events.size() > 10);
    AudioBuffer out;
    CHECK(e.process(y, det, out).has_value() && out.channel(0) == y.channel(0));
    e.setBypassed(false);
    CHECK(e.setParameter("strength", 100.0).has_value());
    auto r = e.process(y, det, out);
    CHECK(r.has_value() && r->samplesEstimated > 0);
    CHECK(sdr(clean.channel(0), out.channel(0)) > sdr(clean.channel(0), y.channel(0)));
    for (const auto& n : r->notes) INFO("%s", n.c_str());
    // clean music: no events, nothing changes
    const auto d2 = e.detect(clean);
    CHECK(d2.events.empty());
    CHECK(e.process(clean, d2, out).has_value() && out.channel(1) == clean.channel(1));
    e.reset();
    CHECK(e.bypassed());
}

// ---------------------------------------------------------------- stereo / phase

namespace {
AudioBuffer independentStereo(lab::Material m, double secs, std::uint64_t seed) {
    AudioBuffer b(2, 0, kFs);
    auto l = lab::makeClean(m, kFs, secs, seed), r = lab::makeClean(m, kFs, secs, seed + 1000);
    AudioBuffer o(2, l.size(), kFs);
    o.channel(0) = l;
    o.channel(1) = r;
    return o;
}
// shared bass line in both channels (a centred 808-like sub), so the low band is correlated as in real mixes
void addCentredBass(AudioBuffer& b) {
    for (std::size_t i = 0; i < b.frames(); ++i) {
        const double t = static_cast<double>(i) / kFs;
        const double env = 0.5 + 0.5 * std::sin(2.0 * 3.141592653589793 * 0.5 * t);
        const double v = 0.2 * env * std::sin(2.0 * 3.141592653589793 * 55.0 * t);
        b.channel(0)[i] += v;
        b.channel(1)[i] += v;
    }
}
double channelSdr(const std::vector<double>& ref, const std::vector<double>& est, std::size_t skipEnd = 0) {
    double s = 0.0, e = 0.0;
    for (std::size_t i = 0; i + skipEnd < ref.size(); ++i) { s += ref[i] * ref[i]; e += (ref[i] - est[i]) * (ref[i] - est[i]); }
    return db(s / std::max(e, 1e-300));
}
std::size_t kindCount(const DetectionResult& d, const char* k) {
    return static_cast<std::size_t>(std::count_if(d.events.begin(), d.events.end(), [&](const DetectedEvent& e) { return e.kind == k; }));
}
} // namespace

TEST(stereo_clean_mixes_raise_nothing) {
    stereo::StereoEngine e;
    (void)e.configure(kFs, 2);
    struct Case { const char* label; AudioBuffer b; };
    std::vector<Case> cases;
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::Mix}) {
        auto b = lab::makeCleanStereo(m, kFs, 8.0, 101);
        addCentredBass(b);
        cases.push_back({lab::toString(m), b});
    }
    cases.push_back({"independent L/R (very wide)", independentStereo(lab::Material::Mix, 8.0, 102)});
    {
        auto mono = lab::makeCleanStereo(lab::Material::Mix, kFs, 8.0, 103);
        mono.channel(1) = mono.channel(0);
        cases.push_back({"dual mono", mono});
    }
    for (auto& c : cases) {
        const auto d = e.detect(c.b);
        INFO("%-28s corr %.2f (best %.2f at %+.0f), bass %.2f, width %.1f dB, mono loss %.1f dB -> %zu events", c.label,
             d.diagnostics.at("correlation"), d.diagnostics.at("best_correlation"), d.diagnostics.at("best_lag_samples"),
             d.diagnostics.at("bass_correlation"), d.diagnostics.at("width_db"), d.diagnostics.at("mono_loss_db"), d.events.size());
        CHECK(d.events.empty());
    }
}

TEST(stereo_finds_and_fixes_polarity_delay_and_bass_phase) {
    auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 8.0, 105);
    addCentredBass(clean);
    stereo::StereoEngine e;
    (void)e.configure(kFs, 2);
    (void)e.setParameter("apply_fixes", 1.0);
    e.setBypassed(false);
    const auto cfg = e.config();

    // 1. polarity
    {
        AudioBuffer bad = clean;
        bad.channel(1) = stereo::invertPolarity(clean.channel(1));
        const auto d = e.detect(bad);
        CHECK(kindCount(d, "polarity-inverted") == 1 && d.events.size() == 1);
        AudioBuffer out;
        auto r = e.process(bad, d, out);
        CHECK(r.has_value() && out.channel(1) == clean.channel(1) && out.channel(0) == clean.channel(0));
        INFO("polarity: corr %.2f, bass %.2f -> detected and restored bit-exactly", d.diagnostics.at("correlation"),
             d.diagnostics.at("bass_correlation"));
    }
    // 2. whole-channel delay (R late by 12 and by 48 samples; L late by 30)
    for (long lag : {12L, 48L, -30L}) {
        AudioBuffer bad = clean;
        const std::size_t d0 = static_cast<std::size_t>(std::labs(lag));
        auto& late = lag > 0 ? bad.channel(1) : bad.channel(0);
        const auto& src = lag > 0 ? clean.channel(1) : clean.channel(0);
        for (std::size_t i = 0; i < late.size(); ++i) late[i] = i >= d0 ? src[i - d0] : 0.0;
        const auto d = e.detect(bad);
        CHECK(kindCount(d, "channel-delay") == 1);
        CHECK(d.diagnostics.at("best_lag_samples") == static_cast<double>(lag));
        AudioBuffer out;
        CHECK(e.process(bad, d, out).has_value());
        const int ch = lag > 0 ? 1 : 0;
        const double s = channelSdr(clean.channel(ch), out.channel(ch), d0);
        INFO("delay %+ld samples: found %+.0f (corr %.2f -> %.2f); late channel restored to %.0f dB SDR (except its last %zu samples)",
             lag, d.diagnostics.at("best_lag_samples"), d.diagnostics.at("correlation"), d.diagnostics.at("best_correlation"), s, d0);
        CHECK(s > 200.0);
    }
    // 3. bass out of phase in R only
    {
        AudioBuffer bad = clean;
        bad.channel(1) = stereo::flipBassPhase(clean.channel(1), kFs, cfg);
        const auto d = e.detect(bad);
        CHECK(kindCount(d, "bass-out-of-phase") == 1 && kindCount(d, "polarity-inverted") == 0);
        AudioBuffer out;
        CHECK(e.process(bad, d, out).has_value());
        const double s = channelSdr(clean.channel(1), out.channel(1));
        const auto after = e.detect(out);
        INFO("bass out of phase: bass corr %.2f -> %.2f after the fix; R restored to %.1f dB SDR; mono loss %.1f -> %.1f dB",
             d.diagnostics.at("bass_correlation"), after.diagnostics.at("bass_correlation"), s, d.diagnostics.at("mono_loss_db"),
             after.diagnostics.at("mono_loss_db"));
        CHECK(after.diagnostics.at("bass_correlation") > 0.9);
        // Below 150 Hz the fix is the exact inverse; in the 150-200 Hz sweep the lab defect and the fix both rotate
        // forward (180 -> 0 degrees), so there the restored phase is off by up to 2 x the sweep. Measured 35.1 dB.
        CHECK(s > 30.0);
        CHECK(after.events.empty());
    }
}

TEST(stereo_engine_contract) {
    stereo::StereoEngine e;
    CHECK(e.bypassed() && *e.parameter("apply_fixes") == 0.0);
    CHECK(!e.setParameter("apply_fixes", 0.5).has_value());
    CHECK(e.configure(kFs, 2).has_value());
    auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 107);
    addCentredBass(clean);
    AudioBuffer bad = clean;
    bad.channel(1) = stereo::invertPolarity(clean.channel(1));
    const auto d = e.detect(bad);
    AudioBuffer out;
    CHECK(e.process(bad, d, out).has_value() && out.channel(1) == bad.channel(1)); // bypassed
    e.setBypassed(false);
    CHECK(e.process(bad, d, out).has_value() && out.channel(1) == bad.channel(1)); // apply_fixes 0
    // mono input: nothing to analyse
    AudioBuffer mono(1, 1000, kFs);
    CHECK(e.detect(mono).events.empty());
    CHECK(e.deserialize(e.serialize()).has_value());
    e.reset();
    CHECK(e.bypassed());
}
