# HEM CounterWave validation report (held-out set)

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
| Command | `counterwave_cli validate /tmp/val_heldout --split held-out --criteria validation/criteria_v1.json` |
| Started (UTC) | 2026-12-14T05:21:38Z |
| Run time | 945 s |
| Split / seeds | held-out / 101 102 103 104 |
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
| dethump | **experimental** | fails accuracy or detection gates |
| declip | **validated (held-out)** | all gates pass |
| hum | **experimental** | fails accuracy or detection gates |
| denoise | **validated (held-out)** | all gates pass |
| continuum | **restricted** | repairs accurately but fails a musical-preservation or speed gate: use only with review |

### declick

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 3.64 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | 1.27 | >= -1 | 16 | pass |
| recall (mean) | detection | 0.745 | >= 0.5 | 16 | pass |
| precision (mean) | detection | 0.837 | >= 0.8 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -36.4 | <= -60 | 16 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.232 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.161 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.0211 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.0049 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 232 | <= 1.2e+04 | 16 | pass |

### decrackle

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 1.31 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | 0.028 | >= -1 | 16 | pass |
| recall (mean) | detection | 0.261 | >= 0.5 | 16 | **FAIL** |
| precision (mean) | detection | 0.806 | >= 0.8 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -54.2 | <= -60 | 16 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.168 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.0327 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.35 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.00645 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 2.43e+03 | <= 1.2e+04 | 16 | pass |

### dethump

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 1.81 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | 0 | >= -1 | 16 | pass |
| recall (mean) | detection | 0.49 | >= 0.5 | 16 | **FAIL** |
| precision (mean) | detection | 0.926 | >= 0.8 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -58.2 | <= -60 | 16 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.448 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.421 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.0448 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.000411 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 213 | <= 1.2e+04 | 16 | pass |

### declip

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 2.21 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | 0.626 | >= -1 | 16 | pass |
| recall (mean) | detection | 1 | >= 0.9 | 16 | pass |
| precision (mean) | detection | 1 | >= 0.9 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -400 | <= -60 | 16 | pass |
| pitch_p95_cents (worst_max) | preservation | 0.234 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.137 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.339 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.00162 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 1.11e+04 | <= 1.2e+04 | 16 | pass |

### hum

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 7.75 | >= 0.5 | 16 | pass |
| sdr_gain (worst_min) | accuracy | -9.3 | >= -1 | 16 | **FAIL** |
| recall (mean) | detection | 0.729 | >= 0.66 | 16 | pass |
| precision (mean) | detection | 0.931 | >= 0.8 | 16 | pass |
| clean:outside_db (worst_max) | preservation | -22.6 | <= -60 | 16 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.302 | <= 5 | 12 | pass |
| harmonic_dev_db (mean) | preservation | 0.456 | <= 1 | 12 | pass |
| formant_dev_db (mean) | preservation | 0.0108 | <= 1 | 12 | pass |
| onset_missed (mean) | preservation | 0.0037 | <= 0.05 | 16 | pass |
| wall_ms (mean) | performance | 321 | <= 1.2e+04 | 16 | pass |

### denoise

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 0.769 | >= 0.5 | 8 | pass |
| sdr_gain (worst_min) | accuracy | 0 | >= -1 | 8 | pass |
| recall (mean) | detection | 0.5 | >= 0.5 | 8 | pass |
| precision (mean) | detection | 1 | >= 0.8 | 8 | pass |
| clean:outside_db (worst_max) | preservation | -60.3 | <= -60 | 8 | pass |
| pitch_p95_cents (worst_max) | preservation | 0.324 | <= 5 | 8 | pass |
| harmonic_dev_db (mean) | preservation | 0.0714 | <= 1 | 8 | pass |
| formant_dev_db (mean) | preservation | 0.538 | <= 1 | 8 | pass |
| onset_missed (mean) | preservation | 0.0104 | <= 0.05 | 8 | pass |
| wall_ms (mean) | performance | 723 | <= 1.2e+04 | 8 | pass |

### continuum

| Gate | Kind | Value | Needs | n | Result |
|---|---|---|---|---|---|
| sdr_gain (ci_low) | accuracy | 0.562 | >= 0.5 | 4 | pass |
| sdr_gain (worst_min) | accuracy | 0.55 | >= -1 | 4 | pass |
| recall (mean) | detection | 0.602 | >= 0.5 | 4 | pass |
| precision (mean) | detection | 1 | >= 0.8 | 4 | pass |
| clean:outside_db (worst_max) | preservation | -34.7 | <= -60 | 2 | **FAIL** |
| pitch_p95_cents (worst_max) | preservation | 0.857 | <= 5 | 4 | pass |
| harmonic_dev_db (mean) | preservation | 0.138 | <= 1 | 4 | pass |
| formant_dev_db (mean) | preservation | 0.497 | <= 1 | 4 | pass |
| onset_missed (mean) | preservation | 0.00863 | <= 0.05 | 4 | pass |
| wall_ms (mean) | performance | 1.39e+04 | <= 3e+04 | 4 | pass |

## Paired comparison: SDR after vs before repair (defect trials)

| Module | n | improved / worse | mean gain dB [95% CI] | Wilcoxon p | sign test p |
|---|---|---|---|---|---|
| continuum | 4 | 4 / 0 | 1.01 [0.56, 1.45] | 0.1 | 0.125 |
| declick | 16 | 16 / 0 | 4.84 [3.64, 6.08] | 0.000482 | 3.05e-05 |
| declip | 16 | 16 / 0 | 3.91 [2.21, 5.70] | 0.000482 | 3.05e-05 |
| decrackle | 16 | 16 / 0 | 2.55 [1.31, 3.84] | 0.000482 | 3.05e-05 |
| denoise | 8 | 4 / 0 | 3.07 [0.77, 5.37] | 0.1 | 0.125 |
| dethump | 16 | 13 / 0 | 2.87 [1.81, 4.08] | 0.00166 | 0.000244 |
| hum | 16 | 14 / 2 | 14.86 [7.75, 21.69] | 0.00411 | 0.00418 |

## Per-module summaries

Mean / median / worst over trials. "clean" rows: adversarial clean input with no defect, so any change is a false-positive repair.

### declick

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 4.84 | 4.27 | 1.27 | n/a | n/a |
| region_sdr_gain | 4.92 | 4.27 | 1.27 | n/a | n/a |
| precision | 0.837 | 1 | 0.324 | 0.75 | 0 |
| recall | 0.745 | 0.745 | 0.5 | n/a | n/a |
| f1 | 0.743 | 0.805 | 0.484 | n/a | n/a |
| outside_db | -269 | -400 | -36.4 | -313 | -36.4 |
| lsd_after | 0.336 | 0.248 | 0.688 | 0.00229 | 0.0298 |
| harmonic_dev_db | 0.161 | 0.0601 | 1.08 | 0.000104 | 0.00123 |
| pitch_p95_cents | 0.0425 | 0.00851 | 0.232 | 0 | 0 |
| formant_dev_db | 0.0211 | 0.0214 | 0.0419 | 5.75e-05 | 0.000541 |
| onset_missed | 0.0049 | 0 | 0.0392 | 0 | 0 |
| stereo_dev | 0.0748 | 0.00304 | 0.486 | 9.55e-06 | 0.000152 |
| loudness_dev_lu | 0.00529 | 0.00314 | 0.0168 | -4.21e-05 | 0 |
| true_peak_dev_db | 0.858 | 0 | 3.84 | 0 | 0 |
| correction_db | -27.1 | -27.5 | -21.9 | -313 | -36.4 |
| wall_ms | 232 | 232 | 245 | 234 | 264 |
| peak_mb | 4.7 | 4.7 | 4.71 | 4.68 | 4.69 |

### decrackle

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 2.55 | 1.61 | 0.028 | n/a | n/a |
| region_sdr_gain | 2.6 | 1.16 | 0.0306 | n/a | n/a |
| precision | 0.806 | 0.962 | 0.444 | 0.5 | 0 |
| recall | 0.261 | 0.201 | 0.00347 | n/a | n/a |
| f1 | 0.289 | 0.268 | 0.00688 | n/a | n/a |
| outside_db | -230 | -239 | -50.7 | -231 | -54.2 |
| lsd_after | 6.53 | 4.68 | 17.1 | 0.153 | 0.773 |
| harmonic_dev_db | 0.0327 | 0.0205 | 0.16 | 0.00168 | 0.0047 |
| pitch_p95_cents | 0.069 | 0.033 | 0.168 | 0.00512 | 0.0188 |
| formant_dev_db | 0.35 | 0.485 | 0.582 | 0.00667 | 0.0236 |
| onset_missed | 0.00645 | 0 | 0.019 | 0 | 0 |
| stereo_dev | 0.00829 | 0.00455 | 0.0264 | 2.47e-05 | 0.00013 |
| loudness_dev_lu | 0.00197 | 0.00202 | 0.00606 | -0.000119 | 0 |
| true_peak_dev_db | 0.00234 | 0 | 0.0375 | 0 | 0 |
| correction_db | -41.5 | -40.1 | -33.5 | -231 | -54.2 |
| wall_ms | 2.43e+03 | 2.44e+03 | 2.54e+03 | 2.46e+03 | 2.55e+03 |
| peak_mb | 7.02 | 6.96 | 7.22 | 5.81 | 6.99 |

### dethump

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 2.87 | 2.67 | 0 | n/a | n/a |
| region_sdr_gain | 2.89 | 2.67 | 0 | n/a | n/a |
| precision | 0.926 | 1 | 0.656 | 0.75 | 0 |
| recall | 0.49 | 0.6 | 0 | n/a | n/a |
| f1 | 0.562 | 0.685 | 0 | n/a | n/a |
| outside_db | -294 | -400 | -58.2 | -315 | -58.2 |
| lsd_after | 0.612 | 0.562 | 1.12 | 0.0518 | 0.244 |
| harmonic_dev_db | 0.421 | 0.247 | 1.03 | 0.000371 | 0.00177 |
| pitch_p95_cents | 0.148 | 0.0721 | 0.448 | 0 | 0 |
| formant_dev_db | 0.0448 | 0.0349 | 0.108 | 0.00226 | 0.0112 |
| onset_missed | 0.000411 | 0 | 0.00658 | 0 | 0 |
| stereo_dev | 0.213 | 0.0637 | 0.723 | 2.83e-05 | 0.000131 |
| loudness_dev_lu | 0.0165 | 0.013 | 0.0375 | -7.25e-07 | 6.1e-06 |
| true_peak_dev_db | 0.733 | 0.245 | 2.7 | 0 | 0 |
| correction_db | -93.1 | -22.6 | -14.5 | -315 | -58.2 |
| wall_ms | 213 | 222 | 336 | 114 | 212 |
| peak_mb | 4.86 | 4.83 | 5.15 | 4.68 | 4.69 |

### declip

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 3.91 | 2.14 | 0.626 | n/a | n/a |
| region_sdr_gain | 3.74 | 1.92 | 0.363 | n/a | n/a |
| precision | 1 | 1 | 1 | 1 | 1 |
| recall | 1 | 1 | 1 | n/a | n/a |
| f1 | 1 | 1 | 1 | n/a | n/a |
| outside_db | -400 | -400 | -400 | -400 | -400 |
| lsd_after | 1.89 | 0.495 | 6.34 | 1.39e-15 | 2.54e-15 |
| harmonic_dev_db | 0.137 | 0.083 | 0.322 | 0 | 0 |
| pitch_p95_cents | 0.093 | 0.0832 | 0.234 | 0 | 0 |
| formant_dev_db | 0.339 | 0.0685 | 0.975 | 0 | 0 |
| onset_missed | 0.00162 | 0 | 0.02 | 0 | 0 |
| stereo_dev | 0.0123 | 0.00646 | 0.0253 | 0 | 0 |
| loudness_dev_lu | 0.0162 | -0.00664 | 0.0999 | 0 | 0 |
| true_peak_dev_db | -1.11 | -1.01 | 0.0727 | 0 | 0 |
| correction_db | -28.7 | -31.2 | -14.7 | -400 | -400 |
| wall_ms | 1.11e+04 | 1.05e+04 | 1.92e+04 | 7.19 | 8.64 |
| peak_mb | 11.8 | 11.7 | 12 | 4.95 | 4.95 |

### hum

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 14.9 | 10.3 | -9.3 | n/a | n/a |
| precision | 0.931 | 1 | 0.4 | 0.875 | 0 |
| recall | 0.729 | 0.833 | 0.333 | n/a | n/a |
| f1 | 0.791 | 0.9 | 0.364 | n/a | n/a |
| outside_db | n/a | n/a | n/a | -353 | -22.6 |
| lsd_after | 0.35 | 0.41 | 0.489 | 0.0419 | 0.374 |
| harmonic_dev_db | 0.456 | 0.128 | 3.98 | 0.329 | 3.94 |
| pitch_p95_cents | 0.0388 | 0.0147 | 0.302 | 0.0297 | 0.297 |
| formant_dev_db | 0.0108 | 0.000703 | 0.0952 | 0.00986 | 0.0952 |
| onset_missed | 0.0037 | 0 | 0.0392 | 0.0037 | 0.0392 |
| stereo_dev | 0.0272 | 0.000304 | 0.214 | 0.00184 | 0.0274 |
| loudness_dev_lu | -0.00212 | 3.12e-05 | 0.000532 | -0.0023 | 0 |
| true_peak_dev_db | 3.99e-05 | -2.22e-05 | 0.0465 | 0.00215 | 0.0344 |
| correction_db | -31.1 | -31.9 | -22.2 | -353 | -22.6 |
| wall_ms | 321 | 342 | 471 | 102 | 153 |
| peak_mb | 19 | 19 | 21.2 | 6.5 | 21.2 |

### denoise

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 3.07 | 3.05 | 0 | n/a | n/a |
| precision | 1 | 1 | 1 | 0.5 | 0 |
| recall | 0.5 | 0.5 | 0 | n/a | n/a |
| outside_db | n/a | n/a | n/a | -230 | -60.3 |
| lsd_after | 8.42 | 8.45 | 14.4 | 3.96 | 7.93 |
| harmonic_dev_db | 0.0714 | 0.0667 | 0.0996 | 0.000265 | 0.000964 |
| pitch_p95_cents | 0.18 | 0.152 | 0.324 | 0.000663 | 0.00149 |
| formant_dev_db | 0.538 | 0.518 | 1.07 | 0.538 | 1.13 |
| onset_missed | 0.0104 | 0.00502 | 0.0304 | 0 | 0 |
| stereo_dev | 0.0126 | 0.0124 | 0.0173 | 0.000212 | 0.000453 |
| loudness_dev_lu | 0.00206 | 0.00211 | 0.00798 | -2.31e-05 | 0 |
| true_peak_dev_db | 0.0418 | 0.0506 | 0.0772 | -0.000899 | 0 |
| correction_db | -217 | -217 | -33.1 | -230 | -60.3 |
| wall_ms | 723 | 728 | 1.23e+03 | 706 | 1.18e+03 |
| peak_mb | 11.3 | 11.3 | 15.2 | 11.3 | 15.2 |

### continuum

| Metric | defect: mean | median | worst | clean: mean | worst |
|---|---|---|---|---|---|
| sdr_gain | 1.01 | 0.931 | 0.55 | n/a | n/a |
| region_sdr_gain | 1.68 | 1.56 | 0.931 | n/a | n/a |
| precision | 1 | 1 | 1 | 1 | 1 |
| recall | 0.602 | 0.674 | 0.333 | n/a | n/a |
| f1 | 0.738 | 0.805 | 0.5 | n/a | n/a |
| outside_db | n/a | n/a | n/a | -38.2 | -34.7 |
| lsd_after | 11.5 | 11.5 | 20.7 | 0.139 | 0.196 |
| harmonic_dev_db | 0.138 | 0.12 | 0.237 | 0.000521 | 0.000857 |
| pitch_p95_cents | 0.399 | 0.322 | 0.857 | 0.542 | 0.659 |
| formant_dev_db | 0.497 | 0.47 | 0.982 | 0.0154 | 0.0192 |
| onset_missed | 0.00863 | 0.0084 | 0.0124 | 0 | 0 |
| stereo_dev | 0.0815 | 0.0758 | 0.164 | 0.00288 | 0.00427 |
| loudness_dev_lu | 0.00812 | 0.0117 | 0.0218 | -0.0197 | -0.0109 |
| true_peak_dev_db | 3.24 | 3.18 | 4.8 | 0.00661 | 0.0135 |
| correction_db | -32.8 | -32.5 | -26.3 | -38.2 | -34.7 |
| wall_ms | 1.39e+04 | 1.41e+04 | 1.43e+04 | 1.12e+04 | 1.12e+04 |
| peak_mb | 95.7 | 95.7 | 108 | 100 | 100 |

## What this does not cover

- No perceptual metric (PEAQ, PEMO-Q, ViSQOLAudio, HAAQI) is run: no implementation with a suitable licence is included yet.
- No human listening test has taken place.
- No commercial tool comparison (iZotope RX, CEDAR) has been run: no licensed access.
- Lab material is synthetic; real Suno songs have no clean reference and are reported separately (measured change, detector findings, Musical DNA, budget).
- Engine confidence values are heuristics, not calibrated probabilities.
