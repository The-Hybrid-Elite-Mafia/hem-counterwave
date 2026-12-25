#pragma once
// HEM CounterWave: steady tone ("whistle") finder and remover.
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
//
// Repair list, item 7 (docs/REPAIR_RESEARCH.md). A whistle is one thin, steady line that is added to the song: it
// holds its pitch and its level for seconds and has no partials. The frame-by-frame stage 4 (resonanceGains) works
// on 43 ms frames 23 Hz wide, may cut at most 12 dB, and loses the line whenever the music has a louder peak within
// a third of an octave. QA gate 7 on 1.3.1: 2.4 to 5.2 dB with the engine alone.
//
// A sine is the one signal that gets narrower the longer you look. So this file looks long (170 ms frames, 6 Hz
// bins), where a steady line stands 6 dB further out of the music than in the short frames, and follows each line
// from frame to frame (the peak-following of sinusoidal analysis, McAulay and Quatieri 1986). A followed line must
// stay within +-0.6% of its own middle pitch and within 9 dB of its own level; when either jumps, it has become
// another line. A line is a whistle only if every one of these holds:
//   - it lasts 3 seconds or longer and is seen in 70% of the frames between its start and its end (shorter
//     lines are too often single partials of played notes; the frame-by-frame stage still treats those as before);
//   - it stands 14 dB or more above the spectrum around it (median over the line's life);
//   - its level is steady: 80% of the time within 6 dB (a plucked or struck note dies away);
//   - it is plainly there: no more than 34 dB under the level of the whole song (fainter lines are left alone);
//   - it is not a partial of a held note: for every harmonic series it could belong to, the partials next to it
//     (or, for a sound with odd partials only, the next but one on each side) are not both there, about as loud
//     as the line and held at least as well as it. A fundamental is tested against its own 2nd and 3rd (or 3rd and
//     5th) partial. Nor may the line stand in exact step with the partials of a series: the three below it, or five or
//     more of them, or one that is held like it and starts and stops with it (the top partial of a chord has nothing
//     above it; found on a real song, 2026-12-25).
// Removal: inside the line's life, the few bins that hold it are brought down toward the level of the bins around
// them, in the same long frames. Nothing else is touched.
//
// The chain uses this on full songs only, never on a single stem of a stem session.
//
// Known limits. A deliberately held, pure sine note (a synth whistle lead holding one pitch for 3 seconds or more,
// with no partials) reads the same as a whistle and is turned down, and so are about 1 in 16 held notes with partials
// (test notes laid over a full mix; it was 7 in 10 before the exact-step rule). A whistle that sits exactly on a partial of a note
// that is held along with it reads as that partial and is left alone. Each removed tone is listed in the report
// with its pitch and times.
#include "core/audio/AudioBuffer.h"

#include <cstddef>
#include <vector>

namespace cw::clean {

struct SteadyTone {
    double hz = 0.0;         // middle pitch
    double loHz = 0.0, hiHz = 0.0; // lowest and highest pitch of the line
    double startSec = 0.0, endSec = 0.0;
    double excessDb = 0.0;   // median height above the surrounding spectrum
    std::size_t firstFrame = 0;
    std::vector<float> frameHz; // the line's pitch in each analysis frame from firstFrame on (gaps filled)
};

// At most 4, strongest first. Empty when nothing qualifies (the normal case).
std::vector<SteadyTone> findSteadyTones(const AudioBuffer& in);

// Brings every listed tone down by 'share' of its height in dB above the bins around it (1 = to their level).
void removeSteadyTones(AudioBuffer& io, const std::vector<SteadyTone>& tones, double share);

} // namespace cw::clean
