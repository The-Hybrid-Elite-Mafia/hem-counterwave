#include "core/numerics/StreamingStft.h"

#include "core/numerics/Parallel.h"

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

FrameSource::FrameSource(const std::vector<double>& x, std::size_t n, std::size_t hop)
    : x_(x), n_(n), hop_(hop), frames_((checkArgs(n, hop), frameCount(x.size(), n, hop))), plan_(n), w_(hannPeriodic(n)) {}

void FrameSource::load(std::size_t f, std::vector<std::complex<double>>& buf) const {
    buf.resize(n_);
    loadFrame(x_, w_, static_cast<std::ptrdiff_t>(f * hop_) - static_cast<std::ptrdiff_t>(n_ - hop_), buf);
    plan_.forward(buf);
}

void forEachFrame(const std::vector<double>& x, std::size_t n, std::size_t hop,
                  const std::function<void(std::size_t, const std::vector<std::complex<double>>&)>& fn) {
    const FrameSource source(x, n, hop); // the transforms run side by side, fn gets the frames one after another, in order
    par::inOrder<std::vector<std::complex<double>>>(source.frames(), [&](std::size_t f, std::vector<std::complex<double>>& buf) { source.load(f, buf); },
                                                    [&](std::size_t f, const std::vector<std::complex<double>>& buf) { fn(f, buf); });
}

std::vector<double> transform(const std::vector<double>& x, std::size_t n, std::size_t hop,
                              const std::function<void(std::size_t, std::vector<std::complex<double>>&)>& fn) {
    checkArgs(n, hop);
    const FftPlan plan(n);
    const auto w = hannPeriodic(n);
    const std::size_t len = x.size();
    std::vector<double> acc(len, 0.0), wsum(len, 0.0);
    const std::size_t half = n / 2, frames = frameCount(len, n, hop);
    const auto from = [&](std::size_t f) { return static_cast<std::ptrdiff_t>(f * hop) - static_cast<std::ptrdiff_t>(n - hop); };
    // Both transforms run side by side; fn gets the frames one after another, in order, and so does the overlap-add.
    const std::size_t batch = par::cores() <= 1 ? 1 : 4 * static_cast<std::size_t>(par::cores());
    std::vector<std::vector<std::complex<double>>> bufs(std::min(batch, frames), std::vector<std::complex<double>>(n));
    for (std::size_t f0 = 0; f0 < frames; f0 += batch) {
        const std::size_t count = std::min(batch, frames - f0);
        const par::Share part(static_cast<double>(count) / static_cast<double>(frames));
        {
            const par::Share there(0.5);
            par::forEach(count, [&](std::size_t i) {
                loadFrame(x, w, from(f0 + i), bufs[i]);
                plan.forward(bufs[i]);
            });
        }
        for (std::size_t i = 0; i < count; ++i) fn(f0 + i, bufs[i]);
        par::forEach(count, [&](std::size_t i) {
            auto& buf = bufs[i];
            buf[0] = {buf[0].real(), 0.0};
            buf[half] = {buf[half].real(), 0.0};
            for (std::size_t k = 1; k < half; ++k) buf[n - k] = std::conj(buf[k]);
            plan.inverse(buf);
        });
        for (std::size_t c = 0; c < count; ++c) {
            const auto& buf = bufs[c];
            const std::ptrdiff_t start = from(f0 + c);
            for (std::size_t i = 0; i < n; ++i) {
                const std::ptrdiff_t j = start + static_cast<std::ptrdiff_t>(i);
                if (j < 0 || j >= static_cast<std::ptrdiff_t>(len)) continue;
                acc[static_cast<std::size_t>(j)] += buf[i].real() * w[i];
                wsum[static_cast<std::size_t>(j)] += w[i] * w[i];
            }
        }
    }
    for (std::size_t i = 0; i < len; ++i) acc[i] = wsum[i] > 0.0 ? acc[i] / wsum[i] : 0.0;
    return acc;
}

} // namespace cw::stft
