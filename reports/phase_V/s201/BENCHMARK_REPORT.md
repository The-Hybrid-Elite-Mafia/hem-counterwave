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
| Command | `counterwave_cli bench /tmp/bench_s201 --seeds 201` |
| Started (UTC) | 2026-12-14T08:24:17Z |
| Total time | 71.8 min |

## Fixtures

| Set | Name | Length | Rate | SHA-256 (samples) | Made from |
|---|---|---|---|---|---|
| lab | lab_damaged_201 | 180.0 s | 48000 | `ba0dd5270bf18b1d...` | lab Mix + clicks 1.5/s + 50 Hz hum family -35 dB + white hiss -38 dB + haze -30 dB (middle third) |
| lab | lab_clean_201 | 180.0 s | 48000 | `dc8fabe6c3b8b095...` | lab Mix, nothing injected (every change is a false repair) |

## Lab songs with a known clean original

SDR = signal-to-distortion ratio against the clean original (higher is better). Click-region SDR = only the samples of the injected clicks. Outside share = share of samples away from clicks that changed (the broadband hum / hiss / haze make that large on purpose). On the clean song every change is a false repair.

| Song | Method | SDR before | SDR after | Gain | Click SDR before -> after | False change re song | DNA | Budget | Time | x real time | Peak heap |
|---|---|---|---|---|---|---|---|---|---|---|---|
| lab_damaged_201 | gentle | 24.9 | 25.7 | 0.86 | -7.7 -> -6.2 | - | pass 20/20 | pass | 46.9 s | 3.84 | 2326 MB |
| lab_damaged_201 | deep | 24.9 | 24.5 | -0.41 | -7.7 -> -6.1 | - | pass 20/20 | pass | 44.4 s | 4.05 | 2326 MB |
| lab_damaged_201 | continuum | 24.9 | 21.9 | -3.00 | -7.7 -> -5.5 | - | pass 20/20 | over | 963.0 s | 0.19 | 3255 MB |
| lab_clean_201 | gentle | - | - | - | - | -36.8 dB | pass 20/20 | pass | 47.5 s | 3.79 | 2326 MB |
| lab_clean_201 | deep | - | - | - | - | -29.2 dB | pass 20/20 | pass | 48.1 s | 3.74 | 2326 MB |
| lab_clean_201 | continuum | - | - | - | - | -24.0 dB | pass 20/20 | over | 746.6 s | 0.24 | 3254 MB |

## Real songs (no clean original)

Events = repairable defects all detectors find in the file (before -> after). Removed = energy of (original - restored) re the song. Loudness / true peak change should stay near 0.

| Song | Method | Events before -> after | Removed | Loudness change | True-peak change | Spectral distance | DNA | Budget | Time | x real time | Peak heap |
|---|---|---|---|---|---|---|---|---|---|---|---|

## Notes per run

- lab_damaged_201 / gentle: back-off steps 0
- lab_damaged_201 / deep: back-off steps 0
- lab_damaged_201 / continuum: approved declick+decrackle+dethump+hum+spectral+warble; declip=not proposed (nothing found) declick=kept decrackle=kept dethump=kept, protected regions restored, backed off to 50% hum=kept, protected regions restored, backed off to 35% denoise=not proposed (only report-only or protected findings) defizz=not proposed (only report-only or protected findings) spectral=kept warble=rejected: it went over the correction budget at every strength (longest_event) stereo=not proposed (nothing found) air=not proposed (nothing found); STOPPED: warble went over the correction budget
- lab_clean_201 / gentle: back-off steps 0
- lab_clean_201 / deep: back-off steps 0
- lab_clean_201 / continuum: approved decrackle+hum+spectral+warble; declip=not proposed (nothing found) declick=not proposed (nothing found) decrackle=kept dethump=not proposed (nothing found) hum=kept, protected regions restored, backed off to 35% denoise=not proposed (only report-only or protected findings) defizz=not proposed (only report-only or protected findings) spectral=kept warble=rejected: it went over the correction budget at every strength (longest_event) stereo=not proposed (nothing found) air=not proposed (nothing found); STOPPED: warble went over the correction budget
