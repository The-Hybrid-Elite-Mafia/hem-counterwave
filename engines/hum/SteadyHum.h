#pragma once
// Is it hum or a bass note? And how loud exactly is the hum? (HEM Hum Null, songs of 10 s and more)
//
// NOT USED BY THE ENGINE since 2026-12-23: MainsHum.h decides this now. This first try took bass notes on 60, 100 and 120 Hz
// that restart at the same phase with short gaps for hum (30 of 30 in tests/scratch/hum_random, and 60 of 159 bass cases in
// reports/hum_null_mains_2026-12-23.md lost more than 1 dB). Kept with its test for comparison; nothing calls it.
//
// Mains hum is one unbroken tone per harmonic: the same level and the same slowly turning phase from the first second to the
// last. A bass on the same pitch is just as clean while it sounds, but every note starts at its own phase and level. So the
// song is cut into blocks of 2 to 4 s, and in every block each harmonic's level and phase are taken as a robust median over
// the block (loud notes pass through, the hum is always there). One level and starting phase per harmonic, turned by one slow
// phase curve that all harmonics share (h times as far for harmonic h, at most 0.55 rad per block: mains wanders by
// hundredths of a hertz), must then explain all blocks.
//   - proven: at least two harmonics where 90% of the blocks agree within half the level and the level stands 10 standard
//     errors clear. Every other harmonic joins with 70% and 6.
//   - hum: at least one of the two at 400 Hz or below. AI songs can carry steady tones on a 50 Hz grid higher up (850 and
//     900 Hz in three Suno songs, 2026-12-22); those are "hum-suspected", reported and left alone.
//   - not a note: the tone may not be missing at the start, at the end, or more than once in between (one dropout up to 1 s
//     is allowed), its level may not swing in step with itself (a struck note that rings out), and its phase and level may
//     not jump from one moment to the next (a new note). Hum too weak to check for jumps is "hum-suspected".
// What is removed is that one constant tone and nothing else, so a bass note on top of real hum keeps its own sound, and
// weak hum under loud music is measured over the whole song. In a dropout nothing is removed.
//
// Limits: a bass note that sounds from the first sample to the last without a break is the same signal as hum. So are notes
// that restart at exactly the same phase with gaps too short to see (under about 0.15 s).
#include <complex>
#include <cstddef>
#include <vector>

namespace cw::hum {

inline constexpr double kSteadyMinSec = 10.0; // shorter files are judged the old way

struct SteadyHum {
    double f0 = 0.0;
    double rate = 0.0;                        // of `phase` and `on` (about 100 Hz)
    double startSec = 0.0;                    // time of their first value
    std::vector<int> harmonics;               // the confirmed ones
    std::vector<std::complex<double>> tone;   // their level (peak) and starting phase
    std::vector<double> snr;                  // level / standard error over the blocks
    std::vector<double> phase;                // the shared phase curve of the fundamental, radians
    std::vector<float> on;                    // 1 = sounding, 0 = dropped out
    int proven = 0;                           // harmonics that pass the strict test
    double swing = 0.0;                       // in-step level swing / quadrature spread (1 = none)
    double missingSec = 0.0;                  // longest stretch without the tone
    double step = 0.0;                        // largest jump in level and phase from one moment to the next, re the level
    int stepVoices = 0;                       // harmonics clear enough to judge that
    int shortBreaks = 0;                      // how often it is gone for a moment
    bool isNote = false;                      // steady, but it starts, stops or rings out: a held note
    bool low = false;                         // a proven harmonic at 400 Hz or below, as mains hum has
    bool isHum() const { return proven >= 2 && low && stepVoices > 0 && !isNote; }
    bool isSteady() const { return proven >= 2; }
};
SteadyHum findSteadyHum(const std::vector<double>& x, double sampleRate, double f0, int maxHarmonic = 20);
// The hum itself, sample by sample: x minus this is the repaired channel.
std::vector<double> renderSteadyHum(const SteadyHum& h, std::size_t frames, double sampleRate);

} // namespace cw::hum
