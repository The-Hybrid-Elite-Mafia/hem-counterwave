#include "core/numerics/StreamingStft.h"

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace cw::stft {

std::size_t frameCount(std::size_t len, std::size_t n, std::size_t hop) {
    if (len == 0) return 0;
    // last frame must start at or after len - hop so that the final sample is covered by N/hop frames
    return (len + n - hop + hop - 1) / hop;
}

std::vector<double> hannPeriodic(std::size_t n) {
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i)
        w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    return w;
}

namespace {
void checkArgs(std::size_t n, std::size_t hop) {
    if (n < 4 || (n & (n - 1)) != 0) throw std::invalid_argument("STFT size must be a power of two >= 4");
    if (hop == 0 || hop > n / 2 || n % hop != 0) throw std::invalid_argument("STFT hop must divide N and be <= N/2");
}

void loadFrame(const std::vector<double>& x, const std::vector<double>& w, std::ptrdiff_t start,
               std::vector<std::complex<double>>& buf) {
    const std::size_t n = w.size();
    const auto len = static_cast<std::ptrdiff_t>(x.size());
    for (std::size_t i = 0; i < n; ++i) {
        const std::ptrdiff_t j = start + static_cast<std::ptrdiff_t>(i);
        buf[i] = (j >= 0 && j < len) ? std::complex<double>(x[static_cast<std::size_t>(j)] * w[i], 0.0) : 0.0;
    }
}
} // namespace

void forEachFrame(const std::vector<double>& x, std::size_t n, std::size_t hop,
                  const std::function<void(std::size_t, const std::vector<std::complex<double>>&)>& fn) {
    checkArgs(n, hop);
    const FftPlan plan(n);
    const auto w = hannPeriodic(n);
    std::vector<std::complex<double>> buf(n);
    const std::size_t frames = frameCount(x.size(), n, hop);
    for (std::size_t f = 0; f < frames; ++f) {
        const std::ptrdiff_t start = static_cast<std::ptrdiff_t>(f * hop) - static_cast<std::ptrdiff_t>(n - hop);
        loadFrame(x, w, start, buf);
        plan.forward(buf);
        fn(f, buf);
    }
}

std::vector<double> transform(const std::vector<double>& x, std::size_t n, std::size_t hop,
                              const std::function<void(std::size_t, std::vector<std::complex<double>>&)>& fn) {
    checkArgs(n, hop);
    const FftPlan plan(n);
    const auto w = hannPeriodic(n);
    std::vector<std::complex<double>> buf(n);
    const std::size_t len = x.size();
    std::vector<double> acc(len, 0.0), wsum(len, 0.0);
    const std::size_t frames = frameCount(len, n, hop);
    const std::size_t half = n / 2;
    for (std::size_t f = 0; f < frames; ++f) {
        const std::ptrdiff_t start = static_cast<std::ptrdiff_t>(f * hop) - static_cast<std::ptrdiff_t>(n - hop);
        loadFrame(x, w, start, buf);
        plan.forward(buf);
        fn(f, buf);
        buf[0] = {buf[0].real(), 0.0};
        buf[half] = {buf[half].real(), 0.0};
        for (std::size_t k = 1; k < half; ++k) buf[n - k] = std::conj(buf[k]);
        plan.inverse(buf);
        for (std::size_t i = 0; i < n; ++i) {
            const std::ptrdiff_t j = start + static_cast<std::ptrdiff_t>(i);
            if (j < 0 || j >= static_cast<std::ptrdiff_t>(len)) continue;
            acc[static_cast<std::size_t>(j)] += buf[i].real() * w[i];
            wsum[static_cast<std::size_t>(j)] += w[i] * w[i];
        }
    }
    for (std::size_t i = 0; i < len; ++i) acc[i] = wsum[i] > 0.0 ? acc[i] / wsum[i] : 0.0;
    return acc;
}

} // namespace cw::stft
