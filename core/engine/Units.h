#pragma once
// Strongly-typed physical units. Engines declare every parameter with an explicit
// unit so that a value in milliseconds can never be passed where samples are expected.
#include <cmath>
#include <cstddef>
#include <string_view>

namespace cw {

enum class Unit { Hertz, Kilohertz, Decibels, Milliseconds, Samples, Percent, DimensionlessQ, Confidence, Ratio, Count };

constexpr std::string_view unitSymbol(Unit u) noexcept {
    switch (u) {
    case Unit::Hertz: return "Hz";
    case Unit::Kilohertz: return "kHz";
    case Unit::Decibels: return "dB";
    case Unit::Milliseconds: return "ms";
    case Unit::Samples: return "samples";
    case Unit::Percent: return "%";
    case Unit::DimensionlessQ: return "Q";
    case Unit::Confidence: return "conf(0..1)";
    case Unit::Ratio: return "x";
    case Unit::Count: return "count";
    }
    return "?";
}

template <class Tag>
struct Quantity {
    double value = 0.0;
    constexpr explicit Quantity(double v = 0.0) : value(v) {}
};
struct HertzTag {};
struct DecibelTag {};
struct MillisecondTag {};
using Hertz = Quantity<HertzTag>;
using Decibels = Quantity<DecibelTag>;
using Milliseconds = Quantity<MillisecondTag>;

inline std::size_t toSamples(Milliseconds ms, Hertz fs) {
    const double s = ms.value * 1e-3 * fs.value;
    return s <= 0.0 ? 0u : static_cast<std::size_t>(std::llround(s));
}
inline double dbToGain(Decibels d) { return std::pow(10.0, d.value / 20.0); }
inline double gainToDb(double g) { return g > 0.0 ? 20.0 * std::log10(g) : -400.0; }

} // namespace cw
