// Phase D ground-truth tests for the HEM Continuum auto-chain (stages 1-5, presets, DIFFERENCE safety check).
// Each defect is synthetic and known exactly, so every claim is scored against the clean reference.
// Gates are set below the values measured on 2026-12-11 (printed by INFO); they are regression floors, not targets.
#include "core/audio/WavFile.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/numerics/Stft.h"
#include "core/validation/Metrics.h"
#include "engines/clean/AutoChain.h"
#include "engines/clean/CleanStages.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;

double db(double r) { return 10.0 * std::log10(std::max(r, 1e-30)); }

AudioBuffer diff(const AudioBuffer& a, const AudioBuffer& b) {
    AudioBuffer d(a.channels(), a.frames(), a.sampleRate());
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) d.channel(c)[i] = a.channel(c)[i] - b.channel(c)[i];
    return d;
}

// Settings with only the listed stage switched on.
clean::ChainSettings only(int stage, clean::Preset p) {
    auto s = clean::presetSettings(p);
    for (int k = 1; k <= 5; ++k) s.enableStage[k] = (k == stage);
    return s;
}

AudioBuffer run(const AudioBuffer& in, const clean::ChainSettings& s, clean::ChainReport* rep = nullptr) {
    AudioBuffer out;
    auto r = clean::runAutoChain(in, s, out);
    CHECK(r.has_value());
    if (r && rep) *rep = *r;
    return out;
}

// How much of a known defect was removed in a band: error energy before / after (dB, positive = better).
double removalDb(const AudioBuffer& clean, const AudioBuffer& dirty, const AudioBuffer& out, double lo, double hi) {
    return db(lab::bandEnergy(diff(dirty, clean), lo, hi) / lab::bandEnergy(diff(out, clean), lo, hi));
}
} // namespace

TEST(chain_stft_reconstructs_exactly) {
    lab::Rng rng(3);
    std::vector<double> x(48000 + 123);
    for (auto& v : x) v = rng.gaussian();
    for (std::size_t n : {std::size_t{1024}, std::size_t{2048}, std::size_t{4096}}) {
        auto s = stft::analyze(x, kFs, n, n / 4);
        auto y = stft::synthesize(s);
        double m = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i) m = std::max(m, std::fabs(x[i] - y[i]));
        INFO("STFT n=%zu: max reconstruction error %.3g", n, m);
        CHECK(m < 1e-12);
    }
}

TEST(chain_presets_order_and_mastering_bypass) {
    auto g = clean::presetSettings(clean::Preset::GentleClean);
    auto d = clean::presetSettings(clean::Preset::DeepClean);
    CHECK(g.presetName == "Gentle Clean");
    CHECK(d.presetName == "Deep Clean");
    CHECK(d.strength > g.strength);
    CHECK(g.masteringBypassed && d.masteringBypassed);
    CHECK(clean::parsePreset("gentle").has_value() && clean::parsePreset("DEEP").has_value() && !clean::parsePreset("loud").has_value());
    auto in = lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 2026);
    clean::ChainReport rep;
    run(in, g, &rep);
    CHECK(rep.stages.size() == 5);
    for (int k = 0; k < static_cast<int>(rep.stages.size()); ++k) CHECK(rep.stages[static_cast<std::size_t>(k)].index == k + 1);
    CHECK(rep.stages[0].status.find("skipped: no stems") == 0);
    CHECK(rep.masteringBypassed);
}

TEST(chain_strength_zero_is_bit_identical) {
    auto in = lab::makeCleanStereo(lab::Material::Mix, kFs, 3.0, 2026);
    auto s = clean::presetSettings(clean::Preset::DeepClean);
    s.strength = 0.0;
    auto out = run(in, s);
    CHECK(metrics::bitIdentical(in, out));
}

TEST(chain_stage2_removes_haze_and_shimmer) {
    for (auto m : {lab::Material::Mix, lab::Material::HarmonicVoice}) {
        auto clean = lab::makeCleanStereo(m, kFs, 8.0, 2026);
        auto dirty = clean;
        lab::addInto(dirty, lab::makeHaze(clean, -24.0, 11));
        lab::addInto(dirty, lab::makeShimmer(clean, -24.0, 12));
        double prev = 0.0;
        for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
            clean::ChainReport rep;
            auto out = run(dirty, only(2, p), &rep);
            const double rem = removalDb(clean, dirty, out, 3000.0, 16000.0);
            const double body = db(lab::bandEnergy(diff(out, dirty), 150.0, 2000.0) / lab::bandEnergy(clean, 150.0, 2000.0));
            INFO("%-15s %-12s haze+shimmer error 3-16 kHz reduced by %.1f dB; change below 2 kHz %.1f dB re clean; stage-2 strength %.2f",
                 lab::toString(m), clean::presetSettings(p).presetName.c_str(), rem, body, rep.stageStrength[0]);
            // Exposed haze (voice: haze is louder than the voice above 3 kHz) must come down clearly. In the dense mix
            // the haze sits 12 dB under hi-hats and plucks and is masked; removing more there would thin the hats
            // (measured 2026-12-11: 0.5 / 0.8 dB, while the hi-hat and pluck no-harm checks below stay clean).
            CHECK(rem > (m == lab::Material::Mix ? 0.3 : 1.5));
            CHECK(body < -40.0);
            CHECK(rem >= prev - 0.1); // Deep never removes less than Gentle
            prev = rem;
        }
    }
}

TEST(chain_stage3_tames_sibilance_and_spares_hihats) {
    auto voice = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 8.0, 2026);
    std::vector<std::pair<std::size_t, std::size_t>> regions;
    auto sib = lab::makeSibilance(voice, -6.0, 21, &regions);
    auto dirty = voice;
    lab::addInto(dirty, sib);
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        auto out = run(dirty, only(3, p));
        // Burst energy 4.5-12 kHz inside the burst regions, before vs after.
        double eb = 0.0, ea = 0.0, outsideChange = 0.0, outsideRef = 0.0;
        const auto d0 = lab::bandEnergy(dirty, 4500.0, 12000.0);
        (void)d0;
        for (int c = 0; c < 2; ++c) {
            std::vector<unsigned char> in(dirty.frames(), 0);
            for (auto [s, l] : regions)
                for (std::size_t i = s; i < s + l; ++i) in[i] = 1;
            for (std::size_t i = 0; i < dirty.frames(); ++i) {
                if (in[i]) { eb += sib.channel(c)[i] * sib.channel(c)[i]; const double r = out.channel(c)[i] - voice.channel(c)[i]; ea += r * r; }
                else { const double ch = out.channel(c)[i] - dirty.channel(c)[i]; outsideChange += ch * ch; outsideRef += voice.channel(c)[i] * voice.channel(c)[i]; }
            }
        }
        const double red = db(eb / ea);
        const double outside = db(outsideChange / outsideRef);
        INFO("%-12s sibilance burst error reduced by %.1f dB; change outside bursts %.1f dB re voice", clean::presetSettings(p).presetName.c_str(), red, outside);
        // v1.1.1: Gentle Clean never turns a top-end band of the clip down by more than 0.6 dB (whole clip) / 2.4 dB
        // (4 s phrase), so on this clip, where the bursts ARE most of the top end, it only takes the edge off. Deep
        // Clean may use up to 2 dB of burst credit and must still clearly tame them.
        CHECK(red > (p == clean::Preset::GentleClean ? 0.3 : 2.0));
        CHECK(outside < -30.0);
    }
    // Hi-hats alone (no voice): the consonant-aware gate must not treat them as sibilance.
    auto hats = lab::makeCleanStereo(lab::Material::HiHats, kFs, 8.0, 2026);
    clean::ChainReport rep;
    auto out = run(hats, only(3, clean::Preset::DeepClean), &rep);
    const double ch = db(lab::bandEnergy(diff(out, hats), 20.0, 20000.0) / lab::bandEnergy(hats, 20.0, 20000.0));
    INFO("hi-hats only, Deep Clean stage 3: change %.1f dB re signal, active frames %.3f", ch, rep.stages[2].numbers.empty() ? 0.0 : rep.stages[2].numbers[3].second);
    CHECK(ch < -40.0);
}

TEST(chain_stage4_cuts_ringing_but_not_notes) {
    auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 8.0, 2026);
    auto dirty = clean;
    auto whistle = lab::makeWhistle(clean, 3150.0, -14.0, 2.0, 4.0);
    lab::addInto(dirty, whistle);
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        auto out = run(dirty, only(4, p));
        const double red = removalDb(clean, dirty, out, 3000.0, 3300.0);
        INFO("%-12s whistle at 3150 Hz: error reduced by %.1f dB", clean::presetSettings(p).presetName.c_str(), red);
        CHECK(red > (p == clean::Preset::GentleClean ? 2.5 : 4.5)); // measured 2.9 / 5.4 dB
    }
    for (auto m : {lab::Material::Mix, lab::Material::HarmonicVoice, lab::Material::PluckedString}) {
        auto c = lab::makeCleanStereo(m, kFs, 8.0, 2026);
        clean::ChainReport rep;
        auto out = run(c, only(4, clean::Preset::DeepClean), &rep);
        const double ch = db(lab::bandEnergy(diff(out, c), 20.0, 20000.0) / lab::bandEnergy(c, 20.0, 20000.0));
        INFO("clean %-15s Deep Clean stage 4 change %.1f dB re signal", lab::toString(m), ch);
        CHECK(ch < -40.0);
    }
}

TEST(chain_stage5_conservative_declick_and_declip) {
    // Declick at the conservative threshold still fixes loud clicks and leaves clean material alone.
    auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 8.0, 2026);
    auto dirty = clean;
    lab::ClickSpec cs;
    cs.minAmplitude = 0.3;
    auto truth = lab::injectClicks(dirty, cs, 77);
    auto out = run(dirty, only(5, clean::Preset::GentleClean));
    std::vector<std::pair<std::size_t, std::size_t>> reg;
    for (const auto& t : truth)
        if (t.channel == 0) reg.push_back({t.start >= 32 ? t.start - 32 : 0, t.length + 64});
    const double before = metrics::regionSnrDb(clean.channel(0), dirty.channel(0), reg);
    const double after = metrics::regionSnrDb(clean.channel(0), out.channel(0), reg);
    INFO("loud clicks (0.3-0.6) on voice, Gentle stage 5: SNR around defects %.1f -> %.1f dB", before, after);
    // Stage 5 reuses the verified declick engine unchanged at a high threshold. Its total error reduction on this
    // material is ~3 dB (reports/raw/lab_detection_repair.csv): short clicks are removed almost completely, the
    // longest ones only partly. Measured here 2026-12-11: 0.5 -> 3.0 dB.
    CHECK(after > before + 2.0);
    for (auto m : {lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        auto c = lab::makeCleanStereo(m, kFs, 8.0, 2026);
        auto o = run(c, only(5, clean::Preset::DeepClean));
        const auto changed = metrics::differingSamples(c, o);
        INFO("clean %-15s Deep stage 5: %zu samples changed", lab::toString(m), changed);
        CHECK(changed == 0);
    }
    // Declip: a sine mix driven into hard clipping at full scale.
    AudioBuffer ref(1, static_cast<std::size_t>(kFs), kFs), clip(1, static_cast<std::size_t>(kFs), kFs);
    for (std::size_t i = 0; i < ref.frames(); ++i) {
        const double t = static_cast<double>(i) / kFs;
        ref.channel(0)[i] = 1.15 * (0.7 * std::sin(2 * std::numbers::pi * 220 * t) + 0.3 * std::sin(2 * std::numbers::pi * 330 * t + 0.4));
        clip.channel(0)[i] = std::clamp(ref.channel(0)[i], -1.0, 1.0);
    }
    auto fixed = clip;
    auto dr = clean::declipRuns(fixed.channel(0), 96, 1.0);
    const double s0 = metrics::snrDb(ref.channel(0), clip.channel(0)), s1 = metrics::snrDb(ref.channel(0), fixed.channel(0));
    INFO("declip: %zu runs found, %zu repaired; SNR vs unclipped %.1f -> %.1f dB", dr.runsFound, dr.runsRepaired, s0, s1);
    CHECK(dr.runsRepaired > 0);
    CHECK(s1 > s0 + 3.0);
    // A file that peaks below 0.98 full scale is never touched by declip.
    auto quiet = ref;
    for (double& v : quiet.channel(0)) v *= 0.5;
    auto q2 = quiet;
    auto dq = clean::declipRuns(q2.channel(0), 96, 1.0);
    CHECK(dq.runsFound == 0 && metrics::bitIdentical(quiet, q2));
}

TEST(chain_stage1_removes_stem_bleed) {
    const lab::Material mats[3] = {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats};
    std::vector<AudioBuffer> src, stems;
    for (auto m : mats) src.push_back(lab::makeCleanStereo(m, kFs, 8.0, 2026));
    for (std::size_t i = 0; i < 3; ++i) {
        auto s = src[i];
        for (std::size_t j = 0; j < 3; ++j)
            if (j != i) lab::addInto(s, src[j], 0.15); // -16.5 dB bleed from each other stem
        stems.push_back(s);
    }
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        auto s = only(1, p);
        std::vector<AudioBuffer> out;
        auto reps = clean::runAutoChainStems(stems, s, out);
        CHECK(reps.has_value() && out.size() == 3);
        if (!reps || out.size() != 3) return;
        for (std::size_t i = 0; i < 3; ++i) {
            const double before = metrics::snrDb(src[i].channel(0), stems[i].channel(0));
            const double after = metrics::snrDb(src[i].channel(0), out[i].channel(0));
            INFO("%-12s stem %zu (%s): SNR vs isolated source %.1f -> %.1f dB", clean::presetSettings(p).presetName.c_str(), i + 1,
                 lab::toString(mats[i]), before, after);
            CHECK(after > before + (p == clean::Preset::GentleClean ? 0.7 : 1.5)); // weakest stem measured +1.0 / +1.7 dB
            CHECK((*reps)[i].stages[0].status == "applied (see stem report)");
        }
    }
}

TEST(chain_difference_check_catches_vocal_body_and_transients) {
    auto in = lab::makeCleanStereo(lab::Material::Mix, kFs, 6.0, 2026);
    auto same = clean::checkDifference(in, in, -30.0, -6.0);
    CHECK(same.pass);
    // Remove the 150-2000 Hz band entirely: vocal body in the difference must fail the check.
    AudioBuffer gutted = in;
    for (int c = 0; c < 2; ++c) {
        auto s = stft::analyze(in.channel(c), kFs, 2048, 512);
        for (std::size_t f = 0; f < s.frames; ++f)
            for (std::size_t k = 0; k < s.bins; ++k)
                if (s.binHz(k) >= 150.0 && s.binHz(k) < 2000.0) s.at(f, k) = 0.0;
        gutted.channel(c) = stft::synthesize(s);
    }
    auto bad = clean::checkDifference(in, gutted, -30.0, -6.0);
    INFO("gutted mids: vocal body %.1f dB, transients %.1f dB, onsets %zu", bad.vocalBodyDb, bad.transientDb, bad.onsetFrames);
    CHECK(!bad.pass);
    // Flatten transients: hats material scaled down only at onsets would show in the difference.
    auto hats = lab::makeCleanStereo(lab::Material::HiHats, kFs, 6.0, 2026);
    AudioBuffer soft = hats;
    for (int c = 0; c < 2; ++c)
        for (double& v : soft.channel(c)) v = std::clamp(v, -0.05, 0.05);
    auto t = clean::checkDifference(hats, soft, -30.0, -6.0);
    INFO("clamped hi-hat peaks: transients %.1f dB over %zu onsets", t.transientDb, t.onsetFrames);
    CHECK(t.onsetFrames > 0);
    CHECK(!t.pass);
}

TEST(chain_full_presets_on_clean_and_dirty_material) {
    for (auto m : {lab::Material::Mix, lab::Material::HarmonicVoice, lab::Material::HiHats, lab::Material::PluckedString}) {
        auto clean = lab::makeCleanStereo(m, kFs, 8.0, 2026);
        auto dirty = clean;
        lab::addInto(dirty, lab::makeHaze(clean, -26.0, 31));
        lab::addInto(dirty, lab::makeShimmer(clean, -26.0, 32));
        lab::addInto(dirty, lab::makeWhistle(clean, 4400.0, -16.0, 1.0, 5.0));
        double inPeak = 0.0;
        for (int c = 0; c < 2; ++c)
            for (double v : clean.channel(c)) inPeak = std::max(inPeak, std::fabs(v));
        for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
            clean::ChainReport rc, rd;
            auto oc = run(clean, clean::presetSettings(p), &rc);
            auto od = run(dirty, clean::presetSettings(p), &rd);
            const double change = db(lab::bandEnergy(diff(oc, clean), 20.0, 20000.0) / lab::bandEnergy(clean, 20.0, 20000.0));
            const double before = metrics::snrDb(clean.channel(0), dirty.channel(0)), after = metrics::snrDb(clean.channel(0), od.channel(0));
            double outPeak = 0.0;
            for (int c = 0; c < 2; ++c)
                for (double v : oc.channel(c)) outPeak = std::max(outPeak, std::fabs(v));
            INFO("%-15s %-12s clean: change %.1f dB, peak %+.2f dB | dirty: SNR %.1f -> %.1f dB, back-offs %d, final check %s",
                 lab::toString(m), rc.preset.c_str(), change, 20.0 * std::log10(outPeak / inPeak), before, after, rd.backoffSteps,
                 rd.checks.empty() ? "n/a" : (rd.checks.back().pass ? "pass" : "FAIL"));
            CHECK(after > before);                          // dirty material always ends closer to the clean original
            CHECK(change < -15.0);                          // clean material is barely touched
            CHECK(outPeak <= inPeak * std::pow(10.0, 0.1 / 20.0)); // no new peaks (no clipping on default load)
            CHECK(rc.checks.empty() || rc.checks.back().pass);
            CHECK(rd.checks.empty() || rd.checks.back().pass);
        }
    }
}

TEST(chain_real_suno_roll_untouched_by_declick) {
    // Real clean hi-hat roll from "FUCK YOUR INDUSTRY" (7.9-8.4 s, judged clean by ear). Its loudest hits score above
    // the conservative repair threshold on their own; detection at the default sensitivity must still see the whole
    // roll and protect it, so stage 5 changes no sample in either preset.
    auto w = readWav(std::string(CW_TEST_DATA_DIR) + "/real_suno/fyi_roll_clean_7.0-9.0s.wav");
    CHECK(w.has_value());
    if (!w) return;
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        clean::ChainReport rep;
        auto out = run(w->audio, only(5, p), &rep);
        const auto changed = metrics::differingSamples(w->audio, out);
        INFO("%-12s stage 5 on the real roll: %zu samples changed", clean::presetSettings(p).presetName.c_str(), changed);
        CHECK(changed == 0);
    }
}

TEST(chain_real_suno_drum_hit_untouched_by_sibilance) {
    // Real clap/rim-style hit at 118.9 s of "FUCK YOUR INDUSTRY": bright above 4.5 kHz and held for ~60 ms, so it
    // looks like a sibilant by level alone. Its simultaneous 1-3.5 kHz crack marks it as a drum attack; stage 3 must
    // leave it untouched (before the fix it removed up to 0.18 full scale here).
    auto w = readWav(std::string(CW_TEST_DATA_DIR) + "/real_suno/fyi_drum_hit_118.4-119.6s.wav");
    CHECK(w.has_value());
    if (!w) return;
    for (auto p : {clean::Preset::GentleClean, clean::Preset::DeepClean}) {
        auto out = run(w->audio, only(3, p));
        double maxChange = 0.0;
        for (int c = 0; c < w->audio.channels(); ++c)
            for (std::size_t i = 0; i < w->audio.frames(); ++i)
                maxChange = std::max(maxChange, std::fabs(out.channel(c)[i] - w->audio.channel(c)[i]));
        // The STFT round trip leaves ~1e-16 rounding, so "untouched" means no change above -100 dBFS.
        INFO("%-12s stage 3 on the real drum hit: largest change %.2e full scale", clean::presetSettings(p).presetName.c_str(), maxChange);
        CHECK(maxChange < 1e-5);
    }
}
