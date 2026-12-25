// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#pragma once
// A song that was made at an old sample rate and brought up to today's rate, once by the bad converter and once with only the copies that converter adds taken away (what a perfect repair would give).
// Written on its own from the textbook formulas: it shares no code with engines/alias.
#include "core/audio/AudioBuffer.h"

#include <cmath>
#include <functional>
#include <numbers>
#include <vector>

namespace cw::ratechange {

enum class Converter { LeakyFilter, NearestSample, StraightLine, Cubic };
struct Pair { AudioBuffer clean, dirty; };

namespace detail {
inline double sinc(double u) { return std::fabs(u) < 1e-12 ? 1.0 : std::sin(std::numbers::pi * u) / (std::numbers::pi * u); }
inline double hann(double u, double reach) { return std::fabs(u) >= reach ? 0.0 : 0.5 + 0.5 * std::cos(std::numbers::pi * u / reach); }
// a kernel h(u), |u| < reach old samples, as a fine table
class Table {
public:
    Table(double reach, const std::function<double(double)>& h) : reach_(reach), t_(static_cast<std::size_t>(2.0 * reach * kPer) + 2) {
        for (std::size_t i = 0; i < t_.size(); ++i) t_[i] = h(static_cast<double>(i) / kPer - reach);
    }
    double at(double u) const {
        const double p = (u + reach_) * kPer;
        if (p < 0.0 || p >= static_cast<double>(t_.size() - 1)) return 0.0;
        const auto i = static_cast<std::size_t>(p);
        return t_[i] + (p - static_cast<double>(i)) * (t_[i + 1] - t_[i]);
    }
    double reach() const { return reach_; }
private:
    static constexpr double kPer = 512.0;
    double reach_;
    std::vector<double> t_;
};
inline double value(const std::vector<double>& lo, double t, double reach, const std::function<double(double)>& h) {
    double s = 0.0;
    for (auto k = static_cast<std::ptrdiff_t>(std::ceil(t - reach)); static_cast<double>(k) <= t + reach; ++k)
        if (k >= 0 && k < static_cast<std::ptrdiff_t>(lo.size())) s += lo[static_cast<std::size_t>(k)] * h(t - static_cast<double>(k));
    return s;
}
} // namespace detail

// leakDb: only for LeakyFilter, how far down the filter pushes the copies.
inline Pair change(const AudioBuffer& x, double oldRate, Converter how, double leakDb = -30.0) {
    using namespace detail;
    const double fs = x.sampleRate(), step = oldRate / fs, up = fs / oldRate;
    // down to the old rate with a proper filter (flat to 0.45 of it)
    const Table down(200.0, [&](double u) { return 0.9 * step * sinc(0.9 * step * u) * hann(u, 200.0); }); // u in new samples
    // back up: a proper filter, and what the converter does instead
    const Table good(48.0, [](double u) { return sinc(u) * hann(u, 48.0); });
    const Table wide(24.0, [&](double u) { return up * sinc(up * u) * hann(u, 24.0); }); // lets every copy through at full size
    const double g = std::pow(10.0, leakDb / 20.0);
    std::function<double(double)> h;
    double reach = 1.0;
    switch (how) {
    case Converter::LeakyFilter: reach = 48.0; h = [&](double u) { return good.at(u) + g * (wide.at(u) - good.at(u)); }; break;
    case Converter::NearestSample: reach = 0.5; h = [](double u) { return u >= -0.5 && u < 0.5 ? 1.0 : 0.0; }; break;
    case Converter::StraightLine: reach = 1.0; h = [](double u) { return std::fabs(u) < 1.0 ? 1.0 - std::fabs(u) : 0.0; }; break;
    case Converter::Cubic:
        reach = 2.0;
        h = [](double u) { const double a = std::fabs(u); return a < 1.0 ? 1.5 * a * a * a - 2.5 * a * a + 1.0 : a < 2.0 ? -0.5 * a * a * a + 2.5 * a * a - 4.0 * a + 2.0 : 0.0; };
        break;
    }
    // the converter's own effect on the sound itself (it dulls the top a little): its kernel, limited to the old band
    const Table own(how == Converter::LeakyFilter ? 1.0 : 48.0, [&](double u) {
        if (how == Converter::LeakyFilter) return 0.0;
        constexpr int per = 200;
        const int n = static_cast<int>(2.0 * reach) * per;
        double s = 0.0;
        for (int i = 0; i < n; ++i) { const double v = -reach + (i + 0.5) / per; s += h(v) * sinc(u - v); }
        return s / per * hann(u, 48.0);
    });
    Pair p{AudioBuffer(x.channels(), x.frames(), fs), AudioBuffer(x.channels(), x.frames(), fs)};
    for (int c = 0; c < x.channels(); ++c) {
        std::vector<double> lo(static_cast<std::size_t>(static_cast<double>(x.frames()) * step) + 2);
        for (std::size_t k = 0; k < lo.size(); ++k) lo[k] = value(x.channel(c), static_cast<double>(k) * up, 200.0, [&](double u) { return down.at(u); });
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double t = static_cast<double>(i) * step;
            p.dirty.channel(c)[i] = value(lo, t, reach, h);
            p.clean.channel(c)[i] = how == Converter::LeakyFilter ? value(lo, t, 48.0, [&](double u) { return good.at(u); }) : value(lo, t, 48.0, [&](double u) { return own.at(u); });
        }
    }
    return p;
}

} // namespace cw::ratechange
