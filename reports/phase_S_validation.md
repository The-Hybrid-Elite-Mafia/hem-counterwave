# Phase S: independent validation framework (v0.12.0)

Spec Sections 15 (validation metrics), 18 (acceptance gates, held-out discipline, classification), 33 and 34 (run
facts, raw results). Every number below comes from the generated reports in `reports/phase_S/` (raw JSON + CSV next
to each report). Nothing was typed in by hand.

## [MODIFIED FILES] and [WHAT CHANGED & WHY]

| File | Change | Why |
|---|---|---|
| `core/validation/Validation.{h,cpp}` (new) | Independent metrics: MSE, SDR, SI-SDR, region SDR, log-spectral distance, spectral convergence, pitch track and cents deviation, harmonic-trajectory deviation, LPC formant deviation, onset timing, stereo coherence, BS.1770-4 loudness, 4x true peak, detection and hum-line scoring, change outside the true defects, correction energy, non-finite count. Statistics: bootstrap 95% CI, Wilcoxon signed-rank, exact sign test. Acceptance criteria: JSON parser, canonical form, SHA-256. | The engines can no longer grade their own work: the validator uses none of their code. |
| `core/validation/ValidationSuite.{h,cpp}` (new) | Lab trials per module (defect + adversarial clean input), 61 engineering invariant checks, module classification, freeze check, CSV / JSON / markdown output. | Section 18. |
| `core/validation/RealSong.{h,cpp}` (new) | No-reference validation of a real song: detectors before/after, confidence spread, Musical DNA, correction budget, change measures. | Real Suno songs have no clean original. |
| `apps/cli/main.cpp` | `validate` and `validate-real` commands; help text. | |
| `validation/criteria_v1.json` + `.sha256` (new) | 70 acceptance gates, frozen before the held-out run. | |
| `tests/integration/test_validation.cpp` (new) | 13 tests. | |
| `tools/cw_refdump.cpp`, `reference_python/verify_reference.py` | 4 new NumPy/SciPy checks (36 of 36 pass). | |
| `CMakeLists.txt`, README, `docs/STATUS.md`, `docs/ARCHITECTURE.md` | New sources, version 0.12.0, docs. | |

No engine, preset or Continuum code was changed. Engines start at 0% strength by design; the lab runs them at 100%.

## How a run works

1. `counterwave_cli validate out/ --split dev` runs every module on the development seeds (1-4) of four lab materials
   (voice, plucked string, hi-hats, mix; 6 s, 48 kHz stereo) with known injected defects, and once more on the same
   material with **no** defect (anything changed there is a false-positive repair).
2. Acceptance criteria are written from principle and frozen: `--criteria validation/criteria_v1.json --freeze`
   writes the SHA-256 of the canonical criteria.
3. `--split held-out` (seeds 101-104, never used in development) refuses to run unless the criteria still match the
   frozen hash. A frozen file is never re-frozen; changing criteria means a new version.
4. Each module is classified: an invariant fails -> **unavailable**; an accuracy or detection gate fails ->
   **experimental**; a preservation or speed gate fails -> **restricted** (use only with review); all pass ->
   **validated (held-out)**.

## Engineering invariants: 61 of 61 pass

Bypass is bit-identical for all 10 engines; WAV write/read/write is byte-identical in all 5 formats; no engine
outputs NaN/Inf on silence, DC, full-scale square, single impulses, loud noise, a 100-sample file or mono; the source
file's SHA-256 is unchanged after restore and export; sample rate, length and channel alignment (cross-correlation lag
0) are kept at 44.1 / 48 / 96 kHz; no engine is generative by default and Continuum never proposes the air rebuild
without permission; the click, crackle, pulse and clip engines change nothing outside their declared events (+-64
samples).

## Held-out result (criteria v1, frozen SHA-256 18db84ea...)

| Module | Status | What failed |
|---|---|---|
| Clipping repair | **validated (held-out)** | nothing: recall 1.0, precision 1.0, +3.9 dB SDR [2.2, 5.7] |
| Noise-floor reduction | **validated (held-out)** | nothing: +3.1 dB SDR where the hiss is exposed (voice); abstains on the dense mix by design |
| Click repair (Impulse Zero) | **restricted** | on clean hi-hats it "repaired" 2 hits it took for clicks (-36 dB change) |
| Crackle repair | **experimental** | finds only 26% of lab crackles; tiny changes on clean voice (-54 dB) |
| Pulse / thump repair | **experimental** | recall 0.49 (gate 0.5); tiny changes on clean voice (-58 dB) |
| Hum Null | **experimental** | on the plucked-string material it takes sustained notes for steady tones: 2 trials end up to 9.3 dB worse, and clean plucks lose energy at -22.6 dB |
| Continuum (full chain) | **restricted** | on a clean mix the crackle and spectral stages still change it at -34.7 dB |

Paired comparison (SDR after vs before repair, held-out): every module improves the damaged audio on average; click,
clip and crackle repair improved all 16 of 16 trials (Wilcoxon p = 0.0005). Hum Null is the only module that made
trials worse (2 of 16).

The development split gave the same picture (declick restricted, crackle and hum experimental, declip and denoise
pass), with two near-threshold flips: dethump restricted on dev (recall 0.51) and experimental on held-out (0.49);
Continuum experimental on dev (SDR CI low 0.36 dB < 0.5, only 4 trials) and restricted on held-out.

## Real song (Fingertips, no clean reference)

`counterwave_cli validate-real mix.wav restored.wav`, from `reports/phase_S/fingertips_real/`:

| | Gentle | Deep | Continuum (with budget) |
|---|---|---|---|
| clicks before -> after | 5 -> 1 | 5 -> 1 | 5 -> 2 |
| crackle before -> after | 65 -> **70** | 65 -> **71** | 65 -> 48 |
| pulses | 2 -> 0 | 2 -> 0 | 2 -> 0 |
| hum lines | 2 -> 2 | 2 -> 2 | 2 -> 0 |
| Musical DNA | 3 fail | 3 fail | 21 / 21 pass |
| correction budget | 5 over | 6 over | 1 over (see note) |
| removed signal re song | -34.1 dB | -31.3 dB | -39.8 dB |

Gentle and Deep leave **more** crackle-like events than they found: their spectral stages create small new
artefacts the crackle detector sees. Continuum lowers four defect counts and keeps the DNA. Note: inside Continuum the
budget excludes the declared hum lines; measured from outside without that exclusion, hum removal in quiet passages
reads as one long repair (488% of the 120 ms limit). That is the hum stage, not a new defect.

None of this proves the song sounds better; only listening can. It shows what changed and that the detectors and the
preservation checks agree.

## Performance

Dev run 16.6 min, held-out about 20 min (two runs in parallel on 4 cores). Mean time per 6 s signal: clip repair
11.6 s (slowest single engine), crackle 2.7 s, hum 0.3 s, Continuum 14.8 s. Peak extra memory per trial at most
108 MB (Continuum).

## What this does not cover

- No perceptual metric (PEAQ, PEMO-Q, ViSQOLAudio, HAAQI): no implementation with a suitable licence is included.
- No human listening test and no commercial tool comparison (no licensed access).
- Lab material is synthetic; the real-song report measures change and consistency, not accuracy.
- Confidence values are heuristics, not calibrated probabilities (spec Section 15 calibration: not done).
- Fixing the failures above is not part of this phase. First candidates: Hum Null on sustained plucked notes, click
  detection on hi-hats, Continuum's spectral stage on clean mixes.
