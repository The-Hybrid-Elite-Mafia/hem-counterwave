#pragma once
// Frame-by-frame STFT for long signals (Phase I engines).
//
// Same framing and window as cw::stft::analyze (periodic Hann, frame f starts at f*hop - (N - hop) of the signal,
// zero-padded outside it), but frames are produced one at a time, so a full song never needs a whole complex
// spectrogram in memory. transform() resynthesises by weighted overlap-add divided by the accumulated squared window,
// so a callback that leaves the spectrum unchanged reproduces the input to rounding error at every sample.
#include "core/numerics/Stft.h"

#include <complex>
#include <cstddef>
#include <functional>
#include <vector>

namespace cw::stft {

// Number of frames needed so every sample of a signal of length len is covered by N/hop frames.
std::size_t frameCount(std::size_t len, std::size_t fftSize, std::size_t hop);

// Periodic Hann window of length n.
std::vector<double> hannPeriodic(std::size_t n);

// The transforms of forEachFrame one by one, for work that runs side by side: load(f, buf) puts the spectrum of frame f into buf.
class FrameSource {
public:
    FrameSource(const std::vector<double>& x, std::size_t n, std::size_t hop);
    std::size_t frames() const noexcept { return frames_; }
    void load(std::size_t f, std::vector<std::complex<double>>& buf) const;
private:
    const std::vector<double>& x_;
    std::size_t n_, hop_, frames_;
    FftPlan plan_;
    std::vector<double> w_;
};

// Analysis only. fn(frameIndex, spectrum) sees the full N-point spectrum; bins 0..N/2 are the meaningful half.
void forEachFrame(const std::vector<double>& x, std::size_t fftSize, std::size_t hop,
                  const std::function<void(std::size_t, const std::vector<std::complex<double>>&)>& fn);

// Analysis, modification, resynthesis. fn may change bins 0..N/2; the upper half is rebuilt as their conjugate
// mirror (and the imaginary parts of bins 0 and N/2 are dropped), so the output is always real.
std::vector<double> transform(const std::vector<double>& x, std::size_t fftSize, std::size_t hop,
                              const std::function<void(std::size_t, std::vector<std::complex<double>>&)>& fn);

} // namespace cw::stft
