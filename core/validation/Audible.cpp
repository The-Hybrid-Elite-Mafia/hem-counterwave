#include "core/validation/Audible.h"

#include "core/numerics/Fft.h"
#include "core/numerics/Parallel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <vector>

namespace cw::validation {

namespace {

constexpr std::array<double, 25> kBark = {20,   100,  200,  300,  400,  510,  630,  770,  920,  1080, 1270, 1480, 1720,
                                          2000, 2320, 2700, 3150, 3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500};
constexpr std::size_t kBands = kBark.size() - 1;

} // namespace

AudibleChange audibleChange(const AudioBuffer& before, const AudioBuffer& after) {
    AudibleChange r;
    if (!before.sameShape(after) || before.frames() == 0 || !(before.sampleRate() > 0.0)) return r;
    const double sr = before.sampleRate();
    std::size_t n = 2048;
    while (static_cast<double>(n) < 0.04 * sr) n *= 2;
    const std::size_t hop = n / 2;
    std::vector<double> window(n);
    double windowPower = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        window[i] = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(n));
        windowPower += window[i] * window[i];
    }
    std::vector<std::size_t> edge(kBands + 1);
    for (std::size_t b = 0; b <= kBands; ++b) edge[b] = std::min(n / 2 + 1, static_cast<std::size_t>(std::ceil(kBark[b] * static_cast<double>(n) / sr)));
    const std::size_t frames = before.frames() <= n ? 1 : (before.frames() - n + hop - 1) / hop + 1;
    std::vector<float> moved(frames, 0.0f); // the biggest change of any counted band, dB
    const double full = 0.5 * windowPower * static_cast<double>(n) / 2.0; // band power of a full-scale sine, for the -80 dB floor
    par::forEach(frames, [&](std::size_t f) {
        const std::size_t at = f * hop;
        for (int c = 0; c < before.channels(); ++c) {
            const auto &x = before.channel(c), &y = after.channel(c);
            const std::size_t end = std::min(x.size(), at + n);
            if (at >= end || std::equal(x.begin() + static_cast<std::ptrdiff_t>(at), x.begin() + static_cast<std::ptrdiff_t>(end), y.begin() + static_cast<std::ptrdiff_t>(at))) continue;
            std::array<double, kBands> level[2];
            for (int k = 0; k < 2; ++k) {
                std::vector<std::complex<double>> buf(n);
                const auto& s = k ? y : x;
                for (std::size_t i = at; i < end; ++i) buf[i - at] = s[i] * window[i - at];
                fft::forward(buf);
                for (std::size_t b = 0; b < kBands; ++b) {
                    double p = 0.0;
                    for (std::size_t q = edge[b]; q < edge[b + 1]; ++q) p += std::norm(buf[q]);
                    level[k][b] = p;
                }
            }
            double loudest = 0.0;
            for (std::size_t b = 0; b < kBands; ++b) loudest = std::max({loudest, level[0][b], level[1][b]});
            const double floor = std::max(loudest * std::pow(10.0, -4.5), full * 1e-8);
            for (std::size_t b = 0; b < kBands; ++b) {
                if (std::max(level[0][b], level[1][b]) < floor) continue;
                const double db = std::fabs(10.0 * std::log10(std::max(level[0][b], 0.01 * floor) / std::max(level[1][b], 0.01 * floor)));
                moved[f] = std::max(moved[f], static_cast<float>(db));
            }
        }
    });
    std::size_t changed = 0;
    for (std::size_t f = 0; f < frames; ++f) {
        changed += moved[f] > kAudibleDb ? 1u : 0u;
        if (moved[f] > r.strongestDb) { r.strongestDb = moved[f]; r.strongestAtSec = static_cast<double>(f * hop + n / 2) / sr; }
    }
    r.share = static_cast<double>(changed) / static_cast<double>(frames);
    r.seconds = r.share * before.durationSeconds();
    r.probablyHeard = r.share > kAudibleShare || r.strongestDb > kPlainlyHeardDb;
    return r;
}

} // namespace cw::validation
