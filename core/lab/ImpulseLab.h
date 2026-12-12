#pragma once
// Phase H ground truth for the crackle and pulse/thump engines: known defects injected into clean lab music.
#include "core/audio/AudioBuffer.h"
#include "core/lab/DegradationLab.h"

#include <cstdint>
#include <vector>

namespace cw::lab {

struct CrackleSpec {
    double perSecond = 400.0;  // crackles per second per channel
    double minDbfs = -48.0;    // peak level range (log-uniform)
    double maxDbfs = -24.0;
    std::size_t maxLength = 4; // samples per crackle (1..maxLength): impulse with an alternating decaying tail
};
// Adds crackle in place (independent per channel). Returns the exact corrupted regions (shape "crackle").
std::vector<InjectedDefect> injectCrackle(AudioBuffer& audio, const CrackleSpec& spec, std::uint64_t seed);

struct PulseSpec {
    double perSecond = 3.0;
    std::size_t minLength = 6, maxLength = 64; // half-sine length in samples
    double minAmplitude = 0.05, maxAmplitude = 0.4;
};
// Adds smooth half-sine pulses ("thumps") in place, at least 50 ms apart. Shape "half-sine".
std::vector<InjectedDefect> injectPulses(AudioBuffer& audio, const PulseSpec& spec, std::uint64_t seed);

} // namespace cw::lab
