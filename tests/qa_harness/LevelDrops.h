// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#pragma once
// Short level drop-outs for tests: the gain of every sample of a song in which the sound falls `count` times by `db` and comes back. Where, how long and how fast is drawn, not picked: one somewhere in every
// equal part of the song, 30 to 200 ms long, each edge its own 1 to 6 ms raised cosine. Written on its own: it shares no code with engines/dropout (which measures with straight edges).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

namespace cw::leveldrops {

struct Planted { double start, end; }; // seconds, the middle of each edge
inline std::vector<double> gains(std::size_t frames, double fs, double db, int count, std::uint64_t seed, std::vector<Planted>* where = nullptr) {
    std::mt19937_64 rng(seed ^ 0x20d20bu);
    const auto draw = [&](double lo, double hi) { return lo + (hi - lo) * static_cast<double>(rng() >> 11) / 9007199254740992.0; };
    const double low = std::pow(10.0, db / 20.0), part = static_cast<double>(frames) / fs / static_cast<double>(count);
    std::vector<double> g(frames, 1.0);
    for (int q = 0; q < count; ++q) {
        const double len = draw(0.030, 0.200), in = draw(0.001, 0.006), out = draw(0.001, 0.006);
        const double from = part * static_cast<double>(q) + draw(0.15, std::max(0.16, part - len - 0.15)), to = from + len;
        for (auto i = static_cast<std::size_t>(from * fs); i < std::min(frames, static_cast<std::size_t>(to * fs) + 1); ++i) {
            const double t = static_cast<double>(i) / fs, u = std::clamp(std::min((t - from) / in, (to - t) / out), 0.0, 1.0);
            g[i] = 1.0 + (0.5 - 0.5 * std::cos(std::numbers::pi * u)) * (low - 1.0);
        }
        if (where) where->push_back({from + 0.5 * in, to - 0.5 * out});
    }
    return g;
}

} // namespace cw::leveldrops
