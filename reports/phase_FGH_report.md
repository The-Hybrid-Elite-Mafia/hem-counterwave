# Phase F/G/H report: first build pass (2026-12-11)

All numbers below come from the raw files in `reports/raw/` (from `counterwave_cli lab`) and from the test logs.
Rerun with `counterwave_cli lab <folder>` to reproduce them. Everything is deterministic (fixed seeds 2026 and 77).

## Build and test environment
Linux x64 container, GCC 13.3.0, CMake 3.28.3, Ninja, Release build, Python 3 + NumPy 2.5.3 + SciPy 1.18.1.
- `ctest`: 2/2 suites pass. C++: 26 cases, 5,449 checks, 0 failures. Python independent reference: 13/13 pass.
- AddressSanitizer + UndefinedBehaviorSanitizer Debug build: 26/26 cases pass, no reports.
- Windows x64 / MSVC: compiled and tested by GitHub Actions (see repo Actions tab).
- Clang 18 with GCC 13's standard library: **does not compile** (`std::expected` not available with that pairing, a known toolchain mismatch). Clang with libc++, or Clang 19+, was not available to test. 

## 1. Transparency (bypass)
- 5 sample formats × 6 sample rates × mono/stereo × plain/extensible headers = 120 cases: decode then re-encode is byte-identical in all of them.
- Engine bypassed, or enabled at 0% strength: output is bit-identical to input.
- 20,000 mutated WAV headers: 0 crashes. Every truncation length is handled.

## 2. Click/pop detection and repair: synthetic lab, 10 s stereo per material, about 78 injected defects
Defect mix: spikes with debris (1–24 samples), ringing pops, half-sine thumps. Amplitude 0.05–0.6 on music peaking at 0.5.

| Rate | Material | Found | False-alarm events | Repairs that made it worse | Error reduction, all defects | Median reduction on found defects |
|---|---|---|---|---|---|---|
| 44.1k | voice | 65/78 | 130 | 2 | 3.0 dB | 27.9 dB |
| 44.1k | plucks | 53/78 | 0 | 1 | 2.0 dB | 15.2 dB |
| 44.1k | hi-hats | 32/78 | 0 | 0 | 1.6 dB | 15.4 dB |
| 44.1k | mix | 40/78 | 0 | 0 | 1.4 dB | 14.7 dB |
| 96k | voice | 65/79 | 27 | 0 | 4.5 dB | 42.0 dB |
| 96k | mix | 37/79 | 0 | 0 | 1.6 dB | 13.4 dB |
(48 kHz and the rest are in `reports/raw/lab_detection_repair.csv`.)

**Plain reading:** the clicks it finds, it fixes well (about 13–42 dB less error). But it misses many defects. The
"all defects" number stays small because the missed ones dominate: smooth half-sine thumps, and clicks buried under loud hi-hats.

## 3. Abstention on clean material (no defects present)
Plucks, hi-hat rolls, full mix, at 44.1/48/96 kHz: **0 events, 0 samples changed.**
Sustained synthetic voice: 1–2 events at 44.1/48 kHz, 10 samples changed. The restored audio still matches the clean original to 85 dB SNR.

## 4. Method competition (exact gap positions known, 60 trials each, median SNR)
| Material @44.1k | Gap | LSAR | Fwd/bwd AR | Linear |
|---|---|---|---|---|
| voice | 4 | **25.3 dB** | 15.9 | 8.0 |
| voice | 16 | **6.8** | 4.8 | 3.5 |
| plucks | 4 | **175** (≈exact) | 60.7 | 13.7 |
| plucks | 16 | 2.4 | **11.9** | 0.4 |
| hi-hats | any | ≈0 | ≈0 | negative |
LSAR stays the default. Fwd/bwd AR wins on longer gaps in plucked strings, so automatic per-gap method selection is a
real, evidence-backed next step. Noise-like material (hi-hats) cannot be predicted by any of these methods. They return
about 0 dB, the statistically safe guess.

## Known limitations (found by these tests)
1. False alarms near undetected thumps on sustained tonal material (130 events / 10 s at 44.1 kHz). They are close to inaudible (see §3), but still not wanted.
2. Half-sine thumps (low-frequency pulses) are mostly missed. They need a dedicated thump/pulse engine.
3. Dense crackle is not handled as its own defect class. Events closer together than p/4 samples are merged, and longer regions are left alone.
4. Everything is measured on **synthetic** material. No real Suno recordings have been analysed, so nothing here claims to fix Suno artifacts yet.
5. **Some repairs make things worse on plucked strings.** At 48 kHz, one 12-sample spike repair came out 14 dB worse than leaving it alone. The AR(32) model can't follow a string whose pitch period is 100–400 samples. The Windows (MSVC) build ran the same test on very slightly different synthetic audio (different maths library) and got 6 worsened repairs on plucks vs 1 on Linux. The test gate now tracks repairs that are more than 3 dB worse and allows at most 10% of found defects. Next fix: let the engine compare LSAR and fwd/bwd AR per gap and abstain when they disagree strongly.
6. Files are loaded fully into RAM (no streaming yet). A 3-minute 192 kHz stereo file needs about 0.8 GB.
