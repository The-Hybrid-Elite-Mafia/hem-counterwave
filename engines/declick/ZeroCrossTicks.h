#pragma once
// Zero-crossing tick-train detector (HEM Artifact Genome entry HEM-AG-0001).
//
// Fingerprint, measured on a real Suno render on 2026-12-11 (see docs/artifact_genome/HEM-AG-0001.md):
// while a nearly pure sustained low tone plays (e.g. an 808 sub), a short broadband tick fires at
// BOTH zero crossings of every cycle. Ticks therefore arrive at ~2x the tone's fundamental and are
// locked to the tone's waveform at two opposite phases. A musical roll (hi-hats, plucks) does not
// do that: its hits are not tied to both polarities of the bass waveform.
//
// Per channel and per analysis window (300 ms, hop 100 ms) the window is flagged only if ALL hold:
//   1. the band below 150 Hz carries >= 85% of the window's RMS (a dominant sustained low tone),
//   2. that tone has a clear fundamental between 30 and 150 Hz (normalised autocorrelation >= 0.5),
//   3. at least 8 ticks stand out above 2 kHz (>= 6x the window's robust high-band level),
//   4. tick rate is within 25% of 2 x fundamental,
//   5. tick phases relative to the tone: half-cycle locking R2 >= 0.6 and full-cycle locking R1 <= 0.35
//      (R_k = |mean(exp(j*k*phase))|; ticks at both polarities give high R2 and low R1).
// Every tick inside flagged windows becomes a repairable event of kind "zc-tick".
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::declick {

struct ZeroCrossTickConfig {
    double windowSeconds = 0.30;
    double hopSeconds = 0.10;
    double highPassHz = 2000.0;
    double lowPassHz = 150.0;
    double minBassShare = 0.85;
    double minF0Hz = 30.0;
    double maxF0Hz = 150.0;
    double minAutocorr = 0.5;
    double tickThreshold = 6.0;   // multiples of 1.4826 * median(|high band|)
    std::size_t minTicks = 8;
    double rateTolerance = 0.25;  // |rate / (2 f0) - 1|
    double minR2 = 0.60;
    double maxR1 = 0.35;
    double tickPreMs = 0.4;      // repair region before the tick peak
    double tickPostMs = 1.0;     // repair region after the tick peak
};

struct ZeroCrossTickRegion {
    int channel = 0;
    std::size_t start = 0;
    std::size_t end = 0;  // exclusive
    double f0Hz = 0.0;
    double r1 = 0.0;
    double r2 = 0.0;
    double tickRateHz = 0.0;
};

struct ZeroCrossTickResult {
    std::vector<ZeroCrossTickRegion> regions;
    std::vector<DetectedEvent> events; // kind "zc-tick", one per tick
};

ZeroCrossTickResult detectZeroCrossTicks(const std::vector<double>& x, int ch, double sampleRate,
                                         const ZeroCrossTickConfig& cfg = {});

} // namespace cw::declick
