# Step 2: make the engines work

Marks as in step 1 (3 dB, 70% kept, clean song under -60 dB, no harm over 0.5 dB). Never lowered. Lab material only so far.

## 1. New tests, and how 1.3.1 did

Gate 9 (keep): `counterwave_qa_harness --gates 9`. A kept part may change by 1 dB at most.
Gate 8 (words): `--gates 8`, now every repair in the damage table, light and heavy, in the real app model.

| Test | 1.3.1 | Now |
|---|---|---|
| Bass held at 60 / 100 / 120 Hz, plucked, safety checks on | 0.0 / -10.7 / -10.0 dB | 0 / 0 / 0 |
| Same, synth notes of 7.5 s | -1.0 / -2.2 / -1.2 dB | 0 / 0 / 0 |
| Same, one note held all song (starts after 1 s) | 0 / -2.0 / 0 dB | 0 / 0 / 0 |
| Same nine, engine alone | -9.9 to -28.1 dB | 0 |
| Clean song under Hum Null (worst of the nine) | -6.5 dB change | untouched |
| Hum Null on real hum, light / medium / heavy | 0.35 / 1.26 / 21.34 dB | 0.35 / 1.26 / 21.34 dB (not better yet) |
| Quiet breaths, soft cymbals, reverb tails, air under Noise Phantom | at most 0.15 dB lost | same (engine not changed yet) |
| "Restored" shown, or a _RESTORED file written, when nothing changed | 2 repairs did it (whistle heavy, Space Reclaim on a heavy voice) | 0 |

Not covered: a bass note that sounds from the very first sample of the file to the last without a break is the same
signal as mains hum. Hum Null can still take that one.

## 2. What changed

- Hum Null: hum never stops, a note does. When all the lines it would remove vanish at the same moment, they are a
  "held-note": reported, never removed.
- The app: "Restored" only for repairs that changed the song and that the safety checks did not mostly hold back. Weak
  ones are named as weak with the share kept; the rest are named under "Did nothing". Nothing repaired = no _RESTORED
  or _DIFFERENCE file, only the report.

## 3. Space Reclaim (tuning seed 31, lab material, factory settings)

NOT good enough: a voice alone misses the mark at every level, and a full mix reads 2.998 at light and 2.94 at medium, both under
the 3 dB mark. (An earlier version of this page rounded 2.998 to 3.00 and called it a pass. It is a fail: 4 of 9 pass, not 5.)
Not judged by ear. Unseen seeds not run yet.

| Material | 1.3.1, safety checks on | Now, engine alone | Now, safety checks on | Result |
|---|---|---|---|---|
| Full mix, light / medium / heavy | 0 / 0 / 0 dB | 3.08 / 3.29 / 3.82 | 2.998 / 2.94 / 3.25 dB | FAIL / FAIL / pass |
| Drums | 0 / 0 / 0 dB | 4.29 / 5.05 / 4.20 | 4.01 / 4.12 / 3.68 dB | pass / pass / pass |
| Voice alone | 0 / 0.07 / 0 dB | 2.80 / 2.56 / 1.88 | 1.67 / 2.08 / 1.21 dB | FAIL / FAIL / FAIL |

- Clean songs untouched. Worst harm 0.49 dB (bass, full mix, light; mark 0.5).
- How: a new engine splits dry sound from room by where it sits between left and right, then predicts the late tail from
  what was played before (`engines/dereverb/RoomSplit.*`).
- Why it is stuck near 3 dB: sideways, half the room's energy can be told apart from the dry sound. The other half sits on
  top of it. Only late tails can be predicted, and in the bass, where most of this damage is, notes predict themselves.
- Songs with wide pads or double-tracked guitars can look like a room. Unsure cases are shown as "suspected" and left alone.
- Maximum reduction went from 9 to 24 dB (stereo). Mono songs still use the old engine and its 9 dB.
- What the safety checks credit to the room changed: per cell, up to 1.5 times the level that has no fixed place. If the full
  repair is refused, the next try is that part alone. No limit was loosened.
- Slow: tens of seconds for a 12 s clip. A whole song takes minutes.

## 4. A fault in the safety checks

A song with a beat slower than about 60 BPM read as a 1 to 5% tempo change when compared with itself (limit 1%). So the
safety checks could refuse every repair on it. Fixed; test `musical_dna_a_slow_beat...` fails on the old code.

## 5. Hum Null, second round (tuning seed 31, lab material, factory settings)

BROKEN BY THIS ROUND, both found after it was pushed (11083d1), neither fixed:
- Grid bass is taken out as hum. Notes that restart on the same phase with short gaps: `tests/scratch/hum_random N mix same`
  gives 30 of 30 sustained basses eaten, gaps up to 0.2 s. The fix chat measured -49 to -80 dB where e90f340 lost nothing.
  60, 100 and 120 Hz all fit a whole number of turns in a beat at 120 BPM, so this is not rare.
- Gate 2's 30 s hum song (60 Hz and harmonics at -15 dB, bass and kick at 132 BPM): 1.3.1 took out 12.38 dB, now 2.96 dB
  (mark 10). Three of six tones are called held notes and left in.

NOT good enough: 60 Hz hum hiding under a bass that plays the same note is not found (the bass is left alone). Hum weaker than
about -40 dBFS under a mix is only reported as suspected. Files under 10 s still use the old way. Not judged by ear.

| Hum on a full mix | 1.3.1 | Now, safety checks on |
|---|---|---|
| light, -25 dB | 0.35 dB | 15.58 dB |
| medium, -15 dB | 1.26 dB | 24.73 dB |
| heavy, -5 dB | 21.34 dB | 36.15 dB |

- Bass: 18 lab basses at 60, 100 and 120 Hz (rests, late entry, early end, short gaps, very quiet, 808s, with hum under
  it) all keep their level: 0.00 dB lost. Before this round the quiet ones lost 18 to 22 dB and the one with hum 11.75 dB.
- 144 random basses with 4 to 14 s notes in three levels: 0 taken for hum. A first version of this same method took 20 of
  them, which the harness alone did not show.
- 72 random hums: 45 found. All 24 loud ones, 21 of 24 at a middle level, none of the weakest 24 (reported as suspected).
- A dropout of 0.1 or 0.5 s in real hum no longer stops the repair (29 to 39 dB out).
- How: `engines/hum/SteadyHum.*`. Hum is one unbroken tone per harmonic for the whole song; that one tone is measured over
  the whole song and only that is removed. Any new start, rest or ringing out makes it a note.
- Known limits: a bass from the first to the last sample without a break is the same signal as hum. So are notes that
  restart at the exact same phase with short gaps (see the top of this section; it said 0.15 s here, 0.2 s fails too).
- Seen in real songs: three Suno songs carry steady tones at 850 and 900 Hz, about -46 to -52 dBFS, the same in each. The
  real cymbal recording does not. Reported as suspected, not removed.
- The command line version (and the drag-and-drop file) now says "NOTHING REPAIRED" and writes no CONTINUUM_RESTORED.wav
  when nothing changed. Run by hand both ways; no automatic test.

## 6. Space Reclaim: wide parts of a dry song

Twelve cases added first (gate 9): wide pad, doubled guitars, stereo chorus, wide backing voices; quiet and loud in a dry full
mix, and on their own. The version of b8ad19d failed one: a loud wide pad lost 5.3 dB, engine alone and with the safety checks.
Now all twelve songs come out untouched, and the damage table is the same as in section 3 (4 of 9 pass).

- New check: a room is one fixed filter of the dry sound. That filter is learned on part of the song and tried on the rest.
  Two players or detuned oscillators fail it even when their levels move together.
- About 120 random lab songs: every wide part scored 0.135 or less, rooms from -10 dB up 0.150 to 0.93. The line is 0.17, so
  1 of 15 random full mixes with a room of -10 dB or louder is only "suspected".
- The price: a room in a song that ALSO has wide pads or doubled guitars is only "suspected" (all 4 tried). So are all
  4 real files. Space Reclaim does nothing on those today.
- Not tested: a wide part added to a song whose room is found. If the room is found, wide parts can be thinned with it.
- Speed: a 3 minute song takes 36 s to look at and 305 s to repair on this 4-core machine, engine alone, 1.6 GB of memory.

## 7. Last full run before handover (ebcc855, seed 31 only)

- Damage table: 26 of 81 pass (1.3.1: 20). All 20 old passes still pass; the 6 new ones are Hum Null 2, Space Reclaim 4.
- Memory check (ASan, UBSan) and thread check (TSan) on the steady hum and Space Reclaim unit tests: clean.
- 222 of 222 unit tests and the studio tests pass.
- Gate 5: every fail was already there in 1.3.1, and hum now passes. Gate 6: no fails. Gate 2: one new fail, the 30 s hum song in section 5.
- Not run: unseen seeds, listening, Windows by hand.
