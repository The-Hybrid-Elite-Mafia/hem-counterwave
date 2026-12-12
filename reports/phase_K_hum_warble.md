# Phase K (first part): steady tones (hum, whine) and harmonic integrity (warble)

Version 0.5.0, 2026-12-12. Two new engines, command line only, not in the Gentle/Deep presets and not in the studio.
Every number below was measured on 2026-12-12 and is printed by `counterwave_tests` (tests/integration/test_hum_warble.cpp).

## cw.hum — HEM Hum Null

What it finds: tones that never stop and never move. Mains hum (a 40-70 Hz family of harmonics), line whine, and
generator tones. Music changes note, decays and re-strikes; these do not.

How (details in `engines/hum/HumNull.h`): very long analysis windows (up to 10.9 s, 0.09 Hz bins) where a steady tone is
a sharp line; the line must be present in at least half of all windows and in 80% of the quietest quarter, hold its
frequency (< 0.1 Hz wander) and level, stand alone (no comb of lines around it: loops and periodic vibrato make combs),
and keep a steady phase from one 4 s window to the next. Hum families add weaker harmonics only when their phase is
steadier still and their own line (if any) sits exactly on h x f0. Removal fits and subtracts only the tones (8 s
windows, least squares, the family's frequency re-found per window). No notch filters.

### Lab ground truth (30 s clips, 48 kHz)

| Case | Found | Found harmonics left | Whole hum left |
|---|---|---|---|
| voice + 50 Hz hum at -35 dB re music | h1-h3 of 1,2,3,5 | -36.5 dB | -15.4 dB (h5 hidden under the voice) |
| mix + 50 Hz hum at -35 dB | h1-h2 | -27.7 dB | -9.3 dB (plucks hide 150 Hz) |
| voice + 60 Hz hum at -35 dB | h1-h3 | -34.8 dB | -15.4 dB |
| mix + 60 Hz hum at -35 dB | h1-h3 | -28.2 dB | -15.3 dB |
| voice / mix + 50 or 60 Hz hum at -22 dB | all 4 | -25.2 to -26.7 dB | same |
| voice + 15.734 kHz whine at -50 dB | 1 tone | -36.1 dB | |
| mix + 15.734 kHz whine at -40 dB | 1 tone | -24.6 dB | |

Clean voice, plucks, hi-hats, mix (two seeds each, 30 s): **0 steady tones**. Subtracting a 60 Hz family from clean
music that has no hum: the music changes by -49 dB. Under the lab mix's continuous hi-hat bed a 15.7 kHz whine at
-50 dB is a line in only ~40% of windows and is not confirmed.

### Real songs

- No hum family in any of the five real files (Suno has no mains hum). Expected.
- Positive control: 60 Hz hum (harmonics 1, 2, 3, 5) added to "FUCK YOUR INDUSTRY" at -20 dB re the song: all four
  harmonics found, hum reduced by 9 dB. At -30 dB only 120/180 Hz are found: the song's 808 sits on 58 Hz and hides the
  60 Hz fundamental in most windows. Below -30 dB: not found. In 808-heavy songs this engine only catches loud hum.
- **New finding: Suno generator tones.** Both Suno WAVs contain faint, perfectly steady tones on an exact 25 Hz grid
  (examples: 2200.003, 3799.997, 8000.001, 11200.001 Hz), at -58 to -73 dBFS, phase-steady for the whole song.
  "We have just begun": 93 (left) / 95 (right) tones, 43 of them less than 30 dB under the music in their 1/3 octave
  (marked `steady-tone`, repaired), the rest `steady-tone-masked` (report only). Removing the 43 takes out a signal at
  -48.8 dB mean (song: -17.8 dB). "FUCK YOUR INDUSTRY": tones at 3.8, 7.0, 8.2, 9.2, 9.4, 9.6, 9.8, 10.2 kHz. Not yet
  judged by ear; a candidate Artifact Genome entry once it is heard.

## cw.warble — HEM Harmonic Integrity

What it finds: held notes whose harmonics jitter and flutter independently of each other ("watery" codec smear).

Why vibrato is safe: a sung note is periodic, so all its harmonics move by the same number of cents. The detector
measures only the *difference* in cents between harmonics of one note (partials tracked with phase-vocoder
frequencies), after removing what follows the note's own pitch slope. Vibrato, scoops and shared jitter cancel.

### Lab ground truth (10 s stereo voice, warble injected 3-7 s)

| Case | Score (cents of independent jitter) | Flagged |
|---|---|---|
| clean voice, 2 seeds | 0.22 median, worst second 0.31 | 0 |
| voice with +-50 cent vibrato and 3 cent shared jitter | worst second 0.92 | 0 |
| clean plucks, hats, mix | (no measurable harmonic pairs) | 0 |
| voice + 10 cent warble | 4.22 | 8 of 8 channel-seconds, 0 outside |
| voice + 7 cent warble | 2.80 | 8 of 8, 0 outside |

Threshold: 1.5 cents. Repair (phase-vocoder smoothing of magnitudes and frequencies over +-43 ms inside flagged seconds,
crossfaded): independent jitter 4.22 -> 1.86 cents (clean 0.23). Strength 0 reproduces the input to 1.3e-11. Outside the
flagged seconds the output is bit-identical. It is a partial repair: the log-spectral distance to the clean original does
not improve, and the resynthesised phase drifts from the original inside a segment.

Limit: the detector needs clearly exposed harmonics (20 dB over their surroundings). In the lab mix (hi-hat bed) it
measures almost nothing and abstains.

### Real songs

| Song | Harmonic pairs (L/R) | Median jitter | Seconds flagged (L/R) |
|---|---|---|---|
| FUCK YOUR INDUSTRY (Suno WAV) | 90 / 92 | 2.1 / 1.9 c | 10 / 7 |
| We have just begun (Suno WAV) | 16 / 11 | 0.8 / 0.9 c | 0 / 0 |
| Circle Jerk Boys MP3s (3 files) | 13-34 | 2.4-3.1 c | 1-3 |

Real mixes measure 2-3 cents where the clean lab voice measures 0.2: partly real smear, partly other instruments
disturbing the partials. These flags are unconfirmed; the engine stays report-first and out of the presets.

## Verification

- 81 test cases, 6043 checks, all pass on Linux GCC 13 (ctest 3/3). New file: `tests/integration/test_hum_warble.cpp`
  (9 cases). ASan + UBSan clean on the engine-contract cases.
- Lab defect added: `lab::applyWarble` (per-bin random frequency and gain processes, ~20 Hz bandwidth).
