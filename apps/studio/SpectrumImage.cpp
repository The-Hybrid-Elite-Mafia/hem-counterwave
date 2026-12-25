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

namespace {

// Turns windowed frames into columns: row r shows the loudest FFT bin inside it, or the nearest bin when the row is narrower than one.
class Columns {
public:
    Columns(const AudioBuffer& a, const AudioBuffer* b, std::size_t fft, const SpectrumImage& img)
        : a_(a), b_(b), N_(fft), plan_(fft), X_(fft), pw_(fft / 2 + 1), win_(fft), k0_(static_cast<std::size_t>(img.rows)), k1_(static_cast<std::size_t>(img.rows)) {
        const double Nd = static_cast<double>(N_), sr = a.sampleRate();
        const std::size_t bins = N_ / 2 + 1;
        for (int r = 0; r < img.rows; ++r) {
            const double lo = img.rowLowHz(r) * Nd / sr, hi = img.rowHighHz(r) * Nd / sr;
            auto a0 = static_cast<std::size_t>(std::ceil(lo)), a1 = static_cast<std::size_t>(std::ceil(hi)); // [a0, a1)
            if (a1 <= a0) { a0 = static_cast<std::size_t>(std::lround(0.5 * (lo + hi))); a1 = a0 + 1; }
            k0_[static_cast<std::size_t>(r)] = std::min(a0, bins - 1);
            k1_[static_cast<std::size_t>(r)] = std::min(std::max(a1, a0 + 1), bins);
        }
        for (std::size_t i = 0; i < N_; ++i) win_[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / Nd);
        norm_ = (Nd / 4.0) * (Nd / 4.0); // |X| of a full-scale sine with a Hann window = N/4
    }
    // The frame centred on sample `centre`, into column col (which keeps the loudest it has seen).
    void add(std::ptrdiff_t centre, int col, SpectrumImage& img) {
        const auto start = centre - static_cast<std::ptrdiff_t>(N_ / 2), n = static_cast<std::ptrdiff_t>(a_.frames());
        for (std::size_t i = 0; i < N_; ++i) {
            const std::ptrdiff_t s = start + static_cast<std::ptrdiff_t>(i);
            double v = 0.0; // the mono mix, silence outside the song
            if (s >= 0 && s < n) {
                for (int c = 0; c < a_.channels(); ++c) v += b_ ? a_.data(c)[s] - b_->data(c)[s] : a_.data(c)[s];
                v /= a_.channels();
            }
            X_[i] = v * win_[i];
        }
        plan_.forward(X_);
        for (std::size_t k = 0; k < pw_.size(); ++k) pw_[k] = std::norm(X_[k]);
        float* dst = img.db.data() + static_cast<std::size_t>(col) * static_cast<std::size_t>(img.rows);
        for (std::size_t r = 0; r < k0_.size(); ++r) {
            double m = 0.0;
            for (std::size_t k = k0_[r]; k < k1_[r]; ++k) m = std::max(m, pw_[k]);
            const float v = m > 0.0 ? static_cast<float>(10.0 * std::log10(m / norm_)) : kSpectrumFloorDb;
            dst[r] = std::max(dst[r], std::max(v, kSpectrumFloorDb));
        }
    }

private:
    const AudioBuffer& a_;
    const AudioBuffer* b_;
    std::size_t N_;
    stft::FftPlan plan_;
    std::vector<std::complex<double>> X_;
    std::vector<double> pw_, win_;
    std::vector<std::size_t> k0_, k1_;
    double norm_ = 1.0;
};

} // namespace

SpectrumImage computeSpectrum(const AudioBuffer& a, const AudioBuffer* b, int maxCols, int rows) {
    SpectrumImage img;
    const double sr = a.sampleRate();
    const std::size_t n = a.frames();
    if (n == 0 || a.channels() <= 0 || sr <= 0.0 || maxCols <= 0 || rows <= 0) return img;
    if (b && !b->sameShape(a)) return img;
    const std::size_t N = sr >= 88200.0 ? 4096 : 2048, hop = N / 2;
    const std::size_t frames = n / hop + 1; // frame f starts at f*hop - N/2 (centred), zero padded at the edges
    img.cols = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(maxCols), std::max<std::size_t>(1, frames)));
    img.rows = rows;
    img.seconds = static_cast<double>(n) / sr;
    img.colSeconds = img.seconds / img.cols;
    img.fLo = 30.0;
    img.fHi = sr * 0.5;
    img.db.assign(static_cast<std::size_t>(img.cols) * static_cast<std::size_t>(rows), kSpectrumFloorDb);
    Columns columns(a, b, N, img);
    for (std::size_t f = 0; f < frames; ++f)
        columns.add(static_cast<std::ptrdiff_t>(f * hop), std::clamp(static_cast<int>(static_cast<double>(f * hop) / sr / img.colSeconds), 0, img.cols - 1), img);
    return img;
}

SpectrumImage computeSpectrumStretch(const AudioBuffer& a, const AudioBuffer* b, double startSec, double lenSec, int cols, int rows) {
    SpectrumImage img;
    const double sr = a.sampleRate();
    if (a.frames() == 0 || a.channels() <= 0 || sr <= 0.0 || cols <= 0 || rows <= 0) return img;
    if (b && !b->sameShape(a)) return img;
    const double song = static_cast<double>(a.frames()) / sr;
    const double t0 = std::clamp(startSec, 0.0, song), t1 = std::clamp(startSec + lenSec, 0.0, song);
    if (!(t1 - t0 > 1.0 / sr)) return img;
    std::size_t N = t1 - t0 < 0.6 ? 512 : t1 - t0 < 2.4 ? 1024 : 2048;
    if (sr >= 88200.0) N *= 2;
    img.cols = cols;
    img.rows = rows;
    img.startSec = t0;
    img.seconds = t1 - t0;
    img.colSeconds = img.seconds / cols;
    img.fLo = 30.0;
    img.fHi = sr * 0.5;
    img.db.assign(static_cast<std::size_t>(cols) * static_cast<std::size_t>(rows), kSpectrumFloorDb);
    Columns columns(a, b, N, img);
    // as many frames in a column as it takes for no sample to be missed
    const int per = std::max(1, static_cast<int>(std::ceil(img.colSeconds * sr / static_cast<double>(N / 2))));
    for (int c = 0; c < cols; ++c)
        for (int k = 0; k < per; ++k)
            columns.add(static_cast<std::ptrdiff_t>((t0 + (c + (k + 0.5) / per) * img.colSeconds) * sr), c, img);
    return img;
}

} // namespace cw::studio
