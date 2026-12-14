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
| Command | `counterwave_cli bench /tmp/bench_ft --no-lab --no-clean-lab --song /tmp/ft/MIX_Fingertips.wav` |
| Started (UTC) | 2026-12-14T08:24:18Z |
| Total time | 37.4 min |

## Fixtures

| Set | Name | Length | Rate | SHA-256 (samples) | Made from |
|---|---|---|---|---|---|
| real | MIX_Fingertips | 232.8 s | 48000 | `385add9e6c1d37cc...` | /tmp/ft/MIX_Fingertips.wav |

## Lab songs with a known clean original

SDR = signal-to-distortion ratio against the clean original (higher is better). Click-region SDR = only the samples of the injected clicks. Outside share = share of samples away from clicks that changed (the broadband hum / hiss / haze make that large on purpose). On the clean song every change is a false repair.

| Song | Method | SDR before | SDR after | Gain | Click SDR before -> after | False change re song | DNA | Budget | Time | x real time | Peak heap |
|---|---|---|---|---|---|---|---|---|---|---|---|

## Real songs (no clean original)

Events = repairable defects all detectors find in the file (before -> after). Removed = energy of (original - restored) re the song. Loudness / true peak change should stay near 0.

| Song | Method | Events before -> after | Removed | Loudness change | True-peak change | Spectral distance | DNA | Budget | Time | x real time | Peak heap |
|---|---|---|---|---|---|---|---|---|---|---|---|
| MIX_Fingertips | gentle | 78 -> 77 | -34.1 dB | -0.01 LU | -0.00 dB | 0.95 dB | FAIL 18/21 | over | 61.7 s | 3.77 | 3009 MB |
| MIX_Fingertips | deep | 78 -> 78 | -31.3 dB | -0.02 LU | -0.00 dB | 1.55 dB | FAIL 18/21 | over | 67.6 s | 3.44 | 3009 MB |
| MIX_Fingertips | continuum | 78 -> 54 | -39.8 dB | -0.00 LU | 0.01 dB | 0.35 dB | pass 21/21 | over | 962.4 s | 0.24 | 4133 MB |

## Notes per run

- MIX_Fingertips / gentle: back-off steps 0
- MIX_Fingertips / deep: back-off steps 0
- MIX_Fingertips / continuum: approved declick+decrackle+dethump+hum+spectral+warble; declip=not proposed (nothing found) declick=kept decrackle=kept dethump=nothing left to repair after the earlier stages hum=kept, protected regions restored denoise=not proposed (only report-only or protected findings) defizz=not proposed (only report-only or protected findings) spectral=kept, protected regions restored, backed off to 25% warble=rejected: it went over the correction budget at every strength (longest_event) stereo=not proposed (nothing found) air=not proposed (only report-only or protected findings); STOPPED: warble went over the correction budget
