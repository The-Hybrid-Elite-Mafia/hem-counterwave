# Architecture (current)

```
core/audio/        AudioBuffer (planar double), WavFile (bit-exact reader/writer, crash-safe temp+rename writes)
core/numerics/     Linalg (Cholesky with diagonal-load fallback), AutoRegressive (autocorr, Levinson, multi-segment Burg, fwd/bwd errors), Fft
core/engine/       Units (typed Hz/dB/ms), Engine contract (capabilities, validated parameters, detect/process, serialise)
core/analysis/     SongAnalyzer: whole-song, read-only measurement + plain-English findings
core/continuum/    RestorationPlan: plan -> explicit approval -> execute -> residual (restored - original)
core/validation/   Metrics: SNR, region SNR, bit-identical comparison
core/residual/     CounterWave Core: correction ledger, per-stage residuals, provenance, rollback, overlap check, bounded correction
core/preservation/ Musical DNA: preservation checks, instrument profiles, protected-region mask, guard, candidate choice
core/continuum/    Continuum.*: full-song scan by every engine, restoration plan + maps, approval gate, coordinated restore
                   (re-detect, time-varying strength curve, Musical DNA check per stage, back-off / reject and skip, ledger)
core/budget/       CorrectionBudget: cumulative change budget vs the untouched original (samples, events, bands,
                   phrases, stems, song), BS.1770 loudness / EBU LRA, stage-history rules, overlap judgement, guard
core/validation/   Validation (independent metrics, statistics, acceptance criteria + SHA-256 freeze), ValidationSuite
                   (lab trials, engineering invariants, module classification, JSON/CSV/markdown), RealSong (no-reference)
core/diagnostics/  Diagnostics: plain-English assistant (offline word table -> symptoms -> hypotheses on existing
                   engines -> evidence from the Continuum scan -> Section 21 explanation + approval list)
core/lab/          DegradationLab: synthetic clean material, injected defects, per-defect scoring
core/project/      SHA-256 source fingerprinting
engines/declick/   ClickDetector, ArInterpolators (LSAR, fwd/bwd AR, linear baseline for tests), DeclickEngine
apps/cli/          counterwave_cli (analyze / restore / bypass-check / lab)
tools/             cw_refdump (feeds the Python reference check)
reference_python/  independent NumPy/SciPy verification
tests/             unit + integration (26 cases)
```

Rules the code enforces:
- An engine starts bypassed at 0% strength. Bypassed or 0% output is bit-identical to the input (tested).
- Correction is bounded: y = x + w·(ŝ − x), with w set by the strength control (linearity tested).
- Estimates are computed from the original input with every suspect sample masked, so results do not depend on processing order.
- Restore refuses without approval, refuses if the plan's source hash differs, and refuses to write over the input file.
- Export keeps the source sample format. No resampling, normalising or dither unless asked. Clipping is counted and reported.
