#pragma once
// Copyright (c) 2026 Steven Reliford / The Hybrid Elite Mafia. All rights reserved.
//
// Mains hum, or a bass note on the same pitch? (HEM Hum Null, songs of 10 s and more.) Since 2026-12-23 this decides it,
// in place of SteadyHum.h, which took bass notes on 60, 100 and 120 Hz for hum when every note restarted at the same phase
// with gaps too short to see.
//
// What tells them apart, measured on six real power-line recordings (ENF-WHU set) and on the bass sounds that broke the
// earlier rules:
//   - Mains hum is one family of tones at 50 or 60 Hz and exact multiples. Its level does not move. Its pitch is never locked
//     to an audio clock: it wanders, slowly and smoothly (the real recordings sat between 49.965 and 50.034 Hz and their
//     phase moved 0.07 to 1.0 rad away from a straight line within a minute), and every harmonic h wanders h times as far.
//   - A bass note is struck, fades, rests, restarts at a new phase, or, when a synth holds it, has a pitch that is exact to
//     the sample clock. An exact tone is never taken for hum, however steady it is: it is the same signal as a held bass.
//
// Everything is measured against the music around each line, so a busy mix makes the answer less sure, never more.
// When it is not sure, nothing is removed and the family is reported.
//
// Verdicts, per family:
//   Hum    steady level, pitch drifts like the mains: removed.
//   Note   it rests, starts late, stops early, restarts at new phases, dips, or its level moves like a played note: left alone.
//   Exact  a steady tone with a pitch exact to the sample clock (a held synth bass, or computer-made hum): left alone.
//   Unsure cannot be tracked well enough under the music, or too short to see drift: left alone.
//   None   no steady line there for 4 s or more.
//
// What makes hum "proven": the family's shared phase wanders 0.02 rad or more from a straight line and 4 times what the
// music lets it be measured to, in every unbroken stretch of 8 s and more, never faster than 0.3 rad/s, and two lines are
// clear (4 times over the music beside them) and agree that harmonic h turns h times as far. A break (a gap, a level dip of
// 40 ms and more, a clear tone coming back at another phase) ends a stretch, and nothing within 1.5 s of one is measured:
// a jump in phase that the slow smoothing carries into its neighbourhood looks like drift.
//
// Removal: every harmonic of a proven family up to about 900 Hz is subtracted as a sinusoid whose phase follows the
// family's shared drift. Weak or masked harmonics are measured coherently over the whole time the hum is on and only
// subtracted when they stand 5 standard errors clear. No notch filter. In a dropout nothing is subtracted, and one edit
// (a jump in the hum's phase) is followed.
//
// Limits, all measured (reports/hum_null_mains_2026-12-23.md):
//   - It takes 20 to 30 s of hum to see the drift. In a 10 s clip real hum is only reported.
//   - Hum whose lines the song's own bass and kick cover (fewer than two clear lines) is only reported. In a full mix with
//     bass and kick on the same pitch that was the case down to hum only 15 dB under the music.
//   - Hum under a bass on the same pitch stays (the bass is safe).
//   - Hum that is exact to the sample clock stays. Real mains never is.
//   - A held bass on exactly 50 or 60 Hz (or a multiple) whose pitch wanders slowly, as an analogue synth's can, with no
//     rest for 20 s, is the same signal as hum and would be taken. So would notes with gaps under 40 ms that come back
//     within about 0.6 rad of the phase they left at and whose pitch wanders; exact ones are safe.
//   - Harmonics above about 900 Hz are not touched here.
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace cw::hum {

inline constexpr double kMainsMinSec = 10.0; // shorter files are judged the old way (HumNull.h)

enum class MainsVerdict { None, Hum, Note, Exact, Unsure };
const char* mainsVerdictName(MainsVerdict v);

// One harmonic of a proven hum over one stretch between edits: level and phase, 20 values a second.
struct MainsTone {
    int harmonic = 0;
    int stretch = 0;           // 0 = before the first phase jump, 1 = after it, ...
    std::vector<double> amp;   // peak level
    std::vector<double> phase; // radians, on top of 2 pi x harmonic x f0 x t
};

struct MainsFamily {
    double nominal = 0.0;                // 50 or 60
    double f0 = 0.0;                     // the measured fundamental
    MainsVerdict verdict = MainsVerdict::None;
    std::string why;                     // the reason, in plain words
    std::vector<int> lines;              // harmonics that stand out of the music as lines
    std::vector<double> lineSnr;         // their level over the music around them
    double onSec = 0.0;                  // how long the tone sounds
    double driftRad = 0.0;               // how far the phase wanders from a straight line (rms, per sounding stretch)
    double noiseRad = 0.0;               // how well that can be measured here: the larger of what the music beside the lines
                                         // allows and how far the clear harmonics disagree
    double besideRad = 0.0;              // ... the first of the two alone
    int clearLines = 0;                  // lines 4 times over the music beside them
    double rateRadPerSec = 0.0;          // fastest phase movement
    double levelSpreadDb = 0.0;          // slow level movement ...
    double levelSpreadLimitDb = 0.0;     // ... and what the music around it explains
    double playedNote = 0.0;             // level moving in step with the tone (0 = none; over 0.04 = a played note)
    int restarts = 0;                    // jumps to a new phase
    int rests = 0;                       // stretches of 0.25 s and more without the tone
    int shortGaps = 0;                   // breaks: gaps seen where the line is calm, level dips of 40 ms and more, and
                                         // shorter dips after which a clear tone comes back at another phase
    bool lateStart = false, earlyEnd = false;

    // What the removal subtracts (Hum only).
    double rate = 20.0;                              // of `on`, and of every tone's amp and phase
    std::vector<float> on;                           // 1 = sounding
    std::vector<double> cuts;                        // times of phase jumps, s
    std::vector<std::pair<double, double>> gaps;     // short gaps, s
    std::vector<MainsTone> tones;
    std::vector<int> removed() const;                // the harmonics in `tones`
};

// The 50 Hz and the 60 Hz family of one channel, the one with more lines first. Families with no line are left out.
std::vector<MainsFamily> findMainsHum(const std::vector<double>& x, double sampleRate);
// The hum itself, sample by sample: x minus this is the repaired channel. `only`: subtract just these harmonics.
std::vector<double> renderMainsHum(const MainsFamily& f, std::size_t frames, double sampleRate, const std::vector<int>* only = nullptr);

} // namespace cw::hum
