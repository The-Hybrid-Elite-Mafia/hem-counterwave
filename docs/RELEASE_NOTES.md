# HEM CounterWave release notes

## 1.3.3 (test version, not released; branch `repairs-clean-start`)

The engines and their limits are those of 1.3.2 (below), with the changes listed here. Nothing here has been judged by ear.

**A simple start screen.** OPEN SONG, FIX MY SONG (the same as AUTO RESTORE), BEFORE / AFTER, OPEN FOLDER. Everything else is behind ADVANCED,
with a button to come back. BEFORE and AFTER go on from the same spot at the same loudness. It names the file it saved, says when a song
was already clean, and shows how long it still takes once that is known.

**What the app's own check finds is on the screen**, in plain words, with the times to listen at. Click a time, or its orange mark on the song.

**The screen fits.** The size comes from the Windows zoom and from the window, and follows when the window is resized. Names that are too long end in
"..." and show in full when you point at them. A test on Windows looks at every page at 100, 125, 150, 175 and 200% zoom on 1920x1080 and 2560x1600
and fails when a word or a button is cut off or lies on another, or when a panel flickers. It found one: with stems open, the left side of
QUICK CLEAN could flicker at some window sizes. Fixed.

**The REPORTS page no longer slows the window down.** Up to 1.3.2 the RESULT page measured the whole song again for every picture on the screen.
Now it is worked out once, together with the repair. The text is the same.

**Fewer clicks made by the repair itself.** 01 IMPULSE ZERO, 02 POP SURGE and 03 CRACKLE MATRIX sometimes smoothed a sharp sound in one channel only,
while the other channel carried the same sound. The difference between the two was a new click. Such a place is left alone now. A click, crackle or pop
that really is in one channel only is still repaired.

**The two reports agree.** The restoration report left out what a repair does on purpose (an S sound turned down), the validation report counted it: "kept" beside
"limit exceeded". Both now use the same rule, both also say what it comes to with everything counted, and both name the longest change and where it
is. The limit itself did not change (120 ms). The Musical DNA checks follow the same rule in both reports now, and their limits did not change either.

**All CPU cores are used,** with the same result to the last bit. It needs more memory than before: up to 6.8 GB for a song of 4 to 5 minutes.

## 1.3.2 (test version, not released; branch `repairs-clean-start`)

Numbers, methods and limits of everything below: `docs/REPAIR_RESEARCH.md`. Almost all of it was measured on made-up test songs.
Nothing here has been judged by ear.

**Off in this version, not fixed**
* **04 FIZZ ERASER is parked.** It did not reach the marks. It stays off until it can be tested on a real fizzy song.
* **14 SPACE RECLAIM is dropped.** It did not remove enough reverb to reach the marks.
* Nobody can switch them on (screen, AUTO RESTORE or command line), and their checks are listed as OFF and not counted. The code is kept.

**Installs next to an older version.** 1.3.2 has its own folder (`HEM CounterWave 1.3.2`), its own Start menu entry and shortcuts with the
version in their names, its own "Open with" entry and its own Uninstall. Installing or removing it does not touch 1.3.1. The window title shows the
version.

**08 SIBILANCE ZERO works on vocal stems and on full mixes.** Limits: the part that finds the singer by place only helps when the hi-hats are
panned away from the singer. With centred hats it does nothing, and on 5 real songs it could not find the singer and fell back to the older
way. A second finder, which tells an S from a hat by its shape, covers centred hats on the made-up test songs, just over the mark on
light damage. On 6 more real mixes neither took hold and the older way did all the work.

**New: on a full mix SIBILANCE ZERO leaves drum hits alone** (short, loudest at the start, then dying away). On 11 real mixes checked against their
stems, the drum sounds it turned down went from 26 to 10, and all 366 real S sounds are still turned down. The 10 left are long cymbal washes or hits
that keep their level. On a vocal stem the rule is not used and nothing changes.

**New modules**
* **13 SPECTRAL SURGEON**: repairs the boxes you draw. It cannot bring back a drum hit or a word that lies under the noise.
* **18 ALIAS GUARD**: takes out the mirrored copies a bad sample-rate change leaves. Whole song or whole stem only.
* **20 DYNAMIC INTEGRITY**: turns sudden level drops (4 to 26 dB, 25 to 300 ms) back up. It can miss one that starts or ends under a drum hit.

**Also changed**
* **16 GAP RECOVERY** is now really in use inside 01 IMPULSE ZERO. Before, the rack said so but nothing chose it.
* The app no longer says "Restored" or writes a _RESTORED file when nothing was repaired.
* Repaired or improved: Pop Surge, Noise Phantom, Atmos Air Clean, Harmonic Integrity, Resonance Guard, Hum Null, Crackle Matrix, Clip Rebuild,
  Impulse Zero, Transient Forge, Codec Recovery, stem bleed removal, AUTO RESTORE and the safety checks.
* **Known and not changed:** 01 IMPULSE ZERO, as in 1.3.1, takes the hard edges of raw chip-style synth waves for clicks and can damage them.
  Leave it off on such a stem.

## 1.3.1 — Wiring and engine audit

* **COMPETITION LAB runs in the program.** The tab used to show a fixed table and send you to a command prompt. It
  now runs the real competition (quick: seconds; full: about 10 minutes, can be stopped), shows every method's
  measured scores and the verdict, and saves the same report and CSV files as `counterwave_cli compete`.
* **Validation table covers all 15 engines.** Space Reclaim, Transient Forge, Comb Guard and Glue Bus were missing.
  Engines that passed the held-out validation (declip, denoise) now show green; they showed grey before because the
  colour check only matched the exact word "validated".
* **No more silent no-ops.** Switching on 14 SPACE RECLAIM, 15 TRANSIENT FORGE or 26 GLUE BUS (or allowing generative
  for 06) after ANALYZE used to let RESTORE run without them and say nothing. RESTORE now asks you to analyze again.
* **Diagnostic assistant.** "Too much reverb" is now checked by Space Reclaim (it used to say no engine could measure
  reverb), "hollow / phasey" by Comb Guard and "smeared, washed" by Transient Forge. When a module is off it says
  "not measured, switch it on", never "not found".
* **Honest stage reports.** Every Continuum stage now says how much of the engine's proposed change the Musical DNA
  and correction-budget checks left in.
* **The safety checks no longer cancel real repairs.** They compared every stage with the song as it came in, so a
  perfect hum or hiss repair looked like damage (hum kept 1%, hiss rejected). Now each repair gets credit for the
  defect it measured (the clicks, clipped runs, thumps and crackles it found, its hum lines, the steady hiss floor,
  the diffuse reverb cells, or a whole-song polarity / comb undo) and only what it changes outside that is judged.
  A stage the checks reject is skipped and the later stages still run (it used to stop the chain). Multi-defect test
  song: +13.5 dB closer to the clean original through Continuum and AUTO RESTORE; a 6 dB top-end cut and flattened
  drum attacks on clean music are still rejected.
* **QA harness (`counterwave_qa_harness`).** A reusable test bench (engine-agnostic core, CounterWave adapters) that
  puts every engine through 7 gates at 44.1 / 48 / 88.2 / 96 kHz in 32-bit float: meter self-check, wiring, real
  work (bit-exact bypass and 0%, monotonic strength, loudness-matched defect reduction, clean material left alone),
  sample-rate and block-size invariance, real-time safety and faults (NaN, Inf, +100 dBFS, denormals, zero heap
  allocations in the playback callback), the chain guards, and determinism. Every measurement is recomputed
  independently in float64 with NumPy/SciPy. Runs in CI on Windows and Linux, under ASan+UBSan and under TSan; each
  run uploads `qa_report.json` / `qa_report.md`. Guide: `tests/qa_harness/README.md`.
* **Bugs the harness found, fixed:** one NaN / Inf sample spread over the whole song (Glue Bus, Hum Null) or hung the
  clean chain; one +100 dBFS spike raised a Glue Bus song by 17 dB; a partial stereo fix in Continuum cancelled the
  polarity / delay repair; Hum Null took a looped kick's comb for hum and missed hum under a bass line; the noise
  floor took a held sung note for hiss (-12 dB) and never confirmed hiss on clips under 8 s; declip went blind when
  a few clicks were louder than the clipping, and "repaired" 6000 peaks of an unclipped test tone; Hum Null fitted
  -150 dB rounding lines of a test tone (adding -104 dB of new content); Pop Surge made pulses worse at 88.2 / 96 kHz
  and smeared the voice under them; Harmonic Integrity missed G3 voices and drifted out of time; the Gentle chain
  failed on files under 4096 frames and stem sessions at 0% were not bit-exact; playback passed NaN to the device and
  a new song played from the old position; Musical DNA read a tempo into a held note's vibrato; Hum Null took the
  lines of a sample-exact loop for steady tones.
* **New tests.** Every engine (14 plus the Glue Bus finish) is checked on 48 kHz 32-bit float stereo test material:
  bypass and 0% are bit-identical, strength 25-100% changes more each step with no NaN, Inf or added DC, and the
  planted defect really goes down. The playback callback is measured to make zero heap allocations.
* Quick Clean screen header no longer says "PHASE U"; `docs/STATUS.md` brought up to date.


## 1.3.0 — Comb Guard, Glue Bus

* **19 COMB GUARD** (`comb`, rack slot of CODEC RECOVERY): finds a fixed comb filter inside a channel (the song plus
  a copy of itself 0.7-12 ms later: hollow, "phasey") from the mean cepstrum of the loud frames, and undoes it with
  the exact inverse. A held note whose pitch period falls in the same range is told apart by the second cepstral
  peak (a real comb shows -a/2 there, a note shows a positive peak). Lab: planted combs 0.8-9 ms found within one
  sample, error -9..-14 dB -> -29..-52 dB after the inverse; clean lab material (voice, plucks, hats, mix, 3 seeds
  each) and the real songs Dead Silence, Different Devils and Fingertips (mix + guitar stem) are
  not offered. Finding: none of the real Suno songs carries a fixed comb (largest |a| 0.07, below the 0.12 bar).
* **26 GLUE BUS** (`glue`, rack slot of MASTER & FINISH, `continuum --glue`): mix-bus compressor + 2-band dynamic EQ
  laid out from the published control set of THE BUS+ (User Guide rev 1.1): 11 ratios (1.3 .. 20 and -2.5, -1.5,
  -0.5), 11 attacks (0.1 .. 40 ms), 9 releases (0.05 .. 1.2 s) + two-stage AUTO (100 ms / 12 s) and AUTO 2
  (50 ms / 6 s), 12 dB/oct side-chain HPF to 300 Hz, LOW THD, feedback detector, colour (9 levels), classic / parallel
  mix, 4 stereo modes, D-EQ with the guide's 16 frequency points per band, 23 range steps, bell with proportional Q.
  Every control is measured against those numbers in `tests/integration/test_glue_bus.cpp`. Our own code and names;
  clean by default, loudness matched, peak-safe. A finish, not a repair: off unless switched on.
* Numbers: `reports/v1_3_0_comb_guard_glue_bus.md`.

## 1.2.0 — Space Reclaim, Transient Forge, resonance note gate

* **14 SPACE RECLAIM** (`dereverb`): diffuse room / reverb reduction for stereo songs. Off unless switched on (rack
  power, `continuum --reverb`). Lab: late-reverb error -1.85 -> -3.66 dB; a dry mix is not changed.
* **15 TRANSIENT FORGE** (`transient`): turns down the smear that swells in before a smeared hit, never the hit
  itself. Off unless switched on (rack power, `continuum --transients`). Lab: 17-19 of 30 smeared hits found, smear
  before them -1.8 to -2.6 dB, attacks untouched, nothing found in clean material. Optional attack lift
  (`enhance_db`) is labelled as an enhancement.
* **Resonance stage** no longer cuts a held note's partials (Fingertips 3:36, 2016 Hz). Gentle Clean now keeps the
  whole correction budget on Fingertips.
* Numbers: `reports/v1_2_0_space_reclaim_transient_forge.md`.

## 1.1.1 — tuning pass (Continuum, sibilance)

* **HEM Continuum** no longer treats sustained notes as hum: the hum slot only repairs a real 50 / 60 Hz mains hum
  family. Full-length lab songs: SDR gain -3.0 / -4.7 dB -> +1.5 / +1.5 dB; change to a clean song -24 / -21 dB ->
  -40 / -42 dB. Real songs now pass the correction budget.
* **Sibilance stage** (Gentle / Deep Clean): softer, per-bin shaped cut with a built-in top-end limit. Full
  Fingertips song, Gentle: top end turned down 1.23 -> 0.38 dB, worst band 2.07 -> 0.60 dB (inside the budget);
  Deep: 1.61 -> 1.00 dB. Deep can still go further on a song really full of harsh "s" sounds.
* Before / after numbers: `reports/tuning_v1_1_1.md`.

## 1.1.0 — one-press AUTO RESTORE

* **AUTO RESTORE** button (restoration workspace toolbar): ANALYZE → approve every proposed repair → RESTORE →
  VALIDATE → EXPORT in one press, with step display (AUTO 1/4 … 3/4), STOP, and a plain-English result line
  ("N of M repairs kept"; says so when the safety checks rejected everything). A song with nothing to repair is left
  untouched. `--auto` automation flag.
* Toolbar buttons widened so REVIEW PLAN is no longer cut off.

## 1.0.0 — first complete build (spec phases A–Y)

Everything in the spec's phase plan has been built to the point described in `STATUS.md`; modules without an engine
are labelled NOT BUILT in the program rather than faked.

* **Restoration workspace** (Steven's target layout): analyze → plan → restore → validate → export, 27-module rack,
  A/B/Δ monitoring, spectrogram, artifact / protection / confidence maps, diagnostic assistant, Musical DNA guard,
  correction budget, undo/redo.
* **Engines**: Impulse Zero declick, crackle, thump, declip (A-SPADE), denoise, defizz, air, Hum Null, harmonic
  integrity (warble), stereo repair, shimmer / haze, sibilance, resonance; HEM Continuum full-song coordination;
  CounterWave residual ledger.
* **Quick Clean** (Gentle / Deep), **stem folders** (12-13 stems), optional **AI Rebuild**.
* **Validation**: independent validation framework, competition lab, full-song benchmark (`BENCHMARK.bat`),
  **blind Listening Lab** (ABX, preference, MUSHRA).
* **Robustness**: malformed-file fuzzing (30,000 mutated WAV files rejected or read safely), edge-case audio
  through every path, sanitizer builds in CI.
* **Packaging**: per-user Windows installer with Start menu / desktop shortcuts and "Open with", uninstaller,
  portable zip, user manual, third-party notices.

Measured in the full benchmark (`reports/phase_V_full_song_benchmark.md`): Gentle Clean improved both lab songs
(+0.9 dB) and changed clean material least; HEM Continuum removed the most defects on real songs but made the
full-length lab songs worse (-3 to -4.7 dB) and changed clean material at -21 to -24 dB, so it stays an explicit,
reviewed choice.

Known limits: see `USER_MANUAL.md`, "What it does not do (yet)", and `STATUS.md`. No independent listening panel has evaluated the
results yet; the program is not code-signed.
