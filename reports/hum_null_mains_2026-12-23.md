# Hum Null: mains hum, or a bass note on the same pitch (2026-12-23)

Branch `fix/hum-null-mains-drift`, on top of `claude/project-thread-uxv1ym` at 0ec3bb9. Nothing on main, no release, no
installer, no Windows build.

Two marks, set by Steven before any run and not lowered:

- **Bass kept:** a bass on the mains grid ends within 1.0 dB of its own level (as a part, and in the 40 to 150 Hz band).
- **Hum removed:** real hum ends 20 dB or more below where it started.

**Result: the bass mark is met everywhere it was tested. The hum mark is not.** Hum Null now takes hum out only when it
can prove it is hum. In a busy mix it mostly cannot, so it reports the hum and leaves it in. Before this change it took
more hum out and also took bass notes out.

Not judged by ear. No real song of Steven's was used. Linux (g++ 13) only: the Windows (MSVC) build was not run.

## 1. What was wrong

Songs of 10 s and more were judged by `engines/hum/SteadyHum.*`: "one steady tone that explains the whole song is hum".
A bass on 60, 100 or 120 Hz whose notes restart at the same phase, with gaps too short to see, is one steady tone too.
It was removed. Measured on this branch's start (0ec3bb9), through `counterwave_cli hum`, on the sounds the fix chat
used: 60 of 159 bass cases lost more than 1 dB, down to -65 dB on the fundamental.

## 2. What changed

`engines/hum/MainsHum.*` (new) decides it for songs of 10 s and more. `SteadyHum.*` is still in the tree with its test,
but nothing calls it.

- **Hum is what drifts.** Six real power-line recordings (ENF-WHU set, the reference channel) sat between 49.965 and
  50.034 Hz and their phase wandered 0.07 to 1.0 rad from a straight line within a minute. Every harmonic wanders h times
  as far. A synth bass does not wander: its pitch is exact to the sample clock.
- **A note is what rests, restarts, dips, or moves in level.** Rests of 0.25 s and more, a late start or early end, jumps
  to a new phase, gaps seen on a fast (45 ms) track, level dips of 40 ms and more, and a level that moves in step with
  the tone.
- **Exact tone = left alone**, however steady. It is the same signal as a held synth bass.
- **Not sure = left alone**, and reported as "hum-suspected".
- Removal subtracts sinusoids that follow the measured drift. No notch. Harmonics up to about 900 Hz; a weak one only when
  it stands 5 standard errors clear.
- Nothing on the mains grid up to 1 kHz is removed one tone at a time any more (a ringing 808 lost 3.9 dB of its 120 Hz
  that way during this work).

Three faults found in the new method while testing it, all fixed and each pinned by a test or a gate:

1. One music partial high up (549.6 Hz) outvoted the hum's own 50, 100 and 150 Hz when the family's pitch was estimated,
   so real hum was not recognised. Lines now count by how clearly they stand out.
2. **It took a bass for hum.** QA gate 9, "bass held at exactly 100 Hz (synth, 7.5 s notes)" and the 120 Hz one: -37.9 and
   -35.4 dB. Two of the three note restarts were missed, and the slow smoothing turned those phase jumps into something
   that looked like drift. Level dips of 40 ms and more now count as breaks and nothing within 1.5 s of one is measured.
3. In a 3 minute song, weak exact partials of the song itself (400, 500, 600 Hz) showed up as members of the hum family
   and real hum on a clean 50 Hz line was called a "played note". A member must now stand twice over the music beside it.

## 3. Numbers

All through the real engine (`counterwave_cli hum`, or the test programs), 48 kHz unless said.

### Bass must stay (within 1 dB)

| Test | Before (0ec3bb9) | Now |
|---|---|---|
| Bass alone on 60 / 100 / 120 Hz, nine styles, loud and quiet (54) | 30 | **54** |
| Gap sweep, same phase, gaps 0.05 to 0.5 s (24) | 12 | **24** |
| Notes at their own phase, and bass inside real recordings (54) | 46 | **54** |
| Bass with real hum on top (27) | 11 | **27** |
| **All bass cases (159)** | **99** | **159** |
| 3 minute song: 60 Hz bass, 3 s notes, 0.05 s gaps / 120 Hz bass, 8 s notes, 0.2 s gaps | not run | bass 0.00 dB / 0.00 dB |
| `mains_hum_keeps_bass_on_the_mains_grid` (54 cases, app lab mix) | did not exist | 54 of 54, worst 0.000 dB |
| QA gate 9, Hum Null: "survives at 100%" (48 checks) and "stays as it is" (32) | not run here | 48 of 48, 32 of 32 |

The sounds: a simple plucked song and five real recordings (librosa example clips) as the music; basses re-typed from the
fix chat's test scripts (`fix-tests` branch of hem-forensic-analyzer).

### Hum must go (20 dB or more)

| Test | Before (0ec3bb9) | Now |
|---|---|---|
| Lab hum (wanders 0.015 Hz), 20 s clips, nine shapes, three levels (45) | 25 | 25 (not the same 25) |
| Lab hum with a bass on the grid (27) | 0 | 0 |
| **Real power-line hum**, 30 and 60 s, alone (24) | 0 | **24** (43 to 56 dB) |
| ... under a simple song (24) | 19 | **24** (29 to 50 dB) |
| ... under a real recording, hum at -34 and -24 dBFS (24) | **13** | **3** |
| Real power-line hum, 3 minutes: alone / simple song / real recording | not run | 56.7 dB / 47.5 dB / 0 dB |
| `mains_hum_removes_wandering_hum` (20 cases, app lab music, -22 dB) | did not exist | 20 of 20 (20.2 to 32.3 dB) |
| 44.1 kHz and 96 kHz (one hum case, one bass case each) | not run | hum -20.9 dB, bass 0.00 dB, both rates |

### The app's own QA harness, Hum Null only (`counterwave_qa_harness --gates 2,7,9 --only hum`)

109 of 121 checks pass. All 12 failures are hum that was left in:

| Gate | Now | The CounterWave chat's last report |
|---|---|---|
| 9: real 50 Hz hum, no dropout / 0.1 s / 0.5 s dropout | 19.2 / 19.5 / 20.3 dB taken out | not listed |
| 9: real 60 Hz hum, no dropout / 0.1 s / 0.5 s dropout | 27.4 / 26.7 / **0 dB (FAIL)** | not listed |
| 9: bass with real hum under it (two cases) | bass 0.00 dB, hum **0 dB (FAIL)** | "not found" as well |
| 7: hum on a full mix, light -25 / medium -15 / heavy -5 dB | **0 (FAIL) / 0 (FAIL)** / 30.7 dB | 15.58 / 24.73 / 36.15 dB |
| 2: 30 s hum song, -15 dB, bass and kick in the same band (mark 10 dB) | **0 dB (FAIL)** | 2.96 dB (1.3.1: 12.38 dB) |

The right-hand column was measured by that chat on hum that is exact to the sample clock. The left-hand column is on hum
that wanders (see section 5). The old engine was not run on the wandering hum in this harness.

### The whole test program

`counterwave_tests`: 228 test cases, 24,920 checks, 0 failed (Linux, 33 minutes).

## 4. NOT good enough

- **Hum in a full mix is mostly left in.** With bass and kick on the same pitch the hum is only proven when it is about
  5 dB under the music. At 15 and 25 dB under, nothing is removed (gate 7). Under a real recording 3 of 24 (before: 13).
  The reason: it needs two clear hum lines, and the music covers them.
- Hum under a bass on the same pitch stays. The bass is safe.
- It takes 20 to 30 s of hum to see the drift. In a 10 s clip real hum is only reported.
- Hum that is exact to the sample clock stays, by design. Real mains never is; a computer-made test hum is.
- Harmonics above about 900 Hz are not removed. The old code went to the 20th harmonic (1000 / 1200 Hz).
- Still the same signal as hum, and would be taken: a held bass on exactly 50 or 60 Hz (or a multiple) whose pitch wanders
  slowly, with no rest for 20 s. Also notes with gaps under 40 ms that come back near the phase they left at, if their
  pitch wanders. Exact ones are safe.
- Files under 10 s, and lone steady tones off the mains grid, are handled the old way. Not looked at here.
- Slow, and it was before: 3 minute mono songs took 45 to 266 s through `counterwave_cli hum` (five runs, a 2-core
  machine that was busy). A 3 minute stereo song took 565 s; the old code 576 s on the same file. The new part takes
  0.9 s of that per channel.

## 5. Tests that were changed, and why

No mark was lowered. What changed is the hum that tests plant:

- `tests/qa_harness/SignalGenerators.h` (`addHum`) and `KeepGate.cpp` (`mainsHum`): the planted hum now wanders a few
  hundredths of a hertz, as the six real recordings do (`gen::gridWanderHz`). Before, it was exact to the sample clock.
  Exact hum is now left alone on purpose, so those gates would read 0 on a signal no power line makes.
- `tests/integration/test_engine_matrix.cpp` (`humAt`): the same, and the clip is 30 s instead of 12 s.
- `tests/integration/test_hum_warble.cpp` (`hum_engine_contract`): runs at -22 dB instead of -35 dB, and now also checks
  that -35 dB under the full mix is reported as "hum-suspected" and the song is untouched. Before, -35 dB was removed.
- `tests/integration/test_continuum.cpp`: the shared 10 s clip carries exact hum at -35 dB. Hum Null now reports it and
  does not propose it, and three checks say so. The chain test for hum is new: `continuum_removes_proven_mains_hum`
  (30 s, -22 dB, hum left -40.6 dB with the guards on). `continuum_skips_a_stage...` switches GLUE BUS on so there is
  still a stage after the rejected one.
- New: `tests/integration/test_mains_hum.cpp` (bass kept, hum removed, other sample rates, the limits, approved harmonics).

## 6. Files

New: `engines/hum/MainsHum.h`, `engines/hum/MainsHum.cpp`, `tests/integration/test_mains_hum.cpp`, this report.

Changed: `engines/hum/HumNull.cpp`, `engines/hum/HumNull.h` (comment), `engines/hum/SteadyHum.h` (comment),
`CMakeLists.txt` (two lines), the five test files in section 5, `tests/scratch/README.md`.

## 7. Not done, not tested

- Windows (MSVC) build and the Studio app: not built. Only the engine, the command line tool and the tests, on Linux.
- No listening. No real song of Steven's, and no Suno song. Whether AI songs carry mains-like hum at all is not known.
- Full QA harness (all gates, all modules): only gates 2, 7 and 9 for Hum Null were run.
- `core/validation` and `core/benchmark` plant hum that is exact to the sample clock. Not changed and not re-run; their
  hum rows will read "not removed".
- The CounterWave plugins (Hum Null plugin, Render) and Forensic Studio: not touched.

Lab scripts and raw logs are in the session workspace, not in the repo.
