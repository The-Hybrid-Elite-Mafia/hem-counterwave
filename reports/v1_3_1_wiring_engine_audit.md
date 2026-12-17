# v1.3.1: wiring and engine audit (2026-12-16)

Steven asked for a full audit of HEM CounterWave 1.3.0: fix known bugs, unwired UI and stale docs, check every rack
module, tab, button, CLI command and engine for dead or faked wiring, and verify every DSP engine end to end. Every
number below comes from the tests added in this release (`tests/integration/test_engine_matrix.cpp`,
`tests/studio/test_competition_lab.cpp`, `tests/studio/test_realtime_alloc.cpp`; Linux GCC 13 Release unless marked. The lab material differs in the last
bits between Linux and Windows maths libraries, so a few rows differ slightly between the two CI builds).

## 1. Bugs and unwired items found and fixed

| # | Where | What was wrong | Fix |
|---|---|---|---|
| 1 | COMPETITION LAB tab | Showed a fixed 12-row table copied from the Phase S run and told the user to run `counterwave_cli compete` in a terminal. | New `apps/studio/CompetitionLabModel` runs the real `core/competition` gap-repair and click-detection contests on a background thread (quick or full, with STOP), the tab shows every contender's measured scores and the verdict, and the same 5 files as the CLI are saved in `CounterWave_Competition_<UTC>` next to the song. Studio flag `--compete quick|full` for automation. |
| 2 | Validation table (`diagnostics::validationTable`) | 12 rows: dereverb, transient, comb and glue (v1.2.0 / v1.3.0) were missing. | 16 rows: all 15 Continuum slots plus the whole chain; the four new rows are "not validated" with their own lab numbers. |
| 3 | Status badge colour | `status == "validated"` missed "validated (held-out)", so declip and denoise, the only two engines that passed held-out validation, showed grey. | `diagnostics::tierOf()`: every "validated ..." status is green, "restricted" amber, the rest grey; tested. |
| 4 | RESTORE after switching on 14 / 15 / 26 | Space Reclaim, Transient Forge and Glue Bus are only scanned when they are on at ANALYZE. Switched on afterwards, RESTORE ran without them and said nothing. | RESTORE refuses with "14 SPACE RECLAIM was switched on after the scan ... press ANALYZE again". Tested. |
| 5 | "Allow generative" after ANALYZE | Same silent no-op for 06 ATMOS AIR REBUILD. | Same message ("was allowed after the scan"). |
| 6 | Diagnostic Assistant | Said "no CounterWave engine measures or removes reverb yet" (stale since v1.2.0); comb filtering and smeared attacks were never considered. | "Too much reverb" -> Space Reclaim, "hollow / phasey / comb" -> Comb Guard, "smeared / washed" -> Transient Forge; reverb words added. When the module is off the finding is "cannot check: not measured, switch it on and ANALYZE again", never "not found". Tested. |
| 7 | Continuum stage status | A stage the guards all but cancelled still read "kept, protected regions restored". | Every masked stage now says how much of the proposed change remains (by level), and "the Musical DNA / budget guards kept almost none of this repair" under 10%. Also in the JSON (`keptShare`). |
| 8 | Quick Clean header | Said "PHASE U". | Says "QUICK CLEAN". |
| 9 | `docs/STATUS.md` | Said 13 Continuum slots / 9 NOT BUILT (v1.0-v1.2 era). | Updated to 18 engine modules on 15 slots, 7 NOT BUILT, plus the 1.3.1 row. README, user manual and release notes updated. |

Checked and found honest (no change needed): all 27 rack rows; every toolbar, rack, plan, assistant, transport,
monitor and listening-lab button is wired to a model call; every CLI subcommand in `usage()` has a handler; the
SPECTRAL SURGERY tab says it is view-only; STEM VIEW sends stem work to QUICK CLEAN. The 7 NOT BUILT modules have no
unwired code behind them in `engines/` or `core/` (searched for alias / spectral-editing / dynamics-repair code: none;
gap repair is `engines/declick/GapArbiter`, already inside 01 IMPULSE ZERO).

## 2. Engine-by-engine verification

Each engine gets its defect planted into a known clean original, 48 kHz, every sample rounded to 32-bit float,
stereo. Checks: the detector finds it; bypassed, 0% and an empty approval are bit-identical; 25 / 50 / 75 / 100%
are finite, never change less as the strength rises and add no DC; at 100% the defect goes down against the clean
original. "Exact blend" = the 50% output is exactly halfway between the input and the 100% output.

| Engine (rack) | Planted defect | Change 25 / 50 / 75 / 100% (dB re song) | Exact blend | Defect before -> after |
|---|---|---|---|---|
| declick (01) | 3 clicks/s in a lab mix | -42 / -36 / -32 / -30 | yes | error -2.0 dB Linux, -1.3 dB Windows (12-13 clicks approved; the hi-hats hide the rest) |
| dethump (02) | low pulses on a voice | -37 / -31 / -27 / -25 | yes | error -3.5 dB Linux, -2.4 dB Windows |
| decrackle (03) | 200 crackles/s on a voice | -47 / -41 / -37 / -35 | yes | error -6.8 dB |
| defizz (04) | 4 dB band flicker above 5 kHz | -55 / -50 / -47 / -45 | no (strength scales the cut) | 4-20 kHz error -3.3 dB |
| air (06, generative) | low-pass at 12 kHz | -35 / -29 / -26 / -23 | yes | energy above 12.5 kHz: 49 dB short of the original -> 8.8 dB short (synthesised, labelled) |
| declip (07) | mix clipped at half its peak | -30 / -24 / -20 / -18 | yes | error -6.3 dB |
| denoise (09) | white hiss -30 dB on a voice | -45 / -39 / -36 / -33 | yes | error -6.2 dB |
| hum (10) | 60 / 120 / 180 Hz at -25 dB | -36 / -30 / -26 / -24 | yes | error -39.3 dB |
| stereo (11 / 21) | right channel polarity flipped | on / off only | n/a | restored bit-exactly |
| dereverb (14) | room, T60 1.2 s, diffuse tail | -22 / -17 / -14 / -12 | no | late-reverb error -1.8 dB |
| transient (15) | 25 ms pre-echo before every hit | -38 / -34 / -32 / -31 | no | pre-hit error (above 200 Hz) -2.4 dB |
| warble (17) | 10-cent independent harmonic jitter | -15 / -8 / -5 / -3 | no | jitter 18.7 -> 12.0 (dB of cents) |
| comb (19) | 2.3 ms comb, +0.25 | -24 / -19 / -15 / -13 | no | error -29.2 dB |
| glue (26, finish) | none (a finish) | -40 / -34 / -30 / -27 | n/a | loudness -19.00 -> -19.00 LUFS, peak -7.5 -> -7.8 dBFS |

Engines marked "no" scale a gain or a cut with strength instead of blending dry and wet; all of them still change
monotonically and add no DC. Not in the matrix: `spectral` (the Gentle / Deep auto-chain stages, covered by
`test_autochain.cpp`), `stems` (a session of the engines above, `test_stems.cpp`) and `neural` (needs the 4.3 GB AI
pack, which CI does not have; CI checks that ONNX Runtime loads).

**Real-time safety.** The engines are offline whole-song processors (`realtimeCapable = false`); the only real-time
path is the Studio's playback callback. A counting allocator in `studio_tests` measured **0 heap allocations** in 165
`render()` blocks driven through source switches, seeks, loops, pause / play, gain changes, listening-lab sources,
publishing tracks while playing and the end of the song.

## 3. Musical DNA and correction-budget guards

**As found (1.3.1 first pass).** Both guards compared every Continuum stage with the song as it came in. That song
contains the defect, so a perfect repair moves away from it: a perfect hum repair (the exact clean original) failed
the Musical DNA (intelligibility 2.0 x its limit), a perfect hiss repair went over the budget's 1 dB per-band limit
(10.6 x), and the guards cut declip and comb repairs to a third or less. Hum kept about 1%, hiss was rejected.

**Resolved (2026-12-17, Steven's spec gate 5 and his choice of "skip it and keep going").**
- *Footprint credit.* A repair's footprint is where the engine itself says the defect is: the sample spans of the
  clicks, crackles, clipped runs and pulses it repairs; the narrow lines (4 Hz) of the hum it nulls; the steady part
  of a denoiser's change (per frequency bin, capped at 1.5 x its median over time); for Space Reclaim the change in
  time-frequency cells where left and right were decorrelated; for a stereo or comb undo (exact, all or nothing) the
  whole change. The change inside the footprint is credited to the defect; the guards judge everything else exactly
  as before, cumulatively, against the original. Bounds: spans may cover at most half the song, at most 64 hum lines.
  Known weak point: a false-positive repair that stays inside its own footprint is credited too, so the detectors'
  own false-alarm tests (clean material left alone, gate 2) carry that risk.
- *Skip and keep going.* A stage the guards reject at every back-off step is skipped; later stages still run and are
  judged on their own (it used to stop the chain, so a false crackle rejection blocked hum and hiss behind it).
- *Still caught:* a 6 dB top-end cut and flattened drum attacks on clean music are rejected (gate 5), and on the real
  song Different Devils a 3 dB cut at 200-600 Hz is rejected by the budget (337% of its limit on the longest event).

Each engine run alone through HEM Continuum with the guards on (QA harness gate 5; Linux GCC 13 Release; "engine
alone" = the same case at 100% without guards):

| Engine | Stage result with the guards on | Raw change kept | Defect reduction with guards | Engine alone | Final DNA + budget |
|---|---|---|---|---|---|
| declip | kept | 100% | 2.47 dB | 2.47 dB | pass |
| declick | kept | 100% | 10.00 dB | 14.27 dB | pass |
| decrackle | kept | 100% | 3.55 dB | 3.55 dB | pass |
| dethump | kept | 100% | 4.50 dB | 4.50 dB | pass |
| hum | kept | 100% | 1.26 dB | 1.26 dB | pass |
| comb | kept | 100% | 13.99 dB | 13.99 dB | pass |
| denoise | kept | 100% | 6.50 dB | 6.50 dB | pass |
| dereverb | kept, protected regions restored, backed off to 35% | 31% | -0.00 dB (not gated: engine alone < 0.1 dB) | 0.06 dB | pass |
| transient | kept | 100% | 3.58 dB | 3.58 dB | pass |
| defizz | kept, protected regions restored, backed off to 50% | 48% | 0.87 dB | 1.31 dB | pass |
| spectral | kept | 100% | 0.16 dB | 0.22 dB | pass |
| warble | kept, protected regions restored, backed off to 35% | 18% | 0.55 dB | 8.65 dB | pass |
| stereo | kept | 100% | restored exactly | restored exactly | pass |
| air | kept, protected regions restored | 38% | 43.68 dB | 52.10 dB | pass |

Multi-defect song (clicks, clipping, 60 Hz hum, comb, 132 BPM): Continuum and AUTO RESTORE both bring it
13.5 dB closer to the clean original (SDR 10.1 -> 23.6 dB), final DNA and budget pass; AUTO RESTORE on a
clean song changes it by -53.2 dB re song.

Where the guards still keep only part of a repair, by design: Harmonic Integrity (warble) keeps about 6% of
its own improvement (the Musical DNA protects pitch and vibrato, and warble's real-song flags are unconfirmed by ear,
so it gets no footprint credit); Fizz Eraser and Atmos Air are backed off where the DNA protects the top end; Space
Reclaim barely moves the lab reverb on its own (under 0.1 dB, reported, not gated).

## 4. Competition Lab, first in-app runs

Quick run (48 kHz, voice + hi-hats, 2 gap lengths, 8 trials): 5.7 s on the 4-core build machine. Gap repair: no
contender met every objective, the lab abstains and LSAR stays. Click detection: the AR prediction-error detector
(current default) won. With 2 trials per cell (the test) LSAR qualifies and wins: the quick lab is small, which is
why the full run exists.

## 5. QA harness and DSP verification (`counterwave_qa_harness`)

Steven's spec (2026-12-17): audit from the raw source and the raw 32-bit float PCM, not from the docs; build a
mastering-grade, reusable QA harness; cross-check it independently in Python; prove every engine in CI.

**What it is.** `tests/qa_harness/`: an engine-agnostic core (signal type, meters, generators, adapter interface,
allocation counter, gates, JSON / Markdown report) and separate CounterWave adapters for all 17 engine folders plus
the real-time playback path. Guide and documented limits: `tests/qa_harness/README.md`. Every run writes
`qa_report.json` and `qa_report.md`.

| Gate | Checks |
|---|---|
| 0 | the harness's own meters against known answers (EBU Tech 3341 loudness, inter-sample true peak, THD+N, correlation): a wrong meter cannot pass a wrong engine |
| 1 | wiring: every control drives a real engine, nothing is a dummy |
| 2 | real work: bypass and 0% bit-identical, 0-25-50-75-100% finite and monotonic, no dry/wet cancellation, loudness-matched defect reduction, no top-end dulling, time-aligned, true peak not raised, clean material left alone; sweep, THD+N and IMD reported |
| 3 | 44.1 / 48 / 88.2 / 96 kHz, odd / prime / tiny lengths and block sizes, re-prepare mid-stream, repeatable reset |
| 4 | real-time safety: zero heap allocations in the playback callback, denormal input not slower than 1.5x, NaN / Inf / +100 dBFS give finite output and the engine recovers |
| 5 | the chain guards: the multi-defect song gets better, a clean song is left alone, every repair is kept and not neutered, real damage is still caught |
| 6 | threads: instances on separate threads agree with one thread, parameter changes from another thread while running (ThreadSanitizer in CI); the float64 dump for the Python cross-check |

**CI.** `.github/workflows/build.yml` runs every gate on Windows MSVC and Linux GCC, gates 0 / 1 / 4 / 6 under
ASan+UBSan, gates 0 / 4 / 6 in a new TSan job, and the Python cross-check (`verify_reference.py --qa-dump`: NumPy /
SciPy recompute RMS, peak, true peak, LUFS, DC, correlation, null, SDR, THD+N and Bark levels of every dumped signal
in float64; agreement to about 1e-8 dB; true peak against the harness's own interpolator rebuilt from its spec to
1e-6 dB and against SciPy's polyphase resampler to 0.25 dB).

### Bugs found by auditing the source and by the harness, all fixed

| # | Where | What was wrong (measured) | Fix |
|---|---|---|---|
| 10 | every engine, Continuum, clean chain | One NaN / Inf sample spread over the whole song (Glue Bus, Hum Null); the clean chain hung on +100 dBFS / NaN input. | Non-finite samples read as 0 at every engine / Continuum / chain entry (`FiniteInput`). |
| 11 | Glue Bus | One +100 dBFS spike raised the whole song about 17 dB (loudness match). | True-peak ceiling; the loudness target ignores overs. |
| 12 | Continuum | A partial-strength stereo fix (crossfade) cancelled a polarity flip and comb-filtered a delay fix. | Stereo and comb fixes are all or nothing. |
| 13 | Continuum | A rejected stage stopped every later stage. | Skipped; later stages run (Steven's choice). |
| 14 | Continuum guards | Correct repairs counted as damage (hum kept 1%, hiss rejected). | Footprint credit (section 3). |
| 15 | Hum Null | A looped kick's steady comb lines were removed as hum; hum under a bass line was missed. | Comb-tooth check; mains family proven by lines on exact 50 / 60 Hz harmonics. |
| 16 | Hum Null | The lines of a sample-exact loop were offered as steady tones. | Exact-loop detector; then only 50 / 60 Hz grid lines can be hum. |
| 17 | Hum Null | -150 dBFS rounding lines of a 32-bit float test tone were fitted, adding -104 dB of new content. | Tones under -120 dBFS are reported only. |
| 18 | Noise floor | A held sung note passed as hiss and lost 12 dB. | Tone-peak test and a 3 dB/octave colour limit on the floor. |
| 19 | Noise floor | Hiss on clips under 8 s was never confirmed (edge blocks). | Short clips are judged on the blocks whose window lies inside the file; 3 s and up confirmed. |
| 20 | Declip | 10 clicks louder than the clip level hid all 575 clipped samples. | Fallback: the most frequent exact plateau level at half the peak or more. |
| 21 | Declip | A 19 + 20 kHz twin tone (repeats every 48 samples) had 6000 single peaks "repaired". | An exactly repeating waveform is repetition, not clipping. |
| 22 | Pop Surge (dethump) | LSAR fill over 50-65 sample pulses in a vibrato voice made the error worse (+2.7 dB); 88.2 / 96 kHz repairs made pulses worse. | Half-sine template subtracted first (music under the pulse kept); AR order scales with the rate. |
| 23 | Harmonic Integrity (warble) | A G3 voice's harmonics were invisible (prominence window); the resynthesis drifted out of time. | +-5 bin window; leaky phase back to the original. |
| 24 | Comb Guard | A 0.25 comb on a full mix scored 19.9 against a bar of 20. | Bar 15 (rahmonic and persistence tests still guard). |
| 25 | Gentle chain / stems | Files under 4096 frames failed; a stem session at 0% was not bit-exact. | Pass-through; exact bypass. |
| 26 | Playback | NaN reached the audio device; a new song played on from the old position. | Non-finite output silenced; opening a song stops at its top. |
| 27 | Musical DNA | A held note's vibrato read as a tempo, so a warble repair "changed the tempo" and was rejected. | A tempo needs an autocorrelation peak 1.5 x the mean of its range. |

### Per-engine results (full harness, Linux GCC 13 Release, all gates)

Gate 0-6 result: **1122 of 1122 gated checks passed**, 187 measurements reported; Python float64 cross-check 61 of 61 signals agree (largest difference 5e-9 dB).

| Engine | Model | Artifact delta (loudness-matched) | Clean null | Clean Bark max | True peak in -> out | Allocations | Rates / blocks / determinism | Bypass + 0% exact | Monotonic | Faults (NaN/Inf/+100 dB) | Denormal ratio |
|---|---|---|---|---|---|---|---|---|---|---|---|
| declick | offline | 5.68 dB (dB error vs clean) | -80.3 dB | 0.00 dB | -1.00 -> -1.00 dBTP | 14638 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.55 |
| dethump | offline | 4.74 dB (dB error vs clean) | -71.5 dB | 0.00 dB | -9.69 -> -9.69 dBTP | 250722 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.86 |
| decrackle | offline | 3.32 dB (dB error vs clean) | -54.3 dB | 0.02 dB | -10.82 -> -10.82 dBTP | 38080 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.48 |
| defizz | offline | 1.36 dB (dB error 4-20 kHz) | untouched | 0.00 dB | -5.80 -> -6.90 dBTP | 290 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.95 |
| air | offline | 75.66 dB (dB shortfall of the 12.5-20 kHz band) | untouched | 0.00 dB | -3.22 -> -2.87 dBTP | 14857 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.99 |
| declip | offline | 2.75 dB (dB error vs clean) | untouched | 0.00 dB | -3.36 -> -2.67 dBTP | 137 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 1.00 |
| denoise | offline | 6.52 dB (dB error vs clean) | untouched | 0.00 dB | -11.03 -> -11.12 dBTP | 48293 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.99 |
| hum | offline | 12.38 dB (dB error vs clean) | untouched | 0.00 dB | -1.04 -> -0.97 dBTP | 29434 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.58 |
| stereo | offline | restored exactly (dB error vs clean) | untouched | 0.00 dB | -1.00 -> -1.00 dBTP | 62 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 1.04 |
| dereverb | offline | 0.18 dB (dB error vs clean) | untouched | 0.00 dB | -1.20 -> -1.23 dBTP | 265 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 1.02 |
| transient | offline | 3.67 dB (dB error >200 Hz in the 30 ms before each hit) | untouched | 0.00 dB | -2.63 -> -2.63 dBTP | 505 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 1.11 |
| warble | offline | 7.95 dB (dB of the median harmonic-pair jitter (cents, the warble analyser's measure)) | untouched | 0.00 dB | -7.74 -> -8.08 dBTP | 2331684 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.90 |
| comb | offline | 15.85 dB (dB error vs clean) | untouched | 0.00 dB | -1.12 -> -0.95 dBTP | 6883 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.98 |
| glue | offline | 2.12 dB (LU spread of 3 s loudness) | -20.9 dB | 0.56 dB | -1.00 -> -1.00 dBTP | 582 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 1.01 |
| clean | offline | 0.32 dB (dB error 4-12 kHz) | -73.7 dB | 0.03 dB | -1.00 -> -1.02 dBTP | 65527 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.95 |
| stems | offline | 0.59 dB (dB error vs clean) | -58.7 dB | 0.07 dB | -0.96 -> -0.96 dBTP | 139466 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 0.94 |
| neural | offline | 6.21 dB (dB error vs clean) | -107.4 dB | 0.00 dB | -11.08 -> -11.24 dBTP | 51 (offline, not a real-time path) | yes / yes / yes | yes | yes | clean | 1.07 |
| playback | realtime | n/a (dB error vs clean) | untouched | 0.00 dB | -0.68 -> -0.68 dBTP | 0 in the audio callback | yes / yes / yes | yes | yes | clean | 1.95 |

Measurement signals through each engine at 100% (reported, not gated). A 32-bit float test tone measures about -150 dB, so the change in brackets overstates small distortion; the Glue Bus is a compressor (a finish, off by default) and adds -68 dB THD+N on a steady sine; the AI Rebuild row is the white-noise stand-in, not the networks.

| Engine | Sweep magnitude deviation | Sweep latency (samples) | THD+N out (change), 997 Hz | IMD out (change), 19+20 kHz | Harness time |
|---|---|---|---|---|---|
| declick | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 15.8 s |
| dethump | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 51.4 s |
| decrackle | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 125.6 s |
| defizz | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 32.9 s |
| air | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 26.5 s |
| declip | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 167.7 s |
| denoise | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 55.5 s |
| hum | 0.00 dB | 0 | -152.95 dB (0.00) | -149.48 dB (1.36) | 128.7 s |
| stereo | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 9.9 s |
| dereverb | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 49.0 s |
| transient | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 93.8 s |
| warble | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 169.1 s |
| comb | 0.00 dB | 0 | -152.95 dB (0.00) | -149.51 dB (1.32) | 62.0 s |
| glue | 0.17 dB | 0 | -68.16 dB (84.79) | -71.67 dB (79.17) | 33.1 s |
| clean | 0.00 dB | 0 | -152.93 dB (0.02) | -151.29 dB (-0.45) | 74.4 s |
| stems | 0.00 dB | 0 | -152.93 dB (0.02) | -151.29 dB (-0.45) | 252.7 s |
| neural | 0.00 dB | 0 | -116.86 dB (36.09) | -149.02 dB (1.81) | 24.3 s |
| playback | 0.00 dB | 0 | -152.95 dB (0.00) | -150.84 dB (0.00) | 3.5 s |

### Second-opinion tests on a real song (Different Devils, 3:43 Suno WAV)

Another Claude session audited a private copy and proposed two checks:
- *A 3 dB cut at 200-600 Hz must be rejected:* rejected by the correction budget (worst item 337% of its limit).
- *Fake hiss above 6 kHz should be removable:* the guards are not the blocker (a found hiss repair is credited and
  kept), but our noise-floor engine does not confirm that hiss: under the song's dense hi-hats it cannot be told
  apart from the hats' own steady texture, so it abstains and the song is untouched. A whole-song lower-tail test
  that did find it there also took lab hi-hats for hiss and made the error 6 dB worse, so it was dropped and a
  regression test pins that (`denoise_never_worsens_hiss_under_hats_and_leaves_40s_of_clean_music_alone`).

### CI

Every push of PR #24 runs windows-msvc, linux-gcc (with the ASan+UBSan pass) and linux-tsan, each with the QA harness and the Python cross-check, and uploads the qa_report files as artifacts: https://github.com/The-Hybrid-Elite-Mafia/hem-counterwave/pull/24/checks
