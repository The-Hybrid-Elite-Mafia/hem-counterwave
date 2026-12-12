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

// Broadband hiss / static floor: Gaussian noise, white (pink = false) or pink (-3 dB/octave, Kellet filter),
// independent per channel, at levelDb re 'like' RMS. driftDepth > 0 adds a slow (0.05-0.15 Hz) level drift of
// +-driftDepth (linear amplitude fraction).
AudioBuffer makeHiss(const AudioBuffer& like, double levelDb, bool pink, double driftDepth, std::uint64_t seed);

// Codec-style fizz (multiplicative, so this returns the DEGRADED signal, not an additive defect): in 1/3-octave
// bands from loHz up, the band energy is multiplied by a random gain (Gaussian in dB, sd depthDb) that changes every
// ~8 ms, independently per band and channel. Applied with a 512-point STFT (hop 128) that differs from the engines'.
AudioBuffer applyFizz(const AudioBuffer& clean, double depthDb, double loHz, std::uint64_t seed);

// Encoder-style band limit: everything at or above cutoffHz removed (brick-wall, 4096-point STFT). Returns the
// band-limited signal.
AudioBuffer applyLowpass(const AudioBuffer& clean, double cutoffHz);

// Codec-style warble ("watery" held notes; multiplicative, returns the DEGRADED signal): every bin of a 1024-point
// STFT (hop 256) gets its own random frequency offset (sd depthCents re the bin frequency) and its own random gain
// (sd ampDb), both smoothed random processes with ~rateHz bandwidth, independent per bin and channel. Neighbouring bins
// of one partial move differently, so partials jitter and flutter independently of each other (natural vibrato moves
// all harmonics together). Regions: only samples inside [startSec, endSec) are affected (crossfaded over 20 ms).
AudioBuffer applyWarble(const AudioBuffer& clean, double depthCents, double ampDb, double rateHz, double startSec, double endSec,
                        std::uint64_t seed);

// Energy (sum of squares over channels) of x inside [loHz, hiHz), via FFT of each channel.
double bandEnergy(const AudioBuffer& x, double loHz, double hiHz);

} // namespace cw::lab
