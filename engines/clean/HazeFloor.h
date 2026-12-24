#pragma once
// HEM CounterWave: haze floor finder and remover (chain stage 2).
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
//
// Repair list, item 4 (docs/REPAIR_RESEARCH.md). Haze is a layer of noise in the top octaves that is always there
// and breathes slowly. The frame-by-frame haze rule of stage 2 (shimmerHazeGains) only trusts a bin whose level is
// steady over two seconds, and keeps every bin for 150 ms after it rose. In a full mix the hi-hats break both, so
// nothing is removed there (QA gate 7 on 1.3.1: 0.00 to 0.20 dB).
//
// The floor is still open between the hits. This file finds it there, the way a noise print is taken by hand:
//   - the spectrum from 2 kHz up is cut into bands 1.5 kHz wide (every 0.75 kHz). The level of a band, pooled over
//     its bins, is read frame by frame;
//   - in every quarter-second window the quietest 40% of the frames give the floor. They must be level with each
//     other within 2.5 dB (a flat bottom: pooled noise holds its level, a dying hi-hat or cymbal keeps falling);
//   - the floor must always be there: it lies no more than 8 dB over the lowest level the band reaches within three
//     seconds either side (a tail that dies away, a pad that stops or a breath between phrases goes far lower), and
//     it is plainly there: the band holds at least -60 dB re the whole song (the song's own silence is no floor);
//   - a band counts when that holds for half of the song or more and the band looks like noise in the frames that
//     sit on the floor: its spectral flatness (geometric over arithmetic mean of the bin powers, frame by frame) is
//     0.42 or more. Noise gives 0.56 to 0.76; the partials of a held note, vibrato or not, give far less;
//   - the bands that count must run together over an octave or more, and the floor in them must add up to at least
//     -45 dB re the whole song (a fainter floor is left alone) and to no more than -12 dB (a file that is mostly
//     noise, a noise or effects stem for one, is that sound itself and is left alone).
// The floor's spectrum is read per bin from the on-floor frames. Where a held voice or pad sits in the band, their
// mean is floor plus music, so the floor is read from the dips instead: the lowest the bin gets within half a
// second either side (minimum statistics, Martin 2001), scaled by how far the dips of pure noise lie under its
// mean (read from the band that looks most like noise). The median across 17 bins then drops a quiet partial that
// never moves. The spectrum follows the edges of the haze band. The breathing is the floor track of each band over
// time. Frames further than half a second from an open stretch have no floor and are not touched.
//
// Removal: the two-step noise reduction of the steady-hiss engine (Plapous et al. 2006; engines/denoise): a first
// gain from the decision-directed signal-to-noise ratio, then the Wiener gain of the ratio read again from the
// frame cleaned by it. Loud cells pass unchanged; a cell at the floor comes down by at most maxCutDb. One thing
// is added here: the decision-directed ratio lags a frame behind a drum hit and would soften its first 40 ms, so
// it is never taken lower than the ratio read across the 13 bins around the cell in the same frame.
//
// Known limits. A deliberate, steady noise bed (tape hiss, vinyl noise, rain, a held noise sweep) has the same
// statistics and is turned down like haze. Haze that follows the music's level by more than 8 dB, or is covered
// by music for more than half of the song in every band, is not found. Not judged by ear.
#include "engines/clean/CleanStages.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cw::clean {

struct HazeFloorSettings {
    double loHz = 2000.0, hiHz = 18000.0; // where a haze floor is looked for (never above 0.45 x sample rate)
    double bandHz = 1500.0;               // width of a band (bands step by half of it)
    double windowSec = 0.128;             // half-length of the window whose quietest frames give the floor
    double flatDb = 2.5;                  // those frames are level with each other within this
    double stableSec = 3.0, stableDb = 8.0; // the floor lies this close to the band's lowest level within +- stableSec
    double minShare = 0.5;                // share of the song's frames for which both hold
    double minFlatness = 0.42;            // spectral flatness of the band in its on-floor frames
    double minOctaves = 1.0;              // the bands that count run together over at least this
    double minLevelDb = -45.0;            // the floor adds up to at least this, re the whole song
    double maxLevelDb = -12.0;            // ... and to no more than this: louder, it is the sound itself, not haze under it
    double minBandLevelDb = -60.0;        // a frame is open only where the floor of its band holds at least this, re the song
    double bridgeSec = 0.5;               // the floor is carried across covered stretches up to this long
    double biasDb = 0.6;                  // the mean of the quietest 40% of noise frames reads this much low
};

// What the finder read in one band (for the report, and to see why a floor was or was not found).
struct HazeBand {
    double loHz = 0.0, hiHz = 0.0;
    double share = 0.0;    // share of the song in which a flat, lasting floor lay open
    double flatness = 0.0; // spectral flatness in the frames on that floor
    double levelDb = -300.0; // the band's floor, re the whole song
    bool counts = false;
};

struct HazeFloor {
    bool found = false;
    std::vector<HazeBand> seen;    // every band that was looked at
    double loHz = 0.0, hiHz = 0.0; // the bands that count
    double levelDb = -300.0;       // the floor in them, re the whole song
    double openShare = 0.0;        // share of the song in which the floor lies open (mean over those bands)
    std::size_t frames = 0, bins = 0, fftSize = 0;
    // The floor itself, kept small: its spectrum, and how each band's floor moves over time.
    std::size_t binLo = 0, binHi = 0;        // the floor is known in bins [binLo, binHi)
    std::vector<float> shape;                // per bin: mean floor power of the magnitude field it was found in
    std::vector<std::uint16_t> band, next;   // per bin: its band, and the band on the other side of it
    std::vector<float> mix;                  // per bin: weight of 'next' (0 at the middle of 'band')
    std::vector<float> track;                // bands x frames: the band's floor re its own mean (power ratio); 0 = none
    std::size_t bandCount = 0;

    // Is there a floor for bin k in frame f?
    bool known(std::size_t f, std::size_t k) const { return found && k >= binLo && k < binHi && track[band[k] * frames + f] > 0.0f; }
    // Floor power of every bin of frame f (0 = no floor there). out is resized to bins.
    void frame(std::size_t f, std::vector<float>& out) const;
};

// mag: the chain's magnitude field (mean of the channels' magnitudes), fftSize n, hop n / 4.
HazeFloor findHazeFloor(const Field& mag, double sampleRate, std::size_t fftSize, const HazeFloorSettings& s = {});

// Gain per cell in [10^(-maxCutDb/20), 1]; 1 wherever the floor is unknown.
Field hazeFloorGains(const Field& mag, const HazeFloor& floor, double maxCutDb);

} // namespace cw::clean
