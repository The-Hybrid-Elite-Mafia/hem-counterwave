#pragma once
// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Clicks that sit in ONE channel of a stereo song (repair list, item 11).
//
// Why: a quiet click just after a drum hit is no louder than the drum's own crack, so a detector that looks at one channel
// misses it. Two things are used here that the per-channel detector (ClickDetector.h) does not use:
//   - the side signal (L-R)/2. Centre-panned music cancels there; a click in one channel stays, at half its size.
//   - the matched filter. In an autoregressive (AR) model of the music a click at sample m disturbs the prediction error of
//     all p samples after it, in a known pattern (the model's own coefficients). Adding that pattern up instead of looking
//     at single samples is the best linear detector for a click of known shape (Vaseghi; Godsill & Rayner ch. 5), and for a
//     click of several samples the same sum, solved as least squares, also gives the click itself, sample by sample.
//
// Method, for every place where the side signal's per-sample statistic peaks above 3:
//   1. AR model of 13 ms on each side of the place. Best click of 1 to 8 samples there: least squares, longer ones pay for
//      their length. (Longer ones are not looked for at any sample rate: at 96 kHz, 16 samples took a clean pluck.)
//   2. It counts as a click when it stands 12 times over the local noise level (1.5 times the engine's threshold, the bar the
//      app repairs from), explains at least 75% of what is unusual there and leaves nothing much behind (at most 3 times the
//      local level: a drum hit, a step in a synth or a consonant goes on, a click is over). A "click" with the shape that
//      is left when the edge of a pulse or square wave is turned into a slope is that edge, not a click.
//   3. It must be in one channel: the same shape, fitted in each channel on its own, must be there in full in one and absent
//      in the other, to within 25% of the click. Under a drum hit that measurement is itself unsure; then it may be off by
//      2.5 times its own standard error, never by more than 35%. What is in both channels, or panned part way, is left to
//      the per-channel detector.
//   4. The clicks found are taken out of a copy and the search is repeated (two clicks close together hide each other).
//   5. Three or more places alike at an even spacing under 50 ms are the pulses of a note (a chip-tune pulse wave), not
//      clicks, even where only one of them passed the rules above.
// Repair: the fitted click (twice what the side signal shows) is subtracted from its channel. No sample outside the click
// changes and no music is made up; what was playing under the click stays.
//
// Limits: stereo files only. A click weaker than the noise of the hit it sits under cannot be given to a channel and stays (it is
// hardly heard there either). Music that is itself a one-channel pulse of up to 8 samples (a hard-panned digital tick) cannot
// be told from a click.
#include "core/audio/AudioBuffer.h"

#include <cstddef>
#include <vector>

namespace cw::declick {

struct OneSidedConfig {
    double minScore = 12.0;      // the click over the local noise level (matched filter)
    double candidateK = 3.0;     // where to look: the per-sample statistic of the side signal
    double explained = 0.75;     // share of the error energy around the place that the click explains
    double left = 3.0;           // what stays there, re the local level
    double offBy = 0.25;         // share of the click seen in its own channel: 1 +- this; in the other: 0 +- this
    double offByErrors = 2.5;    // ... or this many standard errors of that measurement,
    double offByMost = 0.35;     // but never more than this
    std::size_t maxClickSamples = 8;
    double minPeak = 0.001;      // -60 dBFS: quieter clicks are inaudible
    std::size_t arOrder = 32;
    std::size_t blockSamples = 2048; // of the per-sample statistic
    int passes = 3;
    double notePeriodSec = 0.05; // even spacing up to this is a note
    std::size_t stepFrom = 6;    // samples; a click at least this long is checked for being the edge of a pulse wave
    double stepLike = 0.9;       // ... and is one when this much of it has the shape such an edge leaves, and the music stays
                                 // where the edge took it (to within half its height)
};

struct OneSidedClick {
    int channel = 0;
    std::size_t start = 0;
    std::vector<double> shape;   // to subtract from that channel
    double score = 0.0;          // over the local noise level
    double explained = 0.0, left = 0.0, inChannel = 0.0, inOther = 0.0;
};

// Sorted by start. Empty for anything that is not stereo.
std::vector<OneSidedClick> findOneSidedClicks(const AudioBuffer& x, const OneSidedConfig& cfg);

} // namespace cw::declick
