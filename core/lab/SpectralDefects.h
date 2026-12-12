#pragma once
// Phase D ground-truth lab, spectral defects (synthetic stand-ins for common AI-music artefacts).
// Every generator returns ONLY the injected defect signal, so tests can add it to clean material
// and measure exactly how much of it a stage removed and how much clean audio it disturbed.
#include "core/audio/AudioBuffer.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace cw::lab {

double rmsOf(const AudioBuffer& a);
void addInto(AudioBuffer& dst, const AudioBuffer& src, double gain = 1.0);

// Digital haze: stationary band noise 3-16 kHz with slow (0.3-1 Hz) level wander, at levelDb re 'like' RMS.
AudioBuffer makeHaze(const AudioBuffer& like, double levelDb, std::uint64_t seed);
// Metallic shimmer: short (20-60 ms) sine grains at random 5-14 kHz frequencies, ~40 grains/s, at levelDb re RMS.
AudioBuffer makeShimmer(const AudioBuffer& like, double levelDb, std::uint64_t seed);
// Harsh sibilance: 120 ms noise bursts 5-10 kHz every 0.9 s (both channels), at levelDb re RMS. Regions returned.
AudioBuffer makeSibilance(const AudioBuffer& like, double levelDb, std::uint64_t seed, std::vector<std::pair<std::size_t, std::size_t>>* regions);
// Ringing resonance / whistle: steady sine with slight drift, levelDb re RMS, from startSec for durSec.
AudioBuffer makeWhistle(const AudioBuffer& like, double freqHz, double levelDb, double startSec, double durSec);

// Energy (sum of squares over channels) of x inside [loHz, hiHz), via FFT of each channel.
double bandEnergy(const AudioBuffer& x, double loHz, double hiHz);

} // namespace cw::lab
