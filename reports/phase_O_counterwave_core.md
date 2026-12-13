# Phase O: HEM CounterWave Core (corrective residuals)

Version 0.8.0, 2026-12-13. Spec Module 25 (CounterWave Core), with the residual parts of Sections 3, 19 and 20.
Command line (`clean ... --ledger`) and library; the studio screens that use it come with the full interface pass.
The Gentle/Deep output is unchanged: recording the ledger is checked to give bit-identical audio.

## What was built (`core/residual/CounterWave.*`)

- **Correction ledger.** Every stage that turns y[k-1] into y[k] is recorded with its residual r[k] = y[k] - y[k-1]
  (the corrective signal), its engine id and version, parameters, provenance class and the regions it touched (runs
  merged across gaps under 10 ms). A stage is refused unless its input is exactly the previous stage's output, so the
  bookkeeping cannot drift. Residuals are stored as runs of nonzero samples (a declick stage with 3 repairs costs
  almost nothing; full-band stages cost 8 bytes per sample per channel).
- **Verification.** x + sum of r[k] is rebuilt and compared with the final output. Tolerance (documented in the
  code): 4 (K + 1) eps M, where K is the number of stages and M the largest sample in the input, outputs and
  residuals. On the Fingertips mix (Deep Clean, 5 stages): max error 1.4e-17, tolerance 3.4e-15.
- **Monitoring signals (Section 19).** Each stage's residual ("individual engine residual"), ADDED CORRECTION
  (output - original) and REMOVED DIFFERENCE (original - output), as audio.
- **Provenance classes (Section 20).** A deterministic, B statistical estimation, C model-based, D generative,
  E uncertain, F unrecoverable. The auto-chain records haze/shimmer, sibilance and resonance as A, declick and
  declip as B (both LSAR-based).
- **Rollback.** Reject stages by number or whole classes (`--reject 2`, `--reject-class D` for a conservative
  result). Output = x + the kept residuals. When a rejected stage came before a kept one, the result is flagged as an
  approximation, because the later stage was computed on audio that still contained the rejected change.
- **Cross-module conflict check.** Each stage's residual is compared tile by tile (Hann STFT, 2048 points at up to
  48 kHz) with every earlier stage's residual. Where both acted (change above -60 dB of the input in that tile and not
  negligible for the frame), the direction is measured: opposite direction = the later stage partly UNDID the earlier
  one, same direction = it corrected the same information AGAIN. Reported when it covers at least 1% of the tiles the
  later stage touched and its energy there is above -70 dB re song.
- **Per-octave cumulative analysis.** Each stage's change and the whole chain's change per octave band, plus the sum
  of the stages (above the total = stages partly cancelled each other).
- **Bounded correction (Section 3).** y = x + w (s_hat - x) with per-sample confidence weights (w = 0 is exact
  pass-through, w = 1 exactly the candidate), stereo-linked weights (both channels get the mean weight, so a correction
  cannot move the stereo image) and frequency-dependent masks applied to the correction in the STFT domain.
- **Candidate comparison.** Change per candidate (overall and per octave), peak change, and the correlation between
  the candidates' corrections.

## Checks

- 7 new test cases (`tests/integration/test_counterwave_core.cpp`), including: the auto-chain with and without a
  ledger gives bit-identical output (Gentle and Deep, lab mix with clicks, haze, shimmer, sibilance); strength 0
  records five empty stages; a ledger built from other audio is ignored; a tone cut then restored is flagged as UNDO
  (100% of its tiles) and a second cut as REPEAT; stages in separate octaves give no conflict; a frequency mask
  removes a 6 kHz correction to -245 dB; candidate correlations of +1/-1 measured exactly.
- 3 new independent NumPy checks (25 of 25 pass): residual sum (3.5e-18), class-B rollback (exact), and the
  conflict tile counts recomputed with `numpy.fft.rfft` (same pairs, same fractions to 1e-9).
- Full test suite: see the PR.

## Real song: Fingertips mix (Suno, 3:53), Deep Clean

| Stage | Class | Change re song | Regions |
|---|---|---|---|
| Metallic shimmer & digital haze | A | -56.0 dB | whole song |
| Adaptive sibilance | A | -31.5 dB | 78 |
| Dynamic resonance | A | -46.5 dB | 54 |
| Conservative declick | B | -79.6 dB | 3 |
| Conservative declip | B | nothing | 0 |

Overlaps found: sibilance corrected again what haze/shimmer had changed in 9.9% of the places it acted (-39.6 dB re
song) and partly undid it in 2.1% (-51.1 dB); resonance corrected again in 2.9% (-56.7 dB). These are both stages
cutting the same top-end information. They are reported, not yet acted on: deciding how much double cutting is
allowed is the correction-budget phase (R).

Cost: 54 s without the ledger, 97 s with it (including writing seven 89 MB WAVs and running the overlap and band
analyses). Output files identical (`cmp`).

Listening files (residuals boosted to just under full scale; the boost is in each file name):
`/mnt/project-files/counterwave/phase_O/fingertips_what_each_stage_changed/`.

## Limits

- Stem mode: the ledger records the cleanup stages of the mix chain; the stem session's stage 1 (bleed) and AI
  Rebuild are not recorded yet.
- The overlap check reports; it does not yet stop a stage (Phase R, correction budgets).
- Rollback of an earlier stage is an approximation (stated in every rollback message).
- Not in the studio yet (Difference lane, per-module solo).

## Use

```
counterwave_cli clean song.wav cleaned.wav --preset deep --ledger ledger_folder
counterwave_cli clean song.wav cleaned.wav --preset deep --reject 2          # everything except sibilance control
counterwave_cli clean song.wav cleaned.wav --preset deep --reject-class B    # no declick / declip
```
