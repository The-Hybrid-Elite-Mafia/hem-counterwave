// Phase I ground truth: noise floor engine (cw.denoise).
// Every defect is synthetic and known exactly; gates sit below the values measured on 2026-12-12 (printed by INFO).
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/numerics/StreamingStft.h"
#include "engines/air/Air.h"
#include "engines/defizz/Defizz.h"
#include "engines/denoise/Denoise.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;

double energyOf(const std::vector<double>& v) {
    double s = 0.0;
    for (double x : v) s += x * x;
    return s;
}
double diffEnergy(const std::vector<double>& a, const std::vector<double>& b) {
    double s = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) { const double d = a[i] - b[i]; s += d * d; }
    return s;
}
double db(double r) { return 10.0 * std::log10(std::max(r, 1e-300)); }
const char* name(lab::Material m) { return lab::toString(m); }

std::size_t countKind(const DetectionResult& d, const std::string& kind) {
    return static_cast<std::size_t>(std::count_if(d.events.begin(), d.events.end(), [&](const DetectedEvent& e) { return e.kind == kind; }));
}
} // namespace

// ---------------------------------------------------------------- numerics

TEST(streaming_stft_is_transparent) {
    std::vector<double> x(48000 + 37);
    lab::Rng rng(9);
    for (auto& v : x) v = rng.gaussian() * 0.1;
    for (std::size_t n : {256u, 2048u}) {
        const auto y = stft::transform(x, n, n / 4, [](std::size_t, std::vector<std::complex<double>>&) {});
        double m = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i) m = std::max(m, std::fabs(y[i] - x[i]));
        INFO("streaming STFT n=%zu: max reconstruction error %.2e", n, m);
        CHECK(y.size() == x.size());
        CHECK(m < 1e-12);
    }
    std::size_t frames = 0;
    stft::forEachFrame(x, 2048, 512, [&](std::size_t, const std::vector<std::complex<double>>&) { ++frames; });
    CHECK(frames == stft::frameCount(x.size(), 2048, 512));
}

TEST(exponential_integral_and_lsa_gain) {
    // reference values: scipy.special.exp1
    CHECK_NEAR(denoise::expint1(0.01), 4.037929576538114, 1e-12);
    CHECK_NEAR(denoise::expint1(0.5), 0.5597735947761608, 1e-13);
    CHECK_NEAR(denoise::expint1(1.0), 0.21938393439552029, 1e-13);
    CHECK_NEAR(denoise::expint1(5.0), 0.001148295591275326, 1e-15);
    CHECK_NEAR(denoise::expint1(30.0), 3.021552010688813e-15, 1e-25);
    // LSA: high a-posteriori SNR tends to the Wiener gain xi/(1+xi); gain never exceeds 1
    CHECK_NEAR(denoise::lsaGain(3.0, 1e4), 0.75, 1e-4);
    CHECK(denoise::lsaGain(0.01, 0.5) <= 1.0);
    CHECK(denoise::lsaGain(0.01, 0.5) < denoise::lsaGain(1.0, 2.0));
    CHECK(denoise::lsaGain(10.0, 11.0) > 0.9);
}

TEST(noise_tracker_bias_is_calibrated) {
    // noise only: the estimate must land on the true level (the bias factor is measured, not assumed)
    for (bool pink : {false, true}) {
        AudioBuffer like(1, static_cast<std::size_t>(10.0 * kFs), kFs);
        for (auto& v : like.channel(0)) v = 0.1;
        const auto hiss = lab::makeHiss(like, -40.0, pink, 0.0, pink ? 77 : 78);
        const auto cfg = denoise::configForRate(kFs);
        const auto p = denoise::estimateNoise(hiss.channel(0), kFs, cfg);
        const double truth = db(energyOf(hiss.channel(0)) / static_cast<double>(hiss.frames()));
        INFO("%s noise alone: true %.2f dBFS, estimated %.2f dBFS (bias factor %.3f), stationary fraction %.2f",
             pink ? "pink " : "white", truth, p.noiseRmsDbfs, p.bias, p.stationaryFraction);
        CHECK(std::fabs(p.noiseRmsDbfs - truth) < 1.5);
        CHECK(p.stationaryFraction > 0.9);
    }
}

// ---------------------------------------------------------------- noise floor removal

TEST(denoise_removes_hiss_and_keeps_music) {
    // expectConfirm: the hiss is exposed (the music leaves gaps where it can be heard and measured). Where it is hidden
    // in a denser layer the engine must abstain and leave the audio untouched, or (repair list item 3, hidden-floor search) find it
    // and lower the error by more than 3 dB: the lab plucks ring continuously, and the
    // lab mix carries a continuous 16th-note hi-hat bed whose troughs are themselves steady noise (measured: even a hiss
    // only 10 dB below the music is confirmed in just 25% of the bins). Separating hiss from a hi-hat bed is a known
    // limit of this engine.
    struct Case { lab::Material m; double levelDb; bool pink; double drift; bool expectConfirm; };
    const Case cases[] = {
        {lab::Material::HarmonicVoice, -30.0, false, 0.0, true}, {lab::Material::HarmonicVoice, -35.0, true, 0.3, true},
        {lab::Material::PluckedString, -30.0, false, 0.0, false}, {lab::Material::Mix, -30.0, false, 0.0, false},
        {lab::Material::Mix, -10.0, false, 0.0, false},
    };
    for (const auto& cs : cases) {
        const auto clean = lab::makeCleanStereo(cs.m, kFs, 10.0, 61);
        const auto hiss = lab::makeHiss(clean, cs.levelDb, cs.pink, cs.drift, 62);
        AudioBuffer dirty = clean;
        lab::addInto(dirty, hiss);
        const double trueFloor = db(energyOf(hiss.channel(0)) / static_cast<double>(hiss.frames()));

        denoise::DenoiseEngine e;
        CHECK(e.configure(kFs, 2).has_value());
        (void)e.setParameter("strength", 100.0);
        e.setBypassed(false);
        const auto det = e.detect(dirty);
        const std::size_t confirmed = countKind(det, "noise-floor");
        if (!cs.expectConfirm) {
            AudioBuffer out;
            auto r = e.process(dirty, det, out);
            // repair list, item 3 (owner's decision, 2026-12-24): with the hidden-floor search on, the engine may now find this hiss.
            // It must then either leave the audio untouched, as before, or really remove hiss: the error against the
            // clean original, measured on what the engine put out, down by more than 3 dB. Acting for less is a fail.
            double errIn = 0, errOut = 0;
            const bool haveOut = out.channels() == dirty.channels() && out.frames() == dirty.frames();
            for (int c = 0; c < 2; ++c) {
                errIn += diffEnergy(dirty.channel(c), clean.channel(c));
                errOut += haveOut ? diffEnergy(out.channel(c), clean.channel(c)) : diffEnergy(dirty.channel(c), clean.channel(c));
            }
            const double gainDb = db(errIn / std::max(errOut, 1e-300));
            INFO("%-15s %s hiss %.0f dB re music (true floor %.1f dBFS): hidden; %zu confirmed, exposed %.2f, %llu samples "
                 "changed, error against the clean original down %.2f dB",
                 name(cs.m), cs.pink ? "pink " : "white", cs.levelDb, trueFloor, confirmed, det.diagnostics.at("exposed_fraction_ch0"),
                 static_cast<unsigned long long>(r ? r->samplesModified : 0), gainDb);
            CHECK(confirmed == 0 || gainDb > 3.0);
            CHECK(r.has_value() && (r->samplesModified == 0 || gainDb > 3.0));
            continue;
        }
        CHECK(confirmed == 2);
        const auto cfg = e.config();
        double nIn = 0, nOut = 0, mE = 0, mChange = 0, totErrIn = 0, totErrOut = 0;
        for (int c = 0; c < 2; ++c) {
            const auto p = denoise::estimateNoise(dirty.channel(c), kFs, cfg);
            const auto r = denoise::denoiseChannel(dirty.channel(c), p, cfg, 1.0, {&clean.channel(c), &hiss.channel(c)});
            nIn += energyOf(hiss.channel(c));
            nOut += energyOf(r[2]);
            mE += energyOf(clean.channel(c));
            mChange += diffEnergy(r[1], clean.channel(c));
            totErrIn += diffEnergy(dirty.channel(c), clean.channel(c));
            totErrOut += diffEnergy(r[0], clean.channel(c));
        }
        const double noiseDown = db(nIn / nOut), musicChange = db(mChange / mE), totalGain = db(totErrIn / totErrOut);
        INFO("%-15s %s hiss %.0f dB re music%s: floor %.1f dBFS true / %.1f estimated (exposed %.2f); noise down %.1f dB, "
             "music changed %.1f dB re music, total error down %.1f dB",
             name(cs.m), cs.pink ? "pink " : "white", cs.levelDb, cs.drift > 0 ? " (drifting)" : "", trueFloor,
             det.diagnostics.at("noise_rms_dbfs"), det.diagnostics.at("exposed_fraction_ch0"), noiseDown, musicChange, totalGain);
        CHECK(std::fabs(det.diagnostics.at("noise_rms_dbfs") - trueFloor) < 3.0);
        CHECK(noiseDown > 5.0);
        CHECK(musicChange < -25.0);
        CHECK(totalGain > 3.0);
    }
}

TEST(denoise_leaves_clean_music_alone) {
    // The lab harmonic voice is not in this list on purpose: it carries a constant white noise bed (DegradationLab,
    // 0.002 x Gaussian before normalisation), which the engine correctly reports as a floor. The hi-hats are the
    // adversarial case: a continuous noise texture that is music.
    for (auto m : {lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 10.0, 63);
        denoise::DenoiseEngine e;
        (void)e.configure(kFs, 2);
        (void)e.setParameter("strength", 100.0);
        e.setBypassed(false);
        const auto det = e.detect(clean);
        INFO("%-15s clean: %zu confirmed floor events, stationary fraction %.2f / %.2f, exposed %.2f / %.2f", name(m),
             countKind(det, "noise-floor"), det.diagnostics.at("stationary_fraction_ch0"), det.diagnostics.at("stationary_fraction_ch1"),
             det.diagnostics.at("exposed_fraction_ch0"), det.diagnostics.at("exposed_fraction_ch1"));
        CHECK(countKind(det, "noise-floor") == 0);
        AudioBuffer out;
        auto r = e.process(clean, det, out);
        CHECK(r.has_value());
        CHECK(r->samplesModified == 0);
        CHECK(out.channel(0) == clean.channel(0) && out.channel(1) == clean.channel(1));
    }
}

TEST(denoise_never_worsens_hiss_under_hats_and_leaves_40s_of_clean_music_alone) {
    // v1.3.1 (Different Devils test): hiss only above 6 kHz under dense hi-hats. The denoiser may abstain (it cannot
    // tell a steady hiss from a steady hi-hat texture there), but if it acts it must lower the error, and 40 s of clean
    // lab music stays unconfirmed. A whole-song "tail" test tried for this case confirmed hats + hiss and took 6 dB
    // off the hats (error -11.9 -> -5.6 dB), so it was dropped; this test pins that.
    const double secs = 40.0;
    auto clean = lab::makeCleanStereo(lab::Material::PluckedString, kFs, secs, 71);
    {
        const auto hats = lab::makeCleanStereo(lab::Material::HiHats, kFs, secs, 72);
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < clean.frames(); ++i) clean.channel(c)[i] = 0.5 * (clean.channel(c)[i] + hats.channel(c)[i]);
    }
    double rms = 0.0;
    for (int c = 0; c < 2; ++c) rms += energyOf(clean.channel(c));
    rms = std::sqrt(rms / (2.0 * static_cast<double>(clean.frames())));
    denoise::DenoiseEngine e;
    (void)e.configure(kFs, 2);
    (void)e.setParameter("strength", 100.0);
    e.setBypassed(false);
    for (double levelDb : {-30.0, -15.0}) {
        AudioBuffer noisy = clean;
        std::uint64_t st = 0x9E3779B97F4A7C15ull;
        for (int c = 0; c < 2; ++c) {
            std::vector<double> w(clean.frames());
            for (auto& v : w) { // uniform white noise, then everything under 6 kHz removed
                st = st * 6364136223846793005ull + 1442695040888963407ull;
                v = static_cast<double>(st >> 11) / 9007199254740992.0 - 0.5;
            }
            const std::size_t n = 2048, cut = static_cast<std::size_t>(6000.0 / kFs * static_cast<double>(n));
            auto h = stft::transform(w, n, n / 4, [&](std::size_t, std::vector<std::complex<double>>& X) {
                for (std::size_t k = 0; k < cut; ++k) X[k] = 0.0;
            });
            const double hr = std::sqrt(energyOf(h) / static_cast<double>(h.size()));
            for (std::size_t i = 0; i < h.size(); ++i) noisy.channel(c)[i] += rms * std::pow(10.0, levelDb / 20.0) * h[i] / hr;
        }
        const auto det = e.detect(noisy);
        AudioBuffer out;
        auto r = e.process(noisy, det, out);
        CHECK(r.has_value());
        double before = 0.0, after = 0.0;
        for (int c = 0; c < 2; ++c) { before += diffEnergy(noisy.channel(c), clean.channel(c)); after += diffEnergy(out.channel(c), clean.channel(c)); }
        INFO("plucks + hats + hiss above 6 kHz at %.0f dB: %zu confirmed floor events, error vs clean %.2f -> %.2f dB", levelDb,
             countKind(det, "noise-floor"), db(before / energyOf(clean.channel(0))), db(after / energyOf(clean.channel(0))));
        CHECK(after <= before * 1.001);
    }
    for (auto m : {lab::Material::Mix, lab::Material::PluckedString}) {
        const auto c40 = lab::makeCleanStereo(m, kFs, secs, 73);
        const auto d = e.detect(c40);
        INFO("40 s clean %s: %zu confirmed floor events", name(m), countKind(d, "noise-floor"));
        CHECK(countKind(d, "noise-floor") == 0);
    }
}

TEST(denoise_confirms_hiss_on_short_clips) {
    // v1.3.1 (QA harness): on clips under ~8 s the blocks near the ends (cut-short minimum window, smoothing start-up)
    // made a real hiss floor look non-stationary and unexposed; 3-8 s clips of a held note in hiss were never cleaned.
    for (double secs : {3.0, 5.0, 8.0}) {
        AudioBuffer x(1, static_cast<std::size_t>(secs * kFs), kFs);
        std::uint64_t st = 0x2545F4914F6CDD1Dull;
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double t = static_cast<double>(i) / kFs;
            double v = 0.0;
            for (int h = 1; h <= 3; ++h) v += 0.3 / h * std::sin(2.0 * 3.141592653589793 * 196.0 * h * t);
            st = st * 6364136223846793005ull + 1442695040888963407ull;
            v += 0.03 * 1.7320508 * 2.0 * (static_cast<double>(st >> 11) / 9007199254740992.0 - 0.5);
            x.channel(0)[i] = v;
        }
        denoise::DenoiseEngine e;
        (void)e.configure(kFs, 1);
        const auto d = e.detect(x);
        INFO("%.0f s held note in hiss: %zu confirmed floor events, exposed %.2f", secs, countKind(d, "noise-floor"),
             d.diagnostics.at("exposed_fraction_ch0"));
        CHECK(countKind(d, "noise-floor") == 1);
    }
}

TEST(denoise_engine_contract) {
    denoise::DenoiseEngine e;
    CHECK(e.bypassed());
    CHECK(*e.parameter("strength") == 0.0);
    CHECK(!e.setParameter("strength", 101.0).has_value());
    CHECK(!e.setParameter("reduction_db", 1.0).has_value());
    CHECK(!e.setParameter("force", 0.5).has_value());
    CHECK(!e.configure(1000.0, 2).has_value());
    CHECK(e.configure(kFs, 2).has_value());
    const auto caps = e.capabilities();
    CHECK(caps.id == "cw.denoise" && caps.modifiesAudio && !caps.generative && !caps.realtimeCapable);

    const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 5);
    AudioBuffer dirty = clean;
    lab::addInto(dirty, lab::makeHiss(clean, -30.0, false, 0.0, 6));
    const auto det = e.detect(dirty);
    CHECK(countKind(det, "noise-floor") == 2);
    AudioBuffer out;
    // bypassed and strength 0 are bit-exact
    CHECK(e.process(dirty, det, out).has_value());
    CHECK(out.channel(0) == dirty.channel(0));
    e.setBypassed(false);
    CHECK(e.process(dirty, det, out).has_value());
    CHECK(out.channel(1) == dirty.channel(1));
    // engaged: never adds energy overall
    CHECK(e.setParameter("strength", 100.0).has_value());
    auto r = e.process(dirty, det, out);
    CHECK(r.has_value() && r->samplesModified > 0 && r->eventsRepaired == 2);
    CHECK(energyOf(out.channel(0)) < energyOf(dirty.channel(0)));
    for (const auto& n : r->notes) INFO("%s", n.c_str());
    CHECK(e.deserialize(e.serialize()).has_value());
    // force = 1 offers an unconfirmed floor for repair (manual override); by default it is report-only
    const auto mix = lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 7);
    CHECK(countKind(e.detect(mix), "noise-floor") == 0);
    CHECK(e.setParameter("force", 1.0).has_value());
    CHECK(countKind(e.detect(mix), "noise-floor") == 2);
    e.reset();
    CHECK(e.bypassed() && *e.parameter("strength") == 0.0 && *e.parameter("force") == 0.0);
}

// ---------------------------------------------------------------- fizz (band-energy flicker)

namespace {
AudioBuffer diffOf(const AudioBuffer& a, const AudioBuffer& b) {
    AudioBuffer d = a;
    for (int c = 0; c < d.channels(); ++c)
        for (std::size_t i = 0; i < d.frames(); ++i) d.channel(c)[i] -= b.channel(c)[i];
    return d;
}
double totalEnergy(const AudioBuffer& a) {
    double s = 0.0;
    for (int c = 0; c < a.channels(); ++c) s += energyOf(a.channel(c));
    return s;
}
} // namespace

TEST(defizz_abstains_on_clean_music) {
    defizz::DefizzEngine e;
    (void)e.configure(kFs, 2);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 10.0, 71);
        const auto det = e.detect(clean);
        INFO("%-15s clean: fizz index %.2f%% / %.2f%% (chance on white noise %.2f%%), %zu confirmed", name(m),
             det.diagnostics.at("fizz_index_pct_ch0"), det.diagnostics.at("fizz_index_pct_ch1"), det.diagnostics.at("chance_index_pct"),
             countKind(det, "fizz"));
        CHECK(countKind(det, "fizz") == 0);
        // forced repair on clean music (what a wrong approval would cost)
        AudioBuffer forced = clean;
        for (int c = 0; c < 2; ++c) forced.channel(c) = defizz::defizzChannel(clean.channel(c), kFs, e.config(), 1.0);
        const double dmg = db(totalEnergy(diffOf(forced, clean)) / totalEnergy(clean));
        INFO("%-15s clean, forced repair at full strength: change %.1f dB re music", name(m), dmg);
        CHECK(dmg < -25.0);
    }
}

TEST(defizz_lowers_band_flicker) {
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 10.0, 73);
        const auto fizzy = lab::applyFizz(clean, 4.0, 5000.0, 74);
        defizz::DefizzEngine e;
        (void)e.configure(kFs, 2);
        const auto det = e.detect(fizzy);
        CHECK(countKind(det, "fizz") == 2);
        (void)e.setParameter("strength", 100.0);
        e.setBypassed(false);
        AudioBuffer out;
        auto r = e.process(fizzy, det, out);
        CHECK(r.has_value());
        const auto eIn = diffOf(fizzy, clean), eOut = diffOf(out, clean);
        const double hfIn = lab::bandEnergy(eIn, 4000.0, 20000.0), hfOut = lab::bandEnergy(eOut, 4000.0, 20000.0);
        const double lfChange = lab::bandEnergy(diffOf(out, fizzy), 20.0, 3000.0);
        const double red = db(hfIn / hfOut), lf = db(lfChange / totalEnergy(clean));
        INFO("%-15s fizz 4 dB above 5 kHz: index %.2f%% (chance %.2f%%); flicker error 4-20 kHz down %.2f dB; change below 3 kHz "
             "%.1f dB re music; %s",
             name(m), det.diagnostics.at("fizz_index_pct_ch0"), det.diagnostics.at("chance_index_pct"), red, lf,
             r && !r->notes.empty() ? r->notes[0].c_str() : "");
        // Measured 2026-12-12: voice 3.3 dB, hi-hats 0.55 dB, mix 0.58 dB. In the hi-hat material most frames sit
        // inside an attack's protected zone (16ths at 140 BPM), and a noise-like band varies by itself, so little of
        // the flicker is separable there. Gates sit below the measurements.
        CHECK(red > (m == lab::Material::HarmonicVoice ? 2.5 : 0.3));
        CHECK(lf < -60.0);
    }
}

TEST(defizz_engine_contract) {
    defizz::DefizzEngine e;
    CHECK(e.bypassed() && *e.parameter("strength") == 0.0);
    CHECK(!e.setParameter("threshold_db", 0.5).has_value());
    CHECK(!e.setParameter("low_hz", 500.0).has_value());
    CHECK(!e.configure(8000.0, 2).has_value());
    CHECK(e.configure(kFs, 2).has_value());
    const auto caps = e.capabilities();
    CHECK(caps.id == "cw.defizz" && caps.modifiesAudio && !caps.generative && !caps.estimatesMissingData);
    const auto fizzy = lab::applyFizz(lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 4.0, 9), 4.0, 5000.0, 10);
    const auto det = e.detect(fizzy);
    CHECK(countKind(det, "fizz") == 2);
    AudioBuffer out;
    CHECK(e.process(fizzy, det, out).has_value());
    CHECK(out.channel(0) == fizzy.channel(0));
    e.setBypassed(false);
    CHECK(e.setParameter("strength", 100.0).has_value());
    auto r = e.process(fizzy, det, out);
    CHECK(r.has_value() && r->samplesModified > 0);
    CHECK(totalEnergy(out) < totalEnergy(fizzy));
    CHECK(e.deserialize(e.serialize()).has_value());
    e.reset();
    CHECK(e.bypassed() && *e.parameter("strength") == 0.0);
}

// ---------------------------------------------------------------- air (band limit)

namespace {
// Mean log-spectral distance (dB) between ref and test in [loHz, hiHz), over frames where ref has energy there.
double lsdDb(const std::vector<double>& ref, const std::vector<double>& test, double fs, double loHz, double hiHz) {
    const std::size_t n = 2048;
    std::vector<std::vector<double>> pr, pt;
    const auto k0 = static_cast<std::size_t>(std::ceil(loHz * n / fs)), k1 = static_cast<std::size_t>(hiHz * n / fs);
    auto grab = [&](const std::vector<double>& x, std::vector<std::vector<double>>& dst) {
        stft::forEachFrame(x, n, n / 4, [&](std::size_t, const std::vector<std::complex<double>>& X) {
            std::vector<double> v;
            for (std::size_t k = k0; k < k1; ++k) v.push_back(std::norm(X[k]));
            dst.push_back(std::move(v));
        });
    };
    grab(ref, pr);
    grab(test, pt);
    double mean = 0.0, emax = 0.0;
    std::size_t cnt = 0;
    std::vector<double> fe(pr.size(), 0.0);
    for (std::size_t f = 0; f < pr.size(); ++f) {
        for (double v : pr[f]) { mean += v; fe[f] += v; ++cnt; }
        emax = std::max(emax, fe[f]);
    }
    const double eps = 1e-6 * mean / static_cast<double>(std::max<std::size_t>(cnt, 1));
    double sum = 0.0;
    std::size_t frames = 0;
    for (std::size_t f = 0; f < pr.size(); ++f) {
        if (fe[f] < 1e-4 * emax) continue;
        double s = 0.0;
        for (std::size_t k = 0; k < pr[f].size(); ++k) {
            const double d = 10.0 * std::log10(pr[f][k] + eps) - 10.0 * std::log10(pt[f][k] + eps);
            s += d * d;
        }
        sum += std::sqrt(s / static_cast<double>(pr[f].size()));
        ++frames;
    }
    return frames ? sum / static_cast<double>(frames) : 0.0;
}
} // namespace

TEST(air_finds_band_limits_and_ignores_natural_rolloff) {
    air::AirEngine e;
    (void)e.configure(kFs, 2);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 8.0, 81);
        const auto det = e.detect(clean);
        INFO("%-15s full band: largest 1/6-octave drop %.1f dB at %.0f Hz, slope %.1f dB/oct, air ratio %.1f dB -> %zu band limits",
             name(m), det.diagnostics.at("largest_drop_db_ch0"), det.diagnostics.at("largest_drop_at_hz_ch0"),
             det.diagnostics.at("treble_slope_db_per_oct_ch0"), det.diagnostics.at("air_ratio_db_ch0"), countKind(det, "band-limit"));
        CHECK(countKind(det, "band-limit") == 0);
        // The lab voice has nothing above ~7 kHz but its faint noise bed, so low-passing it removes almost nothing;
        // it only serves as the steep natural roll-off case above (31 dB/octave, must not count as a band limit).
        if (m == lab::Material::HarmonicVoice) continue;
        for (double fc : {11000.0, 16000.0}) {
            const auto lp = lab::applyLowpass(clean, fc);
            const auto d2 = e.detect(lp);
            INFO("%-15s low-passed at %.0f Hz: cutoff found at %.0f Hz (drop %.1f dB)", name(m), fc, d2.diagnostics.at("cutoff_hz_ch0"),
                 d2.diagnostics.at("largest_drop_db_ch0"));
            CHECK(countKind(d2, "band-limit") == 2);
            CHECK(std::fabs(d2.diagnostics.at("cutoff_hz_ch0") - fc) < 0.05 * fc);
        }
    }
}

TEST(air_rebuild_is_closer_to_the_lost_band_and_leaves_the_rest) {
    for (auto m : {lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 8.0, 83);
        const double fc = 11000.0;
        const auto lp = lab::applyLowpass(clean, fc);
        air::AirEngine e;
        (void)e.configure(kFs, 2);
        const auto det = e.detect(lp);
        CHECK(countKind(det, "band-limit") == 2);
        (void)e.setParameter("strength", 100.0);
        e.setBypassed(false);
        AudioBuffer out;
        auto r = e.process(lp, det, out);
        CHECK(r.has_value() && r->samplesEstimated > 0);
        const double top = 0.95 * fc * 2.0 > 20000.0 ? 20000.0 : 0.95 * fc * 2.0;
        const double lsdBefore = lsdDb(clean.channel(0), lp.channel(0), kFs, fc * 1.06, top);
        const double lsdAfter = lsdDb(clean.channel(0), out.channel(0), kFs, fc * 1.06, top);
        const double bandRatio = db(lab::bandEnergy(out, fc * 1.06, top) / lab::bandEnergy(clean, fc * 1.06, top));
        const double lowChange = db(lab::bandEnergy(diffOf(out, lp), 20.0, 0.9 * fc) / totalEnergy(clean));
        INFO("%-15s cut at 11 kHz: log-spectral distance in the lost band %.1f dB -> %.1f dB with the rebuild; rebuilt band "
             "level %.1f dB re the original; change below 9.9 kHz %.1f dB re music; %s",
             name(m), lsdBefore, lsdAfter, bandRatio, lowChange, r && !r->notes.empty() ? r->notes[0].c_str() : "");
        CHECK(lsdAfter < lsdBefore - 10.0);
        CHECK(std::fabs(bandRatio) < 9.0);
        CHECK(lowChange < -65.0);
    }
}

TEST(air_engine_contract) {
    air::AirEngine e;
    CHECK(e.bypassed() && *e.parameter("strength") == 0.0);
    const auto caps = e.capabilities();
    CHECK(caps.id == "cw.air" && caps.estimatesMissingData && !caps.generative);
    CHECK(!e.setParameter("level_db", 3.0).has_value());
    CHECK(!e.setParameter("max_hz", 30000.0).has_value());
    CHECK(e.configure(kFs, 2).has_value());
    const auto lp = lab::applyLowpass(lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 85), 12000.0);
    const auto det = e.detect(lp);
    AudioBuffer out;
    CHECK(e.process(lp, det, out).has_value());
    CHECK(out.channel(0) == lp.channel(0));
    e.setBypassed(false);
    CHECK(e.setParameter("strength", 100.0).has_value());
    auto r = e.process(lp, det, out);
    CHECK(r.has_value() && r->samplesEstimated > 0);
    bool labelled = false;
    for (const auto& n : r->notes) labelled |= n.find("SYNTHESISED") != std::string::npos;
    CHECK(labelled);
    // a full-band file gets no event and therefore no rebuild
    const auto full = lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 86);
    const auto d2 = e.detect(full);
    CHECK(e.process(full, d2, out).has_value() && out.channel(1) == full.channel(1));
    CHECK(e.deserialize(e.serialize()).has_value());
    e.reset();
    CHECK(e.bypassed() && *e.parameter("strength") == 0.0);
}
