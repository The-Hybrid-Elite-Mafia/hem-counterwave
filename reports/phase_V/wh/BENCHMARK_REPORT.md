# HEM CounterWave full-song benchmark

Generated from the raw rows in `benchmark_rows.csv` / `benchmark_results.json` (nothing typed by hand).

## Run facts

| | |
|---|---|
| Commit | 44fe667c6105 |
| Build | Release |
| Compiler | GCC 13.3.0 |
| OS | Linux 6.18.44-fc-v1607 x86_64 |
| CPU | Intel(R) Xeon(R) Processor @ 2.30GHz (4 threads, AVX2 enabled at compile time) |
| RAM | 15.7 GB |
| Command | `counterwave_cli bench /tmp/bench_wh --no-lab --no-clean-lab --song /tmp/ft/We_have_just_begun.wav` |
| Started (UTC) | 2026-12-14T08:24:18Z |
| Total time | 43.7 min |

## Fixtures

| Set | Name | Length | Rate | SHA-256 (samples) | Made from |
|---|---|---|---|---|---|
| real | We_have_just_begun | 263.3 s | 48000 | `8424e9430c40e79b...` | /tmp/ft/We_have_just_begun.wav |

## Lab songs with a known clean original

SDR = signal-to-distortion ratio against the clean original (higher is better). Click-region SDR = only the samples of the injected clicks. Outside share = share of samples away from clicks that changed (the broadband hum / hiss / haze make that large on purpose). On the clean song every change is a false repair.

| Song | Method | SDR before | SDR after | Gain | Click SDR before -> after | False change re song | DNA | Budget | Time | x real time | Peak heap |
|---|---|---|---|---|---|---|---|---|---|---|---|

## Real songs (no clean original)

Events = repairable defects all detectors find in the file (before -> after). Removed = energy of (original - restored) re the song. Loudness / true peak change should stay near 0.

| Song | Method | Events before -> after | Removed | Loudness change | True-peak change | Spectral distance | DNA | Budget | Time | x real time | Peak heap |
|---|---|---|---|---|---|---|---|---|---|---|---|
| We_have_just_begun | gentle | 197 -> 192 | -36.4 dB | -0.02 LU | -0.00 dB | 0.09 dB | pass 20/20 | over | 69.3 s | 3.80 | 3403 MB |
| We_have_just_begun | deep | 197 -> 184 | -29.8 dB | -0.06 LU | -0.00 dB | 0.22 dB | FAIL 19/20 | over | 66.9 s | 3.94 | 3403 MB |
| We_have_just_begun | continuum | 197 -> 131 | -38.7 dB | -0.02 LU | 0.22 dB | 0.69 dB | pass 20/20 | over | 1021.4 s | 0.26 | 4641 MB |

## Notes per run

- We_have_just_begun / gentle: back-off steps 0
- We_have_just_begun / deep: back-off steps 0
- We_have_just_begun / continuum: approved declick+decrackle+dethump+hum+spectral; declip=not proposed (nothing found) declick=kept decrackle=kept dethump=kept hum=kept, protected regions restored, backed off to 25% denoise=not proposed (only report-only or protected findings) defizz=not proposed (only report-only or protected findings) spectral=kept, protected regions restored, backed off to 70% warble=not proposed (nothing found) stereo=not proposed (nothing found) air=not proposed (only report-only or protected findings)
