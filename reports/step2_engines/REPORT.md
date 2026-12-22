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
