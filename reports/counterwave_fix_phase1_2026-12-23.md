# CounterWave fix, phase 1 (2026-12-23)

Branch `fix/hum-null-mains-drift`. Base for "before": the Windows run 51351946687 of b5b8bab (1,601 of 1,730 gated checks).
Linux (g++ 13) numbers below unless marked Windows. Not judged by ear.

| Item | Before | After | Status |
|---|---|---|---|
| G1 "16 GAP RECOVERY: the app switches the gap arbiter on" | FAIL | pass | VERIFIED (Linux) |
| Click repair with guards, G5: dB / share kept | 9.998 dB / 0.700 | 9.998 dB / 0.700 | VERIFIED (Linux). Windows before: 11.072 dB / 0.448 (FAIL); Windows after UNTESTED |
| Click repair, G7 full mix light / medium / heavy | 2.50 / 7.95 / 11.33 dB | 2.60 / 7.98 / 11.33 dB | VERIFIED (Linux). Light still under the 3 dB mark |
| Gate 1, all modules | 267 of 269 | 268 of 269 | VERIFIED (Linux) |
| `counterwave_tests` | 228 cases, 0 failed | 228 cases, 24,921 checks, 0 failed | VERIFIED (Linux) |
| NOT BUILT slots in the report | one list of 7 | three groups: planned (13, 18, 20), stems only (12, 22, 24), built into another module (16) | VERIFIED |
| `neural` row labelled as pipeline only (stand-in core, no ONNX weights in CI) | already labelled | unchanged | VERIFIED by reading the report |
| Hum: "6 events, 0 approved, 0 samples changed", G1 / G2 / G3 / G5 hum rows | FAIL | FAIL | NOT FIXED, see below |

## Hum: why it reads -400 dB, and what was tried

All the failing hum rows in gates 1, 2, 3 and 5 are one scene: 60 Hz hum and two harmonics at -15 dB under a 132 BPM mix
whose bass and kick sit on the same lines. The engine finds the family and reports six "hum-suspected" tones. It approves
none, because only one line (180 Hz, 4.8 times the music beside it) is clear; 60 and 120 Hz stand 1.0 and 2.0 times over the
music. Hum is only removed when two lines prove the drift. Nothing approved = nothing changed = -400 dB. The "rates / blocks /
determinism: NO" cell is the same thing at 44.1, 48, 88.2 and 96 kHz ("defect still reduced: 0.000 dB").

Tried: let a half-covered line (1.5 to 4 times the music) back the clear one up if its own phase drifts along with the
family. Measured on the gate 7 "medium" scene: the 120 Hz line gave a fit of -0.34 with a standard error of 0.30, where 0 means
"drifts along" and -1 means "exact, a bass". That does not tell the two apart, so the hum stayed unproven. The 159 bass
cases stayed at 159 of 159 with it, but it never fired in any test, so it was taken out again. No threshold was changed.

Still failing after phase 1, hum only: G1 (1), G2 (2), G3 (4), G5 (3), G7 light and medium, G9 hum under a bass (2 cases) and
the 0.5 s dropout at 60 Hz.

## Files
`core/continuum/Continuum.cpp` (the app sets the click repair's method to 2), `tests/qa_harness/QaReport.cpp` (groups).

## Not done
Phase 2 (guards, under-detection on full mixes, clean-bed changes) and phase 3 (full harness, Windows). The Windows run of
this commit is started by hand after the push; its numbers are not in this file.
