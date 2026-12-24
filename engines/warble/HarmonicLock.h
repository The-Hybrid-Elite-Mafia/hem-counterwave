#pragma once
// HEM CounterWave: harmonic lock, the repair of Harmonic Integrity for sung and played notes.
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
//
// Repair list, item 6 (docs/REPAIR_RESEARCH.md). All harmonics of a sung or played note move together: vibrato, slides
// and natural pitch jitter turn every one of them by the same number of cents. Warble turns each on its own. The first
// repair (smoothRegion in Warble.h) smooths each spectrum bin over time and so works against vibrato as well; it took
// the pitch error of a held voice down by 2.2 dB at best. This one uses what the harmonics share:
//   1. find the notes: a pitch track by harmonic summation (level at the harmonics minus the level half way between
//      them), joined over time; runs of 0.4 s or more count;
//   2. refine the pitch line: turn the note's harmonics to 0 Hz with the line (the heterodyne filter, one window of two
//      pitch periods, which has a null on every neighbouring harmonic), read how far each still turns, and move the
//      line by the weighted median. Vibrato and jitter that all harmonics share are now in the line;
//   3. what a harmonic still turns is its own wobble. How much of that is only noise (drums, other parts) is known from
//      the level half way to the next harmonic; the rest, in cents, is the proof of warble;
//   4. repair: each harmonic's own phase is smoothed over +-150 ms and the harmonic is turned back by the difference,
//      only as far as the noise beside it allows. No level is changed; what the harmonics share stays. Only what lies as
//      close to a harmonic as its own wobble reaches is turned with it (not the bass under it, not a drum), and in stereo
//      every harmonic is turned by one amount in both channels.
// Limits: notes need 8 harmonics under 5 kHz (so below about 600 Hz), 0.4 s and to stand out of the rest. A light warble
// (5 cents) on a voice whose harmonics also drift 1 dB in level is found about half the time. Layered voices, chords and
// choirs are left alone on purpose: their harmonics beat, which cannot be told from warble safely.
#include <cstddef>
#include <vector>

namespace cw::warble {

struct LockConfig {
    double minHz = 80.0, maxHz = 1000.0;  // pitch range of the finder
    double topHz = 7000.0;                // harmonics up to here are repaired
    double minScoreDb = 6.0;              // harmonics over the valleys between them
    double minNoteSec = 0.4;
    double hopSec = 0.002;
    double smoothSec = 0.15;              // a harmonic's own phase, half width
    // A note is a warbled one when all of this holds:
    double thresholdCents = 1.5;          // its harmonics wobble by this much, each on its own
    std::size_t minHarmonics = 8;         // measured on at least this many
    double maxLevelShake = 0.20;          // their level holds still (nepers per 8 ms, median): another sound under a
    double levelPerPitch = 0.15;          // harmonic (second singer, chord note, breath) shakes level and pitch alike;
                                          // strong wobble (radians per 8 ms) shows a little as level too
    double minPitchOverLevel = 2.3;       // energy of the pitch wobble over that of the level wobble, median
    double maxSpread = 0.2;               // all wobble by about the same cents (median deviation over median)
};

struct LockedNote {
    std::size_t start = 0, length = 0;    // samples
    std::vector<double> f0;               // the shared pitch line, one value per hop from 'start' on
    double wobbleCents = 0.0;             // median over harmonics of the wobble each has on its own (noise taken out)
    double levelShake = 0.0, pitchShake = 0.0, pitchOverLevel = 0.0, spread = 0.0;
    std::size_t harmonicsMeasured = 0;
};

// Every note that is found, warbled or not (for reports and tests).
std::vector<LockedNote> findNotes(const std::vector<double>& x, double sampleRate, const LockConfig& cfg);
bool isWarbled(const LockedNote& n, const LockConfig& cfg);
// The change that locks the note's harmonics (add it to x), n.length samples from n.start, faded over 20 ms at both ends.
// strength 0..1: how far each harmonic is turned back.
std::vector<double> lockChange(const std::vector<double>& x, double sampleRate, const LockedNote& n, const LockConfig& cfg, double strength = 1.0);
// The same for a note heard in several channels: every harmonic is turned by one amount in all of them, in proportion to
// what each channel holds of it, so its place in the stereo picture stays and what only one channel holds is not turned.
std::vector<std::vector<double>> lockChannels(const std::vector<const std::vector<double>*>& channels, double sampleRate, const LockedNote& n,
                                            const LockConfig& cfg, double strength = 1.0);
// The same note, along the same pitch line, measured again in x (to prove that a repair worked).
LockedNote measured(const std::vector<double>& x, double sampleRate, const LockedNote& n, const LockConfig& cfg);

} // namespace cw::warble
