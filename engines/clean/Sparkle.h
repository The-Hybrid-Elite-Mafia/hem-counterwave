#pragma once
// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Metallic shimmer as sparkles (repair list item 4, second half): short pure tones at random pitches in the top end that
// swell in and out within a few hundredths of a second. They are what "musical noise" is made of: isolated peaks in the
// spectrogram that no note, hit or voice accounts for.
//
// Method: matching pursuit (Mallat and Zhang 1993) with one kind of atom: a steady tone under half a sine arch. Each
// sparkle is fitted (start, length, pitch, level and phase per channel) and that exact tone is subtracted. Nothing else in the
// song is touched: there is no filter and no gain, so a hit or a note playing at the same moment keeps its level.
//
//   1. Candidates: peaks of two spectrograms (43 and 21 ms) that stand 11 dB over the level beside them in the same frame.
//   2. Fit: start, length and pitch that catch the most energy over what the same shape catches just beside the tone.
//   3. A sparkle must stand far over the level beside it, must explain what is there, must not go on before or after
//      (a held note, a vibrato), and must not be better described by a sudden start and an exponential fall (a pluck, a bell, a
//      jingle, a cymbal).
//   4. Proof, in 20 s stretches: 10 or more "sure" sparkles (19 dB over the level beside them), more of them than struck tones
//      as clear as they are, at pitches that do not repeat (a tune played with short pure tones repeats its notes), together
//      at least 12 dB under the song. Without that proof nothing in the stretch is touched.
//   5. In a proven stretch everything from 17 dB is taken; only the sure ones when the song has many struck tones of its
//      own. (15 dB took more shimmer out of the test song, and plucked strings out of a bright one: docs/REPAIR_RESEARCH.md.)
//
// Limits: 4.5 to 16 kHz, 14 to 80 ms. A sparkle under a loud hi-hat or between the harmonics of a bright voice cannot be told
// from them and stays. That AI shimmer looks like this is the hypothesis the test set is built on (core/lab/SpectralDefects.h);
// it is not yet confirmed on a real AI song.
#include "core/audio/AudioBuffer.h"

#include <complex>
#include <cstddef>
#include <vector>

namespace cw::clean {

struct SparkleConfig {
    double loHz = 4500.0, hiHz = 16000.0;
    double minSec = 0.014, maxSec = 0.080;
    double peakDb = 11.0;     // candidate: over the level beside it in the same frame
    double floorDb = -70.0;   // candidate: re the song's mean frame energy; what is quieter is not looked at
    // a sparkle
    double standDb = 17.0;     // the fitted tone over what the same shape catches beside it
    double sureStandDb = 19.0; // ... of the ones that count for the proof
    double explained = 0.93;   // share of the energy at the tone's place that the fit accounts for
    double around = 0.20;      // level 30 ms before and after, re the tone's own mean level
    double struck = 0.92;      // energy caught by the best struck tone, re the fit
    double struckTone = 1.0;   // from here on it counts as struck
    int passes = 3;            // look again after taking sparkles out: they hide each other
    // the proof
    double manyStruck = 0.25;     // struck tones per sure sparkle from which only sure ones are taken
    double stretchSec = 20.0;
    int minSure = 10;             // in a stretch (a shorter song: in the whole song)
    double maxRepeats = 4.0;      // pairs of sure sparkles within 6 Hz, re what random pitches give
    double maxLevelDb = -12.0;    // all sure sparkles together re the stretch
};

struct Sparkle {
    double startSec = 0.0, lengthSec = 0.0, hz = 0.0;
    double standDb = 0.0;
    std::vector<std::complex<double>> amp; // per channel: Re(amp e^{i 2 pi hz (t - start)}) sin(pi (t - start) / length)
};

struct SparkleResult {
    bool found = false;
    std::vector<Sparkle> sparkles; // to take out, in the order they were fitted (each one fitted without the earlier ones)
    std::size_t sure = 0, struck = 0, candidates = 0;
    double provenSec = 0.0; // length of the stretches with a proof
    double levelDb = -300.0; // the sparkles together, re the song
};

SparkleResult findSparkles(const AudioBuffer& x, const SparkleConfig& cfg = {});
// x -= share * the sparkles
void removeSparkles(AudioBuffer& x, const std::vector<Sparkle>& sparkles, double share = 1.0);

} // namespace cw::clean
