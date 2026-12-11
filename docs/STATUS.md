# Phase status (as of 2026-12-11)

Legend: **DONE** = built and tested here · **PARTIAL** = some deliverables exist · **NOT STARTED** · **BLOCKED** = needs something not available here.

| Phase | Status | Evidence / notes |
|---|---|---|
| A. Inspect existing HEM repos | PARTIAL | No CounterWave code or notes existed in this project. No GitHub repo is attached, so nothing else was inspected. |
| B. Raw audio evidence + primary research | PARTIAL / BLOCKED | No Suno WAV files were provided, so Suno degradation is **not characterised yet**. The research manifest lists the sources the current code uses and which were checked. |
| C. Artifact taxonomy | PARTIAL | HEM Artifact Genome started (`docs/artifact_genome/`). HEM-AG-0001 (zero-crossing tick buzz on sustained sub bass) found on a real Suno WAV and fingerprinted, with regression tests on real excerpts. Now **report-only**: the producer later judged the original fine, so it is not repaired by default. |
| D. Ground-truth degradation lab | PARTIAL | `core/lab/`: synthetic voice, plucks, hi-hats, mix; injected spikes, ringing pops, half-sine thumps; per-defect scoring. Plus (`SpectralDefects`) digital haze, metallic shimmer grains, sibilance bursts, whistling resonances, stem bleed and hard clipping for the auto-chain tests (`tests/integration/test_autochain.cpp`, 12 cases). |
| E. Independent numerical references | PARTIAL | `reference_python/verify_reference.py`: 13 checks vs NumPy/SciPy (autocorrelation, Levinson vs `solve_toeplitz`, Burg, prediction errors, LSAR vs explicit `lstsq`, FFT vs `numpy.fft`, WAV read by SciPy). All pass. |
| F. Transparent import/export/playback | PARTIAL | Import/export DONE and bit-exact (tested over 120 format/rate/layout combinations plus a 20,000-case header fuzz). FLAC/AIFF, sample-rate conversion and **live playback (WASAPI/ASIO) are not started**. |
| G. Shared forensic analysis framework | PARTIAL | `core/analysis/SongAnalyzer`: levels, DC, clipping runs, long-term spectrum, bandwidth, click timeline, plain-English findings. |
| H. Click / pop / crackle engines | PARTIAL | Click/pop engine DONE and measured (see report). **Dense crackle is not handled separately yet**, and smooth low-frequency "thumps" are mostly missed. |
| Continuum auto-chain | DONE (first version) | `engines/clean/`: 5 stages in fixed order (stem bleed, shimmer/haze, sibilance, resonance, conservative declick/declip), presets Gentle Clean / Deep Clean, mastering bypassed, automatic DIFFERENCE check with per-stage back-off. Verified on synthetic ground truth and on one real Suno song (two real-song regressions locked by tests: clean roll untouched by declick, drum hit untouched by sibilance). Not yet judged by ear. |
| I–S | NOT STARTED | Spectral/noise/fizz/air, declipping, phase/stereo, vocal, stems, neural, competition lab UI, CounterWave residual engine, Musical DNA, Continuum, budgets, validation dashboard. Some foundations exist (engine contract, residual export, method-competition benchmark). |
| T. Plain-English diagnosis | PARTIAL | Analyzer writes plain-English findings tied to measurements. The symptom-to-hypothesis assistant ("sounds metallic", …) is not started. |
| U. HEM graphical interface | NOT STARTED | Command-line only for now. |
| V–X | NOT STARTED | No real full songs available yet. ASan + UBSan builds are run (see report). |
| Y. Packaging | NOT STARTED | Windows x64 is built by GitHub Actions (`.github/workflows/build.yml`, MSVC). Check the latest run for whether it passed; local builds were Linux GCC 13 only. |
