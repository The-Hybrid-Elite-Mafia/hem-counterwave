// Artifact Genome regression tests on REAL Suno audio labelled by ear by the producer (2026-12-11).
//
// Source: "FUCK YOUR INDUSTRY" (Suno WAV, 16-bit, 48 kHz). Excerpts are stored unmodified in tests/data/real_suno/.
//  - fyi_roll_clean_7.0-9.0s.wav       : fast roll at 0.87-1.45 s of the clip. Verdict: clean music. Must be PROTECTED.
//  - fyi_zc_tick_glitch_152.5-155.0s.wav: 808 sustain with a tick at both zero crossings of every cycle at
//                                         0.7-1.7 s of the clip. First verdict: corruption; the producer later judged the
//                                         original fine. Must be CAUGHT (reported); repaired only on explicit opt-in.
//  - fyi_lead_in_0.0-0.5s.wav          : the song's first half second. The old detector raised 3 false flags here.
// Both bursts sit on a ~23 ms grid, so "ignore periodic bursts" would have protected the corruption too.
#include "core/audio/WavFile.h"
#include "core/lab/DegradationLab.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declick/ZeroCrossTicks.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <numbers>
#include <string>

using namespace cw;

namespace {
AudioBuffer loadClip(const std::string& name) {
    auto r = readWav(std::string(CW_TEST_DATA_DIR) + "/real_suno/" + name);
    if (!r) {
        INFO("could not read %s: %s", name.c_str(), r.error().c_str());
        return {};
    }
    return r->audio;
}

std::size_t countKind(const DetectionResult& d, const std::string& kind, double fs, double t0, double t1) {
    std::size_t n = 0;
    for (const auto& e : d.events) {
        const double t = static_cast<double>(e.start) / fs;
        if (e.kind == kind && t >= t0 && t < t1) ++n;
    }
    return n;
}

AudioBuffer restoreAll(const AudioBuffer& in, const DetectionResult& det, bool repairZcTicks = false) {
    declick::DeclickEngine eng;
    (void)eng.configure(in.sampleRate(), in.channels());
    (void)eng.setParameter("strength", 100.0);
    (void)eng.setParameter("repair_zc_ticks", repairZcTicks ? 1.0 : 0.0);
    eng.setBypassed(false);
    DetectionResult approved = det;
    approved.events.clear();
    for (const auto& e : det.events)
        if (isRepairable(e) || (repairZcTicks && e.kind == "zc-tick")) approved.events.push_back(e);
    AudioBuffer out;
    (void)eng.process(in, approved, out);
    return out;
}
} // namespace

TEST(genome_real_roll_is_protected_and_left_bit_identical) {
    auto clip = loadClip("fyi_roll_clean_7.0-9.0s.wav");
    CHECK(clip.channels() == 2);
    if (clip.channels() != 2) return;
    const double fs = clip.sampleRate();
    declick::DeclickEngine eng;
    (void)eng.configure(fs, 2);
    auto det = eng.detect(clip);
    const auto zc = countKind(det, "zc-tick", fs, 0.0, 2.0);
    const auto rep = countKind(det, "click", fs, 0.80, 1.50);
    const auto prot = countKind(det, "protected-transient", fs, 0.80, 1.50);
    INFO("roll clip: zc-ticks %zu, repairable clicks in roll %zu, protected hits %zu", zc, rep, prot);
    CHECK(zc == 0);
    CHECK(rep == 0);
    CHECK(prot >= 20);
    auto out = restoreAll(clip, det);
    std::size_t changed = 0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = static_cast<std::size_t>(0.80 * fs); i < static_cast<std::size_t>(1.50 * fs); ++i)
            changed += out.channel(c)[i] != clip.channel(c)[i];
    INFO("roll clip: samples changed inside the roll after a full-strength restore: %zu", changed);
    CHECK(changed == 0);
}

TEST(genome_real_zero_cross_tick_glitch_is_caught_and_repaired) {
    auto clip = loadClip("fyi_zc_tick_glitch_152.5-155.0s.wav");
    CHECK(clip.channels() == 2);
    if (clip.channels() != 2) return;
    const double fs = clip.sampleRate();
    declick::DeclickEngine eng;
    (void)eng.configure(fs, 2);
    auto det = eng.detect(clip);
    std::size_t perCh[2] = {0, 0};
    for (const auto& e : det.events)
        if (e.kind == "zc-tick" && e.genomeId == "HEM-AG-0001") ++perCh[e.channel];
    INFO("glitch clip: HEM-AG-0001 ticks L %zu, R %zu; protected %zu", perCh[0], perCh[1],
         countKind(det, "protected-transient", fs, 0.0, 2.5));
    CHECK(perCh[0] >= 50 && perCh[1] >= 50);
    CHECK(countKind(det, "protected-transient", fs, 0.0, 2.5) == 0);
    // Ticks lie inside the burst Steven marked (153.3-154.2 s of the song = 0.8-1.7 s of the clip), with a margin.
    CHECK(countKind(det, "zc-tick", fs, 0.0, 0.6) == 0);
    CHECK(countKind(det, "zc-tick", fs, 1.8, 2.5) == 0);
    for (int c = 0; c < 2; ++c) {
        auto zc = declick::detectZeroCrossTicks(clip.channel(c), c, fs);
        CHECK(!zc.regions.empty());
        if (zc.regions.empty()) continue;
        INFO("ch%d region %.2f-%.2f s, bass %.1f Hz, R1 %.2f, R2 %.2f, tick rate %.0f/s", c,
             static_cast<double>(zc.regions[0].start) / fs, static_cast<double>(zc.regions[0].end) / fs, zc.regions[0].f0Hz,
             zc.regions[0].r1, zc.regions[0].r2, zc.regions[0].tickRateHz);
        CHECK_NEAR(zc.regions[0].f0Hz, 43.8, 3.0);
        CHECK(zc.regions[0].r2 >= 0.6);
        CHECK(zc.regions[0].r1 <= 0.35);
    }
    // Default: HEM-AG-0001 is report-only (unconfirmed by ear), so a default restore changes nothing in the burst.
    {
        auto def = restoreAll(clip, det);
        std::size_t changed = 0;
        for (int c = 0; c < 2; ++c)
            for (const auto& g : declick::detectZeroCrossTicks(clip.channel(c), c, fs).regions)
                for (std::size_t i = g.start; i < g.end; ++i) changed += def.channel(c)[i] != clip.channel(c)[i];
        INFO("default restore: %zu samples changed inside the HEM-AG-0001 regions (report-only)", changed);
        CHECK(changed == 0);
    }
    // Explicit opt-in repair: the fingerprint must be gone, and nothing outside the repaired ticks may change.
    auto out = restoreAll(clip, det, true);
    for (int c = 0; c < 2; ++c) {
        auto after = declick::detectZeroCrossTicks(out.channel(c), c, fs);
        INFO("ch%d after repair: %zu HEM-AG-0001 regions remain", c, after.regions.size());
        CHECK(after.regions.empty());
        std::vector<unsigned char> inEvent(clip.frames(), 0);
        for (const auto& e : det.events)
            if (e.channel == c && (isRepairable(e) || e.kind == "zc-tick"))
                for (std::size_t i = e.start; i < e.start + e.length && i < clip.frames(); ++i) inEvent[i] = 1;
        std::size_t outside = 0;
        for (std::size_t i = 0; i < clip.frames(); ++i) outside += !inEvent[i] && out.channel(c)[i] != clip.channel(c)[i];
        CHECK(outside == 0);
    }
}

TEST(genome_real_lead_in_raises_no_false_flags) {
    auto clip = loadClip("fyi_lead_in_0.0-0.5s.wav");
    CHECK(clip.channels() == 2);
    if (clip.channels() != 2) return;
    declick::DeclickEngine eng;
    (void)eng.configure(clip.sampleRate(), 2);
    auto det = eng.detect(clip);
    const auto early = countKind(det, "click", clip.sampleRate(), 0.0, 0.05);
    INFO("lead-in: %zu events total, %zu click events in the first 50 ms", det.events.size(), early);
    CHECK(early == 0);
}

TEST(genome_file_edges_are_not_scored_from_one_side) {
    // A loud tone that starts abruptly at sample 0 and stops abruptly at the last sample: only one-sided
    // evidence exists at the edges, which used to produce "clicks" at the very first samples.
    const double fs = 48000.0;
    AudioBuffer a(1, static_cast<std::size_t>(fs * 0.5), fs);
    lab::Rng rng(11);
    for (std::size_t i = 0; i < a.frames(); ++i)
        a.channel(0)[i] = 0.4 * std::sin(2.0 * std::numbers::pi * 220.0 * static_cast<double>(i) / fs) + 0.001 * rng.gaussian();
    a.channel(0)[0] = 0.4; // hard edge
    declick::DeclickEngine eng;
    (void)eng.configure(fs, 1);
    auto det = eng.detect(a);
    std::size_t edge = 0;
    for (const auto& e : det.events)
        if (e.start < 32 || e.start + e.length > a.frames() - 32) ++edge;
    INFO("edge events: %zu", edge);
    CHECK(edge == 0);
}

TEST(genome_synthetic_fingerprint_separates_zero_cross_ticks_from_rolls) {
    // Generalisation check on synthetic material (not tuned on it): a 44 Hz sub with
    //  (a) a short tick at both zero crossings of every cycle  -> must be flagged,
    //  (b) the same sub with a hi-hat roll at a free-running 62 Hz rate -> must not be flagged,
    //  (c) the same sub with ticks at only one phase per cycle  -> must not be flagged (R1 high).
    const double fs = 48000.0, f0 = 44.0;
    const std::size_t N = static_cast<std::size_t>(fs * 1.5);
    auto sub = [&](std::vector<double>& x) {
        x.assign(N, 0.0);
        for (std::size_t i = 0; i < N; ++i) x[i] = 0.4 * std::sin(2.0 * std::numbers::pi * f0 * static_cast<double>(i) / fs);
    };
    auto tick = [&](std::vector<double>& x, std::size_t at, double amp, lab::Rng& rng) {
        for (std::size_t k = 0; k < 12 && at + k < N; ++k) x[at + k] += amp * rng.gaussian() * std::exp(-static_cast<double>(k) / 3.0);
    };
    lab::Rng rng(5);
    std::vector<double> a, b, c;
    sub(a); sub(b); sub(c);
    const double period = fs / f0;
    for (double t = 0.0; t + period < static_cast<double>(N); t += period) {
        tick(a, static_cast<std::size_t>(t), 0.08, rng);                 // upward zero crossing
        tick(a, static_cast<std::size_t>(t + period / 2.0), 0.08, rng);  // downward zero crossing
        tick(c, static_cast<std::size_t>(t + period / 4.0), 0.08, rng);  // one phase only (positive peak)
    }
    for (double t = 0.0; t < static_cast<double>(N); t += fs / 62.0) tick(b, static_cast<std::size_t>(t), 0.08, rng);
    const auto ra = declick::detectZeroCrossTicks(a, 0, fs);
    const auto rb = declick::detectZeroCrossTicks(b, 0, fs);
    const auto rc = declick::detectZeroCrossTicks(c, 0, fs);
    INFO("synthetic: zero-cross ticks -> %zu regions, free roll -> %zu, one-phase ticks -> %zu", ra.regions.size(), rb.regions.size(),
         rc.regions.size());
    CHECK(!ra.regions.empty());
    CHECK(rb.regions.empty());
    CHECK(rc.regions.empty());
}
