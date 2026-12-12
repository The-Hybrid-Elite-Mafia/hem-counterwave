#include "core/lab/ImpulseLab.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cw::lab {

std::vector<InjectedDefect> injectCrackle(AudioBuffer& audio, const CrackleSpec& spec, std::uint64_t seed) {
    std::vector<InjectedDefect> out;
    Rng rng(seed);
    const double fs = audio.sampleRate();
    const std::size_t n = audio.frames();
    for (int c = 0; c < audio.channels(); ++c) {
        auto& x = audio.channel(c);
        const double meanGap = fs / std::max(1e-9, spec.perSecond);
        double pos = rng.uniform(0.0, meanGap);
        while (pos < static_cast<double>(n)) {
            const auto s = static_cast<std::size_t>(pos);
            const std::size_t len = 1 + static_cast<std::size_t>(rng.uniform() * static_cast<double>(spec.maxLength));
            const double db = rng.uniform(spec.minDbfs, spec.maxDbfs);
            const double amp = std::pow(10.0, db / 20.0) * (rng.uniform() < 0.5 ? -1.0 : 1.0);
            std::size_t used = 0;
            for (std::size_t k = 0; k < len && s + k < n; ++k, ++used) x[s + k] += amp * std::pow(-0.55, static_cast<double>(k));
            if (used) out.push_back({c, s, used, "crackle"});
            // exponential gaps, at least the crackle length + 2
            pos += std::max(static_cast<double>(len + 2), -meanGap * std::log(std::max(1e-12, 1.0 - rng.uniform())));
        }
    }
    return out;
}

std::vector<InjectedDefect> injectPulses(AudioBuffer& audio, const PulseSpec& spec, std::uint64_t seed) {
    std::vector<InjectedDefect> out;
    Rng rng(seed);
    const double fs = audio.sampleRate();
    const std::size_t n = audio.frames();
    const auto minGap = static_cast<std::size_t>(0.05 * fs);
    for (int c = 0; c < audio.channels(); ++c) {
        auto& x = audio.channel(c);
        const double meanGap = fs / std::max(1e-9, spec.perSecond);
        std::size_t pos = static_cast<std::size_t>(0.05 * fs + rng.uniform(0.0, meanGap));
        while (pos + spec.maxLength + minGap < n) {
            const std::size_t len = spec.minLength + static_cast<std::size_t>(rng.uniform() * static_cast<double>(spec.maxLength - spec.minLength + 1));
            const double amp = rng.uniform(spec.minAmplitude, spec.maxAmplitude) * (rng.uniform() < 0.5 ? -1.0 : 1.0);
            for (std::size_t k = 0; k < len; ++k)
                x[pos + k] += amp * std::sin(std::numbers::pi * (static_cast<double>(k) + 0.5) / static_cast<double>(len));
            out.push_back({c, pos, len, "half-sine"});
            pos += minGap + static_cast<std::size_t>(rng.uniform(0.0, 2.0 * meanGap));
        }
    }
    return out;
}

} // namespace cw::lab
