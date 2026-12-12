#pragma once
// Short-time Fourier transform with exact weighted-overlap-add resynthesis.
//
// Analysis and synthesis both use a periodic Hann window. Resynthesis divides by the
// accumulated squared window, so analyse -> synthesise with unit gains reproduces the
// input to rounding error (tested < 1e-12) at every sample, including the file edges.
// A precomputed twiddle table makes this FFT much faster than cw::fft for repeated use.
#include <complex>
#include <cstddef>
#include <vector>

namespace cw::stft {

class FftPlan {
public:
    explicit FftPlan(std::size_t n); // n must be a power of two >= 4
    std::size_t size() const noexcept { return n_; }
    void forward(std::vector<std::complex<double>>& x) const;
    void inverse(std::vector<std::complex<double>>& x) const; // includes 1/n
private:
    void run(std::vector<std::complex<double>>& x, bool inv) const;
    std::size_t n_;
    std::vector<std::complex<double>> tw_;
    std::vector<std::size_t> rev_;
};

struct Spectrogram {
    std::size_t fftSize = 0;
    std::size_t hop = 0;
    std::size_t frames = 0;
    std::size_t bins = 0;        // fftSize / 2 + 1
    std::size_t signalLength = 0;
    double sampleRate = 0.0;
    std::vector<std::complex<double>> X; // frames * bins, frame-major

    std::complex<double>& at(std::size_t f, std::size_t k) { return X[f * bins + k]; }
    const std::complex<double>& at(std::size_t f, std::size_t k) const { return X[f * bins + k]; }
    double binHz(std::size_t k) const { return static_cast<double>(k) * sampleRate / static_cast<double>(fftSize); }
};

// Frame f covers samples [f*hop - fftSize + hop, ...) of the zero-padded signal so every
// input sample is covered by fftSize/hop frames.
Spectrogram analyze(const std::vector<double>& x, double sampleRate, std::size_t fftSize, std::size_t hop);
std::vector<double> synthesize(const Spectrogram& s);

} // namespace cw::stft
