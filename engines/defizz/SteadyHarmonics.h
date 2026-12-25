#pragma once
// HEM CounterWave: steady harmonics, the repair of Fizz Eraser for sung and played notes.
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
//
// Repair list, item 1 (docs/REPAIR_RESEARCH.md). Fizz is a flicker: whole bands of the top end jump up and down at random
// every few milliseconds, each band on its own, while everything under about 4 kHz holds still. Lowering the spikes
// (Defizz.h) reaches half of it at best, and in single bands and moments a flicker cannot be told from the sound. In a
// held note it can: the note's own harmonics, turned to 0 Hz along its pitch line, are steady lines, and the flicker is
// what shakes them.
//   1. The notes and their pitch lines come from the harmonic lock (engines/warble/HarmonicLock.h: 0.4 s or more).
//   2. A note has fizz when all of this holds: its harmonics from 5 kHz up shake in level (against their own average over
//      +-60 ms) by 0.35 dB or more and three times as much as those between 1 and 3 kHz; most of it is shared with the harmonics next to
//      it (a band flickers as a whole; breath and drums under a harmonic do not do that); harmonics an octave apart do not
//      (a tremolo, a fade or a pumping compressor moves them all); the shake is quick and never repeats (a phaser, a wah
//      or a filter sweep is slower or comes round again).
//   3. Each harmonic from 4 kHz up is set back to its own level and phase smoothed over +-60 ms, by what it does together
//      with the harmonics on either side of it; what one harmonic does alone is the voice's own life and stays. What the
//      low harmonics do in level at that moment is kept too. All this only as far as the fizz
//      stands out of the other sound under the harmonic (drums, breath), read half way to the next harmonic once the fizz
//      has left there.
//   4. The note is measured again. If it does not shake by a third less, it is left alone.
// Outside such notes nothing changes. Fizz on drums, hats and S sounds is not touched by this.
#include "engines/warble/HarmonicLock.h"

#include <cstddef>
#include <vector>

namespace cw::defizz {

struct SteadyConfig {
    double loHz = 4000.0, hiHz = 20000.0; // harmonics that are repaired
    double hopSec = 0.002;
    double smoothSec = 0.06;              // half width
    double minShakeDb = 0.35;             // the top harmonics' level shake
    double overLow = 3.0;                 // ... and how many times that of the low ones
    double minTogether = 0.22;            // share of it (as energy) that is common to three harmonics next to each other
    double maxAcross = 0.2;               // correlation of harmonics an octave or more apart
    double minQuick = 0.42;               // share of the shake that is quicker than a 60th of a second (a filter sweep is slower)
    double maxQuick = 0.9;                // ... but not all of it (drum hits)
    double maxRepeats = 0.5;              // the shake against itself 40 ms to 0.7 s later (a phaser or a wobble comes round again)
    double maxTurn = 1.8;                 // radians the phase of the top harmonics shakes: more is noise, not harmonics
    double maxShakeDb = 7.0;              // more than this is drums over the note, not fizz
    double caution = 5.0;                 // weight of other sound under a harmonic against its shake. Tried from 0.2 to 6 on a
                                          // voice with hi-hats or a band on top: under 5 loud hats came out worse than before
};

struct FizzNote {
    warble::LockedNote note;
    double topShakeDb = 0.0, lowShakeDb = 0.0, together = 0.0, across = 0.0, quick = 0.0, repeats = 0.0;
    double turn = 0.0; // how far the top harmonics' phase shakes, radians
    double withRest = 0.0; // correlation of the shake with the level half way between the harmonics (drums lift both)
    std::size_t bands = 0; // places in the top end that could be measured
};

FizzNote measureNote(const std::vector<double>& x, double sampleRate, const warble::LockedNote& n, const SteadyConfig& cfg);
bool hasFizz(const FizzNote& n, const SteadyConfig& cfg);
// The change that steadies the note's top harmonics (add it to x), n.length samples from n.start, faded over 20 ms at both ends.
std::vector<double> steadyChange(const std::vector<double>& x, double sampleRate, const warble::LockedNote& n, const SteadyConfig& cfg, double strength = 1.0);

} // namespace cw::defizz
