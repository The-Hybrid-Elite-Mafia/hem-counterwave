#pragma once
// HEM CounterWave: static resonance ("ringing") finder and its exact inverse.
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
//
// Repair list, item 7 (docs/REPAIR_RESEARCH.md). A ringing resonance is a narrow boost that never moves and never
// goes away: whatever passes that frequency, a drum hit or a hat or a note, comes out louder there and rings on.
// The dynamic stage 4 (resonanceGains) looks frame by frame for one peak that stands alone; a resonance does not look
// like that in any single frame, because the music under it comes and goes. 1.3.1 found none (QA gate 7: 0.0 dB).
//
// What a resonance does to the WHOLE song is simple, though: every frame's spectrum is multiplied by the same curve.
// So is any statistic of the frames. This file
//   1. measures the song's "floor spectrum": per frequency bin (about 1.5 Hz wide), the level that is exceeded in
//      80% of the frames. Notes come and go and mostly drop out of it; what is always there stays;
//   2. compares the floor spectrum with its own smoothed shape (the median over +-1/3 octave) and thins out lines
//      a few Hz wide (a steady note that keeps coming back) with a running median over 25 Hz;
//   3. fits a two-pole resonance (centre, width, boost) to every bump of 6 dB or more;
//   4. accepts a bump only if it is a resonance by every one of these:
//      - a boost of 9 dB or more, at least 24 Hz wide, Q between 8 and 200;
//      - the fitted curve within 1.75 dB rms of the measured bump over +-3 widths;
//      - one top, in the middle (a partial of a long held note, widened by vibrato, has two);
//      - not one of a row of evenly spaced bumps of the same height and width (the partials of a note held for
//        the whole song);
//      - the same bump in each quarter of the song on its own, and in the song's quietest moments (the level
//        exceeded in 95% of the frames): a filter never rests;
//      - the sound around it is always there (its average level no more than 10 dB over its floor level) and
//        continues on both sides (floor level below and above the bump within 12 dB). In a bare voice or a bare
//        instrument a resonance cannot be told from the instrument's own colour: nothing is judged there;
//   5. removes it with the exact inverse of the fitted resonance (a peaking cut of the same centre and width).
// The automatic fitting of high-Q peak filters to resonances found in the programme material itself is the published
// approach for room resonances (search summary only: DAFx 2009, "Automated equalization for room resonance
// suppression"); the floor spectrum and the acceptance rules are this file's own and rest on the measurements in the
// research notes.
//
// A song shorter than 8 analysis frames (about 5.5 s at 48 kHz) is not judged: nothing is found.
#include "core/audio/AudioBuffer.h"

#include <vector>

namespace cw::clean {

struct StaticResonance {
    double hz = 0.0;         // centre frequency
    double q = 0.0;          // centre / width
    double peakDb = 0.0;     // boost at the centre
    double fitErrorDb = 0.0; // rms distance between the measured bump and the fitted resonance
    double comeAndGoDb = 0.0; // how far the average level of the sound around it stands above its floor level
    double widthHz() const { return q > 0.0 ? hz / q : 0.0; }
};

// At most 3, strongest first. Empty when nothing qualifies (the normal case).
std::vector<StaticResonance> findStaticResonances(const AudioBuffer& in);

// Applies the exact inverse of every listed resonance to every channel, in place.
void removeStaticResonances(AudioBuffer& io, const std::vector<StaticResonance>& found);

} // namespace cw::clean
