#include "core/numerics/Fft.h"

#include <cmath>
#include <numbers>
#include <utility>

namespace cw::fft {

bool isPowerOfTwo(std::size_t n) noexcept { return n != 0 && (n & (n - 1)) == 0; }

namespace {
bool transform(std::vector<std::complex<double>>& x, bool inv) {
    const std::size_t n = x.size();
    if (!isPowerOfTwo(n)) return false;
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(x[i], x[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * std::numbers::pi / static_cast<double>(len) * (inv ? 1.0 : -1.0);
        for (std::size_t i = 0; i < n; i += len) {
            for (std::size_t k = 0; k < len / 2; ++k) {
                // Direct twiddle evaluation (no recurrence) keeps rounding error low.
                const std::complex<double> w(std::cos(ang * static_cast<double>(k)), std::sin(ang * static_cast<double>(k)));
                const std::complex<double> u = x[i + k];
                const std::complex<double> v = x[i + k + len / 2] * w;
                x[i + k] = u + v;
                x[i + k + len / 2] = u - v;
            }
        }
    }
    if (inv) {
        const double s = 1.0 / static_cast<double>(n);
        for (auto& c : x) c *= s;
    }
    return true;
}
} // namespace

bool forward(std::vector<std::complex<double>>& x) { return transform(x, false); }
bool inverse(std::vector<std::complex<double>>& x) { return transform(x, true); }

std::vector<double> hann(std::size_t n) {
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i)
        w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    return w;
}

void powerSpectrum(std::span<const double> frame, std::span<const double> window, std::vector<double>& out) {
    const std::size_t n = frame.size();
    std::vector<std::complex<double>> buf(n);
    for (std::size_t i = 0; i < n; ++i) buf[i] = frame[i] * window[i];
    forward(buf);
    out.resize(n / 2 + 1);
    for (std::size_t k = 0; k <= n / 2; ++k) out[k] = std::norm(buf[k]);
}

} // namespace cw::fft
