// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Stage 3, "line" rule inside a full mix (repair list item 5, docs/REPAIR_RESEARCH.md): S sounds that share their
// moment with a hi-hat or a cymbal. CleanStages.h leaves anything with a hit on it alone, and judges an S against
// everything below 4 kHz, which in a mix is bass and kick more than voice. Here instead:
//   1. The hats are measured where only they are. A hi-hat is as strong per Hz in 13-16 kHz as it is lower down, an S
//      falls away above 12 kHz by 10 dB and more. So the top end says how loud the hats are at every moment, and what
//      they hold in each band below it is that times one number per band, learned from the song's own hits.
//   2. What is left in 4.5-12 kHz after the hats is looked through for S sounds: at least three frames (~40 ms) where
//      the rest is louder than the hats and four times what even the brightest-bodied hits (90th percentile) would
//      explain; at most 0.4 s with its edges under the hats; swells and holds; noise, not notes; no snare or clap (the
//      2-4 kHz range does not jump with it); a voice within a quarter of a second.
//   3. It is judged whole against the line, set 7.3 dB under the level of 500 Hz to 4 kHz (on a lone voice this is the
//      same line as 8.5 dB under 100 Hz to 4 kHz, but bass and kick do not lift it). Under the line: untouched, exactly.
//   4. Only the S part of each band comes down, to the line, at most maxCutDb. The hats' own level is kept.
// Songs without such hats (a vocal stem, a file with nothing above 13 kHz) are not handled here: hats = false, and the
// caller uses the rule of CleanStages.h.
#pragma once

#include "core/audio/AudioBuffer.h"
#include "engines/clean/CleanStages.h"

#include <cstddef>
#include <vector>

namespace cw::clean {

inline constexpr double kHatSibilanceLineDb = 7.3;

struct HatSibilance {
    bool hats = false;                    // the song has hats this can work with; otherwise nothing below is set
    std::size_t hits = 0;                 // hits the hat level was learned from
    double hatBodyDb = 0.0;               // hats: 5-10 kHz over 13-16 kHz, per Hz
    double levelDb = 0.0;                 // level of 500 Hz - 4 kHz while the song plays
    std::size_t found = 0;                // S sounds found, over or under the line
    Field gains;                          // empty when nothing is over the line
    std::vector<SibilantEvent> events;    // the S sounds that were turned down
};

// The song's 4.5-12 kHz and 13-16 kHz power in windows of a quarter of the chain's length (~11 ms), a quarter of that apart.
struct CloseLook {
    std::size_t hop = 0;           // samples; entry i is centred on sample i * hop
    double scale = 1.0;            // times this = the power the same noise has in the chain's own frames
    std::vector<double> band, top; // empty: the file has no 13-16 kHz range
    // Two channels: 4.5-12 kHz power of the middle (L+R)/2 and of the side (L-R)/2, and what the two have in common. They give the
    // power of any one place left to right, whichever it turns out to be (apartFrom).
    std::vector<double> middle, side, common;
    bool fullMix = false; // soundsLikeAFullMix
};
CloseLook closeLook(const AudioBuffer& in, std::size_t fftSize);

// 4.5-12 kHz power of the sound at place `voice` when the one at place `other` is taken out (place = side over middle, as in
// AutoChain.cpp). Empty for anything but two channels.
std::vector<double> apartFrom(const CloseLook& close, double voice, double other);

// Does the sound in `power` (one value a tick) between two moments have the shape of an S? It starts and ends within 0.4 s, holds
// for 55 ms or more (a shaker's stroke: 40 to 53), is as loud in its first half as in its second (a struck sound dies away, a riser grows), and there are fewer
// than eleven like it in four seconds. Near enough the tests the search below uses where the hats leave a sound open.
bool shapedLikeAnS(const std::vector<double>& power, double tickSec, double fromSec, double tillSec);

// Is it a whole track and not a voice by itself? A track has a kick or a bass and hardly ever stops: 30-70 Hz holds more than a
// tenth of what 150 Hz-4 kHz holds, and it plays for at least 85% of the file. Measured on real songs: 14 full mixes -6.7 to +3.7 dB
// and at most 2% silence, 19 lead and backing vocal stems -15.3 dB or less (18 of them -29 dB or less, and that one is silent for
// 47%). Anything else, a song without a low end for one, counts as "not a full mix".
bool soundsLikeAFullMix(const AudioBuffer& in);

// Does the sound in `power` between two moments go like a drum hit? Struck, then dying away: what stands within 6 dB of its peak is
// over within 43 ms and at least 1.5 dB louder in its first half than in its second, or is over within 55 ms and at least 2.5 dB
// louder. A sung S holds longer or keeps its level (docs/REPAIR_RESEARCH.md, item 5: 16 of 26 drum hits and none of 366 sung S
// sounds in eleven full mixes with stems). Only asked in a full mix: in a vocal stem there is no drum.
bool strikesLikeADrum(const std::vector<double>& power, double tickSec, double fromSec, double tillSec);

// strengthShare = share of the excess that goes (0..1).
HatSibilance hatSibilance(const Field& mag, const Hpss& hp, const CloseLook& close, double sampleRate, std::size_t fftSize, double strengthShare, double maxCutDb,
                          double lineDb = kHatSibilanceLineDb);

} // namespace cw::clean
