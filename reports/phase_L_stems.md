# Phase L part 1: stem session (whole song as 12-13 stems)

Version 0.6.0. Measured 2026-12-13 on Linux (GCC 13, 4-core container, 15 GB RAM).

## What it does

`counterwave_cli stems <folder>` (or drag the folder onto `STEMS_GENTLE_CLEAN.bat` / `STEMS_DEEP_CLEAN.bat`):

1. Loads every WAV in the folder as one song (2 to 16 stems). Suno names such as `Fingertips (Backing Vocals).wav`
   become the labels. The full mix is found automatically (`Fingertips.wav` next to the stems, or a file starting with `MIX`).
   Stems must match in sample rate, channel count and length; a mismatch is refused and names the stem.
2. Silent stems (peak below -60 dBFS) pass through bit-exact and are not used as bleed sources.
3. Stage 1 (stem bleed) runs in place across the active stems, from single-precision magnitudes, computing one stem's gain at a time.
   The maths is unchanged; `runAutoChainStems` uses the same lean path.
4. Stages 2-5 run on several stems side by side. The number of stems at a time comes from a RAM plan: half of the installed RAM
   (`--ram-gb` overrides it), about 150 bytes per channel-sample per stem (measured 144), capped at half the hardware threads.
   It refuses to start if one stem at a time would not fit in 80% of RAM.
5. Each stem is written the moment it is done and then freed.
6. Recombine check and outputs: the cleaned stems, `REBUILT_MIX`, `REBUILT_MIX_DIFFERENCE` (what was removed), `STEM_SUM`,
   and `stem_session_report.txt/.json`.

## Real song: "Fingertips" (Suno, 12 stems + mix, 48 kHz 16-bit stereo, 232.8 s)

Pulled from Steven's Suno library with no download credits used.

| | before (`clean-stems`) | stem session |
|---|---|---|
| time | 789 s | 394 s (3 stems at a time) |
| peak RAM | 12.6 GB | 11.3 GB (plan estimate 11.9 GB) |
| cleaning per stem | — | identical (same removed level on every stem) |

Brass (-90 dBFS peak) and Woodwinds (-90 dBFS) were found silent and skipped. Stage 1 found bleed into Guitar (removed -50 dB re stem)
and Vocals (-77 dB); the other stems came out of stage 1 unchanged. Stages 2-5 removed between -30 dB (Backing Vocals) and -87 dB (Bass) re stem.
Cleaning changed the whole song by -34 dB.

Memory plan for 13 full-length stems (232.8 s stereo): 16 GB RAM gives 1 stem at a time (peak about 5.8 GB), 32 GB gives 4 (15.2 GB),
64 GB gives 8 (27.6 GB, cap 8). On Steven's i7-14700HX (28 threads) the time scales with the stems running at once; 1 stem at a time is about 53 s per active stem.

## Finding: Suno stems do not add back up to the song

The 12 stems summed are 1.6 dB louder than the mix and the leftover (mix minus the best-gain stem sum) is only 14.1 dB below the mix.
There is no time offset (best lag 0 samples, correlation 0.973) and no phase shift; the stems are louder in the highs (best gain about 0.85
below 2 kHz, 0.62 to 0.70 above) and the leftover is noise-like, at -14 to -17 dB in the main bands and -4 to -7 dB above 2 kHz.
This is how neural separation behaves: its masks do not sum to one.

Consequence: a plain sum of the cleaned stems would change the song even if nothing were cleaned. So `REBUILT_MIX` is mix-preserving:
original mix minus the fitted gain times (original stem sum minus cleaned stem sum). Everything the separation missed stays; only what
cleaning took out of the stems goes. `STEM_SUM` is still written for comparison. A lab test locks this
(`stems_rebuilt_mix_keeps_what_the_separation_missed`: a part held by no stem survives in the rebuilt mix and is missing from the stem sum).

## Tests (`tests/integration/test_stems.cpp`, 7 cases)

- Suno label parsing.
- RAM plan for 13 full-length stems at 4, 16, 32 and 64 GB (4 GB refused).
- Session with 3 stems side by side is bit-identical to the sequential auto-chain; a zero stem and a -70 dBFS stem pass through bit-exact.
- Recombine with everything off: fitted gain exact, the rebuilt mix equals the mix (above 250 dB SNR).
- Mix-preserving rebuild when the stems do not rebuild the mix.
- Bad sets refused: length, sample rate, too many stems, mix shape, not enough RAM.
- A 13-stem song (10 parts + 3 empty), 4 stems at a time; inputs freed after cleaning.

## Part 2: stem mode in HEM CounterWave Studio

OPEN STEMS (folder picker) or drop a folder on the window. BEFORE is the full mix (or the stems added up when the folder has none).
Gentle, then Deep, run the stem session in the background ("Cleaning stems: 4 of 12 done") and save every file into
`HEM_GENTLE_CLEAN_STEMS` / `HEM_DEEP_CLEAN_STEMS` inside the folder as they finish. GENTLE / DEEP play the rebuilt mix; REMOVED plays
what was taken out. The STEMS list shows each stem's peak and what each preset took out; silent stems are marked. Clicking a stem
(after cleaning) makes 1-5 play that stem alone: original, Gentle, Deep and what each removed, at the same spot in the song.

Checked on a 30 s slice of the Fingertips stems (12 stems + mix, Suno names): both presets about 41 s each on a 4-core box, 7 active stems,
stem focus switches cleanly (screenshots). Tests: `session_stem_folder_renders_and_focuses_stems`,
`session_stem_folder_without_mix_and_bad_folders` (ASan + UBSan clean).

## Not done

Per-stem preset choice, live mute/solo mixing across stems, stems of different lengths (Suno stems always match).
