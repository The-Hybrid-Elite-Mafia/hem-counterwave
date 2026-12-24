// Phase H ground truth for the crackle engine (cw.decrackle) and the pulse/thump engine (cw.dethump).
// Every defect is synthetic and known exactly; gates sit below the values measured on 2026-12-12 (printed by INFO).
#include "core/audio/WavFile.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/ImpulseLab.h"
#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Linalg.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/decrackle/Decrackle.h"
#include "engines/dethump/Dethump.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <numbers>
#include <vector>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;

double sqErr(const AudioBuffer& a, const AudioBuffer& b) {
    double s = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) { const double d = a.channel(c)[i] - b.channel(c)[i]; s += d * d; }
    return s;
}
double energy(const AudioBuffer& a) {
    double s = 0.0;
    for (int c = 0; c < a.channels(); ++c) for (double v : a.channel(c)) s += v * v;
    return s;
}
double db(double r) { return 10.0 * std::log10(std::max(r, 1e-300)); }

AudioBuffer runCrackle(const AudioBuffer& in, std::size_t* marked = nullptr) {
    AudioBuffer out = in;
    std::size_t m = 0;
    for (int c = 0; c < in.channels(); ++c) {
        auto r = decrackle::decrackleChannel(in.channel(c), decrackle::CrackleConfig{}, out.channel(c));
        m += r.samplesMarked;
    }
    if (marked) *marked = m;
    return out;
}

AudioBuffer runEngine(IEngine& e, const AudioBuffer& in, std::size_t* events = nullptr) {
    (void)e.configure(in.sampleRate(), in.channels());
    (void)e.setParameter("strength", 100.0);
    e.setBypassed(false);
    auto det = e.detect(in);
    if (events) *events = det.events.size();
    AudioBuffer out;
    (void)e.process(in, det, out);
    return out;
}

const char* name(lab::Material m) { return lab::toString(m); }
} // namespace

// ---------------------------------------------------------------- joint LSAR is the true least-squares solution

TEST(crackle_joint_lsar_matches_explicit_least_squares) {
    // AR(3) process, 3 scattered unknowns; compare with brute-force normal equations of the explicit error matrix.
    const std::vector<double> a = {1.0, -1.6, 0.9, -0.2};
    const std::size_t n = 200, p = 3;
    std::vector<double> x(n);
    lab::Rng rng(9);
    x[0] = x[1] = x[2] = 0.0;
    for (std::size_t t = 3; t < n; ++t) x[t] = 1.6 * x[t - 1] - 0.9 * x[t - 2] + 0.2 * x[t - 3] + 0.1 * rng.gaussian();
    std::vector<unsigned char> mask(n, 0);
    const std::vector<std::size_t> unk = {50, 52, 120};
    for (auto u : unk) mask[u] = 1;
    auto y = x;
    for (auto u : unk) y[u] = 5.0; // corrupt
    CHECK(decrackle::jointLsar(y, mask, 0, n, a));
    // explicit: minimise sum_t (sum_k a_k x_{t-k})^2, t = p..n-1, over the unknowns
    la::Matrix M(unk.size());
    std::vector<double> rhs(unk.size(), 0.0);
    for (std::size_t t = p; t < n; ++t) {
        std::vector<double> row(unk.size(), 0.0);
        double known = 0.0;
        for (std::size_t k = 0; k <= p; ++k) {
            const std::size_t j = t - k;
            auto it = std::find(unk.begin(), unk.end(), j);
            if (it != unk.end()) row[static_cast<std::size_t>(it - unk.begin())] += a[k];
            else known += a[k] * x[j];
        }
        for (std::size_t r = 0; r < unk.size(); ++r) {
            for (std::size_t c = 0; c < unk.size(); ++c) M(r, c) += row[r] * row[c];
            rhs[r] -= row[r] * known;
        }
    }
    CHECK(la::solveSpd(M, rhs));
    double err = 0.0;
    for (std::size_t r = 0; r < unk.size(); ++r) err = std::max(err, std::fabs(rhs[r] - y[unk[r]]));
    INFO("joint LSAR vs explicit least squares: max difference %.3g", err);
    CHECK(err < 1e-9);
    // untouched samples are bit-identical
    std::size_t changed = 0;
    for (std::size_t i = 0; i < n; ++i) if (!mask[i]) changed += y[i] != x[i];
    CHECK(changed == 0);
}

// ---------------------------------------------------------------- crackle

TEST(crackle_removed_from_lab_music) {
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 6.0, 41);
        auto dirty = clean;
        lab::CrackleSpec spec;
        spec.perSecond = 200.0;
        // The mix carries hi-hats whose unpredictable noise sits around -33 dBFS (AR residual), so crackle
        // has to be louder there to be audible and detectable at all.
        if (m == lab::Material::Mix) { spec.minDbfs = -30.0; spec.maxDbfs = -12.0; }
        const auto truth = lab::injectCrackle(dirty, spec, 7);
        std::size_t marked = 0;
        const auto out = runCrackle(dirty, &marked);
        const double before = sqErr(dirty, clean), after = sqErr(out, clean);
        const double red = db(before / after);
        // share of injected crackles whose first sample got marked
        std::size_t hit = 0, loud = 0, loudHit = 0;
        const double loudLevel = std::pow(10.0, (spec.maxDbfs - 8.0) / 20.0); // top 8 dB of the injected range
        for (const auto& d : truth) {
            const bool h = out.channel(d.channel)[d.start] != dirty.channel(d.channel)[d.start];
            hit += h;
            if (std::fabs(dirty.channel(d.channel)[d.start] - clean.channel(d.channel)[d.start]) >= loudLevel) { ++loud; loudHit += h; }
        }
        const double hitRate = static_cast<double>(hit) / static_cast<double>(truth.size());
        const double loudRate = static_cast<double>(loudHit) / static_cast<double>(std::max<std::size_t>(1, loud));
        INFO("%-15s %zu crackles (200/s, %.0f..%.0f dBFS): %.0f%% repaired (loudest 8 dB: %.0f%%), error down %.1f dB, %zu samples changed",
             name(m), truth.size(), spec.minDbfs, spec.maxDbfs, 100.0 * hitRate, 100.0 * loudRate, red, marked);
        // Measured 2026-12-12: voice 48% / 6.7 dB, plucks 33% / 3.6 dB, mix 41% / 5.2 dB. Crackle below the music's
        // own unpredictable part (AR residual: voice -55, plucks up to -28, mix -33 dBFS) cannot be told from music.
        // With the interpolation test (repair list, item 9): voice 89% / 14.9 dB, plucks 58% / 4.3 dB, mix 42% /
        // 5.2 dB. The marks below are the 1.3.1 ones, unchanged.
        const double minRed = m == lab::Material::PluckedString ? 2.5 : 4.0;
        const double minHit = m == lab::Material::PluckedString ? 0.25 : 0.35;
        CHECK(red > minRed);
        CHECK(hitRate > minHit);
    }
}

TEST(crackle_leaves_clean_music_alone) {
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 6.0, 43);
        std::size_t marked = 0;
        const auto out = runCrackle(clean, &marked);
        const double change = db(sqErr(out, clean) / energy(clean));
        INFO("%-15s clean: %zu of %zu samples changed, change energy %.1f dB re music", name(m), marked,
             2 * clean.frames(), change);
        CHECK(change < -50.0);
        CHECK(static_cast<double>(marked) < 0.002 * 2.0 * static_cast<double>(clean.frames()));
    }
}

TEST(crackle_engine_contract) {
    decrackle::DecrackleEngine e;
    const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 2.0, 3);
    auto dirty = clean;
    (void)lab::injectCrackle(dirty, lab::CrackleSpec{}, 4);
    CHECK(e.configure(kFs, 2).has_value());
    auto det = e.detect(dirty);
    AudioBuffer out;
    auto r = e.process(dirty, det, out); // bypassed by default (zero-state rule)
    CHECK(r.has_value() && sqErr(out, dirty) == 0.0);
    e.setBypassed(false);
    r = e.process(dirty, det, out);      // strength 0 by default
    CHECK(r.has_value() && sqErr(out, dirty) == 0.0);
    CHECK(!e.setParameter("ar_order", 10.5).has_value());
    CHECK(!e.setParameter("sensitivity_k", 100.0).has_value());
    CHECK(e.setParameter("strength", 100.0).has_value());
    r = e.process(dirty, det, out);
    CHECK(r.has_value() && r->samplesModified > 0);
    // only marked samples changed
    std::vector<unsigned char> inEvent(dirty.frames() * 2, 0);
    for (const auto& ev : det.events) for (std::size_t k = 0; k < ev.length; ++k) inEvent[ev.start + k + ev.channel * dirty.frames()] = 1;
    std::size_t outside = 0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < dirty.frames(); ++i)
            if (!inEvent[i + c * dirty.frames()]) outside += out.channel(c)[i] != dirty.channel(c)[i];
    CHECK(outside == 0);
    INFO("engine: %zu crackle events, %.0f per second per channel, %llu samples modified", det.events.size(),
         det.diagnostics["crackle_per_second"], static_cast<unsigned long long>(r->samplesModified));
    CHECK(e.deserialize(e.serialize()).has_value());
}

// ---------------------------------------------------------------- pulses / thumps

TEST(pulse_engine_finds_smooth_thumps_click_engine_misses) {
    // Three independent thump patterns per material; the gates apply to the mean, because one 52-thump draw is a small
    // sample. Measured 2026-12-12 on Linux/GCC (per draw, seeds 17/27/37): voice 63/59/70% found, 3.3/3.2/3.8 dB;
    // plucks 60/61/52%, 3.3/2.7/1.7 dB. Windows/MSVC builds slightly different lab material (its libm sin/exp differ in
    // the last bits) and measured plucks seed 17 at 58% / 1.9 dB, so the pluck dB figure moves by about 1.5 dB with
    // nothing but rounding. In the dense lab mix (voice + plucks + hi-hats) almost nothing is found: in the AR-whitened
    // domain a smooth pulse only shows at its two kinks, and the mix's unpredictable part hides them. The gate there is
    // "do no harm".
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 10.0, 51);
        double sumRate = 0.0, sumPulse = 0.0, sumClick = 0.0, worstPulse = 1e9;
        const std::uint64_t seeds[] = {17, 27, 37};
        for (const auto seed : seeds) {
            auto dirty = clean;
            const auto truth = lab::injectPulses(dirty, lab::PulseSpec{}, seed);
            dethump::DethumpEngine pe;
            std::size_t evs = 0;
            const auto out = runEngine(pe, dirty, &evs);
            declick::DeclickEngine ce;
            const auto outClick = runEngine(ce, dirty);
            const double before = sqErr(dirty, clean);
            const double redPulse = db(before / sqErr(out, clean));
            const double redClick = db(before / sqErr(outClick, clean));
            std::size_t hit = 0;
            for (const auto& d : truth) {
                const std::size_t mid = d.start + d.length / 2;
                hit += out.channel(d.channel)[mid] != dirty.channel(d.channel)[mid];
            }
            const double rate = static_cast<double>(hit) / static_cast<double>(truth.size());
            INFO("%-15s seed %2llu: %zu half-sine thumps (6-64 samples, 0.05-0.4): pulse engine %.0f%% found, error "
                 "down %.1f dB (click engine alone: %.1f dB), %zu events",
                 name(m), static_cast<unsigned long long>(seed), truth.size(), 100.0 * rate, redPulse, redClick, evs);
            sumRate += rate;
            sumPulse += redPulse;
            sumClick += redClick;
            worstPulse = std::min(worstPulse, redPulse);
        }
        const double n = static_cast<double>(std::size(seeds));
        const double meanRate = sumRate / n, meanPulse = sumPulse / n, meanClick = sumClick / n;
        INFO("%-15s mean of %d draws: %.0f%% found, error down %.2f dB (click engine %.2f dB), worst draw %.2f dB",
             name(m), static_cast<int>(n), 100.0 * meanRate, meanPulse, meanClick, worstPulse);
        CHECK(worstPulse > -0.5);  // never makes a draw worse
        if (m != lab::Material::Mix) {
            CHECK(meanRate > 0.45);
            CHECK(meanPulse > 1.5);
            CHECK(meanPulse > meanClick + 1.0);
        }
    }
}

TEST(pulse_engine_leaves_clean_music_alone) {
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 10.0, 53);
        dethump::DethumpEngine pe;
        std::size_t evs = 0;
        (void)pe.configure(clean.sampleRate(), clean.channels());
        const auto det = pe.detect(clean);
        evs = det.events.size();
        const auto out = runEngine(pe, clean);
        const double change = db(sqErr(out, clean) / energy(clean));
        // The lab voice switches notes every 0.6 s, and its formant weights and band-limit cut switch with them: a
        // real step in the waveform (an audible tick). Events within 15 ms of a note change are those steps.
        std::size_t outside = 0;
        for (const auto& e : det.events) {
            const double t = static_cast<double>(e.start) / kFs;
            const double toNote = std::fabs(t - 0.6 * std::round(t / 0.6));
            outside += toNote > 0.015;
        }
        INFO("%-15s clean 10 s: %zu events (%zu not at a lab note change), change energy %.1f dB re music", name(m), evs, outside, change);
        CHECK(outside <= 2);
        CHECK(change < -50.0);
    }
}

TEST(pulse_engine_second_look_finds_long_pops_scored_under_the_bar) {
    // Repair list, item 2. Twelve long, smooth pops (36-60 samples) at 1.5 times the level of the music around them,
    // on the lab hi-hats. The matched filter scores most of them under its bar of 12 (its noise scale is taken over a
    // whole block, and the hats in the block raise it); the second look in detect() fits each weaker candidate with
    // the music right around it and keeps the ones that stand 8 sigma out, are big against the music and sit in music
    // of the same level on both sides. Measured on Linux/GCC, 2026-12-24: seed 61, 3 of 12 found by the first look and
    // 9 by the second, error down 11.1 dB; seed 17, 4 and 7 (1 missed), error down 8.2 dB. Before the second look
    // only the first-look ones were found. The marks sit at about half of what was measured.
    for (const std::uint64_t seed : {std::uint64_t{61}, std::uint64_t{17}}) {
        const auto clean = lab::makeCleanStereo(lab::Material::HiHats, kFs, 6.0, seed);
        auto dirty = clean;
        std::vector<std::size_t> at, len;
        std::size_t i = 0;
        for (double t = 0.45; t < 5.6; t += 0.43, ++i) {
            const auto s = static_cast<std::size_t>(t * kFs);
            const std::size_t L = 36 + 8 * (i % 4);
            double sq = 0.0;
            for (std::size_t k = s - 2400; k < s + L + 2400; ++k) sq += clean.channel(0)[k] * clean.channel(0)[k];
            const double level = std::sqrt(sq / static_cast<double>(L + 4800));
            const double amp = (i % 2 ? -1.0 : 1.0) * 1.5 * std::max(level, 0.01);
            for (int c = 0; c < 2; ++c)
                for (std::size_t k = 0; k < L; ++k)
                    dirty.channel(c)[s + k] += amp * std::sin(std::numbers::pi * (static_cast<double>(k) + 0.5) / static_cast<double>(L));
            at.push_back(s);
            len.push_back(L);
        }
        dethump::DethumpEngine e;
        (void)e.configure(kFs, 2);
        (void)e.setParameter("strength", 100.0);
        e.setBypassed(false);
        const auto det = e.detect(dirty);
        const double bar = e.parameter("sensitivity_k").value();
        std::size_t first = 0, second = 0;
        for (std::size_t j = 0; j < at.size(); ++j) {
            const DetectedEvent* hit = nullptr;
            for (const auto& ev : det.events)
                if (ev.channel == 0 && ev.kind == "pulse" && ev.start < at[j] + len[j] && at[j] < ev.start + ev.length) hit = &ev;
            if (hit) ++(hit->peakScore < bar ? second : first);
        }
        AudioBuffer out;
        (void)e.process(dirty, det, out);
        const double down = db(sqErr(dirty, clean) / sqErr(out, clean));
        INFO("hi-hats seed %2llu: 12 long pops at 1.5 x the music's level: %zu found by the first look, %zu by the second "
             "look (%.0f second-look events over both channels), error down %.2f dB",
             static_cast<unsigned long long>(seed), first, second, det.diagnostics.at("pulses_from_second_look"), down);
        CHECK(second >= 4);
        CHECK(first + second >= 7);
        CHECK(down > 4.0);
    }
    // clean music: the second look adds nothing
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 6.0, 53);
        dethump::DethumpEngine e;
        (void)e.configure(kFs, 2);
        const auto det = e.detect(clean);
        INFO("%-15s clean 6 s: %.0f pulse(s) from the second look", name(m), det.diagnostics.at("pulses_from_second_look"));
        CHECK(det.diagnostics.at("pulses_from_second_look") == 0.0);
    }
}

TEST(pulse_engine_contract) {
    dethump::DethumpEngine e;
    const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 2.0, 5);
    CHECK(e.configure(kFs, 2).has_value());
    auto det = e.detect(clean);
    AudioBuffer out;
    CHECK(e.process(clean, det, out).has_value());
    CHECK(sqErr(out, clean) == 0.0); // bypassed by default
    CHECK(!e.setParameter("ar_order", 3.0).has_value());
    CHECK(e.deserialize(e.serialize()).has_value());
    const auto cfg = dethump::configForRate(96000.0);
    CHECK(cfg.lengths.back() == 139); // 64 samples at 44.1 kHz = 1.45 ms, scaled to 96 kHz
}

TEST(pulse_engine_protects_rolls) {
    // A regular train of short smooth bursts (a roll: 12 hits, 40 ms apart) on quiet voice must not be repaired,
    // while an isolated pulse of the same shape elsewhere is.
    auto audio = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 3.0, 61);
    auto add = [&](std::size_t at, double amp) {
        for (int c = 0; c < 2; ++c)
            for (std::size_t k = 0; k < 24; ++k) audio.channel(c)[at + k] += amp * std::sin(std::numbers::pi * (static_cast<double>(k) + 0.5) / 24.0);
    };
    for (int i = 0; i < 12; ++i) add(static_cast<std::size_t>(0.95 * kFs) + static_cast<std::size_t>(i) * 1920, 0.3);
    add(static_cast<std::size_t>(2.31 * kFs), 0.3);
    dethump::DethumpEngine e;
    (void)e.configure(kFs, 2);
    const auto det = e.detect(audio);
    std::size_t prot = 0, pulses = 0, isolated = 0;
    for (const auto& ev : det.events) {
        prot += ev.kind == "protected-transient";
        pulses += ev.kind == "pulse";
        const double t = static_cast<double>(ev.start) / kFs;
        if (ev.kind == "pulse" && t > 2.3 && t < 2.32) ++isolated;
        if (ev.kind == "pulse") CHECK(!(t > 0.94 && t < 1.42)); // nothing inside the roll is repaired
    }
    INFO("roll of 12: %zu events protected; isolated pulse found on %zu channel(s); %zu repairable events", prot, isolated, pulses);
    CHECK(prot >= 12);
    CHECK(isolated == 2);
}

// Real Suno regressions ("FUCK YOUR INDUSTRY", excerpts stored unmodified in tests/data/real_suno/).
TEST(real_suno_clean_roll_untouched_by_crackle_and_pulse_engines) {
    auto w = readWav(std::string(CW_TEST_DATA_DIR) + "/real_suno/fyi_roll_clean_7.0-9.0s.wav");
    CHECK(w.has_value());
    if (!w) return;
    const AudioBuffer& in = w->audio;
    const double fs = in.sampleRate();
    // the producer judged 7.9-8.4 s CLEAN: neither engine may change a sample there
    const auto r0 = static_cast<std::size_t>((7.85 - 7.0) * fs), r1 = static_cast<std::size_t>((8.45 - 7.0) * fs);
    dethump::DethumpEngine pe;
    std::size_t pulseEvents = 0;
    const auto outP = runEngine(pe, in, &pulseEvents);
    decrackle::DecrackleEngine ce;
    std::size_t crackleEvents = 0;
    const auto outC = runEngine(ce, in, &crackleEvents);
    std::size_t changedP = 0, changedC = 0;
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = r0; i < r1; ++i) {
            changedP += outP.channel(c)[i] != in.channel(c)[i];
            changedC += outC.channel(c)[i] != in.channel(c)[i];
        }
    INFO("clean roll 7.85-8.45 s: pulse engine %zu events in excerpt, %zu samples changed in the roll; crackle engine %zu events, %zu changed",
         pulseEvents, changedP, crackleEvents, changedC);
    CHECK(changedP == 0);
    CHECK(changedC == 0);
}

TEST(real_suno_glitch_153s_reported_by_crackle_engine) {
    // 153.3-154.2 s was first judged CORRUPTED by the producer (Artifact Genome HEM-AG-0001 region), later judged
    // not worth repairing. The crackle engine must find it, and (being stereo-coincident and dense) report it as
    // protected, consistent with the report-only decision for HEM-AG-0001.
    auto w = readWav(std::string(CW_TEST_DATA_DIR) + "/real_suno/fyi_zc_tick_glitch_152.5-155.0s.wav");
    CHECK(w.has_value());
    if (!w) return;
    decrackle::DecrackleEngine ce;
    (void)ce.configure(w->audio.sampleRate(), w->audio.channels());
    const auto det = ce.detect(w->audio);
    std::size_t inGlitch = 0, repairable = 0;
    for (const auto& e : det.events) {
        const double t = 152.5 + static_cast<double>(e.start) / w->audio.sampleRate();
        inGlitch += t >= 153.3 && t <= 154.2;
        repairable += e.kind == "crackle";
    }
    INFO("crackle engine on 152.5-155 s: %zu events, %zu inside the corrupted 153.3-154.2 s, %zu left repairable",
         det.events.size(), inGlitch, repairable);
    CHECK(inGlitch >= 10);
    CHECK(inGlitch * 2 >= det.events.size()); // most of what it finds is in the corrupted part
    CHECK(repairable * 4 <= det.events.size());
}

TEST(crackle_independent_per_channel_is_not_protected) {
    const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 4.0, 71);
    auto dirty = clean;
    lab::CrackleSpec spec;
    spec.perSecond = 200.0;
    (void)lab::injectCrackle(dirty, spec, 72);
    decrackle::DecrackleEngine ce;
    (void)ce.configure(kFs, 2);
    const auto det = ce.detect(dirty);
    std::size_t prot = 0;
    for (const auto& e : det.events) prot += e.kind == "protected-transient";
    INFO("independent crackle: %zu events, %zu protected", det.events.size(), prot);
    CHECK(prot * 10 <= det.events.size());
}

// ---------------------------------------------------------------- repair list, items 9 and 17 (Decrackle.h, 2'-8')

namespace {
struct CrackleScore { double hitRate = 0.0, errorDownDb = 0.0; std::size_t changed = 0; };

// Runs one detector setting per channel and scores it against the known clean file.
CrackleScore scoreChannels(const AudioBuffer& clean, const AudioBuffer& dirty, const std::vector<lab::InjectedDefect>& truth,
                           const decrackle::CrackleConfig& cfg) {
    AudioBuffer out = dirty;
    CrackleScore sc;
    for (int c = 0; c < dirty.channels(); ++c) sc.changed += decrackle::decrackleChannel(dirty.channel(c), cfg, out.channel(c)).samplesMarked;
    std::size_t hit = 0;
    for (const auto& d : truth) hit += out.channel(d.channel)[d.start] != dirty.channel(d.channel)[d.start];
    sc.hitRate = static_cast<double>(hit) / static_cast<double>(std::max<std::size_t>(1, truth.size()));
    sc.errorDownDb = db(sqErr(dirty, clean) / sqErr(out, clean));
    return sc;
}

// Adds `count` spikes of 1-3 samples (a constant offset, random sign) to the listed channels, the SAME spike in each,
// at least 20 ms apart and away from the file edges. Returns where they start and how long they are.
std::vector<std::pair<std::size_t, std::size_t>> addSpikes(AudioBuffer& a, std::initializer_list<int> channels, std::size_t count,
                                                           double amp, std::uint64_t seed) {
    std::vector<std::pair<std::size_t, std::size_t>> at;
    lab::Rng rng(seed);
    const std::size_t n = a.frames(), step = (n - 9600) / count;
    for (std::size_t k = 0; k < count; ++k) {
        const std::size_t s = 4800 + k * step + static_cast<std::size_t>(rng.uniform() * static_cast<double>(step - 960));
        const std::size_t len = 1 + static_cast<std::size_t>(rng.uniform() * 3.0);
        const double v = rng.uniform() < 0.5 ? -amp : amp;
        for (int c : channels)
            for (std::size_t i = s; i < s + len; ++i) a.channel(c)[i] += v;
        at.emplace_back(s, len);
    }
    return at;
}
} // namespace

TEST(crackle_interpolation_test_finds_dense_crackle_the_single_sample_test_missed) {
    // 500 crackles a second per channel on a voice. 1.3.1 asked ONE sample to look wrong from both directions, and a
    // crackle left in the signal hides its neighbours for the next 48 samples of prediction error. Same file, both
    // tests, each channel on its own (no stereo proof here).
    const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 4.0, 81);
    auto dirty = clean;
    lab::CrackleSpec spec;
    spec.perSecond = 500.0;
    const auto truth = lab::injectCrackle(dirty, spec, 82);
    decrackle::CrackleConfig old;
    old.interpolationTest = false;
    old.thresholdK = 5.0;
    old.passes = 3;
    const auto before = scoreChannels(clean, dirty, truth, old);
    const auto now = scoreChannels(clean, dirty, truth, decrackle::CrackleConfig{});
    INFO("500 crackles/s on a voice, %zu crackles: 1.3.1 test %.0f%% repaired, error down %.1f dB; interpolation test %.0f%%, %.1f dB",
         truth.size(), 100.0 * before.hitRate, before.errorDownDb, 100.0 * now.hitRate, now.errorDownDb);
    // Measured when written: 1.3.1 test 37% repaired / 5.5 dB, interpolation test 78% / 12.5 dB.
    CHECK(now.hitRate > 0.70);
    CHECK(now.hitRate > before.hitRate + 0.20);
    CHECK(now.errorDownDb > before.errorDownDb + 3.0);
}

TEST(crackle_engine_repairs_one_channel_crackle_and_leaves_what_is_in_both_channels) {
    // The stereo proof. 60 spikes in the left channel only (crackle) and 60 identical spikes in BOTH channels (what a
    // centre-panned hit looks like to a one-channel detector). The first must be repaired, the second left alone.
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::Mix}) {
        const auto clean = lab::makeCleanStereo(m, kFs, 4.0, 91);
        auto dirty = clean;
        const double amp = m == lab::Material::Mix ? 0.12 : 0.03;
        const auto one = addSpikes(dirty, {0}, 60, amp, 92);
        const auto both = addSpikes(dirty, {0, 1}, 60, amp, 93);
        decrackle::DecrackleEngine e;
        (void)e.configure(kFs, 2);
        (void)e.setParameter("strength", 100.0);
        e.setBypassed(false);
        const auto det = e.detect(dirty);
        AudioBuffer out;
        (void)e.process(dirty, det, out);
        std::size_t oneHit = 0, bothChanged = 0, rightChanged = 0;
        for (const auto& [s, len] : one) oneHit += out.channel(0)[s] != dirty.channel(0)[s];
        for (const auto& [s, len] : both)
            for (int c = 0; c < 2; ++c)
                for (std::size_t i = s; i < s + len; ++i) bothChanged += out.channel(c)[i] != dirty.channel(c)[i];
        for (std::size_t i = 0; i < dirty.frames(); ++i) rightChanged += out.channel(1)[i] != dirty.channel(1)[i];
        const double inBoth = det.diagnostics.count("runs_in_both_channels") ? det.diagnostics.at("runs_in_both_channels") : -1.0;
        INFO("%-15s one-channel spikes repaired %zu of 60; samples changed at the 60 both-channel spikes %zu; right channel "
             "samples changed %zu; runs judged to be in both channels %.0f",
             name(m), oneHit, bothChanged, rightChanged, inBoth);
        // Measured when written: voice 60 of 60 repaired, 6 other samples changed in the right channel; mix 34 of 60
        // (its hi-hat noise hides the rest from any detector: only 30 of the 60 both-channel spikes were seen at
        // all), 0 other samples. The point of the test is the middle line: nothing that is in both channels changes.
        CHECK(oneHit >= (m == lab::Material::Mix ? 27u : 54u));
        CHECK(bothChanged == 0);
        CHECK(rightChanged <= 30);
    }
}

TEST(crackle_engine_leaves_clean_stereo_and_mono_music_alone) {
    // Item 17. The engine as the app runs it, on clean files: stereo, and the left channel as a mono file (judged at
    // 1.5 times the bar, because one channel cannot prove anything).
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
        const auto stereo = lab::makeCleanStereo(m, kFs, 6.0, 53);
        AudioBuffer mono(1, stereo.frames(), kFs);
        mono.channel(0) = stereo.channel(0);
        const AudioBuffer* files[] = {&stereo, &mono};
        for (const AudioBuffer* in : files) {
            decrackle::DecrackleEngine e;
            const auto out = runEngine(e, *in);
            std::size_t changed = 0;
            for (int c = 0; c < in->channels(); ++c)
                for (std::size_t i = 0; i < in->frames(); ++i) changed += out.channel(c)[i] != in->channel(c)[i];
            const double change = db(sqErr(out, *in) / energy(*in));
            INFO("%-15s clean %s: %zu samples changed, change energy %.1f dB re music", name(m), in->channels() == 2 ? "stereo" : "mono  ",
                 changed, change);
            // Measured when written: stereo voice 3 samples / -68.7 dB, plucks 2 samples / -191 dB, hats and mix 0;
            // mono voice 12 samples / -61.0 dB, the rest 0. (1.3.1, each channel on its own: voice 620 samples /
            // -59.1 dB, mix 10 samples / -65.5 dB.) Stereo is held to the QA mark of -60 dB.
            CHECK(change < (in->channels() == 2 ? -60.0 : -55.0));
            CHECK(changed <= 30);
        }
    }
}

TEST(crackle_engine_mono_file_still_repaired) {
    // The higher bar for a file that is not stereo must not switch the repair off.
    const auto stereo = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 4.0, 71);
    AudioBuffer clean(1, stereo.frames(), kFs);
    clean.channel(0) = stereo.channel(0);
    auto dirty = clean;
    lab::CrackleSpec spec;
    spec.perSecond = 200.0;
    const auto truth = lab::injectCrackle(dirty, spec, 72);
    decrackle::DecrackleEngine e;
    const auto out = runEngine(e, dirty);
    std::size_t hit = 0;
    for (const auto& d : truth) hit += out.channel(0)[d.start] != dirty.channel(0)[d.start];
    const double red = db(sqErr(dirty, clean) / sqErr(out, clean));
    INFO("mono voice, %zu crackles (200/s): %zu repaired, error down %.1f dB", truth.size(), hit, red);
    // Measured when written: 631 of 855 repaired, error down 11.7 dB.
    CHECK(red > 6.0);
    CHECK(hit * 2 > truth.size());
}
