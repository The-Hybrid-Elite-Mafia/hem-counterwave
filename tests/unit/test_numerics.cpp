#include "core/lab/DegradationLab.h"
#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Fft.h"
#include "core/numerics/Linalg.h"
#include "engines/declick/ArInterpolators.h"
#include "tests/TestHarness.h"

#include <complex>
#include <numbers>

using namespace cw;

TEST(levinson_exact_on_analytic_ar1_autocorrelation) {
    // AR(1) x[n] = 0.9 x[n-1] + e  =>  r[k] proportional to 0.9^k. Exact answer: a = [1, -0.9, 0, 0].
    std::vector<double> r = {1.0, 0.9, 0.81, 0.729};
    auto res = ar::levinsonDurbin(r, 3);
    CHECK(res.ok);
    CHECK_NEAR(res.a[1], -0.9, 1e-14);
    CHECK_NEAR(res.a[2], 0.0, 1e-14);
    CHECK_NEAR(res.a[3], 0.0, 1e-14);
    CHECK_NEAR(res.predictionErrorPower, 1.0 - 0.81, 1e-14);
}

TEST(burg_recovers_known_ar2_process) {
    // x[n] = 1.6 x[n-1] - 0.8 x[n-2] + e[n]   => a = [1, -1.6, 0.8]
    lab::Rng rng(5);
    std::vector<double> x(200000, 0.0);
    for (std::size_t n = 2; n < x.size(); ++n) x[n] = 1.6 * x[n - 1] - 0.8 * x[n - 2] + rng.gaussian();
    auto b = ar::burg(x, 2);
    CHECK(b.ok);
    CHECK_NEAR(b.a[1], -1.6, 0.01);
    CHECK_NEAR(b.a[2], 0.8, 0.01);
    CHECK_NEAR(b.predictionErrorPower, 1.0, 0.03);
}

TEST(burg_multi_segment_equals_single_segment_when_contiguous) {
    lab::Rng rng(6);
    std::vector<double> x(4000);
    for (auto& v : x) v = rng.gaussian();
    auto one = ar::burg(x, 10);
    std::vector<std::span<const double>> segs{std::span<const double>(x)};
    auto multi = ar::burg(segs, 10);
    for (std::size_t k = 0; k <= 10; ++k) CHECK(one.a[k] == multi.a[k]);
}

TEST(fft_matches_analytic_results) {
    std::vector<std::complex<double>> x(64, 0.0);
    x[0] = 1.0;
    CHECK(fft::forward(x));
    for (auto& v : x) CHECK_NEAR(std::abs(v - std::complex<double>(1.0, 0.0)), 0.0, 1e-14);
    // Cosine at bin 5: energy exactly at bins 5 and 59, each N/2.
    std::vector<std::complex<double>> c(64);
    for (std::size_t n = 0; n < 64; ++n) c[n] = std::cos(2.0 * std::numbers::pi * 5.0 * static_cast<double>(n) / 64.0);
    auto orig = c;
    fft::forward(c);
    CHECK_NEAR(c[5].real(), 32.0, 1e-12);
    CHECK_NEAR(c[59].real(), 32.0, 1e-12);
    CHECK_NEAR(std::abs(c[6]), 0.0, 1e-12);
    fft::inverse(c);
    for (std::size_t n = 0; n < 64; ++n) CHECK_NEAR(std::abs(c[n] - orig[n]), 0.0, 1e-14);
    std::vector<std::complex<double>> notPow2(48);
    CHECK(!fft::forward(notPow2));
}

TEST(cholesky_solves_spd_system_and_rejects_bad_sizes) {
    la::Matrix A(3);
    const double M[3][3] = {{4, 2, 0.6}, {2, 5, 1}, {0.6, 1, 3}};
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) A(i, j) = M[i][j];
    const std::vector<double> xTrue = {1.0, -2.0, 0.5};
    std::vector<double> b(3, 0.0);
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) b[i] += M[i][j] * xTrue[j];
    CHECK(la::solveSpd(A, b));
    for (int i = 0; i < 3; ++i) CHECK_NEAR(b[i], xTrue[i], 1e-13);
    std::vector<double> wrong(2, 0.0);
    CHECK(!la::solveSpd(A, wrong));
}

TEST(lsar_reconstructs_pure_sinusoid_below_minus_60_db) {
    // A sinusoid obeys an exact AR(2) recursion, so LSAR should recover a 40-sample gap almost exactly.
    // Measured 2026-12-11: max error 2.35e-4 on amplitude 0.5 (about -66 dB). Burg's estimate of a
    // pure tone is slightly biased, which is why this is not at machine precision.
    const double fs = 44100.0;
    std::vector<double> x(4096);
    for (std::size_t n = 0; n < x.size(); ++n) x[n] = 0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(n) / fs + 0.3);
    auto truth = x;
    for (std::size_t n = 2000; n < 2040; ++n) x[n] = 0.9; // destroy the gap
    declick::GapRequest req{2000, 40, 8, 512};
    auto g = declick::reconstructGap(x, {}, req, declick::Method::Lsar);
    CHECK(g.ok);
    double maxErr = 0.0;
    for (std::size_t i = 0; i < 40; ++i) maxErr = std::max(maxErr, std::fabs(g.estimate[i] - truth[2000 + i]));
    INFO("max abs error on 40-sample gap in a 440 Hz sinusoid: %.3g", maxErr);
    CHECK(maxErr < 0.5e-3); // -60 dB re amplitude 0.5
}

TEST(lsar_handles_gap_touching_file_edges) {
    std::vector<double> x(1000);
    for (std::size_t n = 0; n < x.size(); ++n) x[n] = std::sin(0.05 * static_cast<double>(n));
    auto truth = x;
    for (std::size_t n = 0; n < 5; ++n) x[n] = 1.0;
    for (std::size_t n = 995; n < 1000; ++n) x[n] = 1.0;
    auto g1 = declick::reconstructGap(x, {}, {0, 5, 8, 256}, declick::Method::Lsar);
    auto g2 = declick::reconstructGap(x, {}, {995, 5, 8, 256}, declick::Method::Lsar);
    CHECK(g1.ok && g2.ok);
    double e = 0.0;
    for (std::size_t i = 0; i < 5; ++i) e = std::max({e, std::fabs(g1.estimate[i] - truth[i]), std::fabs(g2.estimate[i] - truth[995 + i])});
    INFO("edge-gap max error %.3g", e);
    CHECK(e < 1e-4);
}
