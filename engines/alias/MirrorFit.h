// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#pragma once
// Mirror images left by a bad sample-rate change, found and subtracted. Used by ALIAS GUARD (rack module 18).
//
// Sound that was made at an old rate fo and brought up to today's rate fs without a proper filter carries copies of itself: a part at f' comes back at k*fo - f' and k*fo + f' (k = 1, 2, ...), folded
// at fs/2. A copy is tied to its original cell by cell: same time, same strength ratio G(f), phase that runs with k*fo. Nothing in music does that.
//
// 1. Old rate: on the loudest 10 seconds the first copies of every usual sample rate are fitted, then the best few with three orders of copies. Rates that put their copies in the same places are told apart
//    by which explains most, a low rate before a high one.
// 2. Proof: overtones of raw synth waves line up under many shifts by accident, a converter has one. So the pair map (for every sum S of two frequencies, cells mirrored about S/2 are multiplied, each first
//    brought to about the same size, and added up over 3 kHz) names the strongest other shifts in the song, and none of them may explain even a fifth as much as the old rate does. A copy must also belong
//    to its own moment: a drone matches what it was 1.4 seconds ago just as well.
// 3. Fit, on up to a minute from the loudest stretch: the part of the song below fo/2 is shifted by k*fo in the wave itself and each shifted copy gets a complex gain G_k(f).
//    a) A usual bad converter (nearest sample, straight line, cubic, 4-point polynomial, short sinc) has a known G_k(f); only its start phase is fitted. Then the copies under the music are known too.
//    b) What is left, or everything if no known one fits, gets free gains, smooth over frequency, least squares, in rounds of three orders. The minute is split in two halves (alternating seconds);
//       the gains of one half must explain the other, over every +-250 Hz, or they are not used there.
// 4. Repair: the copies are subtracted. A second of the song whose cells do not get quieter by it keeps its original sound. Everything that is not a copy stays.
#include "core/audio/AudioBuffer.h"

#include <complex>
#include <cstddef>
#include <vector>

namespace cw::alias {

struct ImageGain { // one channel, one copy (order k, may be negative)
    int channel = 0;
    int k = 0;
    std::vector<std::complex<float>> gain; // per bin 0..fftSize/2; 0 = no image there
};
struct MirrorModel {
    double oldRate = 0.0;    // fo, Hz
    std::size_t fftSize = 0;
    std::vector<ImageGain> known;               // copies of a recognised converter: x = y + copies(y), solved for y
    std::vector<std::vector<ImageGain>> rounds; // then, copies with freely fitted gains, one set after the other: y = y - copies(y)
    const char* converter = "";                 // the bad converter it was recognised as, or empty
    double explained = 0.0;  // held-out share of the level-equalised cells that the first round explains, 0..1
    double imageDb = -200.0; // level of the subtracted copies re the song
    bool found = false;
};
// Finds the old rate and fits its images. found = false: nothing to repair.
MirrorModel fitMirrors(const AudioBuffer& x);
// x without the fitted copies. A second of the song that would not get better by it is left as it is.
AudioBuffer removeMirrors(const AudioBuffer& x, const MirrorModel& m);

} // namespace cw::alias
