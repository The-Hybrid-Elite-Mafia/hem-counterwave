# v1.3.0: Comb Guard (19) and Glue Bus (26)

Two requests from Steven (2026-12-15): (1) an engineer friend says Suno 6.1 songs have phasing / comb-filter
problems, so check for them and repair them safely if they are there; (2) add the "depth" his friend gets from a
console-style bus compressor (SSL THE BUS+), built from that unit's official manual rather than from older code.

## 1. Phase and comb scan of the real songs

| Check | Dead Silence | Different Devils |
|---|---|---|
| L/R delay (cross-correlation) | none | none |
| Polarity flips (2 s windows) | rare, short | rare, short |
| Mono-fold loss per band | < 1.1 dB | < 1.1 dB |
| Worst 2 s window, mono-fold | -2 to -3.3 dB (decorrelated reverb / wide parts, not cancellation) | same |
| PHASE ARCHITECT (`stereo`) events | 0 (mono loss -0.2 dB) | 0 (mono loss -0.4 dB) |
| Fixed comb inside a channel, largest \|a\| | 0.07 at 0.73 ms (not offered) | 0.06 at 0.73 ms (not offered) |

Also not offered: Fingertips mix (|a| 0.05) and its guitar stem (0.05). **Finding: none of
the tested Suno songs carries a measurable phase or comb-filter defect.** If a later song does, Comb Guard will offer
it.

## 2. COMB GUARD (`engines/comb`, cw.comb)

Mean real cepstrum of the loud frames, running-median baseline, peak search 0.7-12 ms. Offered only when all hold:
|a| >= 0.12, z >= 20, persistence >= 60 % of frames, and the **rahmonic test**: a real comb puts -a/2 times its peak
at twice the delay (log(1 + a z^-D) = a z^-D - a^2/2 z^-2D ...), while a held note with that pitch period puts a
positive peak there. The rahmonic test was added after the one-press Auto Restore test caught Comb Guard offering a
repair on the synthetic lab song (a held 110 Hz note at 9.07 ms). Repair: exact inverse y[n] = x[n] - a y[n - D].

Planted combs (lab mix, 12 s; `tests/integration/test_comb_guard.cpp`):

| Planted | Found | Error before | Error after inverse |
|---|---|---|---|
| 0.8 ms, +0.30 | 0.792 ms, +0.298 | -10.5 dB | -51.6 dB |
| 2.3 ms, +0.20 | 2.292 ms, +0.194 | -14.0 dB | -43.9 dB |
| 4.0 ms, +0.35 | 4.000 ms, +0.338 | -9.1 dB | -38.2 dB |
| 6.0 ms, -0.30 | 6.000 ms, -0.282 | -10.5 dB | -34.2 dB |
| 9.0 ms, +0.25 | 9.001 ms, +0.286 | -12.0 dB | -29.0 dB |

Clean material, 3 seeds each: harmonic voice (a +0.35, persistence 42 %, rahmonic +0.18), plucked string (a up to
+0.38, persistence up to 78 %, rahmonic +0.31..+0.41: stopped only by the rahmonic test), hi-hats, mix: **none
offered**. Planted into the real Dead Silence (60 s): 0.8 / 2.3 / 4.0 / 6.0 / 9.0 ms all found; a comb planted on the
left only is repaired on the left and the right channel stays bit-identical.

Demo WAVs (60 s of Dead Silence): `COMB_DEMO_1_ORIGINAL`, `COMB_DEMO_2_PLANTED_COMB_2.3ms`, `COMB_DEMO_3_COMB_GUARD_FIXED`.

## 3. GLUE BUS (`engines/glue`, cw.glue)

Source of the control set: THE BUS+ User Guide rev 1.1 (April 2022), downloaded from solidstatelogic.com; panel
scales read from its page 10 and 18 artwork. Our own DSP and names, no hardware model. Every row below is a check in
`tests/integration/test_glue_bus.cpp` (DC steps and sines, 48 kHz).

| Manual | Measured |
|---|---|
| Ratio 11 steps 1.3, 1.5, 2, 3, 4, 5, 10, 20, -2.5, -1.5, -0.5 | GR at 12 dB over = (1/R - 1) x 12 for all 11, error < 0.01 dB; negative steps end 4.8 / 8.0 / 24 dB below threshold |
| Attack 11 steps 0.1 .. 40 ms | 0.104, 0.312, 0.604, 1.000, 3.021, 6.000, 10.02, 15.00, 20.00, 30.00, 40.00 ms |
| Release 9 steps 0.05 .. 1.2 s | all within 0.1 ms of the dial |
| AUTO: 100 ms short / 12 s long | 30 ms burst lets go in 0.100 s; after 4 s of compression 94 % still held; tail 12.00 s |
| AUTO 2: 50 ms / 6 s | 0.050 s; 94 % held; tail 6.00 s |
| S/C HPF 12 dB/oct, OUT .. 300 Hz | -3.01 dB at cut-off, 12.04 dB/oct; 40 Hz at -6 dBFS: GR -8.98 dB (OUT) -> 0.00 dB (300 Hz) |
| LOW THD (guide test: 10:1, 0.1 ms, 0.1 s) | 50 Hz THD -36.0 dB -> below -200 dB; 100 Hz -41.7 dB -> below -200 dB |
| F/B "more relaxed" | 2:1 acts as 1.33:1 (GR -4.00 vs -6.00 dB), 4:1 as 1.75:1, 10:1 as 1.9:1 |
| 4K-style colour, 9 levels | 2nd harmonic -60.0 (1) .. -46.0 (5) .. -40.9 dB (9) at -6 dBFS; 3rd -78 .. -59 dB; nothing above the 3rd |
| MIX classic / parallel (audition at full) | exact to 1e-6 |
| Modes: classic, sum S/C, dual mono, M/S | linked L/R ratio drift 0; dual mono loud side -10.5 / quiet -1.5 dB; M/S keeps a mono source mono; sum S/C ignores an out-of-phase pair |
| D-EQ: 16 points per band, 23 ranges 0.5 .. 15 dB, bell Q 1.04 at 5 dB / 1.87 at 10 dB | tables match; LF shelf +6 dB @ 60 Hz within 0.01 dB of the 1st-order law at 20 / 60 / 200 / 1000 Hz; bell +10.00 dB at 4 kHz |
| D-EQ comp / exp within range | 12 kHz at -6 dBFS: band -6 / +6 dB (exactly the range); at -50 dBFS: 0.00 dB |

Threshold dial 0 dB is set to -18 dBFS (EBU R68). Not built: input 26 kHz low-pass (above Nyquist at 48 kHz),
external side-chain, the hidden transient expander. CounterWave safety on top: AUTO threshold for a target reduction,
BS.1770 gain match, look-ahead peak catch at min(input peak, -0.1 dBFS).

### Real songs (defaults: 2:1, 30 ms, AUTO, S/C HPF 90 Hz, clean)

| Song | Glue amount | Threshold | Loud-half GR | Loudness | Peak | Musical DNA |
|---|---|---|---|---|---|---|
| Dead Silence | 2 dB | -11.9 dBFS | -2.00 dB | -8.21 -> -8.25 LUFS | 0.00 -> -0.10 dBFS (catch -2.25 dB) | stereo, room, attacks, tone kept; dynamics 1.13 dB (expected for a compressor) |
| Dead Silence | 3 dB | -14.4 dBFS | -3.00 dB | -8.21 -> -8.24 LUFS | -0.10 dBFS (catch -3.03 dB) | |
| Different Devils | 2 dB | -18.3 dBFS | -2.00 dB | -15.49 -> -15.49 LUFS | -3.57 -> -3.80 dBFS | stereo, room, attacks kept; dynamics 1.14 dB; bass fundamentals 0.94 dB |
| Different Devils | 3 dB | -20.7 dBFS | -3.00 dB | -15.49 -> -15.49 LUFS | -3.67 dBFS | |

Glue does not move the stereo image (positions 0.01 dB, width 0.001), does not add delay, and keeps room tails
within 0.6 dB. It does what a bus compressor does: about 1.1 dB less dynamic range. On Dead Silence, which is already
at -8 LUFS with 0 dBFS peaks, the loudness match needs the peak catcher (2-3 dB on the fastest peaks).
