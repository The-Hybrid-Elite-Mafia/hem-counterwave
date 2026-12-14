// Phase U: the spectrogram shown in the restoration workspace is a measurement (dB re a full-scale sine).
#include "apps/studio/SpectrumImage.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <numbers>

using namespace cw;
using namespace cw::studio;

namespace {
AudioBuffer sine(double hz, double amp, double seconds, double fs, int channels = 2) {
    AudioBuffer b(channels, static_cast<std::size_t>(seconds * fs), fs);
    for (int c = 0; c < channels; ++c)
        for (std::size_t i = 0; i < b.frames(); ++i) b.channel(c)[i] = amp * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / fs);
    return b;
}
} // namespace

TEST(spectrum_image_reads_a_sine_at_its_level_and_band) {
    for (double fs : {44100.0, 48000.0, 96000.0}) {
        const double amp = std::pow(10.0, -6.0 / 20.0);
        const auto x = sine(1000.0, amp, 15.0, fs);
        const auto img = computeSpectrum(x, nullptr, 512, 160);
        CHECK(img.valid() && img.cols == 512 && img.rows == 160);
        CHECK_NEAR(img.seconds, 15.0, 1e-9);
        const int row = img.rowOfHz(1000.0);
        CHECK(row >= 0);
        CHECK(img.rowLowHz(row) <= 1000.0 && img.rowHighHz(row) > 1000.0);
        // middle of the song, away from the zero-padded edges
        float best = -1000.0f;
        int bestRow = -1;
        const int col = img.cols / 2;
        for (int r = 0; r < img.rows; ++r)
            if (img.at(col, r) > best) { best = img.at(col, r); bestRow = r; }
        if (std::abs(bestRow - row) > 1 || best < -7.6f || best > -5.8f) INFO("fs %.0f: best row %d (%.0f-%.0f Hz) %.2f dB, 1 kHz row %d", fs, bestRow, img.rowLowHz(bestRow), img.rowHighHz(bestRow), best, row);
        CHECK(std::abs(bestRow - row) <= 1);
        CHECK(best > -7.6f && best < -5.8f); // -6 dBFS, Hann scalloping at most 1.42 dB
        CHECK(img.at(col, img.rowOfHz(100.0)) < -60.0f);
        CHECK(img.at(col, img.rowOfHz(10000.0)) < -60.0f);
    }
}

TEST(spectrum_image_of_a_difference_and_edge_cases) {
    const auto x = sine(440.0, 0.5, 1.0, 48000.0);
    const auto same = computeSpectrum(x, &x, 64, 32);
    CHECK(same.valid());
    float mx = -1000.0f;
    for (float v : same.db) mx = std::max(mx, v);
    CHECK(mx == kSpectrumFloorDb); // nothing changed: the difference image is silent
    AudioBuffer half = x;
    for (int c = 0; c < 2; ++c)
        for (double& v : half.channel(c)) v *= 0.5;
    const auto diff = computeSpectrum(x, &half, 64, 32);
    const int r = diff.rowOfHz(440.0);
    CHECK(diff.at(32, r) > -14.0f && diff.at(32, r) < -11.0f); // 0.25 amplitude = -12 dB
    CHECK(!computeSpectrum(AudioBuffer{}).valid());
    AudioBuffer mono(1, 100, 48000.0);
    CHECK(!computeSpectrum(x, &mono).valid()); // shapes must match
    const auto tiny = computeSpectrum(mono, nullptr, 4096, 16);
    CHECK(tiny.valid() && tiny.cols >= 1 && tiny.cols <= 4096);
}
