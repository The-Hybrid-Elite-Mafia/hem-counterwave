#pragma once
// The room model behind SPACE RECLAIM (stereo songs).
//
// Dry sound that is panned sits at a fixed left/right balance: in the plane (left, right) all of it lies on one line per
// source. Reverb comes from everywhere and lies across that line as much as along it. Two steps use that:
//
// 1. Place (panSplit). In every time-frequency cell the line of the dry sound is estimated from the cell and its
//    neighbours, helped by the balances the whole song uses in that frequency range (they are learned from the song: a
//    mix has a handful of sources, each at its own place). What lies across the line is room sound and is taken out; that
//    is half of the room sound's energy, exactly, without touching the dry sound. The other half lies along the line and
//    is as strong as the part across it, so a Wiener gain with that level removes it where it outweighs the dry sound.
//    Run at two window lengths (171 and 85 ms at 48 kHz) and averaged: their errors differ, the dry sound does not.
// 2. Time (predictTail). A late reverb tail is a fixed filter of what was played 32 ms and more before. For each frequency
//    that filter is found by weighted least squares over the whole song (weighted prediction error, Nakatani et al. 2010),
//    weighted by the dry level from step 1 and held down by a prior that decays like a room, hard below 400 Hz where
//    repeating notes predict themselves. Then step 1 runs again on what is left. Skipped under kPredictFrom.
//
// Limits, honestly: sound that is meant to be wide and unrelated left to right (double-tracked guitars, wide pads, stereo
// noise) looks the same as a room in step 1. The engine therefore only offers itself when the wide part follows the music
// the way a tail does (see DereverbEngine::detect). A mono song has no left/right cue and is not handled here.
#include "core/engine/Engine.h"

namespace cw::dereverb {

struct RoomStats {
    double roomShare = 0.0; // estimated room energy / dry energy
    int tailPasses = 0;     // 0 or 1: did step 2 run
};
inline constexpr double kPredictFrom = 0.05; // room energy / dry energy

// The dry sound of a stereo song (same length, same timing). Silence in = silence out.
AudioBuffer splitRoom(const AudioBuffer& in, RoomStats* stats = nullptr);

// Is the wide part a room? `song` against its split `dry`, on up to three 15 s excerpts (detection only).
struct RoomEvidence {
    double roomShare = 0.0; // estimated room energy / dry energy
    double follows = 0.0;   // -1..1: how well the wide part's level over time is explained by the dry sound's past
    double filtered = 0.0;  // 0..1: how much of the wide part one fixed filter of the dry sound explains, on time it has not seen
    double late = 0.0;      // 0..1: how much of that explanation comes 32 ms and more after the dry sound
};
RoomEvidence roomEvidence(const AudioBuffer& in);
// A tail follows the music and comes after it. Wide parts (double tracks, pads, cymbals) have a life of their own or
// sound at the same time. Lab rooms from -10 to 0 dB measured follows 0.52-0.98 and late 0.60-1.00 (2026-12-22).
// 2026-12-23, 120 lab songs, follows x late x filtered: rooms from -10 to 0 dB 0.150 to 0.93 (a -12 dB room 0.09 to 0.27), wide pads,
// doubled guitars, chorus and backing voices at any level at most 0.135, a room with one of those on top at most 0.074. Under
// kRoomSure it is only a suspicion, reported and left alone.
inline constexpr double kRoomShare = 0.05, kRoomFollows = 0.45, kRoomLate = 0.5, kRoomSure = 0.17;

// Step 1 alone.
AudioBuffer panSplit(const AudioBuffer& in);

} // namespace cw::dereverb
