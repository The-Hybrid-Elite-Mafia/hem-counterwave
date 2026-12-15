// GLUE BUS (cw.glue) measured against the published control set of the bus compressor it is laid out from
// (THE BUS+ User Guide rev 1.1, pages 10-19): every ratio step, every attack and release step, the two-stage AUTO
// releases, the 12 dB/oct side-chain high-pass, LOW THD, the feedback detector, the colour levels, the mix modes,
// the stereo modes and the dynamic EQ (frequency points, range table, static gain, compression and expansion, bell
// Q). Test signals are DC steps (the detector then sees a flat level, so time constants read exactly) and sines.
#include "engines/glue/GlueBus.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <random>

using namespace cw;
using namespace cw::glue;

namespace {
constexpr double kFs = 48000.0;
constexpr double kPi = 3.14159265358979323846;

GlueSettings raw() {
    GlueSettings s;
    s.autoThreshold = false;
    s.thresholdDb = 0.0; // -18 dBFS
    s.gainMatch = false;
    s.peakCatch = false;
    s.scHpfHz = 0.0;
    s.attack = 0;
    s.release = 8;
    return s;
}

AudioBuffer stereo(const std::vector<double>& l, const std::vector<double>& r) {
    AudioBuffer b(2, l.size(), kFs);
    b.channel(0) = l;
    b.channel(1) = r;
    return b;
}
AudioBuffer mono2(const std::vector<double>& x) { return stereo(x, x); }

std::vector<double> sine(double f, double peakDbfs, double seconds) {
    const double a = std::pow(10.0, peakDbfs / 20.0);
    std::vector<double> x(static_cast<std::size_t>(seconds * kFs));
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = a * std::sin(2.0 * kPi * f * static_cast<double>(i) / kFs);
    return x;
}

double meanOf(const std::vector<float>& v, std::size_t a, std::size_t b) {
    double s = 0.0;
    for (std::size_t i = a; i < b; ++i) s += v[i];
    return s / static_cast<double>(b - a);
}

// amplitude of frequency f in x[a, b) (single-bin DFT, Hann window)
double amp(const std::vector<double>& x, std::size_t a, std::size_t b, double f) {
    std::complex<double> acc = 0.0;
    double wsum = 0.0;
    const double n = static_cast<double>(b - a);
    for (std::size_t i = a; i < b; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i - a) / n);
        acc += w * x[i] * std::polar(1.0, -2.0 * kPi * f * static_cast<double>(i) / kFs);
        wsum += w;
    }
    return 2.0 * std::abs(acc) / wsum;
}
double dbv(double r) { return 20.0 * std::log10(std::max(r, 1e-15)); }

// THD (harmonics 2..10 against the fundamental), dB
double thdDb(const std::vector<double>& x, std::size_t a, std::size_t b, double f0) {
    const double f = amp(x, a, b, f0);
    double h = 0.0;
    for (int k = 2; k <= 10; ++k) { const double v = amp(x, a, b, f0 * k); h += v * v; }
    return 10.0 * std::log10(std::max(h, 1e-30) / (f * f));
}

// time (s) from 'start' until the trace has moved 63.2 % of the way from its value at start to 'target'
double tau(const std::vector<float>& gr, std::size_t start, double target) {
    const double g0 = gr[start];
    const double goal = g0 + (1.0 - std::exp(-1.0)) * (target - g0);
    for (std::size_t i = start; i < gr.size(); ++i)
        if ((target < g0 && gr[i] <= goal) || (target > g0 && gr[i] >= goal)) return static_cast<double>(i - start) / kFs;
    return -1.0;
}
} // namespace

TEST(glue_static_curve_every_ratio_step) {
    // DC at -6 dBFS = 12 dB over the dial-0 threshold (-18 dBFS); far above the 6 dB knee, so GR = (1/R - 1) x 12
    const std::vector<double> dc(static_cast<std::size_t>(0.5 * kFs), std::pow(10.0, -6.0 / 20.0));
    for (int r = 0; r < 11; ++r) {
        auto s = raw();
        s.ratio = r;
        std::vector<float> gr;
        (void)compress(mono2(dc), s, nullptr, &gr);
        const double got = gr.back();
        const double want = (1.0 / kRatios[static_cast<std::size_t>(r)] - 1.0) * 12.0;
        INFO("ratio %5.1f:1  GR %.3f dB (expected %.3f), output %.2f dB re threshold", kRatios[static_cast<std::size_t>(r)], got, want,
             12.0 + got);
        CHECK_NEAR(got, want, 0.01);
    }
    // the three negative steps put the output BELOW the threshold, more each step (-2.5, -1.5, -0.5)
    CHECK(gainComputerDb(-6.0, -18.0, -2.5) + 12.0 < 0.0);
    CHECK(gainComputerDb(-6.0, -18.0, -0.5) < gainComputerDb(-6.0, -18.0, -1.5));
    CHECK(gainComputerDb(-6.0, -18.0, -1.5) < gainComputerDb(-6.0, -18.0, -2.5));
    // threshold dial: 31 steps -20..+20 dB; at dial +20 (= +2 dBFS) a -6 dBFS level is not compressed
    auto s = raw();
    s.thresholdDb = 20.0;
    std::vector<float> gr;
    (void)compress(mono2(dc), s, nullptr, &gr);
    CHECK_NEAR(gr.back(), 0.0, 1e-9);
}

TEST(glue_attack_every_step) {
    // DC step from -60 dBFS to -6 dBFS at 20:1; the reduction reaches 63 % of its final value after one attack time
    for (int a = 0; a < 11; ++a) {
        auto s = raw();
        s.ratio = 7;
        s.attack = a;
        const std::size_t t0 = static_cast<std::size_t>(0.05 * kFs);
        std::vector<double> x(static_cast<std::size_t>(0.4 * kFs), 0.001);
        for (std::size_t i = t0; i < x.size(); ++i) x[i] = std::pow(10.0, -6.0 / 20.0);
        std::vector<float> gr;
        (void)compress(mono2(x), s, nullptr, &gr);
        const double final = (1.0 / 20.0 - 1.0) * 12.0;
        const double t = tau(gr, t0, final);
        const double want = kAttackMs[static_cast<std::size_t>(a)] * 1e-3;
        INFO("attack step %2d: measured %.3f ms (manual %.1f ms)", a, 1e3 * t, 1e3 * want);
        CHECK(std::fabs(t - want) <= std::max(0.03 * want, 1.5 / kFs));
    }
}

TEST(glue_release_every_step_and_two_stage_auto) {
    for (int r = 0; r < 9; ++r) {
        auto s = raw();
        s.ratio = 7;
        s.release = r;
        const std::size_t t0 = static_cast<std::size_t>(0.3 * kFs);
        std::vector<double> x(static_cast<std::size_t>(6.0 * kFs), 0.001);
        for (std::size_t i = 0; i < t0; ++i) x[i] = std::pow(10.0, -6.0 / 20.0);
        std::vector<float> gr;
        (void)compress(mono2(x), s, nullptr, &gr);
        const double t = tau(gr, t0, 0.0);
        const double want = kReleaseS[static_cast<std::size_t>(r)];
        INFO("release step %d: measured %.4f s (manual %.2f s)", r, t, want);
        CHECK(std::fabs(t - want) <= 0.03 * want);
    }
    // AUTO (100 ms / 12 s) and AUTO 2 (50 ms / 6 s): a short loud burst lets go at the short time; long sustained
    // compression is held by the long stage
    for (int r : {kReleaseAuto, kReleaseAuto2}) {
        const auto [shortS, longS] = releaseTimes(r);
        double tShort = 0.0, held = 0.0, tailTau = 0.0;
        for (double burst : {0.03, 4.0}) {
            auto s = raw();
            s.ratio = 7;
            s.release = r;
            const std::size_t t0 = static_cast<std::size_t>(burst * kFs);
            std::vector<double> x(t0 + static_cast<std::size_t>(30.0 * kFs), 0.001);
            for (std::size_t i = 0; i < t0; ++i) x[i] = std::pow(10.0, -6.0 / 20.0);
            std::vector<float> gr;
            (void)compress(mono2(x), s, nullptr, &gr);
            if (burst < 0.1) {
                tShort = tau(gr, t0, 0.0);
            } else {
                held = gr[t0 + static_cast<std::size_t>(5.0 * shortS * kFs)] / gr[t0]; // share still held after 5 short constants
                // the long stage: time constant of the tail, measured from 1 s after the drop
                const std::size_t a = t0 + static_cast<std::size_t>(1.0 * kFs);
                tailTau = tau(gr, a, 0.0);
            }
        }
        INFO("AUTO %s: 30 ms burst lets go in %.3f s (short %.2f s); after 4 s of compression %.0f %% is still held after 5 short "
             "constants; tail time constant %.2f s (long %.0f s)",
             r == kReleaseAuto ? "1" : "2", tShort, shortS, 100.0 * held, tailTau, longS);
        CHECK(tShort > 0.0 && tShort < 1.6 * shortS);
        CHECK(held > 0.5);
        CHECK(std::fabs(tailTau - longS) < 0.05 * longS);
    }
}

TEST(glue_side_chain_hpf_12db_per_octave) {
    for (double fc : {30.0, 90.0, 150.0, 300.0}) {
        const double atFc = sideChainHpfDb(fc, fc, kFs);
        const double slope = sideChainHpfDb(fc, fc / 8.0, kFs) - sideChainHpfDb(fc, fc / 16.0, kFs);
        INFO("S/C HPF %.0f Hz: %.2f dB at cut-off, %.2f dB/oct well below it, %.3f dB at 1 kHz", fc, atFc, slope,
             sideChainHpfDb(fc, 1000.0, kFs));
        CHECK_NEAR(atFc, -3.01, 0.05);
        CHECK_NEAR(slope, 12.0, 0.3);
    }
    // in use: a loud 40 Hz tone compresses with the filter OUT and is ignored with it at 300 Hz
    const auto x = sine(40.0, -6.0, 1.0);
    auto s = raw();
    s.ratio = 4;
    s.release = 8;
    std::vector<float> off, on;
    (void)compress(mono2(x), s, nullptr, &off);
    s.scHpfHz = 300.0;
    (void)compress(mono2(x), s, nullptr, &on);
    const std::size_t a = static_cast<std::size_t>(0.5 * kFs);
    INFO("40 Hz at -6 dBFS, 4:1: GR %.2f dB with the filter OUT, %.2f dB with it at 300 Hz", meanOf(off, a, off.size()), meanOf(on, a, on.size()));
    CHECK(meanOf(off, a, off.size()) < -8.0);
    CHECK(meanOf(on, a, on.size()) > -0.5);
}

TEST(glue_low_thd_cleans_up_the_low_end) {
    // the guide's own test: 10:1, attack 0.1 ms, release 0.1 s, threshold 0 (here -18 dBFS), a low tone 12 dB over
    for (double f : {50.0, 100.0}) {
        const auto x = sine(f, -6.0, 2.0);
        auto s = raw();
        s.ratio = 6;
        s.attack = 0;
        s.release = 1;
        double thd[2];
        for (int lt = 0; lt < 2; ++lt) {
            s.lowThd = lt == 1;
            const auto y = compress(mono2(x), s).channel(0);
            thd[lt] = thdDb(y, static_cast<std::size_t>(0.5 * kFs), y.size(), f);
        }
        INFO("%.0f Hz, 10:1 / 0.1 ms / 0.1 s: THD %.1f dB normal, %.1f dB with LOW THD", f, thd[0], thd[1]);
        CHECK(thd[1] < thd[0] - 15.0);
        CHECK(thd[1] < -50.0);
    }
}

TEST(glue_feedback_detector_is_more_relaxed) {
    const std::vector<double> dc(static_cast<std::size_t>(0.5 * kFs), std::pow(10.0, -6.0 / 20.0));
    for (int r : {2, 4, 6}) {
        auto s = raw();
        s.ratio = r;
        s.feedback = true;
        std::vector<float> gr;
        (void)compress(mono2(dc), s, nullptr, &gr);
        const double R = kRatios[static_cast<std::size_t>(r)];
        // feedback: the detector sees out = in + GR, so out - T = (in - T) / (2 - 1/R)
        const double want = 12.0 / (2.0 - 1.0 / R) - 12.0;
        INFO("F/B at %.0f:1: GR %.3f dB (feedback law %.3f, feed-forward %.3f)", R, gr.back(), want, (1.0 / R - 1.0) * 12.0);
        CHECK_NEAR(gr.back(), want, 0.05);
        CHECK(gr.back() > (1.0 / R - 1.0) * 12.0);
    }
}

TEST(glue_colour_levels_add_low_harmonics_only) {
    const auto x = sine(1000.0, -6.0, 1.0);
    double last = -200.0;
    for (int lvl : {1, 3, 5, 7, 9}) {
        auto s = raw();
        s.thresholdDb = 20.0; // no gain reduction: colour alone
        s.colour = lvl;
        const auto y = compress(mono2(x), s).channel(0);
        const std::size_t a = static_cast<std::size_t>(0.2 * kFs);
        const double f1 = amp(y, a, y.size(), 1000.0);
        const double h2 = dbv(amp(y, a, y.size(), 2000.0) / f1), h3 = dbv(amp(y, a, y.size(), 3000.0) / f1);
        const double h4 = dbv(amp(y, a, y.size(), 4000.0) / f1);
        const double k = 0.004 * lvl, A = 0.5;
        INFO("colour %d: H2 %.1f dB (expected %.1f), H3 %.1f dB (expected %.1f), H4 %.1f dB", lvl, h2, dbv(k * A / 2.0), h3,
             dbv(0.5 * k * A * A / 4.0), h4);
        CHECK_NEAR(h2, dbv(k * A / 2.0), 0.3);
        CHECK_NEAR(h3, dbv(0.5 * k * A * A / 4.0), 0.5);
        CHECK(h4 < -100.0);
        CHECK(h2 > last);
        last = h2;
    }
}

TEST(glue_mix_classic_and_parallel) {
    const double v = std::pow(10.0, -6.0 / 20.0);
    const std::vector<double> dc(static_cast<std::size_t>(0.3 * kFs), v);
    auto s = raw();
    s.ratio = 6; // 10:1 -> GR -10.8 dB
    const double g = std::pow(10.0, (1.0 / 10.0 - 1.0) * 12.0 / 20.0);
    s.mix = 0.5;
    CHECK_NEAR(compress(mono2(dc), s).channel(0).back(), v * (0.5 + 0.5 * g), 1e-6);
    s.parallelMix = true;
    CHECK_NEAR(compress(mono2(dc), s).channel(0).back(), v * (1.0 + 0.5 * g), 1e-6);
    s.mix = 1.0; // parallel at full = wet only (audition)
    CHECK_NEAR(compress(mono2(dc), s).channel(0).back(), v * g, 1e-6);
    // manual make-up (-10 .. +20 dB) applies to the wet path when gain match is off
    s.parallelMix = false;
    s.makeupDb = 6.0;
    CHECK_NEAR(compress(mono2(dc), s).channel(0).back(), v * g * std::pow(10.0, 0.3), 1e-6);
}

TEST(glue_stereo_modes) {
    // classic stereo: one linked gain, so a left-heavy image keeps its exact L/R ratio
    const auto l = sine(220.0, -4.0, 1.0);
    std::vector<double> r = l;
    for (auto& v : r) v *= 0.25;
    auto s = raw();
    s.ratio = 4;
    s.release = 4;
    const auto y = compress(stereo(l, r), s);
    double worst = 0.0;
    for (std::size_t i = 0; i < l.size(); ++i)
        if (std::fabs(y.channel(0)[i]) > 1e-3) worst = std::max(worst, std::fabs(y.channel(1)[i] / y.channel(0)[i] - 0.25));
    INFO("classic stereo: worst L/R ratio drift %.2e", worst);
    CHECK(worst < 1e-9);
    // dual mono: the quiet side is compressed less than the loud side
    s.mode = BusMode::DualMono;
    const auto d = compress(stereo(l, r), s);
    const std::size_t a = static_cast<std::size_t>(0.5 * kFs);
    const double gl = dbv(amp(d.channel(0), a, l.size(), 220.0) / amp(l, a, l.size(), 220.0));
    const double gr = dbv(amp(d.channel(1), a, l.size(), 220.0) / amp(r, a, l.size(), 220.0));
    INFO("dual mono: loud side %.2f dB, quiet side %.2f dB", gl, gr);
    CHECK(gl < -6.0 && gr > gl + 6.0);
    // mid-side on a centred (mono) source: the side stays exactly zero
    s.mode = BusMode::MidSide;
    const auto m = compress(mono2(l), s);
    double side = 0.0;
    for (std::size_t i = 0; i < l.size(); ++i) side = std::max(side, std::fabs(m.channel(0)[i] - m.channel(1)[i]));
    CHECK(side < 1e-12);
    // sum side-chain: a fully out-of-phase pair has no sum, so it is not compressed
    std::vector<double> inv = l;
    for (auto& v : inv) v = -v;
    s.mode = BusMode::SumSideChain;
    std::vector<float> trace;
    (void)compress(stereo(l, inv), s, nullptr, &trace);
    CHECK(meanOf(trace, a, trace.size()) > -0.01);
}

TEST(glue_dynamic_eq_points_static_gain_and_bell_q) {
    // the guide's tables
    CHECK(kLfHz.front() == 20.0 && kLfHz[4] == 60.0 && kLfHz.back() == 170.0);
    CHECK(kHfHz.front() == 2000.0 && kHfHz[4] == 6000.0 && kHfHz.back() == 17000.0);
    CHECK(kBellHz.front() == 700.0 && kBellHz[7] == 4000.0 && kBellHz.back() == 16000.0);
    CHECK(kRangeDb.size() == 23u && kRangeDb.front() == 0.5 && kRangeDb[15] == 8.0 && kRangeDb.back() == 15.0);
    CHECK_NEAR(bellQ(5.0), 1.04, 0.01);
    CHECK_NEAR(bellQ(10.0), 1.87, 0.01);
    // static LF shelf +6 dB at 60 Hz (1st order): H = 1 + (G - 1) / (1 + j f / fc)
    auto s = raw();
    s.thresholdDb = 20.0;
    s.lf.on = true;
    s.lf.gainDb = 6.0;
    const double G = std::pow(10.0, 6.0 / 20.0);
    for (double f : {20.0, 60.0, 200.0, 1000.0}) {
        const auto x = sine(f, -20.0, 2.0);
        const auto y = compress(mono2(x), s).channel(0);
        const std::size_t a = static_cast<std::size_t>(0.5 * kFs);
        const double got = dbv(amp(y, a, y.size(), f) / amp(x, a, x.size(), f));
        const double want = dbv(std::abs(1.0 + (G - 1.0) / std::complex<double>(1.0, f / 60.0)));
        INFO("LF shelf +6 dB @ 60 Hz: %5.0f Hz %+.2f dB (1st-order law %+.2f)", f, got, want);
        CHECK_NEAR(got, want, 0.1);
    }
    // static HF bell +10 dB at 4 kHz: +10 dB at the centre, Q 1.87
    s = raw();
    s.thresholdDb = 20.0;
    s.hf.on = true;
    s.hf.bell = true;
    s.hf.gainDb = 10.0;
    const auto x = sine(4000.0, -20.0, 0.5);
    const auto y = compress(mono2(x), s).channel(0);
    const double centre = dbv(amp(y, 4800, y.size(), 4000.0) / amp(x, 4800, x.size(), 4000.0));
    INFO("HF bell +10 dB @ 4 kHz: %.2f dB at the centre", centre);
    CHECK_NEAR(centre, 10.0, 0.15);
}

TEST(glue_dynamic_eq_compresses_and_expands_within_range) {
    // HF shelf 6 kHz, amount 10 (threshold -30 dBFS on the band), range 6 dB. A loud 12 kHz tone moves the band by
    // the full range; a quiet one (-50 dBFS) does nothing.
    for (int sign : {-1, +1}) {
        for (double level : {-6.0, -50.0}) {
            auto s = raw();
            s.thresholdDb = 20.0;
            s.hf.on = true;
            s.hf.freq = 4;
            s.hf.amount = 10 * sign;
            s.hf.range = 11;
            const auto x = sine(12000.0, level, 1.0);
            GlueStats st;
            const auto y = compress(mono2(x), s, &st).channel(0);
            const std::size_t a = static_cast<std::size_t>(0.5 * kFs);
            const double got = dbv(amp(y, a, y.size(), 12000.0) / amp(x, a, x.size(), 12000.0));
            const double G = std::pow(10.0, (level > -20.0 ? 6.0 * sign : 0.0) / 20.0);
            // digital (bilinear, pre-warped) 1st-order high-pass at 6 kHz, evaluated at 12 kHz
            const double t = std::tan(kPi * 6000.0 / kFs);
            const auto z1 = std::polar(1.0, -2.0 * kPi * 12000.0 / kFs);
            const auto lp = t * (1.0 + z1) / ((1.0 + t) + (t - 1.0) * z1);
            const double want = dbv(std::abs(1.0 + (G - 1.0) * (1.0 - lp)));
            INFO("HF %s, 12 kHz at %.0f dBFS: %+.2f dB (expected %+.2f with the band at %+.0f dB)", sign < 0 ? "COMP" : "EXP", level, got,
                 want, level > -20.0 ? 6.0 * sign : 0.0);
            CHECK_NEAR(got, want, 0.25);
        }
    }
}

TEST(glue_finish_safety_gain_match_peak_and_bypass) {
    // drum-like test loop: loudness back to the input's, no sample above the input's own peak, bypass bit-identical
    std::mt19937_64 rng(7);
    std::normal_distribution<double> g(0.0, 1.0);
    std::vector<double> l(static_cast<std::size_t>(8.0 * kFs), 0.0), r = l;
    for (std::size_t k = 0; k * 12000 < l.size(); ++k)
        for (std::size_t i = 0; i < 6000 && k * 12000 + i < l.size(); ++i) {
            const double e = std::exp(-static_cast<double>(i) / 1500.0);
            const double kick = 0.6 * std::sin(2.0 * kPi * 55.0 * static_cast<double>(i) / kFs) * e;
            l[k * 12000 + i] += kick + 0.15 * g(rng) * e;
            r[k * 12000 + i] += kick + 0.15 * g(rng) * e;
        }
    for (std::size_t i = 0; i < l.size(); ++i) { const double pad = 0.05 * std::sin(2.0 * kPi * 330.0 * static_cast<double>(i) / kFs); l[i] += pad; r[i] += pad; }
    const auto in = stereo(l, r);
    GlueSettings s; // defaults: auto threshold 2 dB, 2:1, 30 ms, AUTO, S/C HPF 90 Hz, gain match, peak catch
    GlueStats st;
    const auto out = compress(in, s, &st);
    INFO("defaults: threshold %.1f dBFS (dial %+.1f), loud-half GR %.2f dB, loudness %.2f -> %.2f LUFS, peak %.2f -> %.2f dBFS",
         st.thresholdDbfs, st.thresholdDialDb, st.loudGrDb, st.inLufs, st.outLufs, st.inPeakDb, st.outPeakDb);
    CHECK_NEAR(st.loudGrDb, -2.0, 0.15);
    CHECK_NEAR(st.outLufs, st.inLufs, 0.1);
    CHECK(st.outPeakDb <= std::min(-0.1, st.inPeakDb) + 1e-9);

    GlueEngine e;
    CHECK(e.configure(kFs, 2).has_value());
    const auto det = e.detect(in);
    AudioBuffer y;
    CHECK(e.process(in, det, y).has_value()); // bypassed by default
    CHECK(y.channel(0) == in.channel(0) && y.channel(1) == in.channel(1));
    e.setBypassed(false);
    CHECK(e.process(in, det, y).has_value()); // strength 0
    CHECK(y.channel(0) == in.channel(0));
    CHECK(!e.setParameter("ratio", 1.5).has_value());
    CHECK(!e.setParameter("ratio", 11.0).has_value());
    CHECK(e.setParameter("ratio", 10.0).has_value());
}
