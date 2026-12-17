#pragma once
// HEM QA harness: the signal type and the deterministic random source every generator uses.
//
// Engine-agnostic. Nothing in tests/qa_harness/ except the CounterWave* files knows about CounterWave, so the
// harness core (QaSignal, SignalMetrics, SignalGenerators, IEngineTestAdapter, AllocCounter, QaGates, QaReport) can be
// copied into any other C++23 audio project and pointed at its engines through new adapters.
//
// Samples are 32-bit float (what a float WAV, a DAW bus or a plugin buffer holds). Every measurement is accumulated in
// double precision.
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace qa {

inline constexpr double kPi = std::numbers::pi;

struct Signal {
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> ch; // planar: ch[channel][frame]

    Signal() = default;
    Signal(int channels, std::size_t frames, double fs) : sampleRate(fs), ch(static_cast<std::size_t>(channels), std::vector<float>(frames, 0.0f)) {}

    int channels() const noexcept { return static_cast<int>(ch.size()); }
    std::size_t frames() const noexcept { return ch.empty() ? 0 : ch.front().size(); }
    double seconds() const noexcept { return sampleRate > 0.0 ? static_cast<double>(frames()) / sampleRate : 0.0; }
    bool sameShape(const Signal& o) const noexcept { return channels() == o.channels() && frames() == o.frames(); }
    std::vector<float>& operator[](int c) { return ch[static_cast<std::size_t>(c)]; }
    const std::vector<float>& operator[](int c) const { return ch[static_cast<std::size_t>(c)]; }
};

inline bool bitIdentical(const Signal& a, const Signal& b) {
    if (!a.sameShape(b)) return false;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) {
            // compare the bit patterns, so -0.0 vs +0.0 and NaN payloads count as differences
            const float x = a[c][i], y = b[c][i];
            if (std::bit_cast<std::uint32_t>(x) != std::bit_cast<std::uint32_t>(y)) return false;
        }
    return true;
}

// Portable deterministic random numbers (std::normal_distribution differs between standard libraries, so the
// harness never uses it: the same seed gives the same signal on MSVC, libstdc++ and in the Python cross-check).
class Rng {
public:
    explicit Rng(std::uint64_t seed) : s_(seed ^ 0x9E3779B97F4A7C15ull) {}
    std::uint64_t next() noexcept { // SplitMix64
        std::uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    double uniform() noexcept { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); } // [0, 1)
    double uniform(double a, double b) noexcept { return a + (b - a) * uniform(); }
    double gauss() noexcept { // Box-Muller, one value per call
        double u1 = uniform();
        if (u1 < 1e-300) u1 = 1e-300;
        const double u2 = uniform();
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2);
    }

private:
    std::uint64_t s_;
};

} // namespace qa
