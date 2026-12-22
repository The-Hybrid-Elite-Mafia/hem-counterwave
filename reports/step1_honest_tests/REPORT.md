# Step 1: honest tests, run on v1.3.1 unchanged

No engine, guard or app code was changed. Only `tests/qa_harness/` (and its CMake file list) differs from main (e6c383d).
Linux GCC 13, Release. Every signal here is made in the lab; no real song is in this report.

**Result: 20 of 81 damage cases pass, 61 fail.** 7 rack slots are NOT BUILT (12, 13, 16, 18, 20, 22, 24).

## The marks (fixed before the first run)

- The defect drops by at least 3 dB, at factory settings, with the safety checks on.
- At least 70% of what the engine does alone survives the safety checks.
- The undamaged original changes by no more than -60 dB.
- Drums, bass, tone and stereo end no further from the original than they were (+0.5 dB).

Light, medium and heavy damage each count on their own. Damage is scored against the known clean original. Harmonic
Integrity is scored by a separate lock-in pitch meter, checked in gate 0, no longer by its own detector.

## What was wrong with the old tests

- Gate 5 only reported an engine that moved its defect by under 0.1 dB. It now fails.
- Gate 5's mark followed the engine down (half of what it reached). It is now 3 dB for every repair.
- Ten marks in `CounterWaveAdapters.cpp` were under 3 dB (Space Reclaim's was 0.1). All are 3 dB or more now.
- The clean-song limit was -40 dB. It is -60 dB now.
- Haze, shimmer, ringing and whistles were never planted. They are now.
- "NOT BUILT" slots counted as passed checks. They are a separate result now, never a pass.
- New gate 8: the app may not say "Restored", or write a _RESTORED file, when nothing was repaired.
- New refusals the safety checks must keep: 3 dB less bass, a 3 dB cut at 200-600 Hz, a flattened vibrato (all three
  are refused by v1.3.1).

## Limits of these tests

- Glue Bus (26) is a finish and has no defect to score. AI Rebuild's networks are not in the repository, so only the
  code around them is tested.
- Two marks are judgment calls: 3 dB and 70%. Neither has been checked by ear yet.
- Other seeds (`--damage-seed N`) are unseen material, kept for after the fixes. They have not been run.

## Every damage case

| Repair | Material | Damage | Engine alone | With safety checks | Kept | Music harmed | Clean song change | Result |
|---|---|---|---|---|---|---|---|---|
| 01 Impulse Zero | full mix | light: 1 click a second, quiet | 2.50 dB | 2.50 dB | 100% | 0.00 dB | -61.3 dB | FAIL |
| 01 Impulse Zero | full mix | medium: 3 clicks a second | 9.17 dB | 7.95 dB | 87% | 0.00 dB | -61.3 dB | PASS |
| 01 Impulse Zero | full mix | heavy: 10 clicks a second, loud | 12.16 dB | 11.33 dB | 93% | 0.00 dB | -61.3 dB | PASS |
| 02 Pop Surge | held voice | light: 1 pulse a second, half size | 5.12 dB | 5.12 dB | 100% | 0.00 dB | -125.1 dB | PASS |
| 02 Pop Surge | held voice | medium: 3 pulses a second | 5.07 dB | 5.07 dB | 100% | 0.00 dB | -125.1 dB | PASS |
| 02 Pop Surge | held voice | heavy: 4 pulses a second, 1.5x size | 4.93 dB | 4.93 dB | 100% | 0.00 dB | -125.1 dB | PASS |
| 03 Crackle Matrix | held voice | light: 50 crackles a second | 0.00 dB | 0.00 dB | 0% | 0.00 dB | -207.0 dB | FAIL |
| 03 Crackle Matrix | held voice | medium: 200 a second | 3.59 dB | 3.59 dB | 100% | 0.00 dB | -207.0 dB | PASS |
| 03 Crackle Matrix | held voice | heavy: 500 a second | 1.56 dB | 1.56 dB | 100% | 0.00 dB | -207.0 dB | FAIL |
| 04 Fizz Eraser | held voice | light: 2 dB flicker | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 04 Fizz Eraser | held voice | medium: 4 dB flicker | 1.37 dB | 0.90 dB | 66% | 0.05 dB | untouched | FAIL |
| 04 Fizz Eraser | held voice | heavy: 8 dB flicker | 0.47 dB | 0.20 dB | 42% | 0.00 dB | untouched | FAIL |
| 09 Noise Phantom | held voice | light: hiss at -40 dB | 5.94 dB | 5.94 dB | 100% | 0.01 dB | untouched | PASS |
| 09 Noise Phantom | held voice | medium: hiss at -30 dB | 6.68 dB | 6.68 dB | 100% | 0.06 dB | untouched | PASS |
| 09 Noise Phantom | held voice | heavy: hiss at -20 dB | 6.58 dB | 6.58 dB | 100% | 0.34 dB | untouched | PASS |
| 02 Pop Surge | full mix | light: 1 pulse a second, half size | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 02 Pop Surge | full mix | medium: 3 pulses a second | 0.10 dB | 0.10 dB | 100% | 0.00 dB | untouched | FAIL |
| 02 Pop Surge | full mix | heavy: 4 pulses a second, 1.5x size | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 03 Crackle Matrix | full mix | light: 50 crackles a second | 3.78 dB | 3.78 dB | 100% | 0.00 dB | -54.3 dB | FAIL |
| 03 Crackle Matrix | full mix | medium: 200 a second | 1.86 dB | 1.86 dB | 100% | 0.00 dB | -54.3 dB | FAIL |
| 03 Crackle Matrix | full mix | heavy: 500 a second | 1.00 dB | 1.00 dB | 100% | 0.00 dB | -54.3 dB | FAIL |
| 04 Fizz Eraser | full mix | light: 2 dB flicker | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 04 Fizz Eraser | full mix | medium: 4 dB flicker | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 04 Fizz Eraser | full mix | heavy: 8 dB flicker | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 09 Noise Phantom | full mix | light: hiss at -40 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 09 Noise Phantom | full mix | medium: hiss at -30 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 09 Noise Phantom | full mix | heavy: hiss at -20 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 05 Atmos Air Clean (haze) | full mix | light: haze at -36 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 05 Atmos Air Clean (haze) | full mix | medium: haze at -30 dB | 0.02 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 05 Atmos Air Clean (haze) | full mix | heavy: haze at -24 dB | 0.20 dB | 0.16 dB | 81% | 0.00 dB | untouched | FAIL |
| 05 Atmos Air Clean (shimmer) | full mix | light: shimmer at -36 dB | 0.45 dB | 0.21 dB | 47% | 0.00 dB | untouched | FAIL |
| 05 Atmos Air Clean (shimmer) | full mix | medium: shimmer at -30 dB | 0.74 dB | 0.61 dB | 83% | 0.00 dB | untouched | FAIL |
| 05 Atmos Air Clean (shimmer) | full mix | heavy: shimmer at -24 dB | 1.10 dB | 0.54 dB | 49% | 0.00 dB | untouched | FAIL |
| 06 Atmos Air Rebuild | full mix | light: nothing above 16 kHz | 47.56 dB | 47.56 dB | 100% | 0.00 dB | untouched | PASS |
| 06 Atmos Air Rebuild | full mix | medium: nothing above 12 kHz | 47.60 dB | 35.66 dB | 75% | 0.00 dB | untouched | PASS |
| 06 Atmos Air Rebuild | full mix | heavy: nothing above 8 kHz | 48.03 dB | 39.02 dB | 81% | 0.00 dB | untouched | PASS |
| 07 Clip Rebuild | full mix | light: clipped at 70% of peak | 1.37 dB | 1.37 dB | 100% | 0.00 dB | untouched | FAIL |
| 07 Clip Rebuild | full mix | medium: clipped at 50% | 2.28 dB | 2.28 dB | 100% | 0.03 dB | untouched | FAIL |
| 07 Clip Rebuild | full mix | heavy: clipped at 35% | 3.18 dB | 3.18 dB | 100% | 0.15 dB | untouched | PASS |
| 08 Sibilance Zero | vocal stem | light: S sounds 4 dB too loud | 1.50 dB | 1.51 dB | 100% | 0.00 dB | -41.4 dB | FAIL |
| 08 Sibilance Zero | vocal stem | medium: S sounds 8 dB too loud | 0.86 dB | 0.87 dB | 100% | 0.00 dB | -41.4 dB | FAIL |
| 08 Sibilance Zero | vocal stem | heavy: S sounds 12 dB too loud | 0.59 dB | 0.59 dB | 100% | 0.00 dB | -41.4 dB | FAIL |
| 08 Sibilance Zero | full mix | light: S sounds 4 dB too loud | 0.28 dB | 0.27 dB | 96% | 0.01 dB | -58.6 dB | FAIL |
| 08 Sibilance Zero | full mix | medium: S sounds 8 dB too loud | 0.24 dB | 0.24 dB | 100% | 0.02 dB | -58.6 dB | FAIL |
| 08 Sibilance Zero | full mix | heavy: S sounds 12 dB too loud | 0.62 dB | 0.62 dB | 99% | 0.04 dB | -58.6 dB | FAIL |
| 10 Hum Null | full mix | light: 60 Hz hum at -25 dB | 0.35 dB | 0.35 dB | 100% | 0.00 dB | untouched | FAIL |
| 10 Hum Null | full mix | medium: 60 Hz hum at -15 dB | 1.26 dB | 1.26 dB | 100% | 0.00 dB | untouched | FAIL |
| 10 Hum Null | full mix | heavy: 60 Hz hum at -5 dB | 21.34 dB | 21.34 dB | 100% | 0.00 dB | untouched | PASS |
| 11/21 Phase Architect | full mix | light: bass out of phase | 7.66 dB | 7.66 dB | 100% | 0.00 dB | untouched | PASS |
| 11/21 Phase Architect | full mix | medium: right side 0.5 ms late | 55.75 dB | 55.75 dB | 100% | 0.00 dB | untouched | PASS |
| 11/21 Phase Architect | full mix | heavy: right side upside down | 300.00 dB | 300.00 dB | 100% | 0.00 dB | untouched | PASS |
| 14 Space Reclaim | vocal stem | light: 0.8 s room, -10 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 14 Space Reclaim | vocal stem | medium: 1.2 s room, -5 dB | 0.11 dB | 0.07 dB | 66% | 0.00 dB | untouched | FAIL |
| 14 Space Reclaim | vocal stem | heavy: 2 s room, 0 dB | 0.03 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 14 Space Reclaim | drum stem | light: 0.8 s room, -10 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 14 Space Reclaim | drum stem | medium: 1.2 s room, -5 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 14 Space Reclaim | drum stem | heavy: 2 s room, 0 dB | 0.15 dB | 0.00 dB | 3% | 0.00 dB | untouched | FAIL |
| 14 Space Reclaim | full mix | light: 0.8 s room, -10 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 14 Space Reclaim | full mix | medium: 1.2 s room, -5 dB | -0.04 dB | -0.01 dB | 0% | 0.00 dB | untouched | FAIL |
| 14 Space Reclaim | full mix | heavy: 2 s room, 0 dB | 0.04 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 15 Transient Forge | full mix | light: drum hits smeared 25 ms early, -12 dB | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 15 Transient Forge | full mix | medium: drum hits smeared 25 ms early, -6 dB | 3.65 dB | 3.65 dB | 100% | 0.03 dB | untouched | PASS |
| 15 Transient Forge | full mix | heavy: drum hits smeared 25 ms early, 0 dB | 3.73 dB | 0.68 dB | 18% | 0.00 dB | untouched | FAIL |
| 17 Harmonic Integrity | held voice | light: 5 cents of independent wobble | 2.22 dB | 0.43 dB | 19% | 0.00 dB | untouched | FAIL |
| 17 Harmonic Integrity | held voice | medium: 10 cents of independent wobble | 2.21 dB | 0.36 dB | 16% | 0.00 dB | untouched | FAIL |
| 17 Harmonic Integrity | held voice | heavy: 20 cents of independent wobble | 0.85 dB | 0.13 dB | 15% | 0.05 dB | untouched | FAIL |
| 17 Harmonic Integrity | voice in a band | light: 5 cents of independent wobble | 0.59 dB | 0.28 dB | 48% | 0.00 dB | untouched | FAIL |
| 17 Harmonic Integrity | voice in a band | medium: 10 cents of independent wobble | 0.87 dB | 0.39 dB | 45% | 0.05 dB | untouched | FAIL |
| 17 Harmonic Integrity | voice in a band | heavy: 20 cents of independent wobble | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 19 Codec Recovery | full mix | light: 3.1 ms echo at 0.15 | 0.00 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 19 Codec Recovery | full mix | medium: 3.1 ms echo at 0.3 | 15.83 dB | 15.83 dB | 100% | 0.00 dB | untouched | PASS |
| 19 Codec Recovery | full mix | heavy: 3.1 ms echo at 0.6 | 14.41 dB | 14.41 dB | 100% | 0.00 dB | untouched | PASS |
| 23 Resonance Guard (ringing) | full mix | light: 3150 Hz rings, +12 dB | 0.01 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| 23 Resonance Guard (ringing) | full mix | medium: 3150 Hz rings, +18 dB | 0.06 dB | 0.02 dB | 25% | 0.00 dB | untouched | FAIL |
| 23 Resonance Guard (ringing) | full mix | heavy: 3150 Hz rings, +24 dB | 0.35 dB | 0.31 dB | 91% | 0.00 dB | untouched | FAIL |
| 23 Resonance Guard (whistle) | full mix | light: whistle at -26 dB | 2.40 dB | 0.76 dB | 32% | 0.00 dB | untouched | FAIL |
| 23 Resonance Guard (whistle) | full mix | medium: whistle at -20 dB | 5.07 dB | 0.94 dB | 19% | 0.00 dB | untouched | FAIL |
| 23 Resonance Guard (whistle) | full mix | heavy: whistle at -14 dB | 5.22 dB | 0.00 dB | 0% | 0.00 dB | untouched | FAIL |
| Stem bleed removal | vocal stem | light: drums and keys leak in at -24 dB | 3.36 dB | 3.36 dB | 100% | 0.00 dB | -46.1 dB | FAIL |
| Stem bleed removal | vocal stem | medium: drums and keys leak in at -18 dB | 2.71 dB | 2.71 dB | 100% | 0.00 dB | -46.1 dB | FAIL |
| Stem bleed removal | vocal stem | heavy: drums and keys leak in at -12 dB | 1.66 dB | 1.66 dB | 100% | 0.52 dB (stereo width) | -46.1 dB | FAIL |

## Failures in the other gates

- G2   decrackle      clean bed: change (null residual) at 100 %: -54.252 dB re bed (limit -60.000)
- G2   defizz         loudness-matched defect reduction at 100 % (AI fizz: each 1/3-octave band above 5 kHz flickers on its own at random (4 dB, 8 ms steps), on a bright held voice): 1.356 dB (limit 3.000)  [before 71.88, after 70.52 dB error 4-20 kHz; output matched by 0.03 dB]
- G2   declip         loudness-matched defect reduction at 100 % (hard clipping at half the peak): 2.746 dB (limit 3.000)  [before -27.00, after -29.75 dB error vs clean; output matched by 0.05 dB]
- G2   dereverb       loudness-matched defect reduction at 100 % (diffuse exponential reverb tail, T60 1.2 s, 0 dB wet, on the drums): 0.178 dB (limit 3.000)  [before -2.75, after -2.93 dB error vs clean; output matched by -2.49 dB]
- G2   warble         loudness-matched defect reduction at 100 % (warble: independent 10-cent random FM (20 Hz bandwidth) + 1 dB AM on every harmonic of a held voice): 2.291 dB (limit 3.000)  [before 17.74, after 15.45 dB of the lock-in pitch error (cents rms); output matched by 0.03 dB]
- G2   clean          loudness-matched defect reduction at 100 % (harsh 5-10 kHz sibilant bursts on the lead vocal (+6 dB re the music)): 0.324 dB (limit 3.000)  [before 84.33, after 84.01 dB error 4-12 kHz; output matched by -2.70 dB]
- G2   stems          loudness-matched defect reduction at 100 % (4 stems; the lead vocal stem has harsh 5-10 kHz sibilant bursts and clicks): 0.586 dB (limit 3.000)  [before -25.07, after -25.66 dB error vs clean; output matched by -0.04 dB]
- G2   stems          clean bed: change (null residual) at 100 %: -58.682 dB re bed (limit -60.000)
- G5   auto           AUTO RESTORE on a clean song: nothing to do, or changes under -60 dB: -53.210 dB re song (limit -60.000)  [Done. 2 of 2 repairs kept (removed -53.2 dB re song). Restored song, DIFFERENCE and reports saved next to the song (4 files).]
- G5   declip         the repair still reduces the defect with the guards on (not neutered): 2.475 dB (limit 3.000)  [dB error vs clean; engine alone without guards 2.47 dB, so the guards keep 100% of its improvement]
- G5   hum            the repair still reduces the defect with the guards on (not neutered): 1.262 dB (limit 3.000)  [dB error vs clean; engine alone without guards 1.26 dB, so the guards keep 100% of its improvement]
- G5   dereverb       the repair still reduces the defect with the guards on (not neutered): -0.002 dB (limit 3.000)  [dB error vs clean; engine alone without guards 0.06 dB, so the guards keep 0% of its improvement]
- G5   dereverb       at least 70% of the engine's own improvement survives the guards: 0.000 share (limit 0.700)
- G5   defizz         the repair still reduces the defect with the guards on (not neutered): 0.870 dB (limit 3.000)  [dB error 4-20 kHz; engine alone without guards 1.31 dB, so the guards keep 66% of its improvement]
- G5   defizz         at least 70% of the engine's own improvement survives the guards: 0.664 share (limit 0.700)
- G5   spectral       the repair still reduces the defect with the guards on (not neutered): 0.162 dB (limit 3.000)  [dB error 4-12 kHz; engine alone without guards 0.22 dB, so the guards keep 74% of its improvement]
- G5   warble         the repair still reduces the defect with the guards on (not neutered): 0.357 dB (limit 3.000)  [dB of the lock-in pitch error (cents rms); engine alone without guards 2.21 dB, so the guards keep 16% of its improvement]
- G5   warble         at least 70% of the engine's own improvement survives the guards: 0.161 share (limit 0.700)
- G1   notbuilt       module 16 GAP RECOVERY: the app really switches on the gap arbiter it says is built into IMPULSE ZERO  [declick's method defaults to 0 (no arbiter) and Continuum must set it to 2]
- G8   label: loud whistle nothing was really repaired, so the app must not say "Restored": -400.000 dB re song (limit -60.000)  [it says: Restored. Compare A ORIGINAL / B RESTORED / DIFFERENCE, then EXPORT. Removed: -400.0 dB re the song. / state: restored / stage: rejected and skipped: it went over the correction budget at every strength (band)]
- G8   label: loud whistle nothing was really repaired, so no file may be named _RESTORED

## NOT BUILT

- 12 VOCAL RECONSTRUCT NOT BUILT: nothing behind this rack slot  [Not built for a single mix. The AI vocal rebuild works in Stem View (vocal stem).]
- 13 SPECTRAL SURGEON NOT BUILT: nothing behind this rack slot  [Not built yet: manual spectral editing]
- 16 GAP RECOVERY NOT BUILT: nothing behind this rack slot  [Built into IMPULSE ZERO (gap arbiter); no separate control]
- 18 ALIAS GUARD NOT BUILT: nothing behind this rack slot  [Not built yet: aliasing repair]
- 20 DYNAMIC INTEGRITY NOT BUILT: nothing behind this rack slot  [Not built yet: dynamics repair]
- 22 STEM SURGERY NOT BUILT: nothing behind this rack slot  [Works on a stem folder: open one in Stem View]
- 24 GENERATIVE LAB NOT BUILT: nothing behind this rack slot  [AI Rebuild works on stems: open a stem folder in Stem View]
