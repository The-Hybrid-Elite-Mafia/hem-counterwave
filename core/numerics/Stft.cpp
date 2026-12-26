#include "core/numerics/Stft.h"

#include "core/numerics/Parallel.h"

#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace cw::stft {

FftPlan::FftPlan(std::size_t n) : n_(n) {
    if (n < 4 || (n & (n - 1)) != 0) throw std::invalid_argument("FftPlan: size must be a power of two >= 4");
    tw_.resize(n / 2);
    for (std::size_t k = 0; k < n / 2; ++k) {
        const double a = -2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n);
        tw_[k] = {std::cos(a), std::sin(a)};
    }
    rev_.resize(n);
    std::size_t bits = 0;
    while ((std::size_t{1} << bits) < n) ++bits;
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t r = 0;
        for (std::size_t b = 0; b < bits; ++b)
            if (i & (std::size_t{1} << b)) r |= std::size_t{1} << (bits - 1 - b);
        rev_[i] = r;
    }
}

void FftPlan::run(std::vector<std::complex<double>>& x, bool inv) const {
    for (std::size_t i = 0; i < n_; ++i)
        if (i < rev_[i]) std::swap(x[i], x[rev_[i]]);
    for (std::size_t len = 2; len <= n_; len <<= 1) {
        const std::size_t half = len / 2, step = n_ / len;
        for (std::size_t i = 0; i < n_; i += len) {
            for (std::size_t k = 0; k < half; ++k) {
                std::complex<double> w = tw_[k * step];
                if (inv) w = std::conj(w);
                const std::complex<double> u = x[i + k];
                const std::complex<double> v = x[i + k + half] * w;
                x[i + k] = u + v;
                x[i + k + half] = u - v;
            }
        }
    }
    if (inv) {
        const double s = 1.0 / static_cast<double>(n_);
        for (auto& v : x) v *= s;
    }
}

void FftPlan::forward(std::vector<std::complex<double>>& x) const { run(x, false); }
void FftPlan::inverse(std::vector<std::complex<double>>& x) const { run(x, true); }

namespace {
std::vector<double> periodicHann(std::size_t n) {
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    return w;
}
} // namespace

Spectrogram analyze(const std::vector<double>& x, double sampleRate, std::size_t fftSize, std::size_t hop) {
    if (hop == 0 || hop > fftSize) throw std::invalid_argument("stft::analyze: bad hop");
    Spectrogram s;
    s.fftSize = fftSize;
    s.hop = hop;
    s.bins = fftSize / 2 + 1;
    s.signalLength = x.size();
    s.sampleRate = sampleRate;
    const std::size_t pad = fftSize - hop;
    s.frames = (x.size() + pad + hop - 1) / hop;
    s.X.assign(s.frames * s.bins, {0.0, 0.0});
    const FftPlan plan(fftSize);
    const auto w = periodicHann(fftSize);
    par::forEach(s.frames, [&](std::size_t f) { // every frame on its own
        std::vector<std::complex<double>> buf(fftSize);
        // Sample index of buf[0] is f*hop - pad (may be negative => zero).
        for (std::size_t i = 0; i < fftSize; ++i) {
            const std::size_t pos = f * hop + i;
            double v = 0.0;
            if (pos >= pad && pos - pad < x.size()) v = x[pos - pad];
            buf[i] = {v * w[i], 0.0};
        }
        plan.forward(buf);
        for (std::size_t k = 0; k < s.bins; ++k) s.at(f, k) = buf[k];
    });
    return s;
}

std::vector<double> synthesize(const Spectrogram& s) {
    const std::size_t n = s.fftSize, pad = n - s.hop;
    const FftPlan plan(n);
    const auto w = periodicHann(n);
    std::vector<double> acc(s.signalLength + 2 * n, 0.0), norm(s.signalLength + 2 * n, 0.0);
    par::inOrder<std::vector<std::complex<double>>>(s.frames,
        [&](std::size_t f, std::vector<std::complex<double>>& buf) {
            buf.resize(n);
            for (std::size_t k = 0; k < s.bins; ++k) buf[k] = s.at(f, k);
            for (std::size_t k = 1; k < n / 2; ++k) buf[n - k] = std::conj(buf[k]);
            plan.inverse(buf);
        },
        [&](std::size_t f, const std::vector<std::complex<double>>& buf) {
            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t pos = f * s.hop + i;
                acc[pos] += buf[i].real() * w[i];
                norm[pos] += w[i] * w[i];
            }
        });
    std::vector<double> y(s.signalLength, 0.0);
    for (std::size_t i = 0; i < s.signalLength; ++i) {
        const double d = norm[i + pad];
        y[i] = d > 1e-12 ? acc[i + pad] / d : 0.0;
    }
    return y;
}

} // namespace cw::stft
