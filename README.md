# HEM CounterWave — Omega Continuum
**Hybrid Elite Mafia Audio Sciences** · core version 0.1.0 (first build pass: Phases F, G, H foundation)

A standalone C++23 audio restoration lab for AI-generated music. This first pass gives you the
real engine core and a command-line tool. The HEM desktop interface comes in a later phase.

## What works today (built and tested)
- **Lossless WAV in/out**: 16-bit, 24-bit, 32-bit integer and 32/64-bit float, 44.1–192 kHz, mono or stereo.
  Loading a file and saving it back with nothing switched on gives **byte-for-byte the same audio** (tested).
- **Full-song analysis** that never changes the audio: levels, DC offset, possible hard clipping,
  how far up the frequency range the content goes, and a click/pop scan of the whole song, in plain English.
- **Restoration plan + approval gate**: nothing is processed until you approve. The original file is never overwritten.
- **Click/pop repair engine** (Burg AR detection + Janssen LSAR reconstruction). Every sample outside the
  repaired spots stays identical. It also exports a "residual" file that holds exactly what was changed.
- **Artifact Genome** (`docs/artifact_genome/`): defects confirmed by ear on real Suno songs, each with a measured
  fingerprint and a detector. First entry HEM-AG-0001: a tick at both zero crossings of a sustained 808, caught and
  repaired, while a clean hi-hat roll on the same 23 ms grid is protected. Dense rolls that match no known defect are
  listed as "protected-transient" and left untouched.
- **Ground-truth lab** that makes clean test music, injects known clicks, and scores the repair against the clean original.

## Quick use
```
counterwave_cli analyze song.wav --json report.json      # look only, change nothing
counterwave_cli restore song.wav song_fixed.wav --approve --residual what_changed.wav
counterwave_cli bypass-check song.wav copy.wav           # proves the pass-through is bit-identical
counterwave_cli lab lab_output/                           # rerun the measured benchmark
```

## Build
```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```
Needs CMake 3.25+, a C++23 compiler (GCC 13, Clang 18, or MSVC 17.8+), and optionally Python 3 with NumPy + SciPy
for the independent reference test. No other dependencies.

See `docs/STATUS.md` for an honest phase-by-phase status and `reports/phase_FGH_report.md` for measured results.

## License
© 2026 Steven Reliford / The Hybrid Elite Mafia. **All rights reserved.** The code is public to view only; see [LICENSE](LICENSE).
