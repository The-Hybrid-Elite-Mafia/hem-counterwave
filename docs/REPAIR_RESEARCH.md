# Repair research: what each repair must do

## WHERE IT STANDS FOR STEVE (2026-12-25)

**Off in this version, not fixed:**

- **Fizz Eraser: parked** until there is a real fizzy song to test on.
- **Space Reclaim: dropped.** It did not take enough of the room out.

Nobody can switch them on. Their checks are shown as OFF and are not counted. Their code is kept.

**Sibilance Zero is ON for vocal stems and for full mixes.** Its limit: the new stereo part only helps when the hi-hats are panned away from the
singer. With centred hats it still fails, and on 5 real songs it could not find the singer and fell back to the old way. On 6 more real songs (below) it was the same: the old way,
the plain line, did all the work.

**Sibilance Zero leaves drum hits alone on full mixes (new, the owner's go of 2026-12-25).** Counted against the stems of 11 real full mixes, sounds turned down:

| real full mix | real S before | after | drum hits before | after | neither before | after |
|---|---|---|---|---|---|---|
| 1 | 23 | 23 | 11 | **0** | 0 | 0 |
| 2 | 31 | 31 | 7 | **2** | 0 | 0 |
| 3 | 13 | 13 | 0 | 0 | 0 | 0 |
| 4 | 11 | 11 | 1 | 1 | 0 | 0 |
| 5 | 29 | 29 | 6 | 6 | 0 | 0 |
| 6 | 51 | 51 | 0 | 0 | 0 | 0 |
| 7 (looked at only after the rule was fixed) | 18 | 18 | 0 | 0 | 0 | 0 |
| 8 | 54 | 54 | 0 | 0 | 0 | 0 |
| 9 | 28 | 28 | 0 | 0 | 8 | 7 |
| 10 | 62 | 62 | 0 | 0 | 0 | 0 |
| 11 | 46 | 46 | 1 | 1 | 0 | 0 |
| **all** | **366** | **366** | **26** | **10** | 8 | 7 |

Four more mixes without stems (nothing says what each sound was): 102 to 99, 28 to 27, 26 to 24, 0 to 0. Ten vocal stems of the same songs: bit for bit the same with and
without the rule. The 10 drum sounds still turned down are long cymbal washes or hits that keep their level; by shape they cannot be told from an S. Not judged by ear.

**Your answers, and what came of them** (no pass mark was changed)

| | question | your answer | done |
|---|---|---|---|
| A | Smooth the test singer | yes | done. The clean song and the clean vocal stem now come back untouched |
| B | Same test song on Windows and Linux | yes | done |
| C | Measure Space Reclaim another way | no, dropped | switched off |
| D | A real fizzy song for Fizz Eraser | parked, song to come | switched off |
| E | False "Restored" message | yes, fix it | done. It says nothing was repaired and writes no _RESTORED file |
| F | Sibilance on a full mix | first dropped by mistake, then: back on | on, all its checks count |
| G | Gap Recovery | yes, if everything that passes still passes | on, inside Impulse Zero. Gate 7 numbers of Impulse Zero, Pop Surge and Crackle Matrix are the same to the last digit, and its own check in gate 1 passes. Where a click hits both channels, the app's output is now sample for sample what the gap contest picks |
| H | Haze depth | leave it | not touched |

**Still wanted:** a real fizzy song.

**Two mistakes of this branch, found by testing on real songs and drum loops, fixed the same day:**

- **Resonance Guard** took the 7th overtone of a held chord in a real song for a whistle and turned it down by 17 dB for 3 seconds (item 7).
- **Alias Guard** took clicks on an exact tempo for the copies a bad converter leaves. Two of 75 clean drum loops were changed by about -8 dB (item 22).

Branch `repairs-clean-start`. Written before the repair code was changed, kept up to date as each repair is worked on.
For every item on the "what's broken" list: the published method, how the leading restoration tools are described to
do it, and the plain requirement the code is checked against. Sources are at the end.

Status words used here: **looked up** = read in the source named; **standard** = textbook method, source named;
**guess** = my reading, not confirmed by a source.

The pass marks are the ones already in the test set and are not changed: defect down at least 3 dB, at least 70% of
the engine's own improvement kept by the safety checks, music harmed by no more than 0.5 dB, a clean song changed by no
more than -60 dB.

**The Windows and the Linux test run used to test different songs. Fixed on 2026-12-25 with the owner's OK (answer B).** Four lines in the test-song makers drew
two random numbers in one expression (click size and sign, crackle size and length, pop size and sign, the sibilance band). C++ does not fix which of the two is drawn first; the
Linux compiler draws the left one first, the Windows compiler the right one. So from the same seed the two runs got clicks, crackles and pops of different sizes in different
places. Now each number is drawn on its own, and both runs draw the song Linux always drew. **Windows numbers from before that day belong to the other song** and cannot be compared
with later ones. The unit tests still have such lines of their own; the repairs are checked in both orders before a push.

## Where the work stands (2026-12-25)

"Passes" = every check of that repair in the damage test set (gate 7) passes with the marks unchanged. Nothing on this branch has been judged by ear.

**Windows, run 51835332239 (commit f73302d, with Gap Recovery on): 2 failed checks**, 127 when this branch started and 51 on the run before. Both are in one unit test,
`alias_guard_leaves_everything_else_bit_identical`: Alias Guard changed a clean vocal stem. Every gate has 0 failed checks (340 of 340 in gate 7; 4 NOT BUILT, 2 modules OFF). Linux gives the
same result. The cause is fixed in the commits after it (item 22); the Windows run of that is still to be read.

### In the app and tested

Gate 7, whole chain with the safety checks on, light / medium / heavy damage, dB nearer to the clean song. The mark is 3 dB everywhere.

| repair (list item) | checks | numbers |
|---|---|---|
| Impulse Zero (11) | 10 of 10 | 10.7 / 29.9 / 35.7 |
| Pop Surge (2) | 20 of 20 | 6.1 / 9.5 / 9.1; full mix 3.8 / 7.2 / 9.4 |
| Crackle Matrix (9, 17) | 20 of 20 | 24.2 / 14.1 / 10.1; full mix 8.0 / 7.2 / 6.0 |
| Atmos Air Clean (4) | 20 of 20 | haze 3.4 / 4.0 / 4.8; shimmer 3.9 / 5.1 / 6.5 |
| Atmos Air Rebuild | 10 of 10 | 47.6 / 35.7 / 39.0 |
| Clip Rebuild (10) | 10 of 10 | 3.8 / 3.6 / 3.5 |
| **Sibilance Zero (5, 18), vocal stem** | 10 of 10 | 4.1 / 10.0 / 7.6 |
| **Sibilance Zero (5, 18), full mix** | 10 of 10 | **8.2 / 4.7 / 5.4** |
| Noise Phantom (3) | 20 of 20 | 5.9 / 6.7 / 6.6; full mix 3.2 / 4.0 / 5.2 |
| Hum Null (8) | 30 of 30 | 27.8 / 36.2 / 41.2; under an 808: 9.1 / 20.3 / 26.6; with drop-outs: 6.4 / 17.2 / 28.9 |
| Phase Architect | 10 of 10 | 7.7 / 55.7 / exact |
| Spectral Surgeon (21), new | 40 of 40 | 6.7 to 51.2 |
| Transient Forge (12) | 10 of 10 | 4.2 / 4.1 / 3.9 |
| Harmonic Integrity (6) | 20 of 20 | 6.6 / 6.9 / 6.8; 6.4 / 6.8 / 6.8 |
| Alias Guard (22), new | 30 of 30 | 9.0 to 69.4 |
| Codec Recovery (13) | 10 of 10 | 20.5 / 24.5 / 33.3 |
| Dynamic Integrity (23), new | 30 of 30 | 7.8 to 33.3 (table in its section) |
| Resonance Guard (7) | 20 of 20 | 5.1 / 6.7 / 6.6; whistle 21.4 / 26.0 / 29.6 |
| Stem bleed (15, 19) | 10 of 10 | 10.9 / 9.9 / 7.5 |

AUTO RESTORE on a clean song (16) changes it by -70.0 dB (mark -60). The safety checks (20) leave every one of these repairs in and still throw out the five harmful changes of
gate 5. Gap Recovery works inside Impulse Zero.

### Off in this version, not fixed

| repair (list item) | why | checks not counted while it is off |
|---|---|---|
| Fizz Eraser (1) | parked until there is a real fizzy song. On the made-up full mix the fizz sits on hi-hat noise and could not be told from it | all 20 of gate 7 and its rows in gates 2 to 6. When last counted 6 to 12 of the 20 failed, and 1 in gate 2 and 2 in gate 5 |
| Space Reclaim (14) | dropped. 0.00 to 0.15 dB on all nine cases (mark 3 dB) | all 30 of gate 7 and its rows in gates 2 to 6. When last counted 18 of the 30 failed, and 1 in gate 2 and 2 in gate 5 |

### Every test that was changed on this branch

No pass mark was lowered and no check was deleted. Listed: what it was, what it is, why, and the result before and after.

**Test songs**

| # | test | it was | it is | why, and who said yes | result before | result now |
|---|---|---|---|---|---|---|
| 1 | the made-up singer in every test song (`SignalGenerators.h`) | top harmonic switched on and off at full level as the vibrato crossed 5 kHz | fades in over the last 500 Hz | the switching put real clicks into "clean" songs; owner's answer A | clean song through AUTO RESTORE -55.2 dB FAIL; clean vocal stem through the stem session -39 to -51 dB FAIL (mark -60) | -70.0 dB and -84.0 dB, both pass |
| 2 | clicks, crackle, pops, S noise (`SignalGenerators.h`, `DamageCases.cpp`, 4 lines) | two random numbers drawn in one expression | one at a time | Windows drew another song than Linux; owner's answer B | two songs | one song. The Linux song is the same as before |
| 3 | Dynamic Integrity row "vocal stem" (`DamageCases.cpp`) | used the *bass* stem: my mistake, a wrong number | uses the vocal stem | the row said vocal and was not | 3.57 / 3.28 / 3.30 (bass, first engine) | 13.85 / 13.90 / 13.94 (vocal, today's engine) |
| 4 | Alias Guard row "vocal stem, 24 kHz" | the same mistake | uses the vocal stem | the same | 38.2 / 38.2 / 38.2 (bass) | 62.5 / 68.0 / 69.4 (vocal) |
| 5 | Sibilance, full-mix rows only | lead vocal far under the band | lead vocal 1 dB over the band, as on finished songs [GS23] | owner's order, 2026-12-24 | 0.00 / 0.00 / 0.00 | 8.22 / 4.74 / 5.40, all from the repair work that came after |
| 6 | label test (gate 8) | gate 7's loud whistle | a song clipped beyond repair | the whistle is repaired now, so the test ran empty; owner's order, 2026-12-24 | did not run, then FAIL | passes since the app says "nothing repaired" |

**Checks**

| # | test | it was | it is | why | result before | result now |
|---|---|---|---|---|---|---|
| 7 | `denoise_removes_hiss_and_keeps_music`, two lines | the engine must do nothing on these two hissy sounds | do nothing, or lower the error by more than 3 dB | Noise Phantom can find that hiss now; owner's yes, 2026-12-24 | passed by doing nothing | passes, 3.30 and 3.80 dB better |
| 8 | hum unit test, the way the test itself takes the hum out | the old way of the engine | the way the engine does it now | it must copy the engine; the marks in it are the same | pass | pass |
| 9 | `diagnostics_reverb...`: "too much reverb" | checked by Space Reclaim | says "off in this version" and is not checked | Space Reclaim is dropped | pass | pass |
| 10 | rack count (`test_restoration_model.cpp`) | 15 engine slots, 7 NOT BUILT | 16 slots, 4 NOT BUILT, 2 OFF | three modules built, two switched off | pass | pass |
| 11 | "switched on after ANALYZE asks for a new ANALYZE" (same file) | tried with 14 Space Reclaim | tried with 15 Transient Forge | 14 cannot be switched on any more | pass | pass |
| 12 | rows of Fizz Eraser and Space Reclaim in gates 1 to 7 | run and counted | shown as OFF, not run, not counted. New: checks that nothing can switch them on | owner's order: "don't count their checks while they're off" | FAIL | OFF, **not a pass** |

The Sibilance row of gate 2 and the full-mix rows of gate 7 were switched off for some hours on 2026-12-25 because of the note that was wrong. They are back as they were, and they count.

**New tests** (nothing they replace): unit tests for every repair in this file (the last two, on 2026-12-25: `alias_guard_leaves_a_drum_machine_on_an_exact_tempo_alone` and
`steady_tone_leaves_the_overtones_of_a_held_chord_alone`; the code before the fix fails 6 of 36 and 21 of 24 of their checks), 40 checks for Spectral Surgeon, 30 for Alias Guard and 30 for Dynamic Integrity in gate 7.

---

## Item 8. Hum Null (mains hum)

**What hum is.** A set of steady lines at exact multiples of one fundamental near 50 or 60 Hz. Amplitude and phase hold
for many seconds. Mains frequency creeps by a few hundredths of a hertz. Music near those frequencies comes and goes
with the notes.

**Published method (standard; patents looked up).** Model the hum as a sum of harmonics of one fundamental, estimate
the fundamental and each harmonic's amplitude and phase, then *subtract* the model. Do not notch: a notch also removes
the bass that sits on the line and rings. Detection uses long-term averaging, because the line holds its phase and the
music does not. [P1][P2][G&R]

**What the repair must do.**
1. Find the hum by adding each line up coherently over many seconds, weighting quiet moments more than loud ones
   (weighted least squares). Judge a line against the noise *right at the line* (a fraction of a hertz), not against a
   bass note two hertz away.
2. Call it hum only when at least two lines share one fundamental near 50 or 60 Hz. One line alone is a steady tone, not
   a hum family.
3. Tell hum apart from a drum loop: a kick on every beat at 120 BPM puts steady lines on 60 / 120 / 180 Hz, but each
   has equally strong neighbours at the same spacing. Hum does not.
4. Follow the hum over time: one value where it is steady, a moving value where it drifts, separate pieces where it
   drops out and comes back. All harmonics drop out together, so they share the drop-out points.
5. Subtract only what was fitted, shrunk by its own uncertainty, and nothing where no hum was proven.
6. Leave a clean song bit-for-bit alone.

**Where 1.3.1 fell short.** It tested each line on its own in short windows, so a 60 Hz fundamental under a bass line or
an 808 never passed, and light hum showed only its 180 Hz line. A hum that dropped out was not found at all.

**Result (this branch, built to the six points above; GitHub Windows and Linux builds, QA gate 7, safety checks on).**
Full mix light / medium / heavy: 0.35 / 1.26 / 21.34 dB before, 27.77 / 36.16 / 41.23 dB after. Under an 808 tuned
around 60 Hz (new test): 9.12 / 20.32 / 26.56 dB. Hum that drops out and comes back (new test): 6.35 / 17.20 / 28.91
dB. Clean songs untouched. Nothing that passed before fails. Not judged by ear; test songs are synthetic.

## Item 3. Noise Phantom (steady hiss)

**Published method (looked up).** Ephraim-Malah MMSE log-spectral amplitude estimator with the decision-directed
a-priori SNR, driven by a noise floor tracked with minimum statistics (Martin) or IMCRA (Cohen). OM-LSA adds a
speech/music presence probability so the gain floor is only reached where the signal is absent. This family is the
reference because it leaves far less "musical noise" than plain spectral subtraction. [EM84][EM85][C01][C03]

**What the repair must do.** Learn the hiss floor from the song itself (no noise-only sample needed), follow it per
band, remove it with a soft gain that never opens and closes fast enough to chirp, and abstain when no steady hiss is
proven. Cymbals, breath and reverb tails are not hiss.

**Where 1.3.1 fell short (measured).** In a full mix the hiss was never confirmed, so nothing was removed (0 dB at all
three levels). The minimum tracker follows the troughs between hi-hat hits, which never fall to the hiss, and the rule
"40% of all bins must sit on a steady floor" cannot pass when music covers the floor most of the time. Given the true
hiss level, the engine's gain rule (decision-directed, alpha 0.98) still removed only about 2 dB in a mix: it holds
the gain open for half a second after every drum hit.

**What was built (this branch; switched on by the owner on 2026-12-24, see the end of this section).**
1. *Finding the hiss in the gaps.* Pooled over a band 1.5 kHz wide, steady noise holds its level from frame to frame
   within a fraction of a dB. A band whose quietest 30% of frames are that level (a plateau) has an exposed steady
   floor; the troughs between hi-hat hits keep decaying and spread far wider (measured: plateau 0.7-0.9 dB, clean music
   2.1 dB and up). The floor is accepted when plateau bands run up to the top of the spectrum over at least an octave,
   their levels lie on one straight line no steeper than pink noise, and the level is the same in each third of the
   song. The level is the average over the plateau frames (a noise print taken automatically in the gaps); it lands
   within 0.4 dB of the true hiss on every test case.
2. *Removing it.* Two-step noise reduction [P06]: the first gain cleans the frame, the signal-to-noise ratio is read
   again from the cleaned frame, and the final gain uses that. It follows drum hits without lag and closes between them.
3. *Stereo.* Hiss that is independent in left and right (the usual case) is cleaned in mid and side: music in the
   centre is absent from the side signal, so half of the hiss is exposed even while the music plays. The building
   blocks are standard [CMS][MWF]; this exact recipe is my own design, not taken from a paper. Hiss in one channel
   only, or identical in both, is cleaned per channel. A floor confirmed on one side only, when the other side is not
   clearly quieter, is not touched (no lopsided repair).

**Measured (Linux, QA gate 7, safety checks on, seed 31; unseen seeds 7 and 1234 give the same within 0.03 dB).**
Full mix, light / medium / heavy: 0 / 0 / 0 dB before, 3.19 / 4.01 / 5.20 dB after. Held voice unchanged (5.94 / 6.68
/ 6.58). Clean songs untouched; 0 false alarms on 304 clean test songs. 44.1 and 96 kHz: same results.

**How good can it get (fairness of the 3 dB mark).** An ideal gain mask that knows the true music and the true hiss
exactly, limited to the same 12 dB maximum cut, removes 3.5 / 4.6 / 6.2 dB on these three cases. So the light case
passes with little room (3.19 against a ceiling of 3.5); no blind hiss remover can do much better on it.

**Limits (not fixed).** Hiss that is not steady over the song (it rises or falls by more than 2 dB between thirds of
the song) is left alone in a mix. Hiss about as loud as a continuous hi-hat bed cannot be told from it and is left
alone. Pink hiss is found but less of it can be removed (2.0 / 2.5 / 3.1 dB), because most of it sits under the music.

**Owner's decision (2026-12-24): switched on.** With the new finder on, one unit test
(`denoise_removes_hiss_and_keeps_music`) failed on two lines. Those lines said the engine must do nothing on (a)
plucked strings with hiss 30 dB down and (b) a mix with hiss 10 dB down, written when "separating hiss from a hi-hat
bed is a known limit of this engine". The owner approved turning the finder on and changing those two lines to "do
nothing, or lower the error against the clean original by more than 3 dB". The engine gets 3.30 dB and 3.80 dB there
(and still does nothing on the mix with hiss 30 dB down). `hiddenFloorSearch = false` gives the exact 1.3.1 behaviour.

## Items 1, 4. Fizz Eraser, Atmos Air Clean (codec fizz, haze, shimmer)

**Published method (standard; no single paper for AI-codec fizz).** The defect is noise-like energy in the top octaves
that follows the music's envelope (so a steady-hiss model misses it) and is not harmonically related to it. The usual
tool is a tonal / transient / noise split of the spectrum: sinusoidal peaks and onsets are kept, the residual noise
layer above a learned floor is turned down. **Guess:** commercial "AI artifact" cleaners work this way; none publish
their method.

**What the repair must do.** Remove the noise layer in the affected band only, keep hi-hats and S sounds (real
transients and real air), work on a solo voice as well as a full mix, and change nothing below the affected band.

Fizz (item 1) is parked and switched off (below). Haze and shimmer (the two halves of item 4) are done; see below.

### Fizz Eraser (item 1): PARKED, not fixed (owner's decision, 2026-12-25)

**Off in this version. Nobody can switch it on and its checks are not run or counted.** The full mix never reached the marks, and a second
opinion (built and tested by the owner) did not pass either. It waits for a real fizzy song. The code is kept, with the work on held notes below; the
numbers here are from the last time it ran.

**Published basis (looked up).** No published fix for "frame-rate band-energy flicker" was found. The nearest
framework is modulation filtering: the level of each sub-band over time is itself filtered, here low-passed, and
the carrier is kept [At03] (abstract only). Papers on neural vocoders confirm the kind of defect ("short-term
fluctuation in high-frequency signals", metallic and hissing artifacts) but give no repair [SG21] (search summary
only). **So the method below is my own, not a published one.** The engine's own header says that this kind of fizz is
"not yet confirmed on a Suno recording". That is still so.

**What the test does.** `gen::addFizz` splits the song above 5 kHz into 1/3-octave bands with ordinary filters
(band = high-pass minus the next high-pass) and gives each band a new random gain every 8 ms (2 / 4 / 8 dB
standard deviation). Gate 7 then measures the waveform error against the clean song in 4-20 kHz.

**Where 1.3.1 falls short.** It only lowers single upward spikes (a band-frame over both neighbours); flicker goes both
ways, and the band filters turn the phase as well. Full mix: nothing found at any level. Held voice: 0.00 / 1.37 / 0.47 dB.

**A mistake of mine, corrected.** The first try (2026-12-24) ended with "light and medium are out of reach": the best
gain per band and moment, with the clean song known, gives only 2.5 dB on the held voice. That is true of band levels. It
is not the limit. A held note's harmonics can be put right one by one, level and phase, and that goes well past it.

**What was built** (`engines/defizz/SteadyHarmonics.*`). In single bands and moments a flicker cannot be told from the
sound. In a held note it can: turned to 0 Hz along the note's own pitch line, each harmonic is a steady line, and the
flicker is what shakes it.

1. The notes and pitch lines come from Harmonic Integrity's finder (item 6): 0.4 s or longer.
2. A note is fizzy only if all of this holds: harmonics from 5 kHz up shake by 0.35 dB or more, and three times as much as
   those at 1 to 3 kHz; neighbours shake together (a band flickers as a whole; breath and drums do not do that);
   harmonics an octave apart do not (tremolo and pumping move them all); the shake is quick and never repeats (a phaser
   or a filter sweep is slower, or comes round again).
3. Each harmonic from 4 kHz up goes back to its own level and phase averaged over +-60 ms, by what it does together with
   its neighbours. What one harmonic does alone is the singer's own and stays. What the low harmonics do in level stays too.
4. Under other sounds only the part that stands out of them goes. They are read half way between two harmonics, after a
   first pass has cleared the fizz from there. Loud hi-hats: less is taken out, or nothing.
5. The note is measured again. If it does not shake by a third less, it is left alone.

The old spike rule still covers everything outside such notes, unchanged.

**Safety checks (item 20).** Before, they threw out half and more of what little there was. Now the change is credited as
the repair only at harmonics of the notes found, only where the harmonic got steadier, only at its old average level and
only where it stands out of its surroundings. Seven repairs broken on purpose (too loud, too soft, slow and fast wobble,
random jumps, harmonics moved, bits cut out), alone and with a band 6 dB down: 42 cases. 16 were thrown out, 23 cut back to
half or less, 3 kept more (all three still nearer to the clean song than before). Four of the 42 came out slightly worse than the
fizzy song (0.1 to 2.3 dB more error).

**Gate 7, held voice, before and after (Linux; the marks are not changed).**

| fizz | defect drop before | after (mark 3 dB) | share kept by the safety checks (mark 70%) | music harm (mark 0.5 dB) |
|---|---|---|---|---|
| light (2 dB) | 0.00 | 7.80 | 100% | 0.01 |
| medium (4 dB) | 0.91 | 7.18 | 100% | 0.07 |
| heavy (8 dB) | 0.20 | 5.14 | 100% | 0.24 |

**Checked beyond the gate.**

- *Fizz made another way* (random gains put straight on the harmonics, 5 to 20 ms clock, no filters): 6.0 / 6.7 / 8.3 dB
  better, found in 18 of 18 notes, 44.1 to 96 kHz.
- *Hi-hats over the voice*, from quiet to very loud: +7.4 dB down to 0.0, never worse. A band 6 dB under the voice:
  2.9 to 4.3 dB better.
- *Clean sounds* (sung notes with vibrato, slides, breath and tremolo, stems, mixes, phaser, flanger, wah, compressors; 282
  songs and signals, about 1,900 notes): 2 called fizzy, both a filter jumping about at random, made up for this check.
- *Speed*, 4-minute stereo song: 18 s to look through a clean one; 2 minutes for the worst case, one fizzy note held all
  the way.

**Limits.** Only held notes (0.4 s or more) with harmonics over 5 kHz. Not touched: fizz on drums, hats, S sounds and short
notes. May be missed: heavy fizz on a very low voice (110 Hz), light fizz on a voice whose harmonics drift by 1 dB on their
own. An erratic random filter effect can be taken for fizz.

**The full mix: not fixed (6 checks, not counted while it is off).** In the test's mix the top end is hi-hat noise. The clean mix already moves by
7.0 dB from step to step there; with heavy fizz it is 8.4 dB. On the flicker's own clock against off it: 1.031 (clean) and
1.037 (heavy fizz). There is no steady harmonic to hold on to, and evening the bands out anyway made light fizz 8.9 dB
WORSE and changed a clean mix by -35 dB. Nothing is done there. Better on stems than on a mix. A real fizzy song would show
where the defect really sits.

### Atmos Air Clean, haze (item 4): built

**Published method (looked up).** Haze is a noise floor, so the method is the one for broadband noise: learn the
floor's spectrum from stretches where only the floor sounds, then turn each time-frequency cell down by how far it
stands over that floor. The restoration tools do the first step by hand ("learn" a noise profile from a few seconds
of pure noise) or in an adaptive mode that follows a floor that moves [RX-dn][AU-dn] (product manuals; search summary
only). The published automatic way to find the floor without being told where it lies open is minimum statistics:
the lowest the smoothed power of a band gets within a window is the floor, corrected for the known bias of a minimum
[M01] (abstract and summaries only; the bias formula of the paper was not read, the bias is measured on the song
instead, see step 4). Cohen's IMCRA [C01][C03] adds a check that signal is absent before the minimum is trusted.
The removal step is the decision-directed Wiener / log-spectral rule [EM84][EM85] in its two-step form [P06], the
same code the steady-hiss engine uses.

**What the repair must do.** Take the haze down by 3 dB or more of the error against the clean song (gate 7), in a
full mix with drums; leave hits, S sounds and held notes at their level; and change nothing in a song without haze.

**Where 1.3.1 fell short.** Stage 2 of the chain already had a haze rule: a running-minimum floor per bin, and a
subtraction above it. Two guards inside the rule switch it off in any song with a hi-hat: a bin is only trusted
when its level moves by less than 12 dB over two seconds, and every bin is kept for 150 ms after it rose. In the
test mix (about 52 hat hits in 12 s) nothing is left to act on: the engine alone removed 0.00 / 0.02 / 0.20 dB at
light / medium / heavy (mark 3 dB). Noise Phantom's finder does not take this haze either (it breathes and is
band-limited). Measured ceiling with the true floor known and the same kind of gain: about 3.3 / 3.8 / 4.4 dB at
a 7.2 dB cut, 4.0 / 4.7 / 5.5 dB at 12 dB. So 3 dB is within reach, but only with a floor that is found in the
gaps between the hits.

**What was built: a haze floor finder** (`engines/clean/HazeFloor.h`), used by stage 2 before the old rule.

1. The spectrum from 2 kHz up is cut into bands 1.5 kHz wide, stepped by 0.75 kHz. The level of each band is read
   frame by frame (43 ms frames, 11 ms apart).
2. In every quarter second the quietest 40% of the frames give the floor. They must be level with each other
   within 2.5 dB: a flat bottom. A hi-hat tail keeps falling; pooled noise holds its level.
3. The floor must always be there: no more than 8 dB over the lowest level the band reaches within 3 s either
   side, and at least -60 dB re the song in that band. A band counts when this holds for half of the song or more
   and the band looks like noise in the frames on its floor (spectral flatness 0.42 or more; noise gives 0.56 to
   0.76, the partials of a held note far less). The bands that count must run together over an octave or more and
   add up to at least -45 dB and at most -12 dB re the song.
4. The floor's spectrum, per bin, is the mean of the frames on the floor. Where a held voice sits in the band that
   mean is floor plus voice, so the floor is read from the dips instead: the lowest the bin gets within half a
   second either side (minimum statistics), scaled by how far the dips of pure noise lie under its mean; that
   ratio is measured on the band of the same song that looks most like noise. A median across 17 bins drops a
   partial that never moves. The floor's breathing is each band's floor track over time.
5. Removal: the two-step rule [P06], with one addition of our own: the decision-directed estimate lags a frame
   behind a drum hit and softened its first 40 ms, so it is never taken lower than the ratio read across the 13
   bins around the cell in the same frame. A cell at the floor comes down by at most 10 dB (Gentle) or 12 dB
   (Deep). **This depth is a sound choice and is the owner's call:** at the old Gentle stage depth (7.2 dB) light
   haze came down 2.9 dB, a hair under the 3 dB mark.
6. Where no floor is found, stage 2 does exactly what it did in 1.3.1 (tested: bit-identical).
7. Safety checks (item 20): what the haze rule took out of each cell is credited as the repair, cell by cell, and
   no more than that (`explainedChange`, `hazeAllowance` in `core/continuum/Continuum.cpp`). Everything else the
   spectral stages did is judged as before. Before this, the checks cut light haze back to 70% and threw the
   medium and heavy repair out ("stereo_corr": the haze is different in left and right, so taking it away changes
   the stereo picture, which is the repair itself).

**Result, QA gate 7, full mix, seed 31 (Linux; the Windows-order song gives the same numbers):**

| haze | 1.3.1 engine alone | 1.3.1 with safety checks | now engine alone | now with safety checks |
|---|---|---|---|---|
| light (-36 dB) | 0.00 dB | 0.00 dB | 3.36 dB | 3.33 dB |
| medium (-30 dB) | 0.02 dB | 0.00 dB | 4.01 dB | 4.01 dB |
| heavy (-24 dB) | 0.20 dB | 0.16 dB | 4.77 dB | 4.77 dB |

Music harm (drums, bass, tone, stereo; limit +0.5 dB): 0.004 / 0.018 / 0.061 dB. The undamaged original: no floor
found, -400 dB (unchanged). The spectral slot's failed checks: 18 to 13; no check that passed now fails.
Other seeds, final build, safety checks on: seed 7: 3.30 / 4.09 / 4.84 dB; seed 1234: 3.39 / 4.03 / 4.77 dB;
seed 99: 3.40 / 4.06 / 4.81 dB. Failed checks in the spectral slot: 17 -> 12, 18 -> 13, 18 -> 13.

**What the new unit tests found and what was changed** (`tests/integration/test_haze_floor.cpp`, a held voice with
a weak hi-hat every half second, haze at -36 / -30 / -24 dB):

- The first build softened the hits: inside them the song ended 0.7 to 0.9 dB further from the clean one than the
  hazy song was. Cause: the one-frame lag of the decision-directed estimate. With the across-frequency read of
  step 5 the hits keep their level within 0.09 dB.
- A song with noise in its first third only was read as haze (the song's own silence after it counted as a flat
  floor). Now a band is only open where it holds at least -60 dB re the song; that song is left alone.
- Where the held voice sat in the haze band (4 to 6.5 kHz) the floor read 5 to 6 dB too high: voice plus haze.
  With the dips of step 4 the floor is within 0.3 dB of the true haze on average (mean error 0.65 to 0.77 dB while
  the haze itself moves over 3 to 6 dB), and the repair there went from 1.3 to 3.3 dB (haze at -30 dB).
- Final numbers on that song: error 2-18 kHz down 3.7 to 6.6 dB (1.3.1 stage: 0.0 to 3.3 dB); found level within
  2 dB of the true one; change below 1.5 kHz under -87 dB re song.

**Clean songs.** 130 songs without haze (the QA clean songs of seeds 31 and 7, the QA songs damaged by every other
defect, 48 lab songs of 12 and 30 s): no floor found in any. Earlier prototype rules had found one in a clean held
voice with a steady noise-like top band and in two warble-damaged songs; the per-frame flatness test and the level
gates ended that.

**Cost.** About 1 s more on a 3 minute song (45 to 46 s for stage 2 on this machine); no extra memory to speak of.

**Known limits.**

- A deliberate, steady noise bed (tape hiss, vinyl noise, rain, a held noise sweep) has the same statistics as
  haze and is turned down like it. The same limit as Noise Phantom.
- Haze that is covered by music for more than half of the song in every band is not found (lab "mix",
  "plucked-string" and "hi-hats" songs with haze added: not found; they are left as 1.3.1 left them).
- Haze that is there for only part of a song, or that is fainter than -45 dB re the song, is left alone. So is a
  floor louder than -12 dB re the file: a file that is mostly noise (a noise or effects stem) is the sound itself.
- Under a dense, low held note (partials closer than about 100 Hz apart, no vibrato) the floor cannot be seen
  between the partials; the median of step 4 is then the only guard. Not measured.
- Not judged by ear. All numbers are on made test songs; no real AI-generated song with haze has been through it.

### The 1.3.1 shimmer rule and sung vibrato (items 4 and 19): the harm is fixed (2026-12-24)

**What was wrong.** Stage 2 cuts "metallic shimmer": a cell that stands well over its bin's usual level and is gone
within about 65 ms. A harmonic of a sung note with vibrato does exactly that in its bin, because it moves on to the
next one. So 1.3.1 cut the upper harmonics of any voice with vibrato. Clean sung notes, stage 2 alone, Gentle:

| clean voice | 1.3.1 | now |
|---|---|---|
| A3, vibrato +-15 cents, 5 / 7 Hz | -40.2 / -39.3 dB | -114.0 / -102.2 dB |
| A4, vibrato +-15 cents, 5 / 7 Hz | -33.8 / -31.3 dB | -108.0 / -103.7 dB |
| A4, vibrato +-50 cents, 5 Hz | -31.3 dB | -74.7 dB |
| slides of 4 semitones, A3 / A4 | -38.6 / -32.5 dB | -217.9 / -73.3 dB |
| the gate's vocal stem | -49.4 dB | -67.6 dB |

**Method (looked up).** Sinusoidal models follow a sound's partials by joining spectral peaks from frame to frame
within a limited step in frequency; a track that finds no partner "dies" [MQ86] (read through later papers and a
search summary). Vibrato is a known failure of the median-filter harmonic/percussive split this chain uses. Sung
vibrato runs at about 4 to 7 Hz and up to about a semitone either way (search summary).

**The fix.** Before a cell is cut, its peak is followed forwards and backwards. The next point is the strongest bin
within the furthest a vibrato of a semitone at 7 Hz can move in one frame; the track ends when that falls under half
of the cell. Eight frames together (85 ms) make it a harmonic, and it is left alone.

**What it costs.** Shimmer removal in the gate, engine alone: 0.45 / 0.74 / 1.10 dB before, 0.37 / 0.65 / 1.01 now
(mark 3 dB; failed before, fails now). On a voice: 0.27 / 0.89 before, 0.37 / 0.83 now. Haze unchanged.

**Tried and dropped.** Asking instead whether the energy around the cell only moved: worse on both sides (voices -41
to -60 dB, shimmer 0.02 dB).

**Still open.** Very wide vibrato (+-50 cents fast, +-100 cents) on a bright voice is changed by -43 to -55 dB, as in
1.3.1. That is the haze rule, not the shimmer rule: smeared harmonics are as flat as hiss in its window. A flatness
guard was tried and does not tell them apart. Not a gate case; not judged by ear.

### Shimmer (item 4, second half): built (2026-12-24)

**What it is in the test.** `lab::makeShimmer`: 40 short pure tones a second, 20 to 60 ms long, 5 to 14 kHz, at random
pitches and places, swelling in and out. That is "musical noise": isolated peaks and short ridges in the spectrogram that
no note accounts for (**looked up** [G98], [H17], search summaries). Whether the shimmer of a real AI song looks like this
is **not confirmed**: published work on AI music artifacts describes fixed spectral peaks from the upsampling layers [A25] and
gives no repair (search summary).

**Method (looked up).** Matching pursuit [MZ93]: find the tone that explains the most, fit it, subtract it, look again.
Symmetric atoms do not fit struck sounds, damped ones do [GV99] (search summary); that is used here to tell the two apart.

**Where 1.3.1 fell short.** Its shimmer rule turns single spectrogram cells down by a few dB; a 40 ms tone is spread over
dozens of cells and most of them never qualify. Engine alone 0.37 / 0.65 / 1.01 dB (mark 3).

**What was built** (`engines/clean/Sparkle.h`), before everything else in stage 2: each sparkle is fitted (start, length,
pitch, level and phase per channel) and that tone alone is subtracted. No filter, no gain: a hit at the same moment keeps
its level. A song is touched only after a proof: 10 "sure" sparkles in 20 s, more of them than struck tones, at pitches that do
not repeat like notes, together 12 dB or more under the song. The 1.3.1 rule still runs on what is left.

With every sparkle's place known, subtraction could take out 4.9 / 10.9 / 16.9 dB (seed 31) and 6.6 / 12.6 / 18.6 (seed 7).

| shimmer in the test mix, behind the safety checks | light -36 dB | medium -30 | heavy -24 |
|---|---|---|---|
| before | 0.37 | 0.65 | 1.01 |
| seed 31 | 3.95 | 5.12 | 6.52 |
| seed 7 | 3.52 | 4.79 | 6.82 |
| seed 1234 | 3.59 | 5.07 | 6.56 |
| seed 99 | 3.90 | 5.13 | 6.97 |

All 80 checks of haze and shimmer pass on these four songs. Haze is unchanged.

**Safety checks (item 20, shimmer part).** They refused the repair because the damaged song is their yardstick and the
sparkles were "missing". Credited now is, per sparkle and channel, the part of the change that is that very tone with that very
phase, no more than was subtracted. Four broken versions were run (12 cases): top end dulled as well, noise around each
sparkle gated, everything turned down during each sparkle, tones subtracted at the wrong pitch: 4 refused, 8 cut back to 18 to
57% of the change; none passed in full.

**Clean songs.** 0 of 143 clean signals touched (test songs and stems, plucks, hats, bells, glockenspiel, tambourine,
cymbal, shaker, birdsong, chip tunes, vibrato voices). A tambourine fooled an early version: its jingles are short tones too, but
struck; hence the "struck" rule.

**Not tuned to the test's own shape.** On the test mix, other shapes (bell, triangle, flat top, early top with a slow
fall), 3 to 120 sparkles a second and drifting pitch came down by 3.6 to 6.9 dB with a first, looser setting. That setting
took more out of the test mix (4.6 / 6.1 / 7.8 dB) but took real notes out of plucked strings and out of a bright, busy mix (up to 15 dB
worse). The one in the app never made any of 18 such cases worse (0 to 6.6 dB better).

**Known limits.** Sparkles under a hi-hat or between the harmonics of a bright voice stay (bright voice: 2.6 dB). In a busy, bright
mix light shimmer is not found at all. A song with shimmer takes longer to clean. Not judged by ear, not tried on a
real AI song.

**A fault of the first version, fixed 2026-12-25.** On a completely silent song every bin was as loud as the next one, so each
counted as a peak and was fitted: 3 s of silence took 8 minutes. GitHub's thread-checker job found it (AUTO RESTORE on silence ran past
its limit). A bin with no energy is no peak now: 0.12 s. Ten other odd songs (one click, constant offset, dither, white noise, a sine,
half silent, one side silent, very quiet, full-scale square) were timed; none is slow.

## Item 2. Pop Surge (thumps, low-frequency pulses)

**Published method (looked up).** A thump is a long low-frequency pulse added to the music. Godsill and Rayner separate
it with a template or an AR model of the pulse; Esquef's two-pass split-window method estimates the pulse shape from
the signal itself and subtracts it; a later open paper does the same with a non-linear filter. All subtract the pulse,
none high-pass the music. [G&R][E03][A20]

**What the repair must do.** Find each pulse, estimate its shape, subtract it, and leave kicks and 808s (which look
alike but are music) alone.

**Where 1.3.1 fell short (measured).** The detector is a matched filter in the whitened signal. It measures how
unlikely a pattern is, not how big it is. On the QA full mix, which is very predictable, it fired on 217 events per
channel in 12 s: nine in ten under -80 dBFS, the rest edges of synth waves and note changes. The roll protection
(5 or more events in 0.5 s = a drum roll, leave alone) then protected everything, the real pulses too: "0 to repair".
The clean-song check only passed because nothing was ever repaired. A second, smaller loss: only five pulse lengths
were tried, and a template 10% off in length lines up with one end of the pulse and loses half the evidence.

**What was built.** (1) Every candidate is fitted with the repair's own pulse model before it counts. A candidate
whose bump is under 1% (-40 dB) of the music around it is dropped. (2) A candidate is a pulse only if the bump
explains it and explains it clearly better than a level step (the alternative that fits a synth edge or a note
change). Everything else is reported as protected and never touched. (3) A candidate that marks only one end of a
long pulse gets a wider second fit and is moved onto the whole pulse. (4) The roll protection counts confirmed pulses
only. (5) 25 pulse lengths instead of 5. No detection threshold was lowered (K stays 12): at 0.75 K the engine
confirmed 1-2 false pulses per clean song, also on the real roll clip, so that was not kept.

**Result (QA gate 7, Linux; marks unchanged).** Full mix light / medium / heavy: 0.00 / 0.10 / 0.00 dB before,
**3.12 / 5.18 / 8.80 dB** now (mark 3.0), all kept by the guards, harm 0.00 / 0.06 / 0.24 dB (limit 0.5), clean song
untouched. Held voice: 5.12 / 5.07 / 4.93 before, 6.15 / 8.20 / 7.37 now. On two other random songs (seeds 7 and
1234) medium and heavy pass (4.25 / 7.72 and 3.16 / 6.46) and **light does not (2.43 and 2.06 dB)**. Reason, measured:
at "light" the quietest pulses sit under the drums and score 4-7 where the bar is 12, even with the exact pulse shape;
they are not separable from the music by this method without false alarms. Real clips in the repo (4 excerpts of one
Suno song): no sample changed, drum roll 33 of 33 candidates rejected by the shape test.

**Second look (added later on this branch).** The Windows test song (see the note at the top) has its light pops in
other places, and there the first version reached 2.92 dB (mark 3.0). The pops it missed were big and long: up to
1.4 times the music around them, 36-60 samples, scored 6-11.9 where the bar is 12, because a long pop looks to the
detector like the bass. What was added: candidates of 16 samples or longer that score between half the bar and the
bar are fitted with the pulse model too, and count only if (a) the bump is at least 8 times the music's own
prediction error (clean music reached 6.8 at most on every clean song tried), (b) it is at least 0.7 times the music
level around it, and (c) the music is about as loud before as after (the quieter side at least half the louder), so
an attack or a note start cannot qualify. Only the long templates run a second time, so detection takes 16% longer
(5.5 -> 6.4 s for a 12 s song).

Engine alone, light / medium / heavy, full mix. Windows-order song: 2.92 / 4.11 / 6.93 -> **7.38 / 5.71 / 9.32 dB**;
three other random songs 3.07 / 9.90 / 10.94, 4.06 / 6.68 / 12.09, **2.73** / 9.15 / 7.53. Linux-order song: 3.12 /
5.18 / 8.80 -> **3.80 / 7.21 / 9.45 dB**; three others **2.43** / 7.23 / 9.92, **2.06** / 6.81 / 9.69, **2.56** /
8.00 / 7.26. So light still fails on four of the eight songs tried: the pops left are smaller than the music around
them (0.57-1.0 times) or score under half the bar. With the safety checks on (Linux, seed 31) all Pop Surge checks
pass; on the other three Linux songs only the light check fails, with the numbers above. No second-look pulse on any
clean material tried: the clean QA mix (4 songs), 16 clean lab files, the 4 real clips.

**Known limit, as before.** On the dense lab "mix" material Pop Surge finds none of 12 long pops at 1.5-2.5 times
the music level, before and after this change.

**Behaviour change to know about.** Pop Surge now removes only events that look like a smooth bump. A strong event of
another shape (which 1.3.1 could fill by interpolation) is left alone and reported as protected.

**Not proven.** Not judged by ear. The test pulses are ideal half-sines, the same on both channels; real thumps
(plosives, edits, DC steps) have other shapes and were not tested, because the repo has no real recording with a known
clean original.

## Items 11, 9. Impulse Zero, Crackle Matrix (clicks, crackle)

**Published method (looked up).** Model the music as an autoregressive (AR) process; a click is where the prediction
error jumps. Replace the flagged samples by least-squares AR interpolation (LSAR) from both sides. Crackle is the same
with many small events, so the threshold must follow the local level and the model order must be high enough for
tonal music. [G&R]

**What the repair must do.** Catch quiet clicks as well as loud ones (threshold relative to the local prediction error,
not absolute), never flag drum attacks, and change nothing on a clean song. Item 17 (crackle changes clean audio) is
the same threshold problem from the other side.

**Impulse Zero, item 11: where 1.3.1 fell short (measured).** On the QA mix the quiet clicks it misses all sit 4-26 ms
after a drum hit. There the drum's own crack is as unpredictable as the click: the click stands only 2-7 times above
the music's prediction error in its channel, where the detector's bar is 8 and the app repairs from 12. With a perfect
single-channel detector at the app's bar the light case tops out at 2.60 dB (mark 3.0): 4 of the 10 clicks, holding
55% of the damage, are below it. Three things were tried and dropped because they also fired on clean music: a lower
floor for the noise scale (46 false repairs on clean lab material), a burst statistic over 2-6 samples (clean song
changed by -41 dB), and both together.

**What was built.** For stereo files the same detector also runs on the side signal (L-R)/2, at 1.5 times the
threshold (12, the level the app repairs from). Centre-panned music (kick, snare, bass, lead vocal) cancels there, so a
click that sits in one channel stands 9-39 times above what is left. A side event is given to the channel that shows
it and counts only if that channel's own statistic reaches half the threshold, the other channel shows less than half
of that, and nothing was found there or within one model order of it already. Mono, dual-mono and multichannel files
are untouched. Per-channel detection and the repair are unchanged.

**Result (QA gate 7, Linux; marks unchanged).** Full mix light / medium / heavy: 2.50 / 7.95 / 11.33 dB before,
**3.37 / 7.95 / 13.55 dB** now; clean song unchanged (-61.3 dB, as before). Four other random songs, light: 3.05 ->
7.90, 4.48 -> 4.96, 3.92, 6.43 dB. On clean material the side look added nothing: 0 events on 5 clean QA songs, 16
clean lab files and the 4 real clips.

**Known and not fixed.** (1) On one unseen song (seed 1234, heavy) the check "70% of the engine's own improvement
survives" went from 0.71 to 0.56 although the app's result got better (13.43 -> 14.54 dB): the bare engine repairs
every click from 8 up and reached 26 dB, the app only repairs from 12 up and leaves three clicks scored 9.6-11.7.
That gap is the app's own bar, not a guard cutting a repair. (2) A click the app leaves (8-12) stays in the model
of a repair next to it; on that song one 9-sample repair 5 ms after such a click came out with more error than a
click. Keeping those samples out of the model fixed that case (+1.6 dB) but cost 0.6 dB on two others, so it was
not kept. Both belong to item 20. (3) Clicks that are the same in both channels, or sit under hard-panned music,
gain nothing from the side look.

**Not proven.** Not judged by ear. Real songs with hard-panned percussion were not tested: a hard-panned hit shows in
the side signal as strongly as in its own channel, where it is judged by the same bar as before.

### Impulse Zero on the Windows song (item 11, second part): clicks in one channel, found by their shape (2026-12-25)

**What was wrong.** On the song the Windows run draws, the light case read 2.09 dB (mark 3). The clicks missed are 1 to 6
samples long, in one channel, 6 to 26 ms behind a drum hit, and quieter than the drum's own crack. The side look above
helps, but it still judges one sample at a time, and it replaces what lies under the click with a guess.

**Published method (looked up).** A matched filter instead of single samples: a click disturbs the prediction error of an
AR model of the music in a known pattern, and the filter adds that pattern up [V-tnp]. Detection with click templates
and a matched filter, joined with the usual AR detector, is reported to improve restoration [NC-tm]. One comparison
found a simple AR detector better than its matched-filter version [CTU22], so the filter is used here only where it was
measured to help: on the side signal. That one channel subtracted from the other keeps the clicks and drops the
centre-panned music is known practice for mono records played in stereo [AUD]. **Not found in a source, my own step:**
fitting the click itself by least squares in the side signal and subtracting it from the channel it is in.

**What was built (`engines/declick/OneSidedClicks.h`).** Stereo files only. Where the side signal's error peaks, an AR model
of the 13 ms on each side and the best click of 1 to 8 samples in it. It counts as a click only when all of this holds: 12 times
over the local level (the bar the app repairs from), at least 75% of what is unusual there explained, nothing much left
behind, all of it in one channel and none in the other (within 25%, or as far as the measurement itself can tell, never
more than 35%), not part of an evenly spaced row (a note), and not the edge of a pulse wave (the music comes back to
where it was). The click is subtracted; what was playing under it stays, and no sample outside it changes. The older search
runs on the song without these clicks **and** on the song as it came, so nothing clear it found before is lost. Where the
older search still sees a click at the same place, the defect is longer than the fit (a pop) and goes to the older repair.

**Numbers (Linux, whole chain with safety checks; marks unchanged).** Improvement in dB, light / medium / heavy:

| test song | drawn the Windows way | drawn the Linux way |
|---|---|---|
| 31 (the one in the test) | 2.09 / 5.66 / 11.09 -> **8.97 / 28.50 / 34.50** | 3.37 / 7.95 / 13.56 -> **10.07 / 27.39 / 34.21** |
| 7 | 5.28 / 32.58 / 35.83 | 8.08 / 34.35 / 36.61 |
| 1234 | 20.58 / 32.08 / 37.23 | 19.13 / 32.37 / 37.30 |
| 99 | 17.36 / 29.35 / 33.63 | 12.70 / 29.55 / 31.55 |
| 5 | 31.64 / 39.25 / 35.27 | 12.03 / 40.05 / 22.75 |

The safety checks keep all of it (share 1.00 or more in all 30 cases; the 0.56 named under "known and not fixed" (1) above
is 1.11 now). Clean song: -61.33 dB, as before.

**The engine's own lab, other clicks on other sounds (12 songs: sung tone, plucks, mix; clicks, pops, ringing hits).**
All 12 come out better than before, by 0.07 to 1.61 dB. Most of the damage there is long pops, which this does not touch.

**False alarms.** None on the clean test songs, stems, hard and part-panned hats, rim shots and saw bass, and the 4 real clips.

**Known limits.** (1) Mono files gain nothing. (2) A click in both channels, or panned part way, goes to the older search.
(3) A hard-panned digital tick of up to 8 samples in the music cannot be told from a click. (4) The search for clicks takes about twice as long.

**Found in 1.3.1, not changed:** raw narrow pulse waves (chip-tune synths, no filter) are damaged by the click repair: the change is
-4 to -50 dB under the sound, where -60 is the mark. The new part changes that by -1 to +1 dB. Told to the owner.

**Not proven.** Not judged by ear. No real song with real clicks was available. GitHub's Windows run (51715812587) reads 8.97 / 28.49 / 34.49 dB, the same as the Windows-order songs here.

### Crackle Matrix, items 9 and 17

**Published method.** (a) *Looked up, read in full:* Oudre's open reference implementation of the classic AR
declicker flags samples whose prediction error is over K times the error level, notes that one bad sample spreads
through the prediction filter over the next p error samples, and states that the whole process "is likely to provide
better results when iterated several times", because the first model is fitted to the damaged signal. [O15]
(b) *Abstracts only:* Niedzwiecki and Ciolek localise pulses by combining a forward-time and a backward-time
detector [NC13], and later judge a sample by its prediction error together with its leave-one-out interpolation
error, the difference between the sample and what its neighbours on both sides say it should be [NC17]. (c)
*Standard:* the repair is the joint least-squares AR interpolation of Janssen et al. [J86], which 1.3.1 already uses.

**What the repair must do.** Find 1-3 sample spikes also when there are hundreds a second, in a voice and in a full
mix; never take a drum hit or a voice pulse for one; change nothing on a clean song.

**Where 1.3.1 fell short (measured, QA gate 7).**
1. *It never iterated on the repaired signal.* Later passes refitted the model but still measured the error on the
   damaged signal, so every crackle went on hiding its neighbours. On the full mix 39% / 64% / 80% of the crackle
   samples (light / medium / heavy) never became candidates at all. Fed the true crackle positions, its own repair
   reaches 9.1 / 8.9 / 8.4 dB on the mix, so the 3 dB mark is fair and the loss was all in the finding.
2. *It asked one single sample to look wrong from both directions.* A 2-3 sample crackle shows its start from one
   side and its end from the other.
3. *On a clean mix it took centre-panned drum hits for crackle* and "repaired" them: clean song changed by -54.3 dB
   (mark -60). One channel alone cannot tell a hit from a spike.
4. *The roll protection swallowed real crackle.* On the held voice with light crackle the detector also fired on
   about 840 voice pulses per channel, the same in both channels; with those in the chain the whole file counted as
   one "drum roll" and all 3142 events were protected: 0.00 dB.

**What was built.**
- *The test:* for every position and every width of 1-3 samples, leave those samples out, estimate them from both
  sides, and ask how much of the surrounding prediction error that estimate explains. An added spike explains its
  whole footprint. A drum hit or a voice pulse does not: the samples after it follow from it, so leaving it out and
  interpolating gives it back; a noise burst leaves its footprint unexplained and is judged against that. Wider
  bursts must earn each extra sample. (The leave-out idea is [NC17]; the footprint scale and the width rule are this
  branch's own and are justified only by the measurements below.)
- *Iterated as in [O15]:* each of 4 passes runs on the signal with everything found so far repaired, strongest
  candidates first.
- *Stereo proof (this branch's own):* the test also runs on the side signal (L-R)/2, where the centre of the mix
  cancels. Every candidate, wherever it was found, is then filled in both channels and counts as crackle only if the
  fill removes 9 times more energy in one channel than in the other. What shows in both channels is the music and is
  left alone.
- *Bar:* 8 at the control's default (5 changed the clean mix by -53 dB, 6 by -61 dB, 8 by 0-3 samples per song). A
  file that is not stereo has no second channel to prove anything with and is judged at 12 (clean mono mix -63 dB;
  1.3.1 -52 dB).
- *The 1.3.1 test still runs, for the report only.* It is much the better finder of dense stereo bursts: 163 finds
  inside the real corrupted 153.3-154.2 s (6 outside), 92 inside the real clean drum roll, where the new test finds 0
  and 8. The bursts it protects are still listed as "protected-transient"; nothing it finds is repaired.

**Result, engine alone, light / medium / heavy (marks unchanged; 4 random songs in each draw order).**

| | 1.3.1 (seed 31, Windows) | now, Windows-order songs | now, Linux-order songs |
|---|---|---|---|
| held voice | 0.00 / 3.61 / 1.57 dB | 16.6-25.5 / 13.6-15.0 / 9.9-10.3 dB | 19.8-24.2 / 13.2-14.5 / 7.9-10.3 dB |
| full mix | 3.80 / 1.84 / 1.03 dB | 8.0-8.3 / 7.0-7.4 / 6.0-6.1 dB | 8.0-8.5 / 7.0-7.4 / 6.0-6.1 dB |
| clean voice | 6 samples changed | 0 samples | 0 samples |
| clean mix | -54.3 dB | 0-9 samples, -70.5 dB at worst | the same |

With the safety checks on (QA gate 7, Linux, seed 31): held voice 24.23 / 14.14 / 10.12 dB, full mix 8.14 / 7.21 /
6.03 dB, all of it kept (share 1.00), music harm 0.000 dB, clean songs untouched: 0 of the Crackle Matrix checks
fail (6 failed before). Real clips: drum roll 0 samples changed, drum hit 0, lead-in 8 samples (-83 dB), glitch clip 3
samples (-79 dB, just after the corrupted part; 1.3.1 changed 0 there). Clean lab files: 0-22 samples, -68 dB at
worst.

**Speed (measured on a busy machine, so only the ratio counts).** One 8 s stereo song: 1.3.1 about 4 s to scan; now
about 5-10 s, more the more crackle there is (the new test is quicker than the old one, but the old one still runs
for the report). Mono files are quicker than before (0.3-1.5 s against 2 s).

**Known limits.** (1) Crackle that is identical in both channels of a stereo file is left alone (it cannot be told
from a centre-panned hit); a mono file is judged on its own at the higher bar. (2) In the full mix 18-30% of the
crackles are still missed; they are the ones smaller than the music's own unpredictable part. (3) On the dense lab
"mix" (hi-hat noise throughout) the gain is nil: 41% -> 42% of crackles repaired, 5.2 dB both.

**Not proven.** Not judged by ear. The test crackle is 1-3 samples at one level per spike; real vinyl crackle, with
ringing tails, was not tested, because the repo has no real crackled recording with a known clean original.

## Item 10. Clip Rebuild (clipping)

**Published method (looked up).** A-SPADE / S-SPADE: the clipped samples are unknown but bounded (above the clip level
on positive flats, below on negative), and the true signal is sparse in a short-time spectrum. SPADE finds the sparsest
signal consistent with the samples that were not clipped. It is the open reference for declipping quality. [K15][Z19]

**What the repair must do.** Find the clip level even when only a few peaks touch it (light clipping), rebuild those
peaks consistently with the unclipped samples, and leave every unclipped sample alone.

**Second published method (looked up).** Autoregressive interpolation: model the signal around the missing samples as
an AR process and fill them with what the model expects (Janssen, Veldhuis & Vries [J86]). [MR24] calls it the state
of the art for filling compact gaps of up to 80 ms and treats clipping as the same problem with a bound: a clipped
sample is known to lie at or beyond the clip level. [Z21] is the survey and toolbox of declipping methods (abstract
read, not the full text).

**Where 1.3.1 fell short (measured).** Detection was not the problem: on the QA mix it finds the clip level and 38 of
the 42 clipped samples in the light case. The repair was. Sorted by the length of each clipped run:

| clipped run | A-SPADE (1.3.1) | AR model, expected value |
|---|---|---|
| 1-4 samples, QA mix | 1.4 to 2.2 dB | 3.2 to 4.3 dB |
| 65 samples and more, QA mix | 4.9 to 6.5 dB | about the same |
| 9-16 samples, held voice | 7.0 dB | 2.7 dB |

A one-sample tip of a drum hit is not sparse in a 21 ms spectrum, so the sparse model has nothing to hold on to. In
the light case every clipped run is 1 or 2 samples long, which is why light and medium were the weak ones.

**What was built.** After A-SPADE, clipped runs of one or two samples are rebuilt from an AR model (Burg, order 32,
fitted to 21 ms on each side, twice). Each such sample gets its *expected value given that it clipped*: the mean of
the model's prediction cut off at the clip level, never below the clip value and never above 1.5 times it (the bound
A-SPADE already had). Two things stay exactly as in 1.3.1:
- every run of three samples or more;
- single peaks in tonal music (the model predicts 20 dB or more of the signal around them: held voice, ringing
  string). The sparse model is the right one there.

Three choices were made by measurement, not by taste:
1. *Expected value, not the textbook least-squares fill.* On a sharp peak the prediction mostly falls short of the
   clip level, and least squares then returns the clip level itself, which is no repair: 1.1 to 2.8 dB on the QA mix
   against 3.2 to 4.3 dB. (The mean of a Gaussian cut off at a bound is textbook statistics. Using it here, sample
   by sample, is my own step and not taken from a source: a **guess** that the measurements above back.)
2. *Only runs of 1-2 samples.* On the synthetic QA mix the AR fill also wins on runs of 3-8 samples. On the four real
   Suno clips (clipped on purpose, so the truth is known) it loses there: 1.5 to 3.0 dB against 2.5 to 4.9 dB. On
   runs of 1-2 samples it wins on both: real clips 6.2 to 13.5 dB against 5.3 to 7.3 dB. Real music decided.
3. *Not in tonal music.* Without the 20 dB rule a lab voice clipped by 3 dB lost 1.5 dB against 1.3.1.

**Result (QA gate 7, Linux; marks unchanged).** Full mix light / medium / heavy: 1.37 / 2.28 / 3.18 dB before,
**3.79 / 3.57 / 3.45 dB** now; all of it kept by the safety checks (share 1.00); music harmed by 0.00 / 0.05 / 0.14 dB
(limit 0.5); clean song untouched. Three other random songs: 3.85 / 3.53 / 3.33, 3.03 / 3.34 / 3.28 and
3.78 / 3.05 / 3.43 dB: all pass, two of them by less than 0.1 dB.
Lab material, change against 1.3.1: voice 0.00 dB (nothing touched), plucks +0.3 to +3.2 dB, hi-hats +0.04 to
+1.9 dB, mix +0.05 to +2.2 dB. Never worse in any case measured.

**Not proven.**
- On the real Suno clips the total barely moves (0.00 to +0.07 dB). Loudly mastered music clips in long runs, and
  those are still A-SPADE's 1.3.1 result. The gain is on material with sharp isolated peaks.
- Heavy clipping is still only about 3.5 dB. The long runs need a better model than either of these two.
- Not judged by ear. No song that was clipped in real life (truth unknown) was tested.

## Item 12. Transient Forge (smeared drum hits)

**Published method (standard; patent looked up for pre-echo).** Locate the onset, then (a) suppress energy that arrives
before it (pre-echo) and (b) restore the attack-to-body ratio with a short envelope gain around the onset. [P3]

**What the repair must do.** Sharpen only hits that were smeared, by the amount they were smeared, and leave already
sharp hits alone.

**The patent in a little more detail (search summary only, the claims were not read in full).** [P3] finds where the
transient is, reads how wide the pre-echo is from how the energy develops before it, and turns the pre-echo down with
a ducking curve per frequency band that ends before the attack. Tonal parts are left alone. v1.3.1 already works this
way (percussive part split off first, four bands, the swell before each hit turned down to the band's background,
never deeper than 18 dB, never reaching the hit). The method was not the problem. Two numbers and the safety checks
were.

### What was wrong in 1.3.1 (measured, Linux, test song seed 31)

| smear | found | engine alone | after the safety checks |
|---|---|---|---|
| light (-12 dB re the hit) | 0 hits | 0.00 dB | 0.00 dB |
| medium (-6 dB) | yes | 3.65 dB | 3.65 dB |
| heavy (0 dB) | yes | 3.73 dB | 0.68 dB (cut back to about 17%) |

- **Light: not found.** The rise before a hit was followed back only to 20 dB under the hit's peak. A light smear sits
  lower than that for most of its length, so its slow part read 3-5 ms (the rule needs 5) and its energy read -19 to
  -23 dB re the hit (the rule needed -15).
- **Heavy: found and repaired, then thrown out.** The safety checks judged the whole change against the damaged
  input. Taking a loud smear away changes the level envelope in front of every hit, and that read as "voice
  intelligibility" damage (0.0309 against a limit of 0.02) and too much sample change. The repair got no credit for
  being inside the defect the module had found. This is the drum-hit part of item 20.

### What was changed

1. The rise is followed back to 35 dB under the peak (was 20), and a smear counts from -20 dB re the hit (was -15).
2. **New rule, so the looser numbers do not touch clean music: smear is a property of the song.** A codec or a
   generator smears every hit, and smears them alike. So in a band (a) at least half of the onsets must read smeared,
   (b) at least six of them, and (c) they must be smeared alike: the energy of the swell re its hit lies within 6 dB
   (later 8, see the end of this section) for the middle 80% of them. If not, they are taken for what was played (a flam, a ghost note, sung consonants that
   swell in) and nothing in that band is touched. Measured on the QA songs: smeared drums are 1.6 to 3.0 dB apart,
   sung consonants 10 to 13 dB apart.
3. **Where the hit starts.** v1.3.1 takes the steepest 1 ms jump that ends within 1.5 dB of the peak. A noise-like hit
   (a snare) can peak a few ms after it starts. Over a light smear that rule then put the start inside the hit on one
   of 30 hits in a unit-test song, and the hit's first millisecond was turned down. A jump of 13 dB in 1 ms that ends
   within 6 dB of the peak now also counts as the start.
4. **Safety checks (item 20, drum hits).** The change inside the slow parts the module found (plus 1 ms each side) is
   credited as the repair, the same way clicks, crackle, clipping and thumps already are. Everything outside is still
   judged in full. If the spans add up to more than half the song the credit is dropped, as for the others.

**Tried and dropped.** (a) "A hit dies away after its peak" (two versions, 20-40 ms and 50-80 ms after): a long
noisy snare and a short sung S die away the same way, so it either threw out snares or let the S sounds through. (b) Moving the hit's start earlier whenever a 2 ms average showed a
bigger step: cost about 1 dB on heavy smears (seed 31 heavy fell to 2.77 dB, under the mark). (c) Asking two bands to
agree on the start: the test's smear is the same in every band, so it does not separate anything.

### Numbers (Linux, whole chain with safety checks; marks unchanged: 3 dB, 70% kept, clean song -60 dB, harm +0.5 dB)

| test song seed | light | medium | heavy |
|---|---|---|---|
| 31 (the gated one), 1.3.1 | 0.00 | 3.65 | 0.68 |
| 31, now | 4.19 | 4.13 | 3.87 |
| 7, now | 4.65 | 4.73 | 4.51 |
| 1234, now | 4.78 | 4.92 | 4.89 |
| 99, now | 4.53 | 4.57 | 4.20 |

All of the engine's own improvement survives the safety checks at every level and seed (share 1.00). The undamaged
song comes out untouched (-400 dB). Music harm 0.00 to 0.03 dB.

**False alarms (scan of the clean and other-defect songs of the damage set, 210 songs per seed, Linux).**
With v1.3.1's rules 107 onsets in 22 songs read as smeared at seed 31 (for example 13 of 37 onsets on the clean QA
vocal stem). Now: 0 onsets in 0 songs at each of four seeds (31, 7, 1234, 99).

**A clean voice (found while checking, not on the repair list).** v1.3.1's Transient Forge, switched on for a solo
vocal stem, takes sung consonants that swell in for smeared hits and turns them down. Through the whole chain, safety
checks included, the clean QA vocal stem came out changed at every seed tried: -36.9 dB re the song (seed 31), -46.2
(7; the safety checks cut that one back in part), -34.2 (1234), -34.1 (99), with 22 to 42 findings. With rule 2 it is
untouched at all four seeds (0 findings), and so are the same stems with S sounds made 8 and 12 dB too loud, and the
eight other clean voices of the damage set. The module is off until switched on in the rack,
in v1.3.1 and now.

### Known limits

- With the truth known, the best a level repair of this kind can reach on this test is about 7.5 to 8.9 dB. The module
  reaches 3.9 to 4.9. 92% of the smear's error is above 6 kHz, and that is the band it repairs best.
- A song where fewer than half the hits in a band are smeared, or fewer than six, or where the smear differs a lot
  from hit to hit, is left alone (a short one-shot sample is never repaired). That is the price of rule 2.
- Rule 2 was shaped on the QA voices and proven on them and on a separate unit-test voice. A real voice whose
  consonants all swell in alike could still read as smeared. The module is meant for drums and mixes.
- The test's smear is made by a formula (each hit copied early through a noise kernel). No file smeared by a real
  codec or a real generator was tested. Not judged by ear.

### Windows result (GitHub run 51635011222, commit 0e10840): the gate passes, two of the three new unit tests do not

**Damage test set (gate 7), Windows.** All 10 Transient Forge checks pass: light / medium / heavy **4.19 / 4.13 /
3.87 dB** (before: 0.00 / 3.65 / 0.68), 100% kept by the safety checks, clean song untouched (-400 dB), harm 0.00 to
0.03 dB. Against the run before it: 0 checks that passed now fail, 4 that failed now pass. Failed checks in all
84 -> 80 (gate 1: 8, gate 2: 4, gate 5: 9, gate 7: 57, gate 8: 2).

**Unit set, Windows: 246 cases, 25,551 checks, 3 failed checks in 2 cases.** Both cases are new tests written with
this repair; every older test passes. The unit-test songs are drawn with the standard library's random shapes, which
differ between the Linux and the Windows compiler, so Windows tests other songs than Linux did (on Linux: 0 failed).

1. `transient_forge_finds_a_light_smear_on_a_drum_stem`, second song: 16 of 30 smeared hits found, error before the
   hits down by 0.39 dB. The mark written on the Linux songs asks for more than 0.5 dB (Linux read 0.88 and 2.15 dB;
   the first Windows song reads 0.83 dB). The repair helps there, by less than the mark. The mark is left as it is.
2. `transient_forge_leaves_sung_consonants_alone`, first song: **the module takes 22 sung S sounds for smeared hits
   and changes the clean voice by -34.3 dB re song.** The other two songs: nothing found, untouched. This is a real
   hole, not a test quirk: when a voice's S sounds happen to swell in alike, rule 2 ("smeared alike") lets them
   through. 1.3.1 did the same on every test voice (-34 to -46 dB); this code does it on one of the six voices tried
   across the two machines. The module only runs when it is switched on.

### The two Windows failures, fixed (2026-12-24, after the owner's go)

**The Windows songs can now be made on Linux.** A scratch copy of the Windows library's random-number order gives the
unit tests the very songs GitHub's Windows machine tests. It reproduced both failures to the last digit (16 of 30
hits, -0.39 dB; 22 findings, -34.3 dB). The unit set is run both ways from here on before a push.

1. **S sounds: a hit must stand out in time.** New rule: the hit's first 5 ms against the 3 ms before it, plus the
   same against the level 30-35 ms later. The median over a band's smeared onsets must be at least 7 dB. A drum hit
   jumps out of its smear and dies away; an S swells up to its own level and stays there. This is judged on the whole
   band's median, not hit by hit, so a long snare or a short S here and there does not decide it (that is what sank
   the earlier decay rules). Measured: 60 voices 0.5 to 3.8 dB; 18 voice readings with very short S sounds 1.6 to
   8.5 dB (those over 7 dB are 11 dB or more apart in level and fall to the "alike" rule); smeared drums at all
   three levels, alone and under a voice, 8.8 dB and up.
2. **Light smears: the loud hits were the ones being skipped.** A snare has a long body, so the same smear reads 0.5 to
   1.5 dB lower re the hit and fell just under the -20 dB floor; the share of hits found sat at 35 to 60% where the
   rule asks for 50%. The floor is now **-23 dB** (it could only be lowered because rule 1 above keeps voices out).
3. "Smeared alike" allows **8 dB** (was 6): at 6 real drum bands were turned away at medium smears.

| | before | now |
|---|---|---|
| unit test, light smear, Windows songs | -0.83 / **-0.39** dB (mark -0.5) | **-3.51 / -4.53 dB** |
| same, Linux songs | -0.88 / -2.15 dB | -3.30 / -4.73 dB |
| unit test, sung S sounds, Windows songs | 1 of 3 voices changed (-34.3 dB) | 0 of 5 changed |
| sung S sounds, more voices (scratch) | about 1 voice in 10 changed | 0 of 86 changed |
| light smear under a voice, 6 songs | 0 songs helped | 4 songs helped, 2.3 to 3.1 dB |
| gate 7, light / medium / heavy, seed 31 | 4.19 / 4.13 / 3.87 dB | the same |
| gate 7, seeds 7, 1234, 99 | 4.2 to 4.9 dB | the same |
| false alarms on clean and other-defect songs | 0 in 840 songs (4 seeds) | 0 in 840 songs (4 seeds) |

No mark was changed. The voice test got two more voices (seeds 2 and 47: on Linux they need rule 1), and its "one by
one" count switches the new rule off like the other song rules.

**Still true.** The smear and the S sounds in these tests are made by formulas. No real codec file and no real vocal
was tested. A heavy smear on a long, slowly dying cymbal does not jump and does not fall, so it is left alone.

## Item 13. Codec Recovery (echo / comb)

**Published method (standard; looked up).** An echo `y[n] = x[n] + g x[n-D]` shows as a peak at lag D in the cepstrum.
Estimate D and g, then apply the inverse filter `1 / (1 + g z^-D)`. [M-cep]

**What the repair must do.** Detect a light echo (small g), estimate D and g well enough that the inverse filter
cancels rather than adds an echo, and abstain when no echo peak stands out.

**Where 1.3.1 fell short (measured).** The cepstrum was averaged over frames with a plain mean. On a full mix a few
frames with a strong note at the same lag pull the mean down: the echo read 17-19% too small (0.15 read as
0.124-0.131), which put the light echo just under the engine's own evidence bar (z 13.2-13.8, bar 15), so it did
nothing. Medium and heavy were found but under-corrected.

**What was built.** The mean over frames was replaced by the median at each lag, the standard robust average. No
decision limit was changed. The echo now reads 0.134-0.139 / 0.284-0.293 / 0.587-0.596 for 0.15 / 0.3 / 0.6.

**Result (QA gate 7, Linux; marks unchanged).** Full mix light / medium / heavy: 0.00 / 15.83 / 14.41 dB before,
**21.40 / 25.76 / 32.95 dB** now, all kept, harm 0.00, clean song untouched. Seeds 7 and 1234 also pass
(22.69 / 32.17 / 37.74 and 21.15 / 29.50 / 40.77). 315 clean test files: 0 false finds. Full unit set 220 of 220.

**Not proven.** Not judged by ear. The test echo is one clean copy at a whole-sample delay; a real codec pre-echo or a
double-tracked vocal is messier and was not tested.

## Item 14. Space Reclaim (vocal room / reverb)

**Published method (looked up).** Late reverb as an exponentially decaying noise: Lebart's spectral subtraction
predicts the late-reverb power from the signal's own past with a decay constant from T60; Habets generalises it with
the direct-to-reverberant ratio. [L01][H07]

**What the repair must do.** Estimate the decay from the material, subtract only the predicted late tail, keep the
direct sound and early part, and work on a vocal stem as well as a full mix.

### Space Reclaim (item 14): DROPPED, not fixed (owner's decision, 2026-12-25)

**Off in this version. Nobody can switch it on and its checks are not run or counted.** It never reached the marks, and a second opinion (built and
tested by the owner) did not pass either. The code is kept. What was found while it was worked on:

**What 1.3.1 does on the test (Linux, seed 31).** The engine alone scores 0.00 to 0.15 dB on all nine cases (three
materials, three room sizes). At the light level it does not offer a repair at all.

**Test fairness, finding 5.** The gate measures the whole waveform error against the dry original (after matching
loudness) and asks for a 3 dB drop. A room remover of the published kind [L01][H07], and the commercial tools that
work the same way, turns the level down where the room is louder than the music. It cannot remove room sound that
lies under a note that is still playing, and the measure counts that part in full. With the truth known (the best
gain for every time-frequency cell, 2048-point frames), the most such a repair can score on the gate's own measure:

| material | light (0.8 s, -10 dB) | medium (1.2 s, -5 dB) | heavy (2 s, 0 dB) |
|---|---|---|---|
| vocal stem | 2.47 dB | 2.66 dB | 3.15 dB |
| drum stem | 3.39 dB | 7.16 dB | 6.95 dB |
| full mix | 2.68 dB | 4.46 dB | 5.03 dB |

(If both channels must get the same gain, which keeps the stereo image: 1.7 to 2.8 dB on the first five, 3.5 to 6.2
on the rest.) A repair that has to guess reaches a part of that; this engine's own lab test reaches about 40% of its
ideal mask. So vocal stem light and medium and full mix light cannot be passed by any repair of this kind, vocal stem
heavy and drum stem light only by a perfect one, and four cases (drum stem medium and heavy, full mix medium and
heavy) have real room.

**The other published method was tried and is not safe for music.** Delayed linear prediction (WPE, [N10]) predicts
the room from the signal's own past and subtracts it, so it can also take away room that lies under a note. Tried
outside the app (1024-point frames, 32 ms delay, 213 ms filter, both channels, 3 passes): it made the error WORSE on
seven of nine cases (by 0.5 to 7.1 dB), gained 0.3 to 0.6 dB on two, and changed the DRY original by -5.9 dB (mix),
-7.8 dB (vocal) and -17.7 dB (drums) re the song. A held note and a repeating drum pattern are predictable from their
own past, so the method removes them with the room. It is built for speech.

**Not changed.** The engine is exactly as in 1.3.1. Nothing is claimed for item 14.

## Items 15, 19. Stem bleed removal

**Published method (looked up).** Two families.

- *By level.* A Wiener filter per stem built from the other stems' power spectra and an estimated leakage matrix
  (Kokkinis; Pratzlich's kernel version; Seipel and Lerch's spectral-subtraction version). It turns a cell down by as
  much as the leak is estimated to hold. [K12][P15][S18]
- *By reference.* Learn the fixed relationship between the track the bleed comes from and the track it leaked into,
  then subtract the source through that relationship. Clifford and Reiss do it with adaptive filters and a delay
  estimate [CR11] (search summary only). iZotope RX De-bleed is described the same way from the user's side: two
  tracks aligned to within a few milliseconds, "Learn" finds the general relationship between them, then the bleed is
  taken out [RXDB] (manual page, read through a search summary).

**What the repair must do.** Estimate how much of each other stem leaks into this one, remove that much and no more,
and do nothing when the stems do not bleed (item 19). Where the leak is a fixed copy of a stem that is loaded, take
the copy itself out instead of turning the voice down with it.

### Status: built and in the app (2026-12-24). Item 19's last check still fails, for another reason (below)

**What the test does.** The vocal stem gets exact, time-aligned copies of the keys and the drum stems added at -24,
-18 and -12 dB. All four stems then go through the stem session (Gentle Clean). Scored on the waveform error against
the clean vocal stem.

**Where 1.3.1 falls short (measured, Linux, test song seed 31).**

| | light (-24 dB) | medium (-18 dB) | heavy (-12 dB) |
|---|---|---|---|
| bleed's error re the vocal stem | -5.9 dB | +0.1 dB | +6.1 dB |
| bleed stage alone | 3.36 dB | 2.71 dB | 1.67 dB |
| the four stages after it, alone | 0.00 dB | 0.00 dB | 0.00 dB |
| whole session (the gate's number) | 3.36 | 2.71 | 1.66 |

1.3.1 has the by-level family only. A gain per cell cannot take a leak out from under the voice, it can only turn
the cell down, voice and all; and the stage is held back on purpose (leak estimate from the 5th percentile, capped,
gain never under -18 dB). The more bleed, the less of it that method can reach.

**Item 19 (changes clean audio) is not the bleed stage.** On a clean stem set the bleed stage changes the vocal stem
by -357.9 dB: nothing. The -46.07 dB the check reads comes from the stages that run after it, each measured alone on
the clean vocal stem: click repair -40.9 dB, haze/shimmer -49.4 dB, sibilance and resonance nothing. Bass, keys and
drums stems are untouched (-86 dB or less).

- The click repairs are the real clicks in the test's voice (fairness finding 6, item 16). With the smooth voice:
  click repair changes nothing.
- The haze/shimmer stage changed the clean vocal stem by **-50.7 dB** with the smooth voice. That was the app, not the
  test, and as old as 1.3.1.

**The fix.** A "fixed leak" step (`engines/clean/FixedLeak.h/.cpp`) in front of the existing bleed stage, the
by-reference family. For every pair of stems and every 1/3-octave band it learns one complex number over the whole
song, c = sum(own x conj(other)) / sum(|other|^2), and subtracts c x other from the stem. The existing by-level stage
then runs on what is left. A band is used only when all of this holds:

1. cells: frames where the other stem is loud in that band (top 30%), bins where it is strong (the existing stage's
   own rule); first estimate from the cells where this stem is no louder than the other, second estimate from the
   cells where what is left after the first estimate is smaller than the modelled leak (this stem is quiet there);
2. the song is cut into 1 s blocks dealt round-robin into 4 groups; every group must give the same c within 25%;
3. in the quiet cells the leak must explain what is there: coherence at least 0.8;
4. the leak must be there wherever the other stem is loud: at most 10% of those cells may hold less than half of it;
5. c between -50 dB and -6 dB (above -6 dB it is the louder half of a shared part, not bleed);
6. a neighbouring band must have passed 1-5 with a c within 50% of this one.

Numbers of the first scratch version, rules 1-6 only (Linux, seed 31, subtraction at full strength; "drop" is the gate's measure, mark 3 dB):

| what was leaked | 1.3.1 | fixed-leak step + the existing stage |
|---|---|---|
| the test: keys + drums into the vocal, -24 / -18 / -12 dB | 3.36 / 2.71 / 1.67 dB | **16.00 / 25.52 / 23.14 dB** |
| vocal into the drum stem, -12 dB | 2.77 dB | 41.36 dB |
| keys into the vocal AND vocal into the keys, -18 dB: the vocal stem | 1.43 dB | 13.25 dB |
| same case: the keys stem | 0.54 dB | 0.77 dB |
| vocal into the keys, -18 dB: the keys stem | 0.51 dB | 0.78 dB |
| same case: the clean vocal stem | untouched | untouched (bit for bit) |
| clean stem set | untouched | untouched (bit for bit, 0 bands used) |

The two weak rows are the same thing: under a sustained part that shares its notes with the leak (keys under a
voice singing the same chords) the leak cannot be proven below about 1.3 kHz, so it is left to the old stage. Above
that it was found exactly (-18.0 dB) and removed.

**The false alarm that held it back.** Scan (first scratch version) of 144 stem sets with no bleed in them:

| stem sets with no bleed | sets | sets with a false alarm | worst change to a stem |
|---|---|---|---|
| test beds, 6 songs x 4 tempos x 8 / 12 / 30 s | 72 | 0 | none |
| the same played machine-tight (no human timing) | 24 | 0 | none |
| every stem an exact one-bar loop | 24 | 6 | -101.9 dB (far under the -60 dB mark) |
| two phase-locked drones an octave apart (110 Hz under a louder 220 Hz), never stopping | 24 | **24** | **-7.4 to -8.1 dB** |

Two locked synth layers an octave apart are, in the maths, the same thing as a leak: the lower one really does hold a
scaled copy of the upper one's partials. The step took those partials out of the lower layer. No bleed tool that only
looks at the two signals can tell the difference from the shared partials alone (**guess**: RX De-bleed would do the
same if asked; it is only run by hand). CounterWave runs this stage by itself in a preset, so it has to be stricter.

**The two rules that stop it.** For both, the proven c is carried over to the unproven bands from the nearest proven one.

7. *The leak must be heard alone.* A pair of stems is only accepted when there are moments (at least 0.25 s in all,
   in at least two of the four groups) where the other stem plays and this stem holds almost nothing but the modelled
   leak: after taking the model out of the whole frame, what is left is under a quarter of the leak. That is how an
   engineer knows bleed: the drums are in the vocal track while the singer is not singing. Two layers that always play
   together never give such a moment and are left alone. A sustained stem with real bleed is then left to the old
   stage, which is the safe side.
8. *A copy is not a stem with bleed.* If the proven leaks would explain more than 90% of a stem, nothing is
   subtracted from it (the heavy test case is at about 80%).

**One more step: the hidden bands.** Bands this stem's own sound hides all song long cannot pass rules 1-6 (the leak is
under the voice there). They are read from the moments the leak is heard alone, and used only when they fit there
(coherence 0.9) and agree with the nearest proven band within 50%.

**What the app does now.** The leak is worked out from the source stem as it came in and subtracted at stage strength
(Gentle 0.6, Deep 1.0; 0 stays an exact bypass). The 1.3.1 by-level stage then runs on what is left. One switch,
`ChainSettings::fixedLeak`; off = the 1.3.1 stage. The reported "estimated bleed" is the louder of the two readings.
The session's memory plan did not have to change.

| the gate's measure (mark 3 dB), whole stem session, Gentle | light | medium | heavy |
|---|---|---|---|
| 1.3.1, song 31 | 3.36 | 2.71 | 1.66 |
| now, song 31 | **10.93** | **9.92** | **7.46** |
| now, song 7 | 10.87 | 9.75 | 7.22 |
| now, song 1234 | 10.90 | 9.86 | 7.34 |
| now, song 99 | 10.90 | 9.84 | 7.36 |

Gentle can reach 8 dB from the subtraction alone (60% taken out); the rest is the by-level stage. On Deep the unit
test's error falls by 25 to 37 dB. All of the gate's engine improvement survives the safety checks (share kept 1.0),
harm 0.00 dB.

False alarms, scanned with the app's own code (songs with NO bleed: the test beds, machine-tight playing, exact
loops, the locked drones, locked octave stabs that start and stop together, two layers 5 cents apart, a stem that is
a quiet copy of another): **0 of 144 stem sets**. The drones that lost 7 to 8 dB to the first version are now left alone bit for bit.

**The clean vocal stem (item 19).** Two things after the bleed stage changed it:

- *Haze/shimmer, -49.4 dB: fixed, see "Shimmer rule and sung vibrato" under items 1 and 4.* Now -67.6 dB (smooth
  voice: -84.0).
- *Click repair, -40.9 dB: the real clicks in the test's voice* (fairness finding 6). Gone since the test voice is smooth (owner's
  answer A, 2026-12-25): the whole session now changes the clean vocal
  stem by -84.0 dB (mark -60) and the check passes.

**Known limits.** It needs the other stem loaded and sample-aligned: a leak
with a delay of more than a fraction of a millisecond (microphone bleed) is not found and stays with the old stage.
It assumes the leak is the same all song long; a leak that changes over time is only partly removed. Whether the
bleed in AI-separated stems is a fixed copy at all is **not known**: no real stem set was tested. Not judged by ear.

## Items 5, 18. Sibilance Zero (harsh S)

**Status: ON for vocal stems (2026-12-24) and for full mixes (2026-12-25, the owner's final word: an earlier note that dropped the full mix was wrong). Two parts work
together in a mix: see "In a full mix" and "Hats to one side" below. All the full-mix checks count.**

**Published method (looked up).** Split-band or spectral de-essing: detect S sounds by the ratio of energy in the
sibilant band to the whole voice, then turn down only that band, only while the S lasts, only by the excess. [M-de][AV]
The patent literature states the detection rule the same way: a sibilant is too loud when its level stands too high
against the long-term level of the non-sibilant voice, and the cut is the excess over that line. [SIB] (search
summary only). Mixing practice agrees: a de-esser is set on the vocal track, with a threshold only the loud S
crosses. [SOS-de] (search summary only)

**What the repair must do.** Reduce an S that is too loud to the level of a natural S, leave natural S sounds alone
(item 18), and tell an S from a hi-hat or a cymbal.

**Where 1.3.1 fell short.** Stage 3 of the chain marks every frame whose 4.5-12 kHz level stands 6 dB over that
band's own running median, so every S counts, natural or not, and every one is shaved a little: a self-limit then
holds the whole stage to 0.6 dB of loss per band over the song. Result: too-loud S sounds come down by 0.6 to
1.5 dB on a vocal stem (mark 3 dB), and a clean song is changed all the same (-41.4 dB on a clean vocal stem,
-58.6 dB on a clean mix; mark -60 dB). The safety checks keep all of it; the engine is the limit.

**What was built: the "line" rule** (`engines/clean/CleanStages.h`, `sibilanceGains`, `lineDb > 0`).

1. Body level: the mean power of everything from 100 Hz to 4 kHz over the frames within 20 dB of the song's loud
   level. The line lies 8.5 dB under it.
2. A sibilant is found by the 1.3.1 tests (noise-like, 50 ms or longer, holds a plateau, no drum hit at its start)
   with these changes: at most 0.4 s long; a voice within a quarter of a second (was: within 85 ms, which threw out
   an S in the breath before a phrase); a "drum hit" must be a jump of something real below 4 kHz (was: the faint
   low skirt of an S starting out of silence read as a hit and threw out about a quarter of the S sounds in the
   test voice).
3. Two tests tell an S from a struck sound: it swells and holds (the middle of its energy lies at least 38% of the
   way through it; a hi-hat or a pluck is loudest at its start), and its hiss falls away above 12 kHz (per Hz,
   what the burst adds in 13-16 kHz is at least 10 dB under what it adds in 5-10 kHz; a cymbal is as strong up
   there as lower down). A file with nothing above 13 kHz cannot show the second test: there every S is left alone
   and the report says so.
4. The sibilant is judged whole: its plateau level in 4.5-12 kHz against the line. Under the line: untouched,
   exactly. Over the line: the whole S comes down by what it stands over, at most 6 dB (Gentle) or 12 dB (Deep).
   The 0.6 dB self-limit is not used; the line is the limit.
5. Safety checks: the chain reports each S it turned down (start, end, how far over the line, the cut), and
   Continuum credits change inside those stretches in 4-13 kHz to the defect, the way it credits a click.

**Result with the rule switched on** (gate 7, shared slot, safety checks on; Linux order; dB the S error drops):

| | 1.3.1 | line rule, seed 31 | seed 7 | seed 1234 |
|---|---|---|---|---|
| vocal stem, light (S +4 dB) | 1.51 FAIL | **4.00** | 4.82 | 5.72 |
| vocal stem, medium (+8 dB) | 0.87 FAIL | **10.45** | 9.89 | 8.81 |
| vocal stem, heavy (+12 dB) | 0.59 FAIL | **7.86** | 7.02 | 6.02 |
| full mix, light / medium / heavy | 0.27 / 0.24 / 0.62 FAIL | 0.00 / 0.00 / 0.00 FAIL | same | same |
| clean vocal stem changes by | -41.4 dB FAIL | **-63.8 dB** | -64.7 | -64.5 |
| clean full mix changes by | -58.6 dB FAIL | **-400 dB** (untouched) | -400 | -400 |

Safety checks keep 100% on the stem. Heavy is under medium because Gentle stops at 6 dB per S and a heavy S stands
8 to 12 dB over the line. The Windows-order song gives the same stem numbers (scratch copy, order forced).

On clean songs, stage 3 alone with the rule on: 66 different clean songs (every clean test song of seeds 31, 7,
1234, 99 and 18 lab songs: mix, plucked strings, hi-hats) - nothing turned down in 65; in one (the seed 99 vocal
stem) three natural S sounds touch the line and move by under 0.05 dB (-74.3 dB re song).

New unit tests (`tests/integration/test_sibilance_line.cpp`, 5 tests, lab voice with S sounds laid over sung
notes): natural S untouched (-300 dB); loud S: 13 of 13 found, error down 6.5 / 11.3 / 8.5 dB Gentle and
6.5 / 13.2 / 18.5 dB Deep for S sounds 6 / 10 / 14 dB too loud; clean mix, hi-hats, plucks and voice untouched; a
file low-passed at 11 kHz left alone with the note; rule off = 1.3.1.

**Switched on (owner's go, 2026-12-24).** "I work from stems, so the vocal stem is the one that matters, and a
clean song has to come out untouched." The presets now ship with `sibilanceLineDb = kSibilanceLineDb` (8.5 dB).
With it switched off the stage is still the 1.3.1 rule, bit for bit (unit test).

**The test song's vocal level (owner's instruction, same day; pass marks unchanged).** In the test bed
(`gen::musicBed`) the lead vocal sat 19.7 dB under the mix (plain level; drums -1.7, bass -5.8, keys -14.7 dB re
the mix). No finished song is mixed like that. For the Sibilance Zero full-mix rows only, the lead vocal is now
put at the published normal level: **1 dB over everything else**, measured as the study measures it (A-weighted
level of the lead vocal over that of the accompaniment, where the vocal is sung; stretches more than 20 dB under
the vocal's loudest are left out). Source: Gerdes and Siedenburg, "Lead-vocal level in recordings of popular
music 1946-2020", JASA Express Letters 3, 043201 (2023) [GS23]: about 5 dB in 1946, about 1 dB since around 1975
(positive for country, rap and pop, around zero for rock, negative for metal).

- By that measure the old test song read -5.8 dB (vocal under the band). Now +1.0 dB.
- The vocal moved up 6.9 dB and everything else down 0.2 dB, so the song's level is the same. The S sounds
  belong to the singer and moved with the vocal.
- In plain level the vocal is now 12.8 dB under the whole mix (it was 19.7): this bed's bass and kick are heavy,
  and A-weighting, like the ear, counts them for less.
- The vocal-stem rows and every other row are bit for bit what they were.

Gate 7, Sibilance rows, Linux, seed 31, safety checks on (dB the error drops; mark 3 dB):

| | old song, rule off (1.3.1) | new song, rule off | new song, rule ON |
|---|---|---|---|
| vocal stem, light / medium / heavy | 1.51 / 0.87 / 0.59 | same | **4.00 / 10.45 / 7.86** |
| full mix, light / medium / heavy | 0.27 / 0.24 / 0.62 | 0.41 / 1.58 / 0.98 | 0.00 / 0.00 / 0.80 |
| clean vocal stem changes by | -41.4 dB FAIL | same | **-63.8 dB** |
| clean full mix changes by | -58.6 dB FAIL | -47.7 dB FAIL | **-400 dB** (untouched) |

So with the rule on: the stem passes at every level and both clean songs pass. The full mix still fails the 3 dB
mark at every level, also with the vocal at a normal level, and two "70% of the repair survives" marks (light,
medium) read zero because the rule does nothing there; heavy keeps its 70% mark. Spectral-slot failed checks on
the new song: 13 (rule off) -> 10 (rule on). Why the mix is not repaired: see the first known limit below.

**In a full mix (built 2026-12-25, `engines/clean/HatSibilance.h`).** In a mix a hi-hat lands on or next to most S sounds, and the rule above leaves
anything with a hit on it alone. No published method for S sounds *under* a hat was found (two searches; the usual advice for a finished mix is to de-ess the
mid channel only [iZ-m][SA-m], which helps only when the hats sit at the sides). What is built rests on the same known fact as the cymbal test above: a hat is as strong per Hz
at 13-16 kHz as lower down, an S falls away there. So:

1. The top end says how loud the hats are at every moment. What they hold in each band below is learned from the song's own hits (8 at least).
2. What is left in 4.5-12 kHz is searched in short windows (11 ms), because a long window smears a hat over the S beside it. An S holds for 45 ms or more (30 ms where a hat covers a part)
   at one level; a struck sound dies away; a riser grows; a wash is still there behind the next hat; a snare brings up 2-4 kHz too; eleven of a kind in four seconds are a shaker.
3. The line is 7.3 dB under the level of **500 Hz to 4 kHz**. On a lone voice that is the same line as before; bass and kick no longer lift it.
4. Only the S part of each band comes down, to the line, by at most 6 dB (Gentle) or 12 dB (Deep). The hats keep their level. An S within 0.2 dB of the line is left alone.
5. A song without hats (a vocal stem) goes through the old rule, bit for bit.

| gate 7, whole chain, safety checks on (Linux; the Windows song gives the same) | light | medium | heavy |
|---|---|---|---|
| full mix, before | 0.00 FAIL | 0.00 FAIL | 0.80 FAIL |
| full mix, now | **3.05** | **5.19** | **4.87** |
| vocal stem, now (unchanged) | 4.00 | 10.45 | 7.86 |

Clean full mix: untouched, bit for bit. On 14 other test songs (stage alone) light reads 2.5 to 5.3 (one of 14 under 3), medium 5.1 to 8.0, heavy 5.0 to 7.0; the clean mixes were
untouched but for one S at the line in one song (-70 dB).

Awkward drums added to clean songs (snares, claps, dull and bright shakers, dull and open hats, crashes, risers, brushed snares, rim noise; 8 songs, 17 or more hits each): untouched, except
one rim-noise hit in each of 3 songs (-44 to -58 dB of the song) and one moment of a crash in one song (-60 dB, through the old rule).

**Thin:** the light case passed by 0.05 dB on the gate song; with the zip's part (next) it is 8.22 dB.

**Hats to one side: the owner's zip (added 2026-12-25, `stereoSibilants` in `engines/clean/AutoChain.cpp`, made from c8ebdbf).** When the hats sit left or right of the singer,
the singer's own part can be worked out from the two channels: the place of a sound is side over middle, (L-R)/(L+R). The code finds the singer's place from the
sung notes and the hats' place from the top end, takes the hats out for *listening* only, looks for S sounds in what is left, and turns down the real mix there with one gain
for both channels. It acts only when at least three S sounds stand 3 dB or more over the line.

How the two parts share the work: the zip's part goes first. What it leaves (an S alone in a break of the voice, a song with one or two loud ones) goes to the hat finder
above, and no S is turned down twice. With centred hats, a mono file or a vocal stem it steps aside, and the older parts work alone.

| gate 7, whole chain, safety checks on, Linux; mark 3 dB | light | medium | heavy | clean mix |
|---|---|---|---|---|
| full mix, song 31 (the gate's own) | **8.22** | **4.74** | **5.40** | untouched |
| song 7 | 8.17 | 9.70 | 7.81 | untouched |
| song 1234 | 8.27 | 9.78 | 7.79 | untouched |
| song 99 | 7.10 | 8.93 | 8.00 | untouched |
| song 5 | 8.89 | 10.35 | 8.03 | untouched |
| *before the zip, song 31* | *3.05* | *5.19* | *4.87* | *untouched* |
| hats moved to the middle, song 31: zip alone | 0.00 FAIL | 0.00 FAIL | 0.80 FAIL | untouched |
| the same: both parts, as shipped | 3.16 | 5.27 | 6.87 | untouched |

All 20 Sibilance checks (stem and mix) pass on all five songs. The rows with the hats in the middle are a side test on a scratch copy, not part of the test set.

**The limits, plainly.**
- **The zip's part only helps when the hi-hats are panned away from the singer. With centred hats it does nothing.** There the hat finder has to do it alone; on three made-up
  songs it passed (3.16, 3.14 and 3.98 dB on light, just over the mark), and that is thin.
- **On 5 real songs the zip's part could not find the singer and fell back to the old way** (the owner's own test, not repeated here). So on real mixes, expect the fallback.
- What it did on a real mix (the owner's test on a mix of the "No Brakes" stems, with the version of c8ebdbf): 21 loud S sounds turned down, and the voice was the
  loudest thing up there on all 21.
- **On 6 more real mixes (2026-12-25, today's code) neither the zip's part nor the hat finder took hold** (0 hats tracked). The plain line did the work: 34, 38, 102, 28, 26 and 0 sounds, at
  most 6 dB each. Checked against the stems of two of them, 18 of 72 were drum hits. Since then the line leaves most of those alone (next).

**Drum hits in a full mix (added 2026-12-25 on the owner's go, `strikesLikeADrum` in `engines/clean/HatSibilance.h`; switch `sibilanceSparesDrums`).** The plain line asks
one more question before it turns a sound down, and only in a full mix:

- *Full mix or stem?* 30-70 Hz holds more than a tenth of what 150 Hz-4 kHz holds, and the file plays for at least 85% of its length. 14 real full mixes: -6.7 to +3.7 dB, at most 2%
  silence. 19 real vocal and backing stems: -15.3 dB or less. So a vocal stem is never asked, and ten of them came out bit for bit the same with the rule on and off.
- *Struck and dying away?* 4.5-12 kHz in steps of a few ms: the stretch within 6 dB of its peak is over within 43 ms and its first half is at least 1.5 dB louder than its second, or it is over
  within 55 ms and at least 2.5 dB louder. A hit that lies inside a sung S does not count: the attack of a hit was already kept, so only the rest is asked.
- *How it was counted.* A sound is called an S when the voice stems are louder than the drum stems at that moment in 4.5-12 kHz, a drum hit the other way round. The first version (55 ms and
  1.5 dB for all) lost 3 of 366 S sounds, so it was made tighter until it lost none. That was done on songs 1 to 6 and 8 to 11 of the table at the top; song 7 was only looked at afterwards.
- *Left over:* 10 drum sounds. They are 70 to 300 ms long or keep their level, as an S does. A rule for them would take real S sounds with it, so there is none.
- The hat finder and the zip's part are not asked: they already refuse short, struck sounds, and none of the real mixes used them.

Tests, all new in `tests/integration/test_sibilance_line.cpp` (no old test was changed): drum hits between loud S sounds, three songs: 22 of 36 hits turned down without the rule, 0 with it, 39 of 39 S sounds
in both; the same song without its bass is not a full mix and comes out bit for bit the same; the shape by itself on seven made-up envelopes.

**A fault in the zip's part, found and fixed here.** A shaker, a dull crash or a noise riser *in the middle* has the singer's place, so it was taken for an S and cut by up to 12 dB
(24 of 168 songs with awkward drums added changed by -26 to -39 dB of the song). Two rules stop that: the sound must have the shape of an S in short windows (starts and ends, holds for 55 ms
or more, first half as loud as the second, fewer than eleven alike in four seconds), and in the hat finder a sound is left alone when most of its kind are struck, not held.
Now none of the 168 changes, also with the added drums exactly in the middle. New unit test: `sibilance_line_leaves_noise_in_the_singers_place_alone` (12 of its 18 checks fail without the fix).

**A thin margin on the stem (test fairness note, tests not changed).** On the vocal stem a natural S (-8 +/- 2 dB
re the voice) and a "light" too-loud S (+4 dB) touch, so the light row only passes with the line set where this
test voice needs it (8.5 dB); at 9.0 dB a first stand-alone version of the rule already moved the clean stem on 3
of 5 seeds.

**Known limits.**
- In a full mix the voice cannot be measured on its own: guitars or synths that fill 500 Hz to 4 kHz lift the line, and a harsh S under them is left alone. The stem is
  still the better place for this repair.
- In a mix where the S is hidden by a hat for most of its length (about 1 in 10 in the test songs) it is missed.
- An S that shares its moment with an open hat or a crash is mostly missed too.
- The "falls away above 12 kHz" test was tuned on made S sounds (noise from 5 to 10 kHz). A real S that is
  bright above 12 kHz, or a vocal with a strong air boost, would be read as a cymbal and left alone. A dull
  cymbal or shaker (rolled-off top, but not cut off) that swells and holds could be read as an S.
- A file with nothing above 13 kHz is left alone by this stage.
- The 50 ms release of the cut reaches a little past the end of the S (measured -61 to -73 dB re song outside
  the S sounds, 80 ms edge left out).

**Not proven.** No real singer was tested in this repo; the owner's own runs on real songs are named above. Not judged by ear.

### Gate 8 label test: a song that really cannot be repaired (owner's instruction, 2026-12-24)

The label test needs a song where a restore runs and nothing is really repaired (the song changes by -60 dB or
less). It used gate 7's heavy whistle, which 1.3.1 found and then threw out. Resonance Guard now repairs that
whistle, so the test met no such song and its two checks ("the app must not say Restored", "no file may be named
_RESTORED") stopped running.

New song: the gate 7 test mix clipped at 2% of its peak. Nearly every sample is flat-topped, so what the peaks
were is gone and any rebuild is a guess. Clip Rebuild finds the clipping and proposes a rebuild; the safety checks
throw it out at every strength ("it damaged the music at every strength"); the song comes back unchanged
(-400 dB). Candidates that were tried and did not serve: clipped at 10% (rebuilt, -14 dB change), a 2 second
whistle (partly removed), a file of nothing but noise (partly removed), a clean mix (Impulse Zero changes it by
-62 dB). Clipped at 5% is thrown out as well; 2% was taken for margin.

Result (Linux): the self-check passes again, and the two checks run again and **fail**: after a restore that
changed nothing the app says "Restored. ... Removed: -400.0 dB re the song." and exports a file named
`_RESTORED`. The marks are the same.

**The app bug is fixed (2026-12-25, owner's answer E).** When no repair was kept, or what was kept changed nothing you could measure (-120 dB of the song), the app says NOTHING REPAIRED and
names no file `_RESTORED`: on screen, in one-press AUTO RESTORE, on the command line and in the assistant. Both checks pass.

## Item 7. Resonance Guard (ringing, whistles)

**Published method.** (a) *Product description:* compare the spectrum with its own smoothed envelope; narrow peaks
that stand above the envelope and persist are resonances; turn each down by its excess with a narrow dynamic cut.
[iZ] (b) *Search summary only, not read in full:* room resonances are suppressed by fitting a few high-Q peak filters
to them, with the programme itself as the measuring signal [D09]; feedback suppressors find a narrow line that
persists and place a notch on it [FB]. (c) *Standard:* a steady tone is followed from frame to frame by picking
spectral peaks and linking each to the nearest peak of the next frame (sinusoidal analysis, McAulay and Quatieri
1986) [MQ]. (d) *Standard filter theory:* a resonance `H = 1 + g*BP` is undone exactly by the peaking cut
`1/H`, which has the same centre and width.

**What the repair must do.** Two different defects share this module. *Ringing* is a narrow boost that never moves
and never goes away: find it, fit it, undo it. A *whistle* is one thin steady line added to the song for some
seconds: follow it and take it out while it lasts. Sung and played notes are narrow peaks too, but they move, die
away or come with partials, and must be left alone. A clean song must come out untouched.

**Where 1.3.1 fell short (measured, QA gate 7, the same on Windows and Linux).** Stage 4 works frame by frame on
43 ms frames 23 Hz wide, looks for one peak that stands alone, and may cut at most 12 dB.
1. *Ringing:* in any single frame the resonance is hidden by whatever music passes through it. Engine alone 0.01 /
   0.06 / 0.35 dB (light / medium / heavy); mark 3 dB.
2. *Whistle:* the line is lost whenever the music has a louder peak within a third of an octave. Engine alone 2.40 /
   5.07 / 5.22 dB.
3. *Safety checks (item 20):* they had no way to know that this change was the defect. The whistle repair was backed
   off to 35% and 25% and thrown out at heavy: 0.76 / 0.94 / 0.00 dB.

**What was built** (stage 4 of the cleanup chain; `engines/clean/ResonanceFit.*`, `SteadyTone.*`).
- *Ringing.* A resonance multiplies every frame of the song by the same curve, so it shows in any statistic of the
  frames. The "floor spectrum" (per 1.5 Hz bin, the level exceeded in 80% of the frames) drops most notes and keeps
  what is always there. Each bump of the floor spectrum over its own smoothed shape is fitted with a two-pole
  resonance (centre, width, boost) and accepted only if it is 9 dB or more, 24 Hz or wider, Q 8-200, fits within
  1.75 dB rms, has one top in the middle, is not one of a row of like bumps (partials of a note held all song), is
  there in each quarter of the song and in its quietest moments, and sits in sound that is always there on both
  sides (average level within 10 dB of floor level; measured 7.7-8.7 dB on full mixes, 11.5-26 dB on a bare voice).
  It is removed with the exact inverse filter. Given the true numbers the inverse returns the song to -295 dB.
- *Whistle.* 170 ms frames (6 Hz bins), peaks followed from frame to frame [MQ]; a followed line must stay within
  0.6% of its own middle pitch and 9 dB of its own level. It is a whistle only if it lasts 3 s or more, stands 14 dB
  over the sound around it, holds its level (80% of the time within 6 dB), is no more than 34 dB under the song, and
  is not a partial of a held note (no held neighbours on any harmonic series it could belong to). Only the few bins
  that hold the line are turned down, only while it lasts. Full songs only, never a single stem.
- *Strength.* Gentle takes out 60% of what was found (in dB), Deep all of it, as for the rest of that chain.
- *Safety checks.* The band of a fitted resonance (where its boost is 3 dB or more) and the band and time of a
  followed tone are credited as explained change; everything outside is judged as before. The stage line in the
  report names what was found and how far it was turned down.
- The fitting rules and their numbers are this branch's own; they are justified only by the measurements below.

**Result (QA gate 7, Gentle, seed 31, marks unchanged; identical in the Linux and the Windows song order).**

| | 1.3.1 alone | 1.3.1 with safety checks | now alone | now with safety checks |
|---|---|---|---|---|
| ringing light / medium / heavy | 0.01 / 0.06 / 0.35 dB | 0.00 / 0.02 / 0.31 dB | 6.37 / 6.71 / 6.66 dB | 5.11 / 6.69 / 6.66 dB |
| whistle light / medium / heavy | 2.40 / 5.07 / 5.22 dB | 0.76 / 0.94 / 0.00 dB | 21.36 / 25.98 / 29.63 dB | 21.37 / 25.99 / 29.63 dB |

Share kept 0.80 / 1.00 / 1.00 (ringing) and 1.00 (whistle); 90-100% of the change is credited as the defect; music
harm 0.000 dB; undamaged original untouched (-400 dB). All six cases pass every check (all six failed before).

**False finds (the finders alone, final rules).** All 420 songs of the damage test on four random seeds, clean and
damaged, every module: the 12 true ringings and the 12 true whistles are found and nothing else. 48 clean lab songs
(4 kinds, 6 seeds, 12 s and 30 s) and 18 clean songs spliced from 1 s and 2 s lab pieces: nothing found. A held note with vibrato, a pure-sine tune,
a 2 s whistle, a whistle at -45 dB: nothing found. Clean songs through stage 4: bit-identical with the new steps on
or off.

**How often it finds the defect on other material (lab songs, not the QA mix).**
- Ringing (+12 and +24 dB at 2.4, 3.15 and 5.2 kHz, 72 songs): hi-hats 18 of 18, lab mix 9 of 18, plucked strings
  alone 3 of 18, bare voice 0 of 18 (by design). On the lab mix at 3.15 kHz, 6 of 6: fitted boost within -3.7 to
  +4.0 dB of the truth; error down 7.8-9.2 dB (Gentle), 16.1-19.4 dB (Deep).
- Whistle (3 pitches, -26 and -14 dB, 144 lab songs): 115 found. On the lab mix: error down 5.1-5.8 / 10.9-11.6 /
  17.4-17.9 dB at -26 / -20 / -14 dB (what is left is the music that shared the whistle's bins).

**A mistake found on a real song, and fixed (2026-12-25).** In a real full mix the finder took the 7th overtone of a held A sharp (1643 Hz; the chord's overtones stand at 2, 3, 4, 5, 6, 8, 9 and 10
times 234.6 Hz) for a whistle and turned it down by 17 dB for 3.3 s. Two reasons. The neighbours of a partial had to hold steadier than the line itself did, which drums and other notes in a real song
prevent. And the *top* overtone of a note has no neighbour above it, so it always read as a whistle. Now a line is left alone when it stands in exact step with a series (the three partials below it, or
five and more of them), or when one partner in step with it is held like it and starts and stops with it.

| | before | after |
|---|---|---|
| held notes over a full mix taken for a whistle (216 test notes: 3 to 10 overtones, saw, square, the real chord's own levels) | 151 | 13 |
| whistles found that were added to six real songs (96) | 96 | 96 |
| whistles found on lab material (72) | 54 | 52 |
| gate 7, whistle | 21.4 / 26.0 / 29.6 | the same |
| 30 real files (6 mixes, 24 stems): tones taken | 1, wrong | none (16 of the 30 run again, the mix with the mistake among them) |

**Known limits.**
1. Ringing is only judged in a full mix. On a bare voice or a bare instrument it is left alone, because it cannot
   be told from the instrument's own colour. It needs about 5.5 s of music.
2. On sparse material it is often missed (see the counts above). One wrong fit in 180 damaged lab songs: plucked
   strings alone with +24 dB at 5.2 kHz, where a string partial 230 Hz below was fitted instead (a 26 Hz wide cut
   of 6.5 dB in Gentle).
3. A resonant filter that was put on the whole song on purpose and never moves reads as ringing.
4. A whistle must last 3 s. A pure sine note that is held 3 s or more with no partials (a synth whistle lead) reads
   as a whistle and is turned down. A whistle exactly on a partial of a note held along with it is left alone.
5. Haze, shimmer and sibilance share this chain and still fail as before (items 4, 5); nothing of theirs changed.

**Not proven.** Not judged by ear. The test ringing is one two-pole resonance and the test whistle one sine with
slight vibrato; no real recording with a known clean original was available for either. The four real Suno clips
in the repo are 0.5-2.5 s long, too short for either finder to judge (ringing needs about 5.5 s, a whistle 3 s), so
they say nothing here.

## Item 6. Harmonic Integrity (warble)

**What warble is.** A sung or played note is periodic: vibrato, slides and natural pitch jitter move all its harmonics
by the same number of cents (**looked up**: harmonic analysis of singing, sources). Codec and AI warble moves every
harmonic on its own.

**Published method.** There is no single paper for AI warble (**not found**; restoration papers cover tape "wow", which
is slow and shared by all harmonics). The parts are standard: follow the pitch by summing the levels at the harmonics
(harmonic summation / SWIPE, **looked up**), turn each harmonic to 0 Hz along that pitch and low-pass it (the heterodyne
filter, **looked up**), work on what is left. Putting them together this way is my design, not a published one.

**What the repair must do.** Take out what each harmonic does on its own; keep what they do together; change no level;
leave the bass, the drums and the stereo place of the voice alone; leave a clean voice bit for bit as it was.

### What was wrong in 1.3.1 (measured, Linux, song seed 31)

The repair smooths each spectrum bin over time. That works against vibrato as well as warble: engine alone 2.22 / 2.21 /
0.85 dB on a held voice and 0.59 / 0.87 / 0.00 dB in a band (mark 3 dB); the safety checks then kept 15 to 48% of it.

### What was built (`engines/warble/HarmonicLock.h`)

1. Find held notes (0.4 s or more) by harmonic summation; refine the pitch line until it holds everything the
   harmonics share.
2. A note is warbled only when all of this holds: its harmonics wobble by 1.5 cents or more each on its own; 8 or more
   of them can be measured; their level holds fairly still while the pitch wobbles (two singers, a chord or breath shake
   level and pitch alike); they all wobble by about the same number of cents.
3. Turn each harmonic back to its own smoothed phase (+-150 ms), as far as the noise beside it allows. Only what lies as
   close to the harmonic as its own wobble reaches is turned. In stereo one turn is used for both channels.
4. Measure the note again. If it does not wobble by a third less, it is left alone.

The old smoothing still runs on warbled stretches that are not such notes.

The first version of step 3 worked just as well on the voice but dragged the band along: against the true clean song the
bass attacks went from 0.19 to 2.02 of the safety limit and the stereo place from 0.02 to 14.5. The safety checks
refused it, rightly. The narrower filter and the shared turn brought both back to where they were before the repair.

### The safety checks (item 20, warble part)

The checks compare a repair with the damaged song, so they read the missing wobble as harm. For a proven note the
turning of a harmonic is now credited; every change of the loudness of a harmonic's own band is still judged, as is
everything outside the note. To see that this does not wave harm through, four broken versions of the repair were
run through the whole chain (24 cases): note 3 dB quieter, note pumped by +-3 dB, note scrambled: 18 of 18 refused; the
version that drags the band along: 3 of 3 refused in a band (and kept on the solo voice, where there is no band to harm).

### Numbers (Linux, whole chain with safety checks, marks unchanged)

| | light 5 cents | medium 10 | heavy 20 |
|---|---|---|---|
| held voice, before | 0.43 dB | 0.36 | 0.13 |
| held voice, now | 6.61 | 6.92 | 6.84 |
| voice in a band, before | 0.28 | 0.39 | 0.00 |
| voice in a band, now | 6.44 | 6.84 | 6.82 |

Three more songs (seeds 7, 1234, 99): 18 of 18 cases pass at 5.95 to 6.96 dB. One of them (seed 1234, held voice, light) was
refused until the tempo check was fixed; see item 20.

Clean material called warbled: 0 of 312 signals (2,592 notes): test songs, single stems, wide vibrato, slides, breathy
voices, 2 and 4 singers in unison, octave and third doubles, detuned synths, stiff strings, hi-hats.

### Known limits

- Notes above about 600 Hz have too few harmonics under 5 kHz to prove warble; the old smoothing is all they get.
- A light warble (5 cents) on a voice whose harmonics also drift 1 dB in level is found about half the time.
- Layered voices, choirs and chords are left alone, warbled or not.
- A heavy warble (20 cents) on a voice that hardly moves in level (0.5 dB of drift) is still refused by the word-clarity
  check (1.6 times its limit). The test voices, which drift 1 dB, read 0.6 to 0.8.
- Not judged by ear. Not tried on a real AI song with this defect.

## Item 16. AUTO RESTORE on a clean song

**Requirement.** Every engine must abstain unless its own defect is proven. A clean song in gives the same song out
(change at or below -60 dB).

### Status: the test song was not clean; fixed in the test song with the owner's OK (2026-12-25), no app code changed

**The check.** Gate 5 runs one-press AUTO RESTORE on the test's clean 30 s song. It reads -55.2 dB (mark -60 dB), the
same on Linux and Windows.

**What AUTO RESTORE does there (measured, Linux, scratch probe).** The scan proposes two repairs and nothing else:
click repair (98 findings, 50 to repair) and crackle repair (527 findings, 15 to repair). Click repair alone changes
the song by -55.4 dB, crackle repair alone by -68.6 dB. Every other module abstains.

**Test-fairness finding 6: the test song's voice has real clicks in it.** All 50 click repairs sit in the lead voice
(33) and the keys (16, next to the voice's steps in the mix), none at a drum hit. The voice maker
(`tests/qa_harness/SignalGenerators.h`, the line `for (int h = 1; h * f0 < 5000.0; ++h)`) builds the voice from
harmonics and stops at the last one under 5 kHz. The voice has vibrato, so its pitch moves, and the top harmonic
crosses 5 kHz back and forth: it is switched on and off at full level in the middle of its wave, many times a second.
Each switch is a small step in the waveform, which is what a click is. Checked by rebuilding the voice four ways:

| lead voice, 30 s, alone | clicks the app would repair (two test songs) |
|---|---|
| as the test makes it | 82, 104 |
| top harmonic fades in over the last 500 Hz, tone still jumps at note changes | 0, 0 |
| tone glides at note changes, top harmonic still switched hard | 84, 102 |
| both smooth | 0, 0 |

With the top harmonic faded in (scratch copy of the song maker, nothing else changed) the clean song gets **0** click
repairs and AUTO RESTORE changes it by **-70.0 dB**: the check passes with the app as it is. (Crackle repair still
proposes 12 repairs there; they are the -70 dB.)

**So.** On this check the app is doing its job: it finds real steps and repairs them. A real voice has no harmonics
switched on mid-wave. The fix belonged in the song maker, one line, and it changes every test song a little, so every
number on this branch moved slightly. **The owner said yes on 2026-12-25 (answer A).** The marks are the same. The same clicks were half of
item 19 (stem bleed).

**Result.** AUTO RESTORE changes the clean song by -70.0 dB (mark -60): passes.

## Item 20. Safety checks

**Done so far.** Drum hits (item 12, above): the change inside the smears the module found is credited as the repair.
Clicks, crackle, clipping, thumps, hum, resonances, hiss, haze and S sounds already had their credit. Warble (item 6)
and shimmer (item 4) are done.

**Fizz on held notes (item 1): credited** under the tight conditions listed there. Not in use while Fizz Eraser is off.

**Vocal room is not credited, on purpose.** Credit is given for a defect the engine has proven, and it says "count this change as
the repair". Here the engine alone does not do the job yet (0.06 dB, mark 3 dB), so there is no proven defect to
credit, only a change. Letting it through in full would let an unproven change past the checks, which is what they are there to stop. The credit
comes with the repair, and Space Reclaim is dropped (item 14).

**Tempo check: it heard a beat in a held note (fixed 2026-12-24).** The check first asks whether the original has a beat:
the best lag of the onset autocorrelation had to reach 1.5 times the mean. The random flutter of one held note passes
that now and then; the "beat" is then a chance lag, any repair of the note moves it, and the repair is refused for
changing the tempo by 9%. Measured best-lag-to-mean ratio: held notes 1.2 to 2.1 (24 signals); beds, drum and bass stems,
hats, plucks and sung phrases with a beat 3.0 to 19. The bar is now 2.5. The check's limit is not changed. Three
near-steady pad stems (ratio 1.5 to 1.7), whose "tempo" was not the song's tempo either, lose this check; timing and the attack checks
still judge them. Proof: 16 of 24 held notes were said to have a beat before, 0 of 24 now; music at 0.96 or 1.04 times
its speed is still refused, 6 of 6 (`tests/integration/test_dna_tempo.cpp`).

**Requirement.** The checks exist to stop a repair from harming music. They must judge the change *outside* the defect
the engine proved, and credit the part inside it. A repair that only removes its proven defect must pass in full; a
repair that also dulls the top end, smears attacks, thins the bass, cuts the low mids, flattens vibrato or removes the
vocal must still be refused.

## Item 21. Spectral Surgeon (built 2026-12-25)

**What it is.** The user draws a box on the spectrogram around a noise (a squeak, a phone beep, a chair, a feedback whistle); the app repairs what
is in the box and nothing else. It never looks for anything by itself.

**How it is done (looked up, product manuals through search summaries [RXSR]).** Restoration tools offer a few ways to repair a
selection: *attenuate* turns the noise down towards the level of what surrounds it; *replace* throws the selection away and makes it again from
the surroundings; *partials + noise* carries the notes across and fills the rest with matching noise; the surroundings can be taken from before and
after, or from above and below. Short full-band selections are a gap in the wave and are filled as one (AR interpolation, [J86]).

**What the repair must do.** Change nothing outside the box. Take out what stands out from the sound around it. Leave what does not stand out. Say so
when it cannot (no surroundings to go by). Come back bit-identical when bypassed, at 0% and without a box.

**What was built** (`engines/surgeon`, tab SPECTRAL SURGERY, command line `--box 3.10-3.42,2300-3700,down`):

- TURN DOWN: every cell of the box that is clearly louder than the sound around it comes down to that level. Up to 4.8 dB over it is left alone,
  from 9.5 dB over it comes right down. Nothing is made louder. The level comes from just before and just after the box; for a box longer than
  4 s, from just below and above.
- REBUILD: the cells that stand out are made again: notes carried across from both sides, matching noise for the rest; a box up to 20 ms is
  filled as a gap in the wave.
- In a pause (the breath between two words) the bands around the box fall silent and the wanted level falls with them.
- The safety checks credit the change inside the box: that is what the user pointed at. If the boxes cover more than half of the whole song, no credit.
- Boxes are drawn, moved, resized and deleted with the mouse; each restore remembers its boxes (undo brings them back); a new song starts without any.

**Numbers** (Linux, whole chain with safety checks; dB closer to the clean song; boxes drawn a little too large, as by hand):

| noise, re the song | -20 dB | -10 dB | 0 dB |
|---|---|---|---|
| squeak 0.3 s, full mix, turn down | 12.1 | 21.6 | 31.2 |
| phone beep 0.5 s, full mix, rebuild | 6.7 | 16.1 | 25.8 |
| squeak in a pause of the voice, turn down | 51.3 | 51.3 | 51.3 |

| | -30 dB | -20 dB | -10 dB |
|---|---|---|---|
| whistle 6 s, full mix, turn down | 10.8 | 20.1 | 29.6 |

**What was tried and thrown out.** Taking the level from above and below the box instead of from the sides: worse on every mix and no better on a
voice. Letting the neighbours also *raise* the level (to keep a drum hit under the noise): the noise's own edges protected it, 13 dB became 6.
Rebuilding everything in the box instead of what stands out: 1 to 27 dB worse.

**Known limits.**
- Under a singing voice a noise that is quieter than the voice cannot be boxed out: at -20 dB (a 0.5 s beep in four places) the result was 4 to 10 dB
  *worse* than the noise itself; at 0 dB it was 9 to 18 dB better. The voice moves from note to note inside the box and nothing beside the box knows
  where to. The first version of the test had such a case; it was replaced by the noise in a pause, and the limit is written here, in the
  manual and on the tool's button instead.
- A soft, wide rustle or hiss burst (-20 dB) in a full mix gets no better (-3 to +4 dB).
- A box drawn on clean music by mistake still changes it a little: -40 to -56 dB under the song.
- A drum hit or a word that was under the noise does not come back.

## Item 22. Alias Guard (built 2026-12-25)

**What the fault is.** Sound made at one sample rate and brought up to another without a proper filter carries copies of itself: a part at f comes
back at k x old rate minus f and plus f, folded at half the new rate. The copies are mirrored or shifted, so they do not follow the key: a gritty, metallic
top end. Neural audio models do the same inside when they stretch their layers ("upsampling artifacts", "spectral replicas") [PO21][SR21]; a finished file
gets it from a cheap converter [AUD-m].

**What is published.** Everything found is about *avoiding* the fault (better filters, anti-aliased oscillators [PEK][NAM], cleaner layers). One paper on
taking aliasing out of a finished recording was found, by a trained network [EUS23]. **No published method for undoing mirror copies in a finished song was
found**; what is built here is worked out from the textbook formula of the fault (standard): a copy is tied to its original cell by cell, same moment, same
strength ratio, a phase that runs with the old rate.

**What the repair must do.** Name the old rate. Subtract only what is such a copy. Prove it on sound the fit has not seen. Come back bit-identical on
clean songs, stems, chip sounds, noise and on songs that were converted properly.

**What was built** (`engines/alias`, chain slot `alias` after the hum, command line `counterwave_cli alias`):

1. Every usual rate (8, 11.025, 12, 16, 22.05, 24, 32, 44.1, 48, 88.2, 96 kHz) is tried on the loudest 10 seconds: the sound below half of it is shifted to where its copies would
   be, and least squares says how much of the song that explains. Fitted on every other second, judged on the seconds between.
2. Two proofs that it is a converter and not music. No unrelated shift may explain a fifth as much (raw synth waves have overtones that line up under many shifts).
   And the sound of 1.4 seconds earlier may not explain a fifth as much either (a held drone fits any moment, a copy only its own).
3. The fit, on the loudest minute. The usual bad converters (nearest sample, straight line, cubic, 4-point polynomial, short sinc) have a known response, so their copies are known
   even under the music; only the start phase is fitted. What is left, or everything when none fits, gets a smooth free gain per copy, up to 12 orders.
4. The copies are subtracted. A free gain is only used where the copies are at least 15% of what is there; fainter ones are masked, and chance matches live
   there. A second of the song that does not get quieter by it keeps its original sound.
5. The safety checks credit the whole change: it is a sum of shifted copies of the song and nothing else.
6. A third proof (added 2026-12-25, after the mistake below). The old rate must explain clearly more than shifts no converter makes: three round ones, and the two that suit the song best.

**A mistake found and fixed (2026-12-25).** A click has every frequency at once, so any shifted copy of it fits it. When the clicks stand on an exact tempo or on round times, the usual rates fit all of them
together. The test singer starts and stops his notes on such times; once his false clicks were gone (test change 1) nothing covered these faint ones any more, and the unit test caught it on both
systems. A wider look showed worse: clean drum machine loops at 65, 70, 90, 130 and 180 BPM were called faulty, and the ones at 90 and 180 BPM were changed by about -8 dB.

| | before | after |
|---|---|---|
| clean drum machine loops, 60 to 180 BPM (75) called faulty | 5 | 0 |
| clean mixes and stems of 36 test songs (180) called faulty | 33 | 1 (copies 65 dB under the stem) |
| 30 real files (6 mixes, 24 stems) | 0 | 0 (16 of them run again) |
| gate 7 | 30 of 30 | 30 of 30, the same numbers |

**Numbers** (Linux, gate 7, whole chain with safety checks; dB closer to the same conversion without the copies; the test's converters are written on their own and share no code
with the engine):

| | light | medium | heavy |
|---|---|---|---|
| full mix made at 32 kHz, filter leaks at -40 / -30 / -20 dB | 34.6 | 35.0 | 34.8 |
| vocal stem made at 24 kHz, filter leaks at -40 / -30 / -20 dB | 62.5 | 68.0 | 69.4 |
| full mix made at 44.1 kHz, cubic / straight line / nearest sample | 46.8 | 35.2 | 9.0 |

(Until 2026-12-25 the vocal row used the bass stem by mistake: 38.2 on all three.)

A wider table (voice, keys, bass and drum stems and the full mix, seven conversions each from 16 to 44.1 kHz, 35 cases): 30 found, 3 to 84 dB better, none worse. The 5 left alone
were fainter than -69 dB under the song.
Untouched, bit for bit: clean mixes, stems and lab sounds (18), 24 raw synth tunes, 63 raw drones, noise, clicks, silence, and the 35 properly converted versions of the table above.
Scan of a clean 4-minute song: 1.5 s. A song with the fault: 36 s, with the crudest converter 2.6 minutes (4 cores).

**What was tried and thrown out.** Looking for the mirror line directly (cells multiplied across a mirror axis): sharp on a full mix, blind on a single voice or bass; now only used to find rival shifts.
Allowing any old rate: one in four raw synth tunes was called faulty. Free gains from 1% instead of 15%: two voice stems with an almost silent fault came out 12 to 15 dB worse.

**Known limits.**
- The fault must run through the song or stem. A mix where only one instrument has it is left alone: repair that stem. If half of the loudest minute is clean, nothing is done.
- Sound that was folded down on itself when a song was made at a *lower* rate without a filter is not undone: the original is not in the file.
- A bad converter also dulls the top a little; that is not brought back.
- Only the usual rates. A song that was also sped up or slowed down by a tape-style pitch change is not recognised.
- Nearest-sample conversion is improved by 3 to 10 dB, not removed.
- Lo-fi samplers do this on purpose. Then switch it off; the app cannot know.
- **Not proven:** no real song with this fault was available, and whether AI songs have it is unknown. Not judged by ear.

## Item 23. Dynamic Integrity (built 2026-12-25)

**What the fault is.** The level of the whole channel falls for a moment, everything by the same amount, and comes back: a bad file join, a worn tape, a converter or a plugin that ducks for
an instant. The song runs on under it, only quieter. (The rack calls this module "dynamics repair". Undoing a compressor needs the compressor's settings [GR13]; from the finished song
alone only a trained network has been shown to try [DYN24]. That is not what is built here.)

**What is published.** Gap filling: stretches that are *gone* are filled from both sides with an AR model of the notes [J86][RXD]. For a stretch that is only quieter, codec and splice patents were
found and **no published method**. What is built here is our own, from textbook parts: AR gap filling with one more unknown, the gain between the two sides.

**What the repair must do.** Find the moment, name the gain, put the edges where they are, divide by the gain. Leave gates, chops, tremolo, side-chain pumping, stops and re-struck synth notes alone, bit for bit.

**What was built** (`engines/dropout`, chain slot `dropout` after the pop repair, command line `counterwave_cli dropout`):

1. Edges: in ten bands of 750 Hz the notes are run through a 12 ms gap from both sides; least squares names the level step and its margin of error in each band. Bands that can tell must agree.
2. Pairs: a step down and a step up with the same gain, 25 to 300 ms apart. If one edge is certain and has no partner, the partner is looked for from outside: the notes are forecast into the
   drop at the gain that is now known, 5 ms at a time.
3. Proof on the wave itself: at both edges the notes as they would have run on, times one straight fade and one gain, must explain nearly all of the sound, and far better than "nothing fell".
4. A repair that would leave a spike at an edge is dropped. Dips that keep time are an effect: all of them are left alone. So is a song full of sharp falls that never come back sharply.
5. A drum hit in the middle hides a small step from left and from right, but it cancels in what the two *differ* by. So that difference is searched too (its largest part, so it is
   not blind when one side dominates). What is found there counts only if the middle names the same gain at one edge at least, and **no pitch range of the middle stays where it was**:
   when one wide instrument plays softer by itself, the rest of the song stands still and gives it away.
6. When only one channel falls, the other one is the witness: it kept playing. The first is compared with it, and at least five bands must agree or the proof must be a hundred to one.
7. An edge that is only just proven is looked for again within 20 ms, now that the gain is known.
8. Repair: divided by the gain. The safety checks credit the change inside the drop.

**Numbers** (Linux, gate 7, whole chain with safety checks; error against the clean song, mark 3 dB; six drops in 10 seconds at drawn moments, 30 to 200 ms, edges 1 to 6 ms):

| | 6 dB | 12 dB | 20 dB | first version, 2026-12-25 morning |
|---|---|---|---|---|
| vocal stem | 13.85 | 13.90 | 13.94 | 3.57 / 3.28 / 3.30, but that row used the bass stem by mistake |
| full mix | 7.81 | 8.72 | 8.85 | **1.33 FAIL** / 4.23 / 4.63 |
| full mix, left channel only | 33.28 | 31.56 | 29.36 | **1.35 FAIL** / 4.21 / 4.22 |

The full mix of gate 2 (another song, 12 dB drops), which read 1.76 (FAIL) before, reads 10.62 now.

The number says how many of the six were found: each one found is nearly gone, each one missed stays. So it moves with the drawn moments. Ten full mixes with six drops a channel:

| drops found | 6 dB | 12 dB | 20 dB |
|---|---|---|---|
| both channels fall | 88 of 120, 8 of 10 songs over 3 dB | 100 of 120, 9 of 10 | 102 of 120, 10 of 10 |
| one channel falls | 53 of 60, 10 of 10 songs | 57 of 60, 10 of 10 | 53 of 60, 8 of 10 |

- Five more one-channel drops (four at 6 dB, one at 12 dB) were found with one edge 14 to 20 ms short: that bit of the drop stays quiet. Nothing that was not a drop was touched.
- One instrument that plays softer by itself for a moment (the case that fooled the first try at step 5): 180 songs, 0 touched.
- Untouched, bit for bit: clean mixes, stems and lab sounds; synth tunes made to look like drops (notes let go and struck again); meant dips (pumping, tremolo, 16th gates, stops).
- Time for a 4-minute song: 13 s clean, 15 s with 8 drops (all 16 channel drops found), 27 s with 60.

**What was tried and thrown out.** Placing an edge band by band (wrong in weak bands): now on the added-up wave. Judging only the bands that can tell: one more drop found, one synth tune
wrongly changed. Allowing edges longer than 8 ms: synth releases were taken for drops.

**Known limits.**
- An edge right under a drum hit or a new note can still be missed: about one drop in four at 6 dB, one in six at 12 and 20 dB (made-up mixes). Then the drop stays as it is.
- The end of a drop can come out up to 20 ms short. That moment stays quiet.
- Nothing is found in drums or hats alone: no notes run on there.
- Only drops of 4 to 26 dB, 25 to 300 ms, with edges up to 8 ms. Not jumps to a louder level, not slow fades, not full silence (that is a gap).
- One single meant dip that looks exactly like a fault (a one-off gate) cannot be told from one. Switch the module off then.
- **Not proven:** no real recording with this fault was available. Not judged by ear.

---

## Version 1.3.3 (2026-12-26): clicks the repair made itself, two reports that disagreed, speed

Asked for by the owner after running 1.3.2 on his own two songs: the app's own check found more clicks after AUTO RESTORE than before (0 to 6 and 5 to 7), the two reports
disagreed about the correction budget (99% and 108%), and a 4:16 song took about 15 minutes with the CPU around 5%.

### More clicks after the repair than before: real, and the repair made them

Click, crackle and thump repair looked at each channel on its own. A sharp sound that sits in both channels (a pick, a hi-hat, a hard synth edge) could pass for a crackle in one
channel and just miss the bar in the other. It was then smoothed in that one channel only. The difference between the two channels is a new click. On a real song of 102 s, 17 of the
18 new clicks came from repairs in one channel only.

**The rule (`engines/declick/SideCheck`).** The side signal (L-R)/2 knows. A defect in one channel is in the side signal too, at half its size, and taking it out makes the side
signal more regular. A sound that both channels share is not in the side signal, and changing it in one channel puts it there. The repair's change is whitened with a model of
the side signal and compared with what the side signal holds at that place: 1 = all of the change was there, 0 = none of it. Under one half the side signal is rougher after the
repair than before (this follows from least squares, it is not a tuned number), and the repair is taken back. Only places changed in one channel are judged. The judgement is always made on the
full repair, so the same places are left alone at every strength and 50% is exactly half of 100%.

| what was measured | result |
|---|---|
| real defects put into one channel of real songs, taken back by mistake (2 to 240 samples long) | 0 of 38 |
| shared sounds changed in one channel, taken back | 38 of 38 |
| crackles put into one channel, repaired by the whole engine | 46 of 46, 30.0 dB nearer to the clean song |
| clicks put into one channel, repaired by the whole engine | 46 of 46, 35.9 dB |
| real song of 102 s, made by the repair itself, before the rule and with it | clicks 17 and 0, crackles 21 and 2 |

Unit tests: `tests/integration/test_side_check.cpp`.

**What it costs Pop Surge.** The pops of the repair test (gate 7) are the same in both channels. Pop Surge sometimes finds such a pop in one channel only. 1.3.2 then
took it out of that one channel, which counts as half a repair and makes a click in the difference. By the rule it is left alone in both: 10 of the 192 pops of that test. So the
numbers are lower than in 1.3.2, and every mark still passes (3 dB, unchanged). Light on the full mix is close to the mark.

| Pop Surge, dB nearer to the clean song | light | medium | heavy |
|---|---|---|---|
| held voice, 1.3.2 | 6.15 | 9.47 | 9.14 |
| held voice, 1.3.3 | 6.15 | 8.20 | 9.14 |
| full mix, 1.3.2 | 3.80 | 7.19 | 9.40 |
| full mix, 1.3.3 | **3.04** | 7.03 | 7.62 |

Not built, for the owner to decide: take such a pop out of both channels when it is found in one. It would have to be told from music that is in both channels.

### What the check counts now

A count that goes up is not always a new click: taking a loud defect away lets a quiet one next to it stand out. So the check now compares by place. A finding is **new** when
nothing was found there before, and **made by the repair** when it sits in what the repair changed. Only what the repair made is a warning. It is shown on the screen with the times to
listen at. The totals are still in the report.

### The two reports

| | restoration report | validation report |
|---|---|---|
| 1.3.2 | left out what a repair does on purpose (an S sound turned down): "kept" | counted it: "limit exceeded" |
| 1.3.3 | the same rule | the same rule |

The same goes for the Musical DNA (`dna::judge`): on one of the 16 full songs below, 1.3.2 and the first build of 1.3.3 said "kept" in one report and "1 check fails" in the
other. The check was "Drum transients (top end)", 28.3% against 25%. By the stems, 21 of the 24 places that lost the most were S sounds of the voice, turned down on purpose; the other three are in
no stem, so what they are is not known.

The rule for the verdict is the restoration report's: side effects only. No limit was moved. Both reports also say what it comes to with everything counted, and name the longest change and its time. On two real
songs that change was an S sound turned down (169.4 ms at 55.620 s, and 121.3 ms at 38.241 s). The limit is as it was, 120 ms.

### Sixteen full songs

AUTO RESTORE with the engine of 1.3.3, then the app's own check. "Made by the repair" is what the check finds new, by place. 16 different real songs, no names here.

| song | length | clicks | crackles | pulses | made by the repair | longest change (S sound turned down) | budget in both reports |
|---|---|---|---|---|---|---|---|
| A | 1:40 | 49 → 46 | 28 → 5 | 21 → 12 | none | none over 120 ms | agree |
| B | 2:08 | 31 → 28 | 36 → 2 | 23 → 17 | none | 2.1 dB, 0.15 s at 0:13 | agree |
| C | 2:47 | 1 → 1 | 27 → 4 | 2 → 0 | none | none over 120 ms | agree |
| D | 3:07 | 3 → 0 | 3 → 0 | 2 → 0 | none | 3.1 dB, 0.14 s at 1:49 | agree |
| E | 4:17 | 17 → 12 | 78 → 6 | 1 → 2 | 1 crackle (3:28); 1 pulse (3:59) | none over 120 ms | agree |
| F | 4:23 | 19 → 12 | 303 → 26 | 35 → 16 | 1 click (1:45); 7 crackles (0:24, 0:39, 2:17, 3:11, 3:22, 4:15, 4:17) | none over 120 ms | agree |
| G | 4:12 | 7 → 4 | 4 → 2 | 4 → 0 | none | 3.6 dB, 0.17 s at 2:12 | agree |
| H | 4:58 | 28 → 26 | 85 → 23 | 33 → 15 | 2 crackles (3:56, 4:27) | 3.6 dB, 0.15 s at 2:10 | agree |
| I | 3:26 | 12 → 7 | 170 → 19 | 76 → 43 | 1 click (2:19); 6 crackles (0:34, 1:46, 2:17, 2:19, 3:07) | 5.3 dB, 0.15 s at 1:04 | agree |
| J | 3:29 | 3 → 2 | 88 → 13 | 2 → 0 | none | none over 120 ms | agree |
| K | 3:30 | 1 → 0 | 41 → 4 | 6 → 2 | none | 5.6 dB, 0.21 s at 2:49 | agree |
| L | 3:41 | 5 → 4 | 8 → 2 | 2 → 0 | none | 3.9 dB, 0.17 s at 2:44 | agree |
| M | 3:44 | 54 → 46 | 70 → 11 | 17 → 6 | none | 3.3 dB, 0.13 s at 1:31 | agree |
| N | 3:52 | 3 → 0 | 39 → 6 | 7 → 0 | none | 4.8 dB, 0.22 s at 2:08 | agree |
| O | 4:01 | 0 → 0 | 98 → 15 | 3 → 2 | none | 2.1 dB, 0.19 s at 2:30 | agree |
| P | 4:44 | 4 → 5 | 260 → 87 | 29 → 10 | 1 click (1:09); 9 crackles (0:44, 1:09, 1:12, 1:21, 1:56, 4:44) | 2.8 dB, 0.15 s at 2:16 | agree |
| **all 16** | | 237 → 193 | 1338 → 225 | 263 → 125 | 3 clicks, 25 crackles, 1 pulse | | |

The same count on what 1.3.2 makes of three of them: A 12 clicks and 7 crackles made by the repair, B 14 and 15, C 0 and 1.

The spots the repair still makes are listed on the screen with their times. What each of them is was not looked into one by one, and nobody has listened to these files.

### All cores, the same samples

`core/numerics/Parallel` splits the work into pieces that do not depend on each other and puts them together in the old order, so the number of cores cannot change the result.
Checked with the click rule left out, against 1.3.2: three full songs (A, B, C) and 15 short pieces are the same, sample for sample. With it: the same file on 1, 4 and 28 threads.

It needs more memory than 1.3.2: up to 6.8 GB for songs of 4 to 5 minutes on 4 cores.

It also counts what is finished, and that count drives the progress bar and the time left. The time is shown only once there is something to work it out from.
Engines that need much memory for each part run only as many at a time as fit in about 4 GB.

### The one test that was changed for 1.3.3

No mark was lowered, nothing was taken out.

| test | it was | it is | why |
|---|---|---|---|
| `tests/windows/side_by_side.ps1` | only 1.3.1 as the old version | 1.3.1 as before, and 1.3.2 with `-OldVersion` | the owner wants 1.3.3 next to 1.3.2. 1.3.2 has its version in its folder and shortcut names, 1.3.1 has not |

New tests: `test_side_check.cpp` (5), `test_real_song_report.cpp` (4), `test_parallel.cpp` (4), two in `test_playback_engine.cpp` (BEFORE / AFTER at the same spot and loudness), one in
`test_restoration_model.cpp` (the time left is only said when it is known) with more checks in two others, the side-by-side test with the 1.3.2 installer, and the screen test (`--check-layout`).
Every one of the screen test's rules was tried on a screen with that mistake planted in it, and it failed there.

## Sources

- [G&R] S. J. Godsill, P. J. W. Rayner, *Digital Audio Restoration*, Springer 1998.
  http://www-sigproc.eng.cam.ac.uk/Main/SJGSpringer
- [EM84][EM85] Y. Ephraim, D. Malah, MMSE short-time spectral amplitude / log-spectral amplitude estimators, IEEE
  Trans. ASSP 1984, 1985. https://malah.net.technion.ac.il/
- [C01][C03] I. Cohen, OM-LSA and IMCRA noise estimation, 2001-2003. https://webee.technion.ac.il/people/IsraelCohen/
- [MQ86] R. J. McAulay, T. F. Quatieri, "Speech analysis/synthesis based on a sinusoidal representation", IEEE Trans.
  ASSP 34(4), 1986, partial tracking; read through later papers: https://www.arxiv.org/pdf/1901.05044 and
  https://ccrma.stanford.edu/%7Ejos/parshl/parshl.pdf (search summary only)
- Sung vibrato, rate and depth (search summary only): https://pmc.ncbi.nlm.nih.gov/articles/PMC9510150 ,
  https://pubmed.ncbi.nlm.nih.gov/15193655/ . Median-filter split and vibrato (search summary only):
  https://asmp-eurasipjournals.springeropen.com/track/pdf/10.1186/s13636-014-0026-5
- Warble: harmonic / heterodyne analysis of notes and voices (search summaries only):
  https://exponent.montana.edu/rmaher/publications/maher_applac_0290_219-245.pdf ,
  https://thesis.library.caltech.edu/3297/5/dolson-mb_1983.pdf ,
  https://staff.aist.go.jp/m.goto/PAPER/ICASSP2006fujihara.pdf ; SWIPE and harmonic summation (search summaries only):
  https://scholarsmine.mst.edu/ele_comeng_facwork/7041 , https://arxiv.org/html/2507.11233v1
- [MZ93] S. Mallat, Z. Zhang, "Matching pursuits with time-frequency dictionaries", IEEE Trans. Signal Processing, 1993 (read
  through summaries): https://www.wikipedia.org/wiki/Matching_pursuit , https://arxiv.org/pdf/2202.12380
- [GV99] M. Goodwin, M. Vetterli, matching pursuit with damped sinusoids (named in a search summary only; page not read)
- [G98] Z. Goh, K.-C. Tan, B. T. G. Tan, "Postprocessing method for suppressing musical noise generated by spectral
  subtraction" (search summary only): https://phyweb.physics.nus.edu.sg/~phytanb/postprocessing.pdf
- [H17] musical noise as isolated spots (ICASSP 2017, search summary only):
  https://personalpages.surrey.ac.uk/w.wang/papers/HamonERWP_ICASSP_2017.pdf
- [EUS23] removing aliasing with a network, EUSIPCO 2023 (search summary only): https://eurasip.org/Proceedings/Eusipco/Eusipco2023/pdfs/0000321.pdf
- [PEK][NAM] anti-aliased oscillators (search summaries only): https://ccrma.stanford.edu/~juhan/pubs/Pekonen2010ICGCS.pdf ,
  https://mac.kaist.ac.kr/pubs/jnam-taslp2010.pdf
- [PO21] J. Pons et al., "Upsampling artifacts in neural audio synthesis", 2021 (search summary only): https://arxiv.org/abs/2010.14356
- [SR21] spectral replicas in neural vocoders (search summary only): https://arxiv.org/pdf/2111.11773
- [AUD-m] mirror frequencies after resampling without a filter (search summary only): https://forum.audacityteam.org/t/mirror-frequencies-on-fft-spectrum/102806
- [A25] Afchar et al., "A Fourier Explanation of AI-music Artifacts", ISMIR 2025 (search summary only): https://arxiv.org/html/2506.19108v1
- [M01] R. Martin, "Noise power spectral density estimation based on optimal smoothing and minimum statistics",
  IEEE Trans. Speech and Audio Processing 9(5), 2001 (abstract and summaries only).
  https://www.iks.rwth-aachen.de/publikationen/publications-detail//martin01c/
- [RX-dn] iZotope RX, Spectral De-noise manual: learned noise profile, adaptive mode (search summary only).
  https://s3.amazonaws.com/izotopedownloads/docs/rx9/en/spectral-de-noise/index.html
- [AU-dn] Adobe Audition, noise reduction / "Capture Noise Print" (search summary only).
  https://helpx.adobe.com/audition/using/noise-reduction-restoration-effects.html
- [At03] L. Atlas, "Modulation spectral filtering of speech", Eurospeech 2003 (abstract only).
  https://www.isca-archive.org/eurospeech_2003/atlas03_eurospeech.html
- [SG21] "SingGAN: Generative adversarial network for high-fidelity singing voice generation", 2021 (search summary
  only: neural vocoders and short-term high-frequency fluctuation). https://arxiv.org/pdf/2110.07468
- [GS23] K. Gerdes and K. Siedenburg, "Lead-vocal level in recordings of popular music 1946-2020", JASA Express
  Letters 3, 043201 (2023), doi 10.1121/10.0017773 (press release and summaries read; the number used is the
  paper's "around 1 dB since about 1975"). https://publishing.aip.org/publications/latest-content/lead-vocal-tracks-in-popular-music-go-quiet/
- [P06] C. Plapous, C. Marro, P. Scalart, "Improved signal-to-noise ratio estimation for speech enhancement" (two-step
  noise reduction), IEEE TASLP 2006. https://hal-univ-tlse3.archives-ouvertes.fr/INRIA/inria-00450766v1
- [CMS] "Custom mid-side signals" for running a one-channel enhancer on stereo (Dolby), 2022.
  https://www.alphaxiv.org/overview/2211.14378
- [MWF] Multichannel Wiener filter (spectral + spatial filtering), KU Leuven course notes.
  https://homes.esat.kuleuven.be/~dspuser/dasp/material/Slides_2023_2024/Chapter-4%20Adaptive%20Beamforming-pp40.pdf
- [K15] S. Kitic, N. Bertin, R. Gribonval, "Sparsity and cosparsity for audio declipping" (SPADE), 2015.
  https://arxiv.org/pdf/1506.01830
- [Z19] P. Zaviska, P. Rajmic et al., "S-SPADE done right", 2019. https://arxiv.org/abs/1809.09847
- [Z21] P. Zaviska, P. Rajmic, A. Ozerov, L. Rencker, "A survey and an extensible toolbox for audio declipping",
  IEEE JSTSP 2021. https://arxiv.org/abs/2007.07663
- [J86] A. Janssen, R. Veldhuis, L. Vries, "Adaptive interpolation of discrete-time signals that can be modeled as
  autoregressive processes", IEEE Trans. ASSP 1986.
  https://research.utwente.nl/en/publications/adaptive-interpolation-of-discrete-time-signals-that-can-be-model/
- [O15] L. Oudre, "Automatic detection and removal of impulsive noise in audio signals", Image Processing On Line
  5, 2015 (read in full). https://doi.org/10.5201/ipol.2015.64
- [NC13] M. Niedzwiecki, M. Ciolek, "Elimination of impulsive disturbances from archive audio signals using
  bidirectional processing", IEEE TASLP 2013 (abstract only).
  https://mostwiedzy.pl/en/publication/elimination-of-impulsive-disturbances-from-archive-audio-signals-using-bidirectional-processing,123745-1
- [NC-tm] M. Niedzwiecki, M. Ciolek, "Localization of impulsive disturbances in audio signals using template matching"
  (search summary only).
  https://pub.pg.edu.pl/pl/download/133086-localization-of-impulsive-disturbances-in-audio-signals-using-template-matching
- [V-tnp] S. Vaseghi, *Advanced Digital Signal Processing and Noise Reduction*, ch. 13, "Transient noise pulses": matched
  filter for detection, subtraction, interpolation (search summary only). https://studfile.net/preview/339602/page:2/
- [CTU22] Ozdogru, comparison of AR click detectors, CTU Prague 2022 (search summary only).
  https://mmtg.fel.cvut.cz/wp-content/uploads/2022/07/NS_047_Ozdogru.pdf
- [AUD] Audacity forum, "How about removing the stereo pops from mono records?" (search summary only).
  https://forum.audacityteam.org/t/how-about-removing-the-stereo-pops-from-mono-records/13898
- [NC17] M. Niedzwiecki, M. Ciolek, semi-causal and noncausal detection of impulsive disturbances (prediction errors
  judged together with leave-one-out interpolation errors), 2017 (abstract only).
  https://mostwiedzy.pl/en/publication/new-semi-causal-and-noncausal-techniques-for-detection-of-impulsive-disturbances-in-multivariate-sig,141122-1
- [MR24] O. Mokry, P. Rajmic, "Regularized autoregressive modeling and its application to audio signal
  reconstruction", 2024. https://arxiv.org/pdf/2410.17790
- [L01] K. Lebart, J. M. Boucher, P. Denbigh, "A new method based on spectral subtraction for speech dereverberation",
  2001. https://www.ee.columbia.edu/~dpwe/papers/LebBD01-ssdereverv.pdf
- [H07] E. Habets, *Single- and multi-microphone speech dereverberation using spectral enhancement*, TU Eindhoven 2007.
  https://research.tue.nl/
- [K12] E. Kokkinis, J. Reiss, J. Mourjopoulos, "A Wiener filter approach to microphone leakage reduction in close-
  microphone applications", IEEE TASLP 2012. (dblp: KokkinisRM12)
- [S18] F. Seipel, A. Lerch, "Multi-track crosstalk reduction using spectral subtraction", AES 2018.
  https://musicinformatics.gatech.edu/
- [P15] T. Pratzlich, R. Bittner, A. Liutkus, M. Muller, "Kernel additive modeling for interference reduction in
  multi-channel music recordings", ICASSP 2015 (search summary only). https://members.loria.fr/ALiutkus/kamir/
- [CR11] A. Clifford, J. Reiss, "Microphone interference reduction in live sound", DAFx 2011 (search summary only).
  https://dafx.de/paper-archive/details/8clJbpIDnpGeL9ePqKOcYQ
- [RXSR] iZotope RX, Spectral Repair, user manual, and "Removing intermittent noises using RX" (read through search summaries).
  https://s3.amazonaws.com/izotopedownloads/docs/rx9/en/spectral-repair/index.html ,
  https://downloads.izotope.com/docs/rx6/35-spectral-repair/index.html ,
  https://www.izotope.com/en/learn/removing-intermittent-noises-using-rx
- [RXDB] iZotope RX, De-bleed module, user manual (read through a search summary).
  https://s3.amazonaws.com/izotopedownloads/docs/rx9/en/de-bleed/index.html
- [RXD] iZotope, "Removing dropouts and gaps using RX" (search summary only). https://www.izotope.com/en/learn/removing-dropouts-and-gaps-using-rx
- [GR13] S. Gorlow, J. Reiss, "Model-based inversion of dynamic range compression", IEEE TASLP 2013 (search summary only).
  https://joshreiss.github.io/documents/2013/Gorlow%20Reiss%20-%20IEEE%20TASLP%202013.pdf
- [DYN24] Undoing dynamic range compression with a trained model, 2024 (search summary only). https://arxiv.org/html/2411.04337v1
- Drop-out and splice patents looked through (search summaries only): US 9799344, US 11183202, US 10152982, US 10176813, US 6044338, US 7039835, US 8463220, US 10079025.
- [E03] P. Esquef et al., "Removal of long pulses from audio signals using two-pass split-window filtering", AES.
  https://www.aes.org/e-lib/browse.cfm?elib=12221
- [A20] Low-frequency pulse suppression, open paper. https://arxiv.org/abs/2005.14181
- [P1] US20210366504A1, hum detection and removal. https://patents.google.com/patent/US20210366504A1
- [P2] US11488619, hum removal. https://patents.google.com/patent/US11488619
- [P3] US11373666, pre-echo post-processing. https://patents.google.com/patent/US11373666
- [N10] T. Nakatani, T. Yoshioka, K. Kinoshita, M. Miyoshi, B.-H. Juang, "Speech dereverberation based on
  variance-normalized delayed linear prediction", IEEE Trans. Audio, Speech, and Language Processing 18(7), 2010
  (the method as commonly described; the paper itself was not re-read for this work).
- [M-de] MathWorks, "Split-Band De-Essing". https://www.mathworks.com/
- [M-cep] MathWorks, "Cepstrum Analysis". https://www.mathworks.com/
- [AV] Avid, "What is spectral de-essing". https://www.avid.com/
- [iZ-m] iZotope, "De-essing a master" (search summary only). https://www.izotope.com/en/learn/de-essing-a-master-tools-tips-and-tricks
- [SA-m] Sage Audio, "De-essing during mastering" (search summary only). https://www.sageaudio.com/articles/de-essing-during-mastering
- [iZ] iZotope, "How to find and fix resonant frequencies". https://www.izotope.com/
- [SIB] "Sibilance detection and mitigation", US 10867620 (search summary only).
  https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/10867620
- [SOS-de] Sound On Sound, "Techniques for vocal de-essing" (search summary only).
  https://www.soundonsound.com/techniques/techniques-vocal-de-essing
- [D09] "Automated Equalization for Room Resonance Suppression", DAFx 2009 (search summary only).
  https://dafx.de/paper-archive/details/D6LuM-727vTaTBD4ftc-7Q
- [FB] "Method and apparatus for suppressing acoustic feedback in an audio system", US 5717772 (search summary
  only). https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/5717772
- [MQ] R. McAulay, T. Quatieri, sinusoidal analysis/synthesis (peak picking and frame-to-frame peak matching),
  1986; MIT Lincoln Laboratory overview "Audio signal processing based on sinusoidal analysis/synthesis" (search
  summary only). https://www.ll.mit.edu/r-d/publications/audio-signal-processing-based-sinusoidal-analysissynthesis
