// Phase P: HEM Musical DNA Protection System (spec Section 10).
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/preservation/MusicalDna.h"
#include "core/validation/Metrics.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <numbers>

using namespace cw;

namespace {

const dna::CriterionResult* find(const dna::Verdict& v, const std::string& id) {
    for (const auto& c : v.criteria)
        if (c.id == id) return &c;
    return nullptr;
}

bool failed(const dna::Verdict& v, const std::string& id) {
    const auto* c = find(v, id);
    return c && c->applicable && !c->pass;
}

AudioBuffer withHaze(const AudioBuffer& clean, double db, std::uint64_t seed) {
    AudioBuffer x = clean;
    lab::addInto(x, lab::makeHaze(clean, db, seed));
    return x;
}

AudioBuffer smoothTransients(const AudioBuffer& x) {
    AudioBuffer y = x;
    const double fs = x.sampleRate();
    const double af = std::exp(-1.0 / (0.001 * fs)), as = std::exp(-1.0 / (0.03 * fs));
    for (int c = 0; c < x.channels(); ++c) {
        double ef = 0.0, es = 0.0;
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double v = std::fabs(x.channel(c)[i]);
            ef = af * ef + (1.0 - af) * v;
            es = as * es + (1.0 - as) * v;
            y.channel(c)[i] = x.channel(c)[i] * (ef > 1.2 * es ? 1.2 * es / ef : 1.0);
        }
    }
    return y;
}

AudioBuffer toMono(const AudioBuffer& x) {
    AudioBuffer y = x;
    for (std::size_t i = 0; i < x.frames(); ++i) {
        const double m = 0.5 * (x.channel(0)[i] + x.channel(1)[i]);
        y.channel(0)[i] = m;
        y.channel(1)[i] = m;
    }
    return y;
}

AudioBuffer delayed(const AudioBuffer& x, std::size_t d) {
    AudioBuffer y = x;
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) y.channel(c)[i] = i >= d ? x.channel(c)[i - d] : 0.0;
    return y;
}

AudioBuffer scaled(const AudioBuffer& x, double db) {
    AudioBuffer y = x;
    const double g = std::pow(10.0, db / 20.0);
    for (int c = 0; c < y.channels(); ++c)
        for (auto& v : y.channel(c)) v *= g;
    return y;
}

// Sung-like notes (0.5 s each) with vibrato, stereo, harmonics with a formant-like envelope.
AudioBuffer melody(double fs, double seconds, double centsOffset, double vibCents) {
    const std::size_t n = static_cast<std::size_t>(fs * seconds);
    AudioBuffer a(2, n, fs);
    const double notes[] = {220.0, 246.94, 261.63, 293.66, 329.63, 293.66, 261.63, 246.94};
    double phase[20] = {};
    const double k = std::pow(2.0, centsOffset / 1200.0);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / fs;
        const double f0 = notes[(i / static_cast<std::size_t>(fs * 0.5)) % 8] * k * std::pow(2.0, vibCents * std::sin(2.0 * std::numbers::pi * 5.5 * t) / 1200.0);
        double s = 0.0;
        for (int h = 1; h <= 20; ++h) {
            phase[h - 1] += 2.0 * std::numbers::pi * f0 * h / fs;
            const double fh = f0 * h;
            s += (0.2 / h + 1.0 / (1.0 + std::pow((fh - 800.0) / 350.0, 2))) * std::sin(phase[h - 1]);
        }
        a.channel(0)[i] = 0.12 * s;
        a.channel(1)[i] = 0.10 * s;
    }
    return a;
}

double maxAbsDiff(const AudioBuffer& a, const AudioBuffer& b) {
    double m = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) m = std::max(m, std::fabs(a.channel(c)[i] - b.channel(c)[i]));
    return m;
}

} // namespace

TEST(dna_identity_passes_every_check_and_mask_matches_the_audio) {
    auto x = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 8.0, 11);
    auto d = dna::MusicalDna::analyze(x, {});
    CHECK(d.has_value());
    if (!d) return;
    const auto& m = d->mask();
    CHECK(m.fftSize == 2048);
    CHECK(m.hop == 512);
    CHECK(m.frames == (x.frames() - 1 + m.hop - 1) / m.hop + 1);
    CHECK(m.p.size() == m.frames * m.bands);
    CHECK(m.coverage() > 0.05 && m.coverage() < 0.95);
    const auto v = d->evaluate(x);
    CHECK(v.pass);
    std::size_t judged = 0;
    for (const auto& c : v.criteria) {
        if (!c.applicable) continue;
        ++judged;
        CHECK(c.measured < 1e-3 || c.id == "user_protected");
    }
    CHECK(judged >= 15);
    INFO("identity: %zu checks judged, mask coverage %.1f%%", judged, 100.0 * m.coverage());
    CHECK(d->summary().onsets[0] + d->summary().onsets[1] + d->summary().onsets[2] >= 20);
    CHECK(d->summary().tempoBpm > 40.0);
}

TEST(dna_true_artifact_removal_passes_and_musical_damage_is_rejected) {
    for (auto mat : {lab::Material::Mix, lab::Material::HarmonicVoice}) {
        const auto clean = lab::makeCleanStereo(mat, 48000.0, 10.0, 7);
        const auto x = withHaze(clean, -40.0, 3);
        auto d = dna::MusicalDna::analyze(x, {});
        CHECK(d.has_value());
        if (!d) return;
        const auto fix = d->evaluate(clean);
        CHECK(fix.pass); // removing the injected artifact is not musical damage
        INFO("%s: true haze removal %s (closest: %s %.0f%%)", lab::toString(mat), fix.pass ? "passes" : "FAILS", fix.worstId.c_str(), 100.0 * fix.worstRatio);
        const auto smooth = d->evaluate(smoothTransients(x));
        CHECK(!smooth.pass);
        CHECK(failed(smooth, "attack_low") || failed(smooth, "attack_mid") || failed(smooth, "distortion_crest"));
        const auto mono = d->evaluate(toMono(x));
        CHECK(!mono.pass);
        CHECK(failed(mono, "stereo_corr"));
        const auto late = d->evaluate(delayed(x, 48)); // 1 ms
        CHECK(failed(late, "timing"));
        const auto quiet = d->evaluate(scaled(x, -3.0)); // an overall level change is not musical damage (Section 11 tracks loudness)
        CHECK(quiet.pass);
        if (mat == lab::Material::Mix) {
            const auto dull = d->evaluate(lab::applyLowpass(x, 6000.0));
            CHECK(!dull.pass);
            CHECK(failed(dull, "attack_high"));
            CHECK(failed(dull, "timbre"));
        }
    }
}

TEST(dna_pitch_vibrato_and_formants_are_protected) {
    const double fs = 48000.0;
    const auto x = melody(fs, 6.0, 0.0, 15.0);
    auto d = dna::MusicalDna::analyze(x, {dna::Profile::Vocals, {}, 0});
    CHECK(d.has_value());
    if (!d) return;
    CHECK(d->summary().voicedShare > 0.8);
    CHECK(d->summary().vibratoRuns >= 3);
    CHECK(d->evaluate(x).pass);
    const auto sharp = d->evaluate(melody(fs, 6.0, 20.0, 15.0));
    const auto* p = find(sharp, "pitch");
    CHECK(p && p->applicable && !p->pass);
    if (p) CHECK_NEAR(p->measured, 20.0, 3.0);
    const auto flat = d->evaluate(melody(fs, 6.0, 0.0, 0.0)); // vibrato ironed out
    const auto* v = find(flat, "vibrato");
    CHECK(v && v->applicable && !v->pass);
    if (v) INFO("vibrato removed: %.1f cents of pitch movement lost (limit %.1f)", v->measured, v->limit);
    // A formant shift: an extra resonance boost at 2.5 kHz (simple peaking change of the envelope).
    AudioBuffer bright = x;
    lab::addInto(bright, lab::applyLowpass(x, 3000.0), -0.6);
    const auto fv = d->evaluate(bright);
    CHECK(failed(fv, "formant") || failed(fv, "timbre"));
}

TEST(dna_profiles_and_labels) {
    CHECK(dna::profileForLabel("Vocals") == dna::Profile::Vocals);
    CHECK(dna::profileForLabel("Backing Vocals") == dna::Profile::Vocals);
    CHECK(dna::profileForLabel("Drums") == dna::Profile::Drums);
    CHECK(dna::profileForLabel("Percussion") == dna::Profile::Drums);
    CHECK(dna::profileForLabel("808") == dna::Profile::Bass);
    CHECK(dna::profileForLabel("Bass") == dna::Profile::Bass);
    CHECK(dna::profileForLabel("Guitar") == dna::Profile::Guitars);
    CHECK(dna::profileForLabel("Keyboard") == dna::Profile::Keys);
    CHECK(dna::profileForLabel("Synth") == dna::Profile::Synth);
    CHECK(dna::profileForLabel("Strings") == dna::Profile::Orchestral);
    CHECK(dna::profileForLabel("Brass") == dna::Profile::Orchestral);
    CHECK(dna::profileForLabel("Song") == dna::Profile::FullMix);
    CHECK(dna::parseProfile("drums").value() == dna::Profile::Drums);
    CHECK(!dna::parseProfile("kazoo").has_value());
    // Drums are not judged on pitch; vocals are not judged on bass.
    auto x = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 6.0, 5);
    auto dd = dna::MusicalDna::analyze(x, {dna::Profile::Drums, {}, 0});
    auto dv = dna::MusicalDna::analyze(x, {dna::Profile::Vocals, {}, 0});
    CHECK(dd && dv);
    if (!dd || !dv) return;
    const auto vd = dd->evaluate(x), vv = dv->evaluate(x);
    CHECK(!find(vd, "pitch")->applicable);
    CHECK(find(vd, "attack_high")->applicable);
    CHECK(!find(vv, "bass")->applicable);
    CHECK(find(vv, "intelligibility")->applicable);
    CHECK(dna::defaultLimits(dna::Profile::Drums).maskTransient == 1.0);
    CHECK(dna::defaultLimits(dna::Profile::Vocals).maskHarmonic > dna::defaultLimits(dna::Profile::FullMix).maskHarmonic);
}

TEST(dna_protection_mask_is_an_exact_linear_gate) {
    auto clean = lab::makeCleanStereo(lab::Material::Mix, 44100.0, 3.0, 9);
    auto x = withHaze(clean, -30.0, 4);
    auto d = dna::MusicalDna::analyze(x, {});
    CHECK(d.has_value());
    if (!d) return;
    dna::Mask m = d->mask();
    std::fill(m.p.begin(), m.p.end(), 0.0f);
    auto y0 = dna::applyProtection(x, clean, m);
    CHECK(y0 && metrics::bitIdentical(*y0, clean)); // nothing protected: the candidate exactly
    std::fill(m.p.begin(), m.p.end(), 1.0f);
    auto y1 = dna::applyProtection(x, clean, m);
    CHECK(y1 && maxAbsDiff(*y1, x) < 1e-12); // everything protected: the original
    std::fill(m.p.begin(), m.p.end(), 0.25f);
    auto yq = dna::applyProtection(x, clean, m);
    AudioBuffer expect = x;
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) expect.channel(c)[i] += 0.75 * (clean.channel(c)[i] - x.channel(c)[i]);
    CHECK(yq && maxAbsDiff(*yq, expect) < 1e-12);
    dna::Mask bad = m;
    bad.frames += 1;
    CHECK(!dna::applyProtection(x, clean, bad).has_value());
}

TEST(dna_choice_rejects_candidates_that_buy_artifact_removal_with_damage) {
    const auto clean = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 8.0, 21);
    const auto x = withHaze(clean, -40.0, 8);
    auto d = dna::MusicalDna::analyze(x, {});
    CHECK(d.has_value());
    if (!d) return;
    // The lowpass removes more haze than anything else (largest artifact gain) but dulls the music.
    std::vector<AudioBuffer> cands{x, clean, lab::applyLowpass(x, 4000.0)};
    std::vector<std::string> labels{"do nothing", "haze removal", "lowpass 4 kHz"};
    auto c = dna::chooseCandidate(*d, cands, labels, {0.0, 20.0, 30.0});
    CHECK(c && c->chosen == 1);
    CHECK(c && !c->verdicts[2].pass);
    auto none = dna::chooseCandidate(*d, {lab::applyLowpass(x, 4000.0), toMono(x)}, {"dull", "mono"}, {30.0, 5.0});
    CHECK(none && none->chosen == -1); // doing nothing is the right call
    CHECK(!dna::chooseCandidate(*d, cands, labels, {1.0}).has_value());
    if (c) INFO("%s", c->text.c_str());
}

TEST(dna_guard_keeps_good_corrections_and_backs_off_or_rejects_bad_ones) {
    const auto clean = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 8.0, 31);
    const auto x = withHaze(clean, -40.0, 2);
    auto d = dna::MusicalDna::analyze(x, {});
    CHECK(d.has_value());
    if (!d) return;
    auto good = dna::guard(*d, clean);
    CHECK(good && good->chosenTry == 0 && !good->changed);
    CHECK(good && metrics::bitIdentical(good->out, clean));
    auto bad = dna::guard(*d, smoothTransients(x));
    CHECK(bad.has_value());
    if (!bad) return;
    CHECK(bad->tries.size() >= 2);
    CHECK(bad->changed);
    if (bad->chosenTry >= 0) {
        CHECK(d->evaluate(bad->out).pass); // whatever the guard keeps passes
    } else {
        CHECK(metrics::bitIdentical(bad->out, x)); // nothing passed: the original
    }
    INFO("transient-smoothing candidate: %s (%zu tries)", bad->action.c_str(), bad->tries.size());
    auto wrong = dna::guard(*d, AudioBuffer(2, 100, 48000.0));
    CHECK(!wrong.has_value());
}

TEST(dna_user_overrides_protect_allow_disable_and_limits) {
    auto r = dna::parseRegion("2-3.5@1000-8000", true);
    CHECK(r && r->startSec == 2.0 && r->endSec == 3.5 && r->loHz == 1000.0 && r->hiHz == 8000.0 && r->protect);
    CHECK(dna::parseRegion("4-5", false).has_value());
    CHECK(!dna::parseRegion("5-4", true).has_value());
    CHECK(!dna::parseRegion("abc", true).has_value());
    CHECK(!dna::parseRegion("1-2@900-100", true).has_value());

    const auto clean = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 6.0, 41);
    const auto x = withHaze(clean, -40.0, 5);
    dna::Settings s;
    s.overrides.regions.push_back({2.0, 3.0, 0.0, 0.0, true});
    auto d = dna::MusicalDna::analyze(x, s);
    CHECK(d.has_value());
    if (!d) return;
    // The protected region is fully masked.
    const auto& m = d->mask();
    const std::size_t f = static_cast<std::size_t>(2.5 * 48000.0 / static_cast<double>(m.hop));
    for (std::size_t b = 0; b < m.bands; ++b) CHECK(m.at(f, b) == 1.0f);
    // Any change inside the protected region fails; the guard restores it.
    const auto v = d->evaluate(clean);
    CHECK(failed(v, "user_protected"));
    auto g = dna::guard(*d, clean);
    CHECK(g && g->chosenTry >= 1);
    if (g) {
        const auto* up = find(g->tries[static_cast<std::size_t>(g->chosenTry)].verdict, "user_protected");
        CHECK(up && up->pass);
        INFO("protected region after the guard: change %.1f dB re the original (limit %.0f dB)", up ? up->measured : 0.0, up ? up->limit : 0.0);
    }
    // Disabled criteria are not judged, custom limits are used, unknown ids are refused.
    dna::Settings s2;
    s2.overrides.disabled.insert("stereo_corr");
    s2.overrides.limits["stereo_level"] = 100.0;
    auto d2 = dna::MusicalDna::analyze(x, s2);
    CHECK(d2.has_value());
    if (d2) {
        const auto vm = d2->evaluate(toMono(x));
        CHECK(!find(vm, "stereo_corr")->applicable);
        CHECK(find(vm, "stereo_level")->limit == 100.0);
        CHECK(vm.pass); // the user accepted a mono fold
    }
    dna::Settings s3;
    s3.overrides.disabled.insert("sparkle");
    CHECK(!dna::MusicalDna::analyze(x, s3).has_value());
    // A full-band allow region is not judged.
    dna::Settings s4;
    s4.overrides.regions.push_back({0.0, 6.0, 0.0, 0.0, false});
    auto d4 = dna::MusicalDna::analyze(x, s4);
    if (d4) { const auto va = d4->evaluate(smoothTransients(x)); CHECK(va.pass); if (!va.pass) INFO("%s", dna::toPlainText(va).c_str()); }
}

TEST(dna_features_are_deterministic_across_thread_counts_and_stems_balance) {
    const auto x = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 4.0, 51);
    const auto a = dna::extractFeatures(x, 1), b = dna::extractFeatures(x, 4);
    CHECK(a.bandE == b.bandE && a.flux == b.flux && a.f0 == b.f0 && a.stereo == b.stereo && a.chroma == b.chroma);
    const auto s1 = lab::makeCleanStereo(lab::Material::HarmonicVoice, 48000.0, 2.0, 1);
    const auto s2 = lab::makeCleanStereo(lab::Material::HiHats, 48000.0, 2.0, 2);
    const auto s2q = scaled(s2, -3.0);
    auto bal = dna::stemBalance({&s1, &s2}, {&s1, &s2q}, {"Vocals", "Hats"});
    CHECK(!bal.pass);
    CHECK(bal.changeDb[1] < -1.0 && bal.changeDb[0] > 0.0);
    auto same = dna::stemBalance({&s1, &s2}, {&s1, &s2}, {"Vocals", "Hats"});
    CHECK(same.pass && same.worstDb < 1e-12);
    auto d = dna::MusicalDna::analyze(x, {});
    CHECK(d.has_value());
    if (d) {
        const auto pgm = dna::maskToPgm(d->mask(), 300);
        CHECK(pgm.rfind("P5\n", 0) == 0);
        CHECK(pgm.size() > 300u * d->mask().bands * 4u);
    }
}

TEST(dna_timing_check_is_not_fooled_by_sustained_notes) {
    // Regression (Fingertips bass / guitar / vocal stems): a steady note that swells correlates better one period away
    // than at lag 0 unless each lag is normalised by its own energy; a tiny correction then read as a timing shift.
    const double fs = 48000.0;
    const std::size_t n = static_cast<std::size_t>(fs * 8.0);
    AudioBuffer x(2, n, fs);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / fs;
        const double v = (0.05 + 0.3 * t / 8.0) * (std::sin(2.0 * std::numbers::pi * 55.0 * t) + 0.3 * std::sin(2.0 * std::numbers::pi * 110.0 * t));
        x.channel(0)[i] = v;
        x.channel(1)[i] = 0.9 * v;
    }
    auto d = dna::MusicalDna::analyze(x, {dna::Profile::Bass, {}, 0});
    CHECK(d.has_value());
    if (!d) return;
    AudioBuffer y = x;
    lab::addInto(y, lab::makeHaze(x, -45.0, 12));
    const auto v = d->evaluate(y);
    const auto* tm = find(v, "timing");
    CHECK(tm && tm->applicable && tm->pass && tm->measured < 0.05);
    const auto late = d->evaluate(delayed(x, 24)); // 0.5 ms
    const auto* tl = find(late, "timing");
    CHECK(tl && tl->applicable);
    if (tl) CHECK_NEAR(tl->measured, 0.5, 0.05);
}

TEST(musical_dna_a_slow_beat_does_not_read_as_a_tempo_change_of_the_unchanged_song) {
    // Beats around 60 BPM, the slow end of the tempo search. The song against itself has no tempo change.
    const double fs = 48000.0;
    for (double bpm : {57.0, 58.0, 59.0, 59.5, 60.5}) {
        const std::size_t n = static_cast<std::size_t>(16.0 * fs);
        AudioBuffer x(2, n, fs);
        const double beat = 60.0 / bpm;
        for (std::size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / fs, p = std::fmod(t, beat);
            const double v = 0.5 * std::min(1.0, p / 0.06) * std::exp(-p / 0.12) * std::sin(2.0 * std::numbers::pi * 700.0 * t);
            x.channel(0)[i] = v;
            x.channel(1)[i] = 0.8 * v;
        }
        auto d = dna::MusicalDna::analyze(x, {dna::Profile::FullMix, {}, 0});
        CHECK(d.has_value());
        if (!d) return;
        const auto v = d->evaluate(x);
        const auto* c = find(v, "tempo");
        CHECK(c && c->measured < 1e-9);
        if (c) CHECK_NEAR(c->measured, 0.0, 1e-9);
    }
}
