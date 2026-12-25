// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#pragma once
// Short level drop-outs found and undone. Used by DYNAMIC INTEGRITY (rack module 20).
//
// The fault is a gain on everything: for 25 to 300 ms the whole channel is quieter by the same amount, with sharp edges, and then comes back to where it was. The song itself runs on under it: every note is
// still there, in step, only smaller. Music seldom does that: a note that stops takes its own overtones with it and leaves the rest, a drum hit adds what it adds, a stop leaves nothing.
//
// 1. Edges. The song is cut into bands of 750 Hz. In every band a predictor (AR model) learns the notes from both sides of a 12 ms gap, and the gap is filled so that the notes run through it. That has one
//    free number, the gain between the two sides, and least squares gives it together with its own margin of error. Where the bands that can tell name the same gain, there may be an edge.
// 2. Pairs. A drop-out is an edge in and an edge out, 25 to 300 ms apart, with the same gain. Where one edge is certain and has no partner (a hit or a new note may hide it), the partner is looked for from
//    outside: the notes are forecast 15 ms ahead into the drop-out, step by step, and compared with the wave at the gain that is now known.
// 3. Proof. At both edges the notes, as they would have run on, are added up to a wave and compared with the wave as it is. What lies between the two must be a straight fade of at most a few milliseconds: its
//    middle, its length and one gain for both edges are fitted. Most of the wave has to be explained, and far better than without a drop-out (kRules). A repair that would leave a spike at an edge is dropped.
// 4. Stereo, second look. What sits in the middle (kick, snare, bass, voice) is gone from the difference of the channels, L - R, and with it most of the hits that hide an edge. The same search runs on that,
//    and a drop-out found there counts for both channels only if the middle names the same gain at one edge at least and none of its bands stays where it was (or it is one wide part played softer). Where one channel alone fell, the other is the best witness
//    there is: each channel is searched once more with what the two share taken out.
//    An edge that is only just proven is looked for again within 28 ms at the gain now known: a hit next to an edge can pass for the edge.
// 5. Repair: divided by the gain. Nothing outside the drop-out changes, and nothing is made up.
//
// Left alone: dips that keep time (gate, chopped synth, tremolo), and a song full of sharp falls that never come back sharply (side-chain, compressor).
// No published method for undoing a level drop-out was found (codec and splice patents only); the parts are textbook: AR gap filling (Janssen, Veldhuis, Vries 1986) with one gain as an extra unknown.
#include "core/audio/AudioBuffer.h"

#include <cstddef>
#include <vector>

namespace cw::dropout {

struct Drop {
    int channel = 0;
    double start = 0.0, end = 0.0;    // samples, the middle of each edge
    double inLen = 1.0, outLen = 1.0; // samples from the start to the end of each edge
    double gainDb = 0.0;              // below 0
    double errorDb = 0.0;             // margin of error of the gain
    int bands = 0;                    // bands that could tell, both edges together
};
struct DropScan {
    std::vector<Drop> drops;  // in time order
    std::size_t rhythmic = 0; // dips left alone because they keep time
};
DropScan findDrops(const AudioBuffer& x);
// Gain at a sample inside or near the drop-out (1 outside).
double gainAt(const Drop& d, double sample);
// First and one past the last sample a repair of this drop-out can change.
void reach(const Drop& d, std::size_t frames, std::size_t& a, std::size_t& b);

} // namespace cw::dropout
