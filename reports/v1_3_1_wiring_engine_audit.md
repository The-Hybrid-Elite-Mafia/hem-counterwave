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

Each engine run alone through HEM Continuum with the guards at their defaults (as AUTO RESTORE does):

| Engine | Stage result | Left by the guards | Defect |
|---|---|---|---|
| declick | kept (Linux: protected regions restored, about 95% left) | 95-100% | -1.6 dB Linux, -1.2 dB Windows |
| declip | kept, protected regions restored, backed off to 50% | about 30% | -2.0 dB |
| comb | kept, protected regions restored, backed off to 35% | about 22% | -1.9 dB |
| hum (-40 dB) | kept, protected regions restored | about 0% | 0.0 dB |
| denoise (hiss -45 dB) | rejected: over the correction budget (band) | 0% | 0.0 dB |

**Finding (behaviour unchanged, now reported):** both guards compare against the song as it came in, so they cannot
tell a real steady defect from damage. For the hum test even a perfect repair (the exact clean original) fails the
Musical DNA (intelligibility 2.0 x its limit); for the hiss test a perfect repair goes over the budget's 1 dB
per-band limit (10.6 x). Inside Continuum and AUTO RESTORE, hum and clear steady hiss are therefore effectively not
repaired, and the guards also cut declip and comb repairs to a third or less. The engines on their own
(`counterwave_cli hum` / `denoise` / `declip` / `comb`) apply them in full. Changing that means letting the guards
credit a confirmed defect (the budget already does this for hum lines, the DNA does not), which would also let hum's
known false positive (long held plucked notes, "experimental" in the validation table) through. That is a product
decision, so it is left as is and pinned by `engine_matrix_guards_cancel_hum_and_hiss_repairs_and_say_so`.

## 4. Competition Lab, first in-app runs

Quick run (48 kHz, voice + hi-hats, 2 gap lengths, 8 trials): 5.7 s on the 4-core build machine. Gap repair: no
contender met every objective, the lab abstains and LSAR stays. Click detection: the AR prediction-error detector
(current default) won. With 2 trials per cell (the test) LSAR qualifies and wins: the quick lab is small, which is
why the full run exists.
