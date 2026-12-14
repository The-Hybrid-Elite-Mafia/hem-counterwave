# HEM CounterWave validation report (dev set)

Generated from the raw results (`validation_results.json`, `validation_trials.csv`) of this run. Nothing below was typed in by hand.

## Run facts

| | |
|---|---|
| Commit | e420994f88be |
| Build | Release |
| Compiler | GCC 13.3.0 |
| OS | Linux 6.18.44-fc-v1607 x86_64 |
| CPU | Intel(R) Xeon(R) Processor @ 2.30GHz (4 threads, AVX2 enabled at compile time) |
| RAM | 15.7 GB |
| Command | `counterwave_cli validate /tmp/val_dev2 --split dev --criteria validation/criteria_v1.json` |
| Started (UTC) | 2026-12-14T05:21:38Z |
| Run time | 958 s |
| Split / seeds | dev / 1 2 3 4 |
| Criteria | v1, SHA-256 18db84eaf0ee450f... (frozen before this run) |

## Engineering invariants (Section 18)

| Check | Module | Result | Detail |
|---|---|---|---|
| Bypassed engine returns the input bit for bit | declip | pass | identical |
| Bypassed engine returns the input bit for bit | declick | pass | identical |
| Bypassed engine returns the input bit for bit | decrackle | pass | identical |
| Bypassed engine returns the input bit for bit | dethump | pass | identical |
| Bypassed engine returns the input bit for bit | hum | pass | identical |
| Bypassed engine returns the input bit for bit | denoise | pass | identical |
| Bypassed engine returns the input bit for bit | defizz | pass | identical |
| Bypassed engine returns the input bit for bit | warble | pass | identical |
| Bypassed engine returns the input bit for bit | stereo | pass | identical |
| Bypassed engine returns the input bit for bit | air | pass | identical |
| WAV pass-through is bit-identical (pcm16) | all | pass | identical |
| WAV pass-through is bit-identical (pcm24) | all | pass | identical |
| WAV pass-through is bit-identical (pcm32) | all | pass | identical |
| WAV pass-through is bit-identical (float32) | all | pass | identical |
| WAV pass-through is bit-identical (float64) | all | pass | identical |
| No non-finite output samples on hostile inputs | declip | pass | all finite |
| No non-finite output samples on hostile inputs | declick | pass | all finite |
| No non-finite output samples on hostile inputs | decrackle | pass | all finite |
| No non-finite output samples on hostile inputs | dethump | pass | all finite |
| No non-finite output samples on hostile inputs | hum | pass | all finite |
| No non-finite output samples on hostile inputs | denoise | pass | all finite |
| No non-finite output samples on hostile inputs | defizz | pass | all finite |
| No non-finite output samples on hostile inputs | warble | pass | all finite |
| No non-finite output samples on hostile inputs | stereo | pass | all finite |
| No non-finite output samples on hostile inputs | air | pass | all finite |
| The source file is never modified | all | pass | SHA-256 unchanged after read, restore and export |
| Sample rate, length and channel alignment preserved at 44.1 kHz | declip | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | declick | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | decrackle | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | dethump | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | hum | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | denoise | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | defizz | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | warble | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | stereo | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 44.1 kHz | air | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | declip | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | declick | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | decrackle | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | dethump | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | hum | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | denoise | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | defizz | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | warble | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | stereo | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 48.0 kHz | air | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | declip | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | declick | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | decrackle | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | dethump | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | hum | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | denoise | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | defizz | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | warble | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | stereo | pass | same rate, length, lag 0 |
| Sample rate, length and channel alignment preserved at 96.0 kHz | air | pass | same rate, length, lag 0 |
| Generative reconstruction never runs without explicit permission | all | pass | no engine generative by default; the synthesised air band is found but not proposed without permission |
| Changes only inside the declared repair regions | declick | pass | 59 samples changed, 0 of them outside the declared events (+-64 samples) |
| Changes only inside the declared repair regions | decrackle | pass | 40 samples changed, 0 of them outside the declared events (+-64 samples) |
| Changes only inside the declared repair regions | dethump | pass | 57 samples changed, 0 of them outside the declared events (+-64 samples) |
| Changes only inside the declared repair regions | declip | pass | 11 samples changed, 0 of them outside the declared events (+-64 samples) |

61 of 61 invariant checks pass.

## Module verdicts

| Module | Status | Why |
|---|---|---|
| declick | **restricted** | repairs accurately but fails a musical-preservation or speed gate: use only with review |
| decrackle | **experimental** | fails accuracy or detection gates |
| dethump | **restricted** | repairs accurately but fails a musical-preservation or speed gate: use only with review |
| declip | **passes development gates (held-out not run)** | all gates pass |
| hum | **experimental** | fails accuracy or detection gates |
| denoise | **passes development gates (held-out not run)** | all gates pass |
| continuum | **experimental** | fails accuracy or detection gates |

### declick

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 2.3 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | 1.05 | >= -1 | 16 | pass |
| recall (mean) | detection | 0.602 | >= 0.5 | 16 | pass |
| precision (mean) | detection | 0.832 | >= 0.8 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -33.6 | <= -60 | 16 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.287 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.172 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.0304 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.00175 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 237 | <= 1.2e+04 | 16 | pass |

### decrackle

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 1.31 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | 0.0471 | >= -1 | 16 | pass |
| recall (mean) | detection | 0.261 | >= 0.5 | 16 | **FAIL** |
| precision (mean) | detection | 0.796 | >= 0.8 | 16 | **FAIL** |
| clean:outside_db (worst_max) | preservation | -55.3 | <= -60 | 16 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.206 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.0685 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.351 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.0129 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 2.44e+03 | <= 1.2e+04 | 16 | pass |

### dethump

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 1.92 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | 0 | >= -1 | 16 | pass |
| recall (mean) | detection | 0.512 | >= 0.5 | 16 | pass |
| precision (mean) | detection | 0.93 | >= 0.8 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -58 | <= -60 | 16 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.34 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.448 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.0475 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.00243 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 210 | <= 1.2e+04 | 16 | pass |

### declip

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 2.17 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | 0.464 | >= -1 | 16 | pass |
| recall (mean) | detection | 1 | >= 0.9 | 16 | pass |
| precision (mean) | detection | 1 | >= 0.9 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -400 | <= -60 | 16 | pass |
| pitch_p95_cents (worst_max) | preservation | 0.259 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.136 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.337 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.00468 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 1.13e+04 | <= 1.2e+04 | 16 | pass |

### hum

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 9.31 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | -10.2 | >= -1 | 16 | **FAIL** |
| recall (mean) | detection | 0.729 | >= 0.66 | 16 | pass |
| precision (mean) | detection | 0.925 | >= 0.8 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -21.6 | <= -60 | 16 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.423 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.644 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.00985 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.000977 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 333 | <= 1.2e+04 | 16 | pass |

### denoise

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 0.768 | >= 0.5 | 8 | pass |
| sdr_gain (worst_min) | accuracy | 0 | >= -1 | 8 | pass |
| recall (mean) | detection | 0.5 | >= 0.5 | 8 | pass |
| precision (mean) | detection | 1 | >= 0.8 | 8 | pass |
| clean:outside_db (worst_max) | preservation | -60.4 | <= -60 | 8 | pass |
| pitch_p95_cents (worst_max) | preservation | 0.315 | <= 5 | 8 | pass |
| harmonic_dev_db (mean) | preservation | 0.0804 | <= 1 | 8 | pass |
| formant_dev_db (mean) | preservation | 0.556 | <= 1 | 8 | pass |
| onset_missed (mean) | preservation | 0.0125 | <= 0.05 | 8 | pass |
| wall_ms (mean) | performance | 706 | <= 1.2e+04 | 8 | pass |

### continuum

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 0.356 | >= 0.5 | 4 | **FAIL** |
| sdr_gain (worst_min) | accuracy | 0.282 | >= -1 | 4 | pass |
| recall (mean) | detection | 0.607 | >= 0.5 | 4 | pass |
| precision (mean) | detection | 0.929 | >= 0.8 | 4 | pass |
| clean:outside_db (worst_max) | preservation | -40.6 | <= -60 | 2 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.718 | <= 5 | 4 | pass |
| harmonic_dev_db (mean) | preservation | 0.277 | <= 1 | 4 | pass |
| formant_dev_db (mean) | preservation | 0.51 | <= 1 | 4 | pass |
| onset_missed (mean) | preservation | 0.00568 | <= 0.05 | 4 | pass |
| wall_ms (mean) | performance | 1.52e+04 | <= 3e+04 | 4 | pass |

## Paired comparison: SDR after vs before repair (defect trials)

| Module | n | improved / worse | mean gain dB [95% CI] | Wilcoxon p | sign test p |
|---|---|---|---|---|---|
| continuum | 4 | 4 / 0 | 0.77 [0.36, 1.41] | 0.1 | 0.125 |
| declick | 16 | 16 / 0 | 3.04 [2.30, 3.84] | 0.000482 | 3.05e-05 |
| declip | 16 | 16 / 0 | 3.86 [2.17, 5.70] | 0.000482 | 3.05e-05 |
| decrackle | 16 | 16 / 0 | 2.58 [1.31, 3.88] | 0.000482 | 3.05e-05 |
| denoise | 8 | 4 / 0 | 3.05 [0.77, 5.33] | 0.1 | 0.125 |
| dethump | 16 | 14 / 0 | 2.87 [1.92, 3.87] | 0.0011 | 0.000122 |
| hum | 16 | 13 / 3 | 16.82 [9.31, 24.71] | 0.00348 | 0.0213 |

## Per-module summaries

Mean / median / worst over trials. "clean" rows: adversarial clean input with no defect, so any change is a false-positive repair.

### declick

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 3.04 | 2.65 | 1.05 | n/a | n/a |
| region_sdr_gain | 3.07 | 2.72 | 1.05 | n/a | n/a |
| precision | 0.832 | 1 | 0.297 | 0.688 | 0 |
| recall | 0.602 | 0.562 | 0.333 | n/a | n/a |
| f1 | 0.646 | 0.648 | 0.432 | n/a | n/a |
| outside_db | -246 | -400 | -33.6 | -290 | -33.6 |
| lsd_after | 0.381 | 0.319 | 0.8 | 0.00261 | 0.0308 |
| harmonic_dev_db | 0.172 | 0.128 | 0.39 | 0.000119 | 0.00135 |
| pitch_p95_cents | 0.0673 | 0.0191 | 0.287 | 0 | 0 |
| formant_dev_db | 0.0304 | 0.0325 | 0.081 | 6.79e-05 | 0.000715 |
| onset_missed | 0.00175 | 0 | 0.0156 | 0 | 0 |
| stereo_dev | 0.128 | 0.00688 | 0.655 | 9.26e-06 | 0.000147 |
| loudness_dev_lu | 0.00884 | 0.00737 | 0.0222 | -5.76e-05 | 0 |
| true_peak_dev_db | 0.992 | 0.53 | 4.47 | 0 | 0 |
| correction_db | -27.8 | -28.2 | -22.8 | -290 | -33.6 |
| wall_ms | 237 | 235 | 260 | 231 | 254 |
| peak_mb | 4.7 | 4.69 | 4.7 | 4.68 | 4.69 |

### decrackle

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 2.58 | 1.64 | 0.0471 | n/a | n/a |
| region_sdr_gain | 2.6 | 1.54 | 0.0495 | n/a | n/a |
| precision | 0.796 | 0.9 | 0.45 | 0.5 | 0 |
| recall | 0.261 | 0.206 | 0.00348 | n/a | n/a |
| f1 | 0.289 | 0.283 | 0.00692 | n/a | n/a |
| outside_db | -229 | -238 | -51 | -230 | -55.3 |
| lsd_after | 6.66 | 4.89 | 16.5 | 0.13 | 0.619 |
| harmonic_dev_db | 0.0685 | 0.0189 | 0.543 | 0.00173 | 0.00515 |
| pitch_p95_cents | 0.0727 | 0.0395 | 0.206 | 0.0051 | 0.0235 |
| formant_dev_db | 0.351 | 0.484 | 0.569 | 0.00573 | 0.0193 |
| onset_missed | 0.0129 | 0.00641 | 0.0513 | 0 | 0 |
| stereo_dev | 0.00807 | 0.00463 | 0.0259 | 1.79e-05 | 8.48e-05 |
| loudness_dev_lu | 0.00196 | 0.00207 | 0.0059 | -8.54e-05 | 0 |
| true_peak_dev_db | 0.0107 | 0 | 0.171 | 0 | 0 |
| correction_db | -41.4 | -39.4 | -34.3 | -230 | -55.3 |
| wall_ms | 2.44e+03 | 2.48e+03 | 2.7e+03 | 2.46e+03 | 2.55e+03 |
| peak_mb | 7.02 | 6.96 | 7.23 | 5.81 | 6.99 |

### dethump

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 2.87 | 2.82 | 0 | n/a | n/a |
| region_sdr_gain | 2.88 | 2.83 | 0 | n/a | n/a |
| precision | 0.93 | 1 | 0.667 | 0.75 | 0 |
| recall | 0.512 | 0.613 | 0 | n/a | n/a |
| f1 | 0.587 | 0.738 | 0 | n/a | n/a |
| outside_db | -315 | -400 | -58 | -315 | -58 |
| lsd_after | 0.612 | 0.56 | 1.14 | 0.0507 | 0.235 |
| harmonic_dev_db | 0.448 | 0.409 | 1.36 | 0.000377 | 0.0017 |
| pitch_p95_cents | 0.148 | 0.0898 | 0.34 | 0 | 0 |
| formant_dev_db | 0.0475 | 0.0427 | 0.126 | 0.0022 | 0.0101 |
| onset_missed | 0.00243 | 0 | 0.0132 | 0 | 0 |
| stereo_dev | 0.214 | 0.0589 | 0.725 | 2.86e-05 | 0.000128 |
| loudness_dev_lu | 0.0184 | 0.0161 | 0.0418 | -9.64e-07 | 3.1e-06 |
| true_peak_dev_db | 1.32 | 0.984 | 4.27 | 0 | 0 |
| correction_db | -68.9 | -22 | -14.8 | -315 | -58 |
| wall_ms | 210 | 203 | 331 | 113 | 204 |
| peak_mb | 4.83 | 4.81 | 5.1 | 4.68 | 4.69 |

### declip

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 3.86 | 2.24 | 0.464 | n/a | n/a |
| region_sdr_gain | 3.74 | 2.11 | 0.569 | n/a | n/a |
| precision | 1 | 1 | 1 | 1 | 1 |
| recall | 1 | 1 | 1 | n/a | n/a |
| f1 | 1 | 1 | 1 | n/a | n/a |
| outside_db | -400 | -400 | -400 | -400 | -400 |
| lsd_after | 1.88 | 0.674 | 6.33 | 1.39e-15 | 2.56e-15 |
| harmonic_dev_db | 0.136 | 0.0704 | 0.323 | 0 | 0 |
| pitch_p95_cents | 0.101 | 0.0844 | 0.259 | 0 | 0 |
| formant_dev_db | 0.337 | 0.0479 | 0.976 | 0 | 0 |
| onset_missed | 0.00468 | 0 | 0.0222 | 0 | 0 |
| stereo_dev | 0.0103 | 0.00566 | 0.0247 | 0 | 0 |
| loudness_dev_lu | 0.0139 | -0.00395 | 0.0994 | 0 | 0 |
| true_peak_dev_db | -1.07 | -0.831 | -0.438 | 0 | 0 |
| correction_db | -28.5 | -28.7 | -14.7 | -400 | -400 |
| wall_ms | 1.13e+04 | 1.2e+04 | 1.8e+04 | 7.42 | 8.6 |
| peak_mb | 11.8 | 11.9 | 12 | 4.95 | 4.95 |

### hum

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 16.8 | 18.4 | -10.2 | n/a | n/a |
| precision | 0.925 | 1 | 0.5 | 0.812 | 0 |
| recall | 0.729 | 0.833 | 0.333 | n/a | n/a |
| f1 | 0.781 | 0.9 | 0.4 | n/a | n/a |
| outside_db | n/a | n/a | n/a | -330 | -21.6 |
| lsd_after | 0.377 | 0.473 | 0.561 | 0.0445 | 0.356 |
| harmonic_dev_db | 0.644 | 0.183 | 3.64 | 0.175 | 1.57 |
| pitch_p95_cents | 0.0603 | 0.0158 | 0.423 | 0.0517 | 0.431 |
| formant_dev_db | 0.00985 | 0.00103 | 0.0614 | 0.009 | 0.0615 |
| onset_missed | 0.000977 | 0 | 0.0156 | 0.000977 | 0.0156 |
| stereo_dev | 0.000803 | 0.000401 | 0.00515 | 0.000375 | 0.00482 |
| loudness_dev_lu | -0.002 | -4.37e-07 | 0.000467 | -0.00217 | 0 |
| true_peak_dev_db | -0.00548 | -0.000148 | 0.0242 | -0.00258 | 0.00393 |
| correction_db | -30.9 | -31.7 | -21.3 | -330 | -21.6 |
| wall_ms | 333 | 419 | 471 | 103 | 150 |
| peak_mb | 19.3 | 19 | 23.4 | 7.55 | 21.2 |

### denoise

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 3.05 | 3.02 | 0 | n/a | n/a |
| precision | 1 | 1 | 1 | 0.5 | 0 |
| recall | 0.5 | 0.5 | 0 | n/a | n/a |
| outside_db | n/a | n/a | n/a | -230 | -60.4 |
| lsd_after | 8.44 | 8.5 | 14.5 | 3.95 | 7.93 |
| harmonic_dev_db | 0.0804 | 0.0736 | 0.119 | 0.000263 | 0.000948 |
| pitch_p95_cents | 0.189 | 0.18 | 0.315 | 0.000692 | 0.00142 |
| formant_dev_db | 0.556 | 0.54 | 1.1 | 0.534 | 1.13 |
| onset_missed | 0.0125 | 0.0124 | 0.0256 | 0 | 0 |
| stereo_dev | 0.0126 | 0.0127 | 0.0175 | 0.000212 | 0.000452 |
| loudness_dev_lu | 0.00214 | 0.0022 | 0.00859 | -2.29e-05 | 0 |
| true_peak_dev_db | 0.0258 | 0.0451 | 0.139 | -0.000387 | 0.00143 |
| correction_db | -217 | -217 | -33.1 | -230 | -60.4 |
| wall_ms | 706 | 694 | 1.15e+03 | 723 | 1.18e+03 |
| peak_mb | 11.3 | 11.3 | 15.2 | 11.3 | 15.2 |

### continuum

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 0.767 | 0.538 | 0.282 | n/a | n/a |
| region_sdr_gain | 1.17 | 0.861 | 0.422 | n/a | n/a |
| precision | 0.929 | 1 | 0.714 | 1 | 1 |
| recall | 0.607 | 0.568 | 0.417 | n/a | n/a |
| f1 | 0.711 | 0.661 | 0.588 | n/a | n/a |
| outside_db | n/a | n/a | n/a | -41.2 | -40.6 |
| lsd_after | 11.5 | 11.5 | 20.7 | 0.122 | 0.155 |
| harmonic_dev_db | 0.277 | 0.178 | 0.64 | 0.000932 | 0.0011 |
| pitch_p95_cents | 0.345 | 0.279 | 0.718 | 0.4 | 0.515 |
| formant_dev_db | 0.51 | 0.489 | 0.992 | 0.0201 | 0.0234 |
| onset_missed | 0.00568 | 0.00564 | 0.00617 | 0 | 0 |
| stereo_dev | 0.0789 | 0.0717 | 0.163 | 0.00104 | 0.00105 |
| loudness_dev_lu | 0.0162 | 0.018 | 0.0258 | -0.0126 | -0.0113 |
| true_peak_dev_db | 3.71 | 4.18 | 5.62 | 0.0226 | 0.0394 |
| correction_db | -36 | -35.5 | -28.3 | -41.2 | -40.6 |
| wall_ms | 1.52e+04 | 1.48e+04 | 1.74e+04 | 1.36e+04 | 1.59e+04 |
| peak_mb | 93.7 | 91.7 | 108 | 100 | 100 |

## What this does not cover

- No perceptual metric (PEAQ, PEMO-Q, ViSQOLAudio, HAAQI) is run: no implementation with a suitable licence is included yet.
- No human listening test has taken place.
- No commercial tool comparison (iZotope RX, CEDAR) has been run: no licensed access.
- Lab material is synthetic; real Suno songs have no clean reference and are reported separately (measured change, detector findings, Musical DNA, budget).
- Engine confidence values are heuristics, not calibrated probabilities.
