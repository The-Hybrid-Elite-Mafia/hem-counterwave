#pragma once
// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// A repair in ONE channel of a stereo song must not make a click of its own.
//
// Why (1.3.3): Steve's report after AUTO RESTORE read "0 -> 6 clicks, 0 -> 10 crackles". They were real. A sharp corner in a
// centre-panned wave (a pick, a hi-hat, a hard synth edge) can pass for a crackle or a thump in one channel and just miss the
// bar in the other. Smoothing it in that one channel only leaves the corner in the other, and the difference between the two is a
// new click. Measured on a real song (102 s): 18 of the 25 clicks found after the restoration were made that way.
//
// The test: the side signal (L-R)/2 knows. A defect that sits in one channel sits in the side signal too, at half its size, and
// taking it out makes the side signal more regular. Something both channels share is not in the side signal, and changing it in
// one channel puts it there. So the repair's own change is whitened with the side signal's model of the music (autoregressive,
// from both sides of the place) and compared with what the side signal really holds there:
//     share = <what is there, the change> / <the change, the change>
// 1 = the side signal holds all of what the repair takes out, 0 = nothing of it. Under a half, the side signal is rougher after
// the repair than before (least squares: |e - h|^2 > |e|^2 exactly when the share is under 1/2), so the repair is taken back.
//
// Only places changed in one channel are judged. What is repaired in both channels, and mono or multichannel files, stay as they are.
#include "core/audio/AudioBuffer.h"
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::declick {

inline constexpr double kSideShare = 0.5;

// The share for every event that was changed in one channel only; NaN for the others (not changed, changed in both, or not to be judged).
std::vector<double> sideShares(const AudioBuffer& in, const AudioBuffer& out, const std::vector<DetectedEvent>& events, double strength, std::size_t arOrder);

// Takes every such repair back (out = in there). events: the places that were repaired; strength 0..1: how much of the full repair is in
// 'out'. Returns one flag per event: 1 = taken back.
std::vector<unsigned char> undoShared(const AudioBuffer& in, AudioBuffer& out, const std::vector<DetectedEvent>& events, double strength, std::size_t arOrder);

} // namespace cw::declick
