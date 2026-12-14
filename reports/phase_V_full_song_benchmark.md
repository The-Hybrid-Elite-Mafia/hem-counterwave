# Phase V: full-song benchmark

Shipped in 1.0.0. Spec Section 34 (benchmark run facts), Section 38 (no fabricated numbers).

## What was built

* `core/benchmark/Benchmark.*`: builds 3-minute **lab songs with a known clean original** (mix material plus clicks
  1.5/s, a 50 Hz hum family at -35 dB, white hiss at -38 dB and haze at -30 dB in the middle third) and a **clean
  lab song** (any change is a false repair), then runs **Gentle Clean, Deep Clean and HEM Continuum** on them and on
  real songs. Measures SDR before / after, click-region SDR, false change on the clean song, the phase S real-song
  metrics (detector events before / after, removed energy, loudness and true-peak change, spectral distance, Musical
  DNA, correction budget), time, real-time factor and peak heap. Writes raw CSV + JSON and a generated Markdown report.
* `counterwave_cli bench <out> [--quick] [--song x.wav ...] [--seconds] [--seeds] [--methods] [--no-lab] [--no-clean-lab]`,
  `tools/BENCHMARK.bat` (drag songs onto it), `tools/run_benchmarks.sh`.
* Tests: `tests/integration/test_benchmark.cpp` (quick configuration end to end; 2 cases).

## The full run (this sandbox)

Four processes ran in parallel (lab seed 201, lab seed 202, Fingertips, "We have just begun"), so the times below
are slower than one run alone (4 CPU threads shared). The binary was built from the phase V working tree on top of
commit 44fe667 (the "Commit" line in the generated reports). Raw files: `reports/phase_V/{s201,s202,ft,wh}/`.

### Lab songs (known clean original, 180 s each)

| Song | Method | SDR before → after | Gain | Click SDR before → after | DNA | Budget | Time |
|---|---|---|---|---|---|---|---|
| damaged 201 | Gentle | 24.9 → 25.7 dB | **+0.86 dB** | -7.7 → -6.2 dB | pass | pass | 47 s |
| damaged 201 | Deep | 24.9 → 24.5 dB | -0.41 dB | -7.7 → -6.1 dB | pass | pass | 44 s |
| damaged 201 | Continuum | 24.9 → 21.9 dB | **-3.00 dB** | -7.7 → -5.5 dB | pass | over | 963 s |
| damaged 202 | Gentle | 24.8 → 25.7 dB | **+0.94 dB** | -8.7 → -7.2 dB | pass | pass | 48 s |
| damaged 202 | Deep | 24.8 → 24.9 dB | +0.12 dB | -8.7 → -7.1 dB | pass | pass | 45 s |
| damaged 202 | Continuum | 24.8 → 20.1 dB | **-4.69 dB** | -8.7 → -6.5 dB | pass | over | 928 s |

| Clean song | Gentle | Deep | Continuum |
|---|---|---|---|
| change made (false repair), seed 201 | -36.8 dB | -29.2 dB | **-24.0 dB** |
| seed 202 | -39.5 dB | -31.4 dB | **-21.2 dB** |

### Real songs (no clean original)

| Song | Method | Detector events before → after | Removed | Loudness / true-peak change | DNA | Time |
|---|---|---|---|---|---|---|
| Fingertips (232.8 s) | Gentle | 78 → 77 | -34.1 dB | -0.01 LU / 0.00 dB | FAIL 18/21 | 62 s |
| | Deep | 78 → 78 | -31.3 dB | -0.02 LU / 0.00 dB | FAIL 18/21 | 68 s |
| | Continuum | 78 → **54** | -39.8 dB | 0.00 LU / +0.01 dB | pass 21/21 | 962 s |
| We have just begun (263.3 s) | Gentle | 197 → 192 | -36.4 dB | -0.02 LU / 0.00 dB | pass 20/20 | 69 s |
| | Deep | 197 → 184 | -29.8 dB | -0.06 LU / 0.00 dB | FAIL 19/20 | 67 s |
| | Continuum | 197 → **131** | -38.7 dB | -0.02 LU / +0.22 dB | pass 20/20 | 1021 s |

Peak heap: Gentle / Deep 2.3-3.4 GB, Continuum 3.3-4.6 GB.

## What this shows (plain English)

* **On real songs Continuum does what it is for**: it removes the most detected defects (78 → 54, 197 → 131) while
  keeping the Musical DNA intact, and Gentle / Deep barely move the detector counts.
* **On the full-length lab songs Continuum makes the measured result worse, not better** (-3.0 and -4.7 dB SDR), and
  on the clean lab song it changes the most (-21 to -24 dB): it proposes crackle, hum, spectral and warble repairs on
  clean material. The 8-second quick run (+1.7 dB) did not show this; the full 3-minute run does. This matches the
  phase S validation status ("Continuum: restricted — changes a clean mix"). Continuum stays an explicit choice
  (ANALYZE → approve → RESTORE), never automatic.
* **Gentle Clean is the only method that improved the lab songs on both seeds** (+0.9 dB) and changed the clean song
  least. Deep trades accuracy for strength.
* The correction budget flags every Continuum run as "over"; on Fingertips it stopped the warble stage.
* Speed: Gentle / Deep run about 4× faster than real time here; Continuum about 0.2× (15-17 minutes for a 4-minute
  song with three other jobs sharing the CPU).

Presets and Continuum settings were **not** changed (presets stay as they are until Steven allows tuning). The first
things to tune, from these numbers: Continuum's crackle / hum / warble proposals on clean material, and its speed.

## [MODIFIED FILES] / [WHAT CHANGED & WHY]

* `apps/cli/main.cpp`: new `bench` command (existing commands unchanged).
* `CMakeLists.txt`: `core/benchmark/Benchmark.cpp`, benchmark test.
* `.github/workflows/build.yml`: ships `BENCHMARK.bat`.
