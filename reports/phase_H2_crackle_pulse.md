# Phase H, part 2: crackle engine and pulse/thump engine (2026-12-12)

Two new engines close the gaps listed in `phase_FGH_report.md` (dense crackle not handled; smooth half-sine thumps
mostly missed). Both follow the engine contract (bypassed and 0% strength by default, bit-identical outside repaired
samples) and are **not part of the Gentle/Deep presets**: they are available from the command line
(`counterwave_cli decrackle` / `dethump`) and report-only unless an output file is given.

## cw.decrackle — dense crackle (`engines/decrackle/`)
Method: iterative Burg AR(48) forward+backward prediction error; local robust scale = largest of the median |e|
around / before / after the sample plus the two-sided mean |e| (marked samples excluded); runs <= 6 samples with
hysteresis; density gate (abstain above 10% candidates); merged stretches longer than 8 samples left alone; joint
multi-gap LSAR repair with linear-fill + refit (two iterations). Burst protection: >= 8 events with gaps <= 100 ms,
>= 60% stereo-coincident within 0.3 ms -> "protected-transient".

Lab ground truth (48 kHz, 6 s stereo, 200 crackles/s/channel, 1-4 samples each, `tests/integration/test_crackle_pulse.cpp`):

| Material | Crackle level | Repaired | Loudest 8 dB repaired | Error reduction |
|---|---|---|---|---|
| harmonic voice | -48..-24 dBFS | 48% | 86% | 6.7 dB |
| plucked strings | -48..-24 dBFS | 33% | 59% | 3.6 dB |
| mix (voice+plucks+hi-hats) | -30..-12 dBFS | 41% | 75% | 5.2 dB |

Clean material (no crackle): voice 620 of 576,000 samples changed at -59 dB re music; plucks 0; hi-hats 0; mix 10 at -66 dB.
Limit measured: crackle below the music's own unpredictable part cannot be separated (AR residual of the lab material:
voice about -55 dBFS, plucks up to -28 dBFS, mix about -33 dBFS). Long interpolations (> 8 samples) on bright material
made errors larger than the crackle, which is why merged stretches are skipped.

## cw.dethump — smooth pops and short thumps (`engines/dethump/`)
Method: matched-filter GLRT for half-sine templates in the AR-whitened domain (short templates at full rate, long ones
on a 4x decimated low-pass copy), two-sided local scale, exact-length refinement (every length 3..1.5x the longest
template: in the whitened domain the evidence sits in the pulse's two kinks, so the length must match), LSAR repair
with a plausibility check. Roll protection: >= 5 events of a channel within 0.5 s -> "protected-transient".

Lab ground truth (48 kHz, 10 s stereo, half-sines 6-64 samples, amplitude 0.05-0.4), three random thump patterns
per material (seeds 17 / 27 / 37), Linux/GCC:

| Material | Found (per draw) | Error reduction (per draw) | Mean | Click engine alone |
|---|---|---|---|---|
| harmonic voice | 63 / 59 / 70% | 3.3 / 3.2 / 3.7 dB | 3.4 dB | 0.1 dB |
| plucked strings | 60 / 61 / 52% | 3.3 / 2.6 / 1.7 dB | 2.6 dB | 0.0 dB |
| mix | 2 / 4 / 2% | 0.0 / 0.4 / 0.0 dB | 0.2 dB | 0.0 dB |

The plucked-string figure is sensitive: one draw is only ~50 thumps, and the Windows/MSVC build (whose libm makes
lab material that differs in the last bits) measured seed 17 at 58% / 1.9 dB instead of 60% / 3.3 dB. The test gate
is therefore on the mean of three draws (found > 45%, error down > 1.5 dB and > click engine + 1 dB; no draw worse
than -0.5 dB).

Clean material: no events except at the lab voice's note changes (real steps in that synthetic signal), change energy
-59 dB re music. **Known limit:** inside a dense mix the pulse's kinks are hidden by the mix's unpredictable part, so the
engine finds almost nothing there; it does no harm either. Long low-frequency vinyl thumps (10-100 ms) are not handled.

## Real Suno songs (report mode)
| Song | Crackle events (repairable / protected) | Pulse events (repairable / protected) |
|---|---|---|
| FUCK YOUR INDUSTRY (2:37) | 136 / 572 | 16 / 33 |
| We have just begun (4:23) | 136 / 9 | 9 / 0 |

The producer's clean hi-hat roll (7.9-8.4 s, FYI) first triggered both engines (94 crackle and 20 pulse events). The
roll rules above now protect it; `real_suno_clean_roll_untouched_by_crackle_and_pulse_engines` locks that in (0 samples
changed). The 153.3-154.2 s glitch region is found by the crackle engine and reported as protected, consistent with the
report-only decision for HEM-AG-0001. Whether the remaining repairable events on real songs are audible defects has not
been judged by ear.

Run time (Linux, one core): crackle scan 67 s for 2:37, 114 s for 4:23; pulse scan about 5 s per song.
