#pragma once
// In-place iterative radix-2 complex FFT (power-of-two sizes) and helpers.
// Verified against numpy.fft by reference_python/verify_reference.py.
#include <complex>
#include <cstddef>
#include <span>
#include <vector>

namespace cw::fft {

bool isPowerOfTwo(std::size_t n) noexcept;
// Forward transform (e^{-j...}), no scaling. Returns false if size is not a power of two.
bool forward(std::vector<std::complex<double>>& x);
// Inverse transform including 1/N scaling.
bool inverse(std::vector<std::complex<double>>& x);

// Periodic Hann window of length n.
std::vector<double> hann(std::size_t n);

// Power spectrum |X[k]|^2 for k = 0..n/2 of a windowed real frame (frame.size() == window.size(), power of two).
void powerSpectrum(std::span<const double> frame, std::span<const double> window, std::vector<double>& out);

} // namespace cw::fft
