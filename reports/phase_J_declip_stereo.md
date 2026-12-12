# Phase J: clipping and stereo/phase engines (first versions)

Measured 2026-12-12, Linux/GCC 13 Release, 48 kHz lab material. Numbers are printed by
`tests/integration/test_declip_stereo.cpp` (INFO lines); gates sit below them. Both engines start bypassed and change
nothing until a confirmed, approved event exists.

## cw.declip: hard clipping (A-SPADE)
Detection: per polarity, samples within 1e-6 of the extreme count as clipped when the extreme is a plateau (3 or more
runs of 3+ identical samples) or a pile-up (8+ samples at the extreme, outnumbering 2:1 the samples between 98% and
the extreme). On lab material clipped 6 dB under its peak it found every clipped sample (voice 15,947, plucks 1,936,
hi-hats 535, mix 5,953, all exact). Unclipped material and a pure 44 Hz sub at 0.9 raise nothing.

Repair: A-SPADE (Kitic, Bertin & Gribonval 2015; Zaviska et al. 2019), 1024-sample blocks, 2x redundant DFT
Parseval frame, exact consistency projection (unclipped samples never change; clipped samples stay at or beyond the
observed value, at most 1.5x it), sparsity growing by 1 then 5% per iteration. Compared with the LSAR+clamp declip
that the auto-chain already uses (stage 5):

| Material | Clipped | SDR clipped | A-SPADE | LSAR baseline |
|---|---|---|---|---|
| voice, -3 dB | 2.0% | 21.1 dB | 30.6 dB (+9.5) | 23.6 dB (+2.5) |
| voice, -6 dB | 5.8% | 12.2 dB | 19.3 dB (+7.1) | 16.5 dB (+4.3) |
| plucks, -3 dB | 0.1% | 35.8 dB | 35.0 dB (-0.8) | 35.8 dB (0.0) |
| plucks, -6 dB | 0.6% | 23.8 dB | 25.9 dB (+2.1) | 24.0 dB (+0.2) |
| mix, -3 dB | < 0.1% | 39.1 dB | 40.8 dB (+1.7) | 39.2 dB (+0.1) |
| mix, -6 dB | 1.0% | 23.4 dB | 28.4 dB (+5.0) | 24.2 dB (+0.9) |

Overshoot cap chosen by measurement (1.5x beat 2x and 3x on 5 of 6 cases). All blocks converged (about 105-112
iterations per block); speed about 1.5 s per second of heavily clipped mono audio. **Known limits:** when only a
few noisy attacks clip, the sparse model fits them badly (plucks at -3 dB lost 0.8 dB SDR); soft clipping and
limiting are not detected; restored peaks can exceed 0 dBFS (reported; export as 32-bit float).

## cw.stereo: polarity, channel delay, out-of-phase bass
Welch-averaged cross-spectra give correlation against lag (+-5 ms), band correlations, width and mono loss.

| Lab case | Found | Fix result |
|---|---|---|
| right channel inverted | corr -0.97, bass -1.00 | restored bit-exactly |
| R late by 12 / 48 samples, L late by 30 | lag +12 / +48 / -30 exactly | late channel identical except its last samples (now silence) |
| R bass (< 150 Hz) out of phase | bass corr -1.00 | bass corr 1.00, mono loss -3.9 -> -0.1 dB, R at 35.1 dB SDR |
| clean voice / plucks / mix, very wide (independent L/R), dual mono | | no events |

## Real songs (report mode)
| File | Hard clipping | Correlation (bass) | Width | Mono loss | Events |
|---|---|---|---|---|---|
| FUCK YOUR INDUSTRY (WAV) | none | 0.93 (0.99) | -14.1 dB | -0.17 dB | none |
| We have just begun (WAV) | none | 0.88 (0.90) | -12.1 dB | -0.26 dB | none |
| 320 kb/s MP3 upload A | none | 0.84 (0.89) | -10.6 dB | -0.36 dB | none |
| 64 kb/s MP3 upload | none | 0.94 (0.97) | -15.4 dB | -0.12 dB | none |
| 320 kb/s MP3 upload B | | 0.97 (0.95) | -17.6 dB | -0.08 dB | none |

## Not done in this pass
Harmonic reconstruction of distorted (soft-clipped / saturated) material, fractional-sample alignment, and
per-instrument phase analysis. Neither engine is in the Gentle/Deep presets or the studio window yet (command line:
`declip`, `stereo`).
