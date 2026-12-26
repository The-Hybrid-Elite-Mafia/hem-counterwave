#pragma once
// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// HEM CounterWave - would you hear the difference between two versions of a song?
//
// A plain measurement, not a listening test: every 46 ms the level in each of 24 hearing-wide bands (Bark bands) of the two versions is
// compared. A band counts when it can matter to the ear at that moment (within 45 dB of the loudest band then, and above -80 dB full
// scale). About 1 dB in one band is the smallest level change people notice, so a moment is "changed" when some counted band moved by more
// than kAudibleDb. The answer says "probably", because no meter can say what one person hears.
#include "core/audio/AudioBuffer.h"

namespace cw::validation {

inline constexpr double kAudibleDb = 1.5;       // a band has to move by more than this
inline constexpr double kAudibleShare = 0.005;  // the change is called inaudible when no more of the song than this has moved ...
inline constexpr double kPlainlyHeardDb = 6.0;  // ... and no single moment by more than this (one loud click taken out is a short change, but you hear it)

struct AudibleChange {
    double seconds = 0.0;   // how much of the song has at least one band that moved by more than kAudibleDb
    double share = 0.0;     // the same as a share of the song
    double strongestDb = 0.0, strongestAtSec = 0.0; // the biggest move of any counted band, and where
    bool probablyHeard = false;
};

AudibleChange audibleChange(const AudioBuffer& before, const AudioBuffer& after);

} // namespace cw::validation
