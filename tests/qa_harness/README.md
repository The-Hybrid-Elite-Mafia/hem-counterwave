# HEM QA harness (`counterwave_qa_harness`)

A mastering-grade QA and DSP verification harness. It puts every engine through the same gates and writes a
pass/fail report with the measured number behind every check. The core does not know about CounterWave and can be
reused for any other HEM app or plugin.

## Files

| File | Part | What it is |
|---|---|---|
| `QaSignal.h` | core | planar float signal, deterministic RNG |
| `SignalMetrics.h/.cpp` | core | RMS, peak, true peak (4x), LUFS (BS.1770 K-weighting + gating), DC, L/R correlation, THD+N, SDR, null, Bark bands |
| `SignalGenerators.h` | core | clean material (multi-stem music bed, held harmonic voice, sweep, tones, Dirac) and planted defects (clicks, crackle, half-sine pulses, clipping, hum, comb, reverb, fizz, warble, noise, stereo faults, smeared attacks) |
| `IEngineTestAdapter.h` | core | the one interface an engine is wrapped in |
| `AllocCounter.h/.cpp` | core | counts heap allocations inside a real-time callback |
| `QaGates.h/.cpp` | core | gates 0, 2, 3, 4, 6 and the Python cross-check dump |
| `QaReport.h/.cpp` | core | `qa_report.json` + `qa_report.md` |
| `CounterWaveAdapters.*` | CounterWave | one adapter per engine slot, with its planted-defect case and limits |
| `CounterWaveGates.*` | CounterWave | Gate 1 (wiring: rack, Continuum slots, validation table, Competition Lab) and Gate 5 (Continuum / AUTO / guards) |
| `DamageCases.*`, `DamageGate.cpp` | CounterWave | Gate 7: the planted damage, the marks and the scoring |
| `CounterWaveQaMain.cpp` | CounterWave | the command line |

## Gates

- **G0** meter self-check: the harness's own meters against known answers (EBU/ITU tones, inter-sample true peak, correlation +1/0/-1). A wrong meter cannot pass a wrong engine.
- **G1** wiring (app-specific): every control drives a real engine; nothing is a dummy.
- **G2** real work: bypass and 0 % bit-identical; 0-25-50-75-100 % monotonic and finite; no dry/wet cancellation; loudness-matched defect reduction (no credit for turning it down); no top-end dulling; time-aligned; true peak not raised; clean bed left alone; sweep, THD+N and IMD reported.
- **G3** sample rates 44.1/48/88.2/96 kHz, odd/prime/tiny lengths and blocks, re-prepare mid-stream, reset() repeatable.
- **G4** real-time safety: 0 allocations in the callback, denormal input not slower than 1.5x, NaN/Inf/+100 dBFS give finite output and the engine recovers.
- **G5** chain guards (app-specific): the full chain and one-button restore help a multi-defect song and leave a clean song alone; every repair run alone through the guards is kept (not rejected), still removes at least 3 dB of its defect, and keeps at least 70% of what the engine removes without guards. An engine that does nothing fails. The guards must still reject a 6 dB top-end cut, flattened drum attacks, thinner bass, a body cut and a flattened vibrato on clean music.
- **G6** threads: instances on separate threads agree with one thread; parameter changes from another thread while running. Run under ThreadSanitizer in CI.
- **G7** damage (app-specific): every repair on light, medium and heavy damage at factory settings with the guards on, scored against the known original. Marks in `DamageCases.h`; writes `damage_table.csv` / `.md`.
- **G8** labels (app-specific): the app may not say "Restored" or write a _RESTORED file when nothing was repaired.

A rack slot with nothing behind it is reported as NOT BUILT, never as a pass. A module that is switched off in this version (`kOffModules` in
`core/continuum/Continuum.h`: Fizz Eraser, parked; Space Reclaim, dropped) is reported as OFF: not run, not counted, not a pass and not fixed.
Its cases and marks are still here and count again as soon as it is switched back on.

## Running

```
counterwave_qa_harness [--gates 0,1,2,3,4,5,6,7,8] [--only declick,hum] [--no-timing]
                       [--report-dir qa_report] [--dump qa_report/crosscheck] [--source-root <repo>]
                       [--damage-seed N] [--workers N]
python3 reference_python/verify_reference.py --qa-dump qa_report/crosscheck
```

`--no-timing` reports timing ratios without failing on them (sanitizer builds). `--dump` writes the signals plus the
C++ measurements; the Python script recomputes them independently in float64 (NumPy/SciPy) and writes
`python_qa_crosscheck.json`. True peak is checked twice: against the harness's own interpolator rebuilt from its spec
(129-tap Kaiser-8 sinc, 4x) to 1e-6 dB, and against SciPy's polyphase resampler (a different filter) to 0.25 dB. THD+N
and IMD of the measurement signals are reported as the output value and its change: a 32-bit float test tone measures
about -150 dB, so a change alone overstates a still-tiny distortion. The exit code is non-zero when any gated check
fails.

CI (`.github/workflows/build.yml`) runs all gates on Windows MSVC and Linux GCC, gates 0/1/4/6 under ASan+UBSan, gates
0/4/6 under TSan, and uploads every `qa_report` as an artifact.

## Putting another engine through it

1. Write a class that implements `qa::IEngineTestAdapter`: `info()` (id, source folder, processing model, limits),
   `prepare`, `reset`, `setStrength`, `setBypass`, `process` (offline) or `processBlock` (real-time, must not
   allocate), and `generateArtifactInput()` that plants the engine's defect into a known clean original.
2. Keep the default marks in `AdapterInfo` (3 dB off the defect, -60 dB on clean material) or set stricter ones. Set
   them before testing. Never lower one to make an engine pass.
3. Register the adapter in your main and call the core gates:

```cpp
qa::Report report;
qa::gate0MeterSelfCheck(report);
for (auto& make : myAdapters) {
    qa::gate2RealWork(make, report, opt);
    qa::gate3Invariance(make, report, opt);
    qa::gate4RealtimeSafety(make, report, opt);
    qa::gate6Threads(make, report, opt);
}
report.writeJson("qa_report/qa_report.json");
report.writeMarkdown("qa_report/qa_report.md");
```

To reuse it in another repository, copy every "core" file above (they depend only on the C++23 standard library),
write the adapters and a main, and copy the `--qa-dump` part of `reference_python/verify_reference.py`.

## Documented limits (measured, not hidden)

- Hum Null: a kick drum at exactly 120 BPM puts steady comb lines every 2 Hz, right on 60/120/180 Hz; no single-file method can split those from hum. The case uses 132 BPM.
- Comb Guard: at 2.3 ms the second rahmonic lands on an A3 pitch period and the comb is left "unconfirmed" by design. The case uses 3.1 ms.
- Pop Surge: 15-35 Hz sub-waves are shaped like 808s and kicks and are left alone by design.
- Harmonic Integrity: notes below about 170 Hz (F3) are not measured with the 2048-point analysis.
- Fizz Eraser: on noise-like top ends (hi-hats, cymbal wash) little of the flicker can be separated; it only lowers spikes, never fills dips.
- Hum Null: a song that is an exact sample-for-sample loop is detected; only lines on the 50/60 Hz grid can then be hum. Perfectly steady synthetic held notes (no drift at all) can still be taken for steady tones.
- Noise floor: hiss hidden under a continuous hi-hat texture (lab hats, or hiss only above 6 kHz under the dense hats of a real song) is not confirmed: the engine cannot tell it from the hats and abstains. A whole-song lower-tail test that found it also took the hats for hiss (6 dB worse on lab material) and was dropped.
- Hum Null: a pure steady tone counts as a steady tone (a whine), so the 19 kHz half of the IMD twin tone is offered for removal; the IMD row of the measurement table reflects that, not distortion.
- Space Reclaim: one gain per time-frequency cell, so it only separates reverb where the reverb dominates (tails). Under a held mix it cuts little.
