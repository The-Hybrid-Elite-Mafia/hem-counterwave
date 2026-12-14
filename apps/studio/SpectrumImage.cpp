#include "apps/studio/SpectrumImage.h"

#include "core/numerics/Stft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace cw::studio {

double SpectrumImage::rowLowHz(int row) const {
    if (rows <= 0 || fHi <= fLo) return 0.0;
    return fLo * std::pow(fHi / fLo, static_cast<double>(row) / rows);
}
double SpectrumImage::rowHighHz(int row) const { return rowLowHz(row + 1); }
int SpectrumImage::rowOfHz(double hz) const {
    if (rows <= 0 || !(hz >= fLo) || !(hz < fHi)) return -1;
    return std::clamp(static_cast<int>(std::floor(std::log(hz / fLo) / std::log(fHi / fLo) * rows)), 0, rows - 1);
}

SpectrumImage computeSpectrum(const AudioBuffer& a, const AudioBuffer* b, int maxCols, int rows) {
    SpectrumImage img;
    const double sr = a.sampleRate();
    const std::size_t n = a.frames();
    const int ch = a.channels();
    if (n == 0 || ch <= 0 || sr <= 0.0 || maxCols <= 0 || rows <= 0) return img;
    if (b && !b->sameShape(a)) return img;
    const std::size_t N = sr >= 88200.0 ? 4096 : 2048;
    const std::size_t hop = N / 2;
    const double Nd = static_cast<double>(N);
    std::vector<double> mono(n, 0.0);
    for (int c = 0; c < ch; ++c) {
        const double* x = a.data(c);
        const double* y = b ? b->data(c) : nullptr;
        for (std::size_t i = 0; i < n; ++i) mono[i] += y ? x[i] - y[i] : x[i];
    }
    for (double& v : mono) v /= ch;

    const std::size_t frames = n / hop + 1; // frame f starts at f*hop - N/2 (centred), zero padded at the edges
    img.cols = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(maxCols), std::max<std::size_t>(1, frames)));
    img.rows = rows;
    img.seconds = static_cast<double>(n) / sr;
    img.colSeconds = img.seconds / img.cols;
    img.fLo = 30.0;
    img.fHi = sr * 0.5;
    img.db.assign(static_cast<std::size_t>(img.cols) * static_cast<std::size_t>(rows), kSpectrumFloorDb);

    // which FFT bins feed each row: bins inside the row, or the nearest bin when the row is narrower than one bin
    const std::size_t bins = N / 2 + 1;
    std::vector<std::size_t> k0(static_cast<std::size_t>(rows)), k1(static_cast<std::size_t>(rows));
    for (int r = 0; r < rows; ++r) {
        const double lo = img.rowLowHz(r) * Nd / sr, hi = img.rowHighHz(r) * Nd / sr;
        auto a0 = static_cast<std::size_t>(std::ceil(lo)), a1 = static_cast<std::size_t>(std::ceil(hi)); // [a0, a1)
        if (a1 <= a0) { a0 = static_cast<std::size_t>(std::lround(0.5 * (lo + hi))); a1 = a0 + 1; }
        k0[static_cast<std::size_t>(r)] = std::min(a0, bins - 1);
        k1[static_cast<std::size_t>(r)] = std::min(std::max(a1, a0 + 1), bins);
    }
    std::vector<double> win(N);
    for (std::size_t i = 0; i < N; ++i) win[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(N));
    const double norm = (Nd / 4.0) * (Nd / 4.0); // |X| of a full-scale sine with a Hann window = N/4
    stft::FftPlan plan(N);
    std::vector<std::complex<double>> X(N);
    std::vector<double> pw(bins);
    for (std::size_t f = 0; f < frames; ++f) {
        const auto start = static_cast<std::ptrdiff_t>(f * hop) - static_cast<std::ptrdiff_t>(N / 2);
        for (std::size_t i = 0; i < N; ++i) {
            const std::ptrdiff_t s = start + static_cast<std::ptrdiff_t>(i);
            X[i] = (s >= 0 && s < static_cast<std::ptrdiff_t>(n)) ? std::complex<double>(mono[static_cast<std::size_t>(s)] * win[i], 0.0) : 0.0;
        }
        plan.forward(X);
        for (std::size_t k = 0; k < bins; ++k) pw[k] = std::norm(X[k]);
        const double centre = static_cast<double>(f * hop) / sr;
        const int col = std::clamp(static_cast<int>(centre / img.colSeconds), 0, img.cols - 1);
        float* dst = img.db.data() + static_cast<std::size_t>(col) * static_cast<std::size_t>(rows);
        for (int r = 0; r < rows; ++r) {
            double m = 0.0;
            for (std::size_t k = k0[static_cast<std::size_t>(r)]; k < k1[static_cast<std::size_t>(r)]; ++k) m = std::max(m, pw[k]);
            const float v = m > 0.0 ? static_cast<float>(10.0 * std::log10(m / norm)) : kSpectrumFloorDb;
            dst[r] = std::max(dst[r], std::max(v, kSpectrumFloorDb));
        }
    }
    return img;
}

} // namespace cw::studio
