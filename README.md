# HEM CounterWave — Omega Continuum
**Hybrid Elite Mafia Audio Sciences** · version 1.3.3 (phases A-Y: engines, Continuum, validation, diagnosis, studio workspace, benchmark, listening lab, installer)

A standalone C++23 audio restoration lab for AI-generated music: the engine core, a command-line tool and
**HEM CounterWave Studio**, the desktop window.

## Install (Windows)
Run `HEM_CounterWave_1.3.3_Setup_x64.exe` (per-user, no administrator rights; installs next to older versions in its own folder; Start menu, optional desktop shortcut
and "Open with" for WAV / FLAC / MP3), or unzip the portable `HEM_CounterWave_1.3.3_windows_x64.zip`. Full guide:
[docs/USER_MANUAL.md](docs/USER_MANUAL.md). Release notes: [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md).

## HEM CounterWave Studio (Windows: `HEM_CounterWave_Studio.exe`)
The window opens on a **simple screen**: OPEN SONG, FIX MY SONG, BEFORE / AFTER, OPEN FOLDER. **ADVANCED** opens the full
**restoration workspace** (Steven's target layout), described here. Nothing is ever processed on import.
**AUTO RESTORE** (one press): scan, approve every proposed repair, restore, validate and save next to the song.

1. **IMPORT** a song (WAV, FLAC or MP3) or drop it on the window. Everything starts in the zero state: every module off at 0%.
2. **ANALYZE** scans the whole song with every engine (a few minutes for a 4-minute song). The song is not changed.
   The ARTIFACT MAP / MUSICAL PROTECTION / CONFIDENCE lanes and the RESTORATION PLAN fill in.
3. Tick plan lines (or **APPROVE ALL**), or describe what you hear in the **DIAGNOSTIC ASSISTANT** and press
   **APPLY SUGGESTION**, or set modules by hand in the 27-module **RESTORATION ENGINE RACK** (power + strength). The
   **HEM CONTINUUM** knob is the master strength. Modules marked NOT BUILT have no
   engine yet, and 04 FIZZ ERASER (parked) and 14 SPACE RECLAIM (dropped) are off in this version, not fixed; none of these can be switched on.
4. **RESTORE**. Compare with **MONITOR A ORIGINAL / B RESTORED / Δ DIFFERENCE** (keys 1 / 2 / 3, same spot, no click).
   **S** on a rack module plays only what that module changed. **UNDO / REDO** step through the last 3 restores.
5. **VALIDATE** measures the restored song against the original; **EXPORT** writes `<song>_RESTORED.wav`,
   `_DIFFERENCE.wav` and the reports next to the song. The original is never changed. Nothing goes online.

**COMPETITION LAB** tab: runs the algorithm competition in the program (quick run in seconds, full run about 10
minutes), shows each method's measured scores and the verdict, saves the report next to the song, and lists the
validation status of all 15 engines.

**LISTENING LAB** tab: a blind test the program runs for you. Pick ABX (can I hear a difference?), PREFERENCE (which
sounds better?) or MUSHRA (rate versions 0-100 against the original, with a hidden reference and a dull 3.5 kHz
anchor). Versions are level-matched and play from the same spot; labels stay hidden until the end; SAVE RESULTS writes
the answers and the revealed mapping next to the song.

**BENCHMARK.bat**: drag songs onto it to benchmark Gentle, Deep and HEM Continuum on lab songs with a known clean
original plus your own songs (1-2 hours, writes `BENCHMARK_REPORT.md`).

**QUICK CLEAN** (top right) opens the one-click screen: press RENDER on **Gentle Clean** / **Deep Clean**, switch
BEFORE / GENTLE / DEEP / what each removed with keys 1-5, SAVE FILES. Stem folders (12-13 Suno stems) and the optional
AI Rebuild live there too.

## What works today (built and tested)
- **Lossless WAV in/out**: 16-bit, 24-bit, 32-bit integer and 32/64-bit float, 44.1–192 kHz, mono or stereo.
  Loading a file and saving it back with nothing switched on gives **byte-for-byte the same audio** (tested).
- **Full-song analysis** that never changes the audio: levels, DC offset, possible hard clipping,
  how far up the frequency range the content goes, and a click/pop scan of the whole song, in plain English.
- **Restoration plan + approval gate**: nothing is processed until you approve. The original file is never overwritten.
- **Click/pop repair engine** (Burg AR detection + Janssen LSAR reconstruction). Every sample outside the
  repaired spots stays identical. It also exports a "residual" file that holds exactly what was changed.
- **HEM Continuum auto-chain** (`engines/clean/`), two presets, **Gentle Clean** (safe default for full mixes) and
  **Deep Clean** (stronger shimmer/haze removal for rough Suno tracks). Fixed order: 1 stem bleed removal (only when
  stems are loaded), 2 metallic shimmer and digital haze suppression (no static high-cut), 3 adaptive sibilance control
  (4.5-12 kHz, consonant-aware), 4 dynamic resonance suppression (narrow cuts only on ringing peaks), 5 conservative
  declick/declip (roll protection, start-of-file fix). Mastering stays bypassed. The **DIFFERENCE (removed)** signal is
  checked automatically: if it holds vocal body (150 Hz-2 kHz) or drum attacks, the stage responsible is backed off
  until it doesn't.
- **Artifact Genome** (`docs/artifact_genome/`): measured fingerprints of defects found on real Suno songs. First entry
  HEM-AG-0001 (a tick at both zero crossings of a sustained 808) is detected and reported; since the producer later
  judged the original fine it is not repaired by default. Dense rolls that match no known defect are listed as
  "protected-transient" and left untouched.
- **AI Rebuild** (optional, generative, **off by default**, stems only): AI models re-render each stem that has one
  (vocals, guitar, bass, keys, synth, strings/brass/woodwinds, drums, percussion): de-noise first, then the instrument's
  restoration model. Needs the `AI_PACK` folder (about 4.3 GB of model files plus ONNX Runtime) next to the program.
  In the Studio: open a stem folder and switch **AI REBUILD** on. A stem the AI wipes out is caught and gets the normal
  cleaning instead. See `reports/phase_M2_ai_rebuild.md` (models trained on non-commercial data: check before selling).
- **Ground-truth lab** that makes clean test music, injects known clicks, and scores the repair against the clean original.
- **QA harness** (`counterwave_qa_harness`, `tests/qa_harness/`): a reusable test bench that puts every engine and the
  playback path through 7 gates (meter self-check, wiring, real work, 44.1-96 kHz and block-size invariance, real-time
  safety and NaN / Inf / +100 dBFS faults, the chain guards, determinism) in 32-bit float, writes `qa_report.json` /
  `qa_report.md`, and has every number recomputed independently in float64 by `reference_python/verify_reference.py
  --qa-dump`. The core knows nothing about CounterWave, so other projects can plug in their own adapters.
- **CounterWave Core** (`clean ... --ledger folder`): records what every cleaning stage changed as its own audio file,
  proves the stages add up exactly to the total change, flags stages that undo or repeat each other's work, and can
  reject a stage or a whole class of change (`--reject 2`, `--reject-class D`). Output unchanged. See
  `reports/phase_O_counterwave_core.md`.
- **Musical DNA protection** (`dna`, `dna-check`, `clean --dna <profile>`, `stems --dna auto`): measures what makes the
  original musical (pitch, vibrato, formants, kick/pick/drum attacks, bass, timing, tempo, harmony, dynamics, stereo,
  ambience, intentional distortion, timbre, balance) with instrument profiles for vocals, drums, bass, guitars, keys,
  synth, orchestral and full mixes, builds a protected-region map, and judges every correction against it. A correction
  that damages the music is restored where it hurts, backed off, or rejected (the original is kept). User overrides:
  `--protect 12.5-14[@2000-8000]`, `--allow 30-31`, `--dna-off id`, `--dna-limit id=value`. Off unless asked for.
  See `reports/phase_P_musical_dna.md`.
- **HEM Continuum** (`counterwave_cli continuum song.wav --out folder [--approve all]`): every engine scans the whole
  song and a restoration plan is written with full-song corruption, protection and confidence maps; nothing changes
  until actions are approved. Approved engines then run one at a time on the current audio, correct only where their
  defects are (smooth strength curve), and the result is checked against the original's Musical DNA after every
  stage (restored where it hurts, backed off, or rejected and skipped while the later stages still run). See `reports/phase_Q_continuum.md`.
- **Correction budget** (`counterwave_cli budget original.wav processed.wav`, on by default in `continuum`): measures how
  much of each kind of change a processed song has spent against the untouched original (largely replaced samples,
  longest repair, every 1/3-octave band, every 4 s phrase, top end, low/mid/high balance, harmonic and non-harmonic
  energy, new tonal content, transients, stereo width and coherence, phase, loudness, loudness range, vocal band) and
  stops repeated treble cuts, dullness, transient loss, vocal smoothing, phase damage, artificial dynamics, repeated
  synthesis and stereo changes from piling up. `clean --budget` audits Gentle/Deep stage by stage (report only);
  `stems --budget normal` backs each stem's cleaning off until it is within budget. See `reports/phase_R_correction_budget.md`.
- **Independent validation** (`counterwave_cli validate results/`): every module runs on known-answer lab material and is
  measured with metrics that do not belong to any engine (SDR, SI-SDR, spectral distance, pitch, harmonics, formants,
  attacks, stereo, loudness, true peak, detection precision/recall, false-positive repairs on clean input, speed,
  memory), with bootstrap confidence intervals and paired tests. 61 engineering invariant checks (bypass, WAV
  pass-through, no NaN/Inf, source untouched, rate/length/alignment, no unauthorised generation, localized repairs).
  Acceptance criteria are frozen by SHA-256 before the held-out set opens; each module comes out validated,
  restricted, experimental or unavailable. `validate-real original.wav restored.wav` reports what can be said about a
  real song without a clean reference. See `reports/phase_S_validation.md`.
- **Plain-English diagnostic assistant** (`counterwave_cli diagnose song.wav --say "the singer sounds underwater"`):
  turns everyday words into possible causes (offline word table, no AI model, no internet), measures each cause on
  the whole song, and explains what was detected, what is only suspected, what it would repair and preserve, what
  might be lost or synthesised, how confident it is and whether those repairs passed validation. `--restore` runs
  exactly the proposed repairs through Continuum; when nothing is found it does nothing. `explain "..."` shows what
  it would check. See `reports/phase_T_diagnostic_assistant.md`.
- **Competition lab** (`counterwave_cli compete`): six gap-repair methods, three click detectors and a per-click referee
  compete on the ground-truth lab under objectives fixed before the run; the simplest method that meets them all wins,
  or the lab abstains. First result: nobody qualified, LSAR and the AR detector stay. The referee (`restore --method
  compete`) changed far less good audio than LSAR and stays opt-in. See `reports/phase_N_competition_lab.md`.

## Quick use
```
counterwave_cli analyze song.wav --json report.json      # look only, change nothing
counterwave_cli restore song.wav song_fixed.wav --approve --residual what_changed.wav
counterwave_cli bypass-check song.wav copy.wav           # proves the pass-through is bit-identical
counterwave_cli clean song.wav song_clean.wav --preset gentle --difference removed.wav --report r.json
counterwave_cli clean song.wav song_clean.wav --preset deep  # stronger, for rough Suno tracks
counterwave_cli clean song.wav song_clean.wav --preset deep --dna mix      # same, guarded by the Musical DNA checks
counterwave_cli continuum song.wav --out plan/                            # full-song restoration plan + maps, nothing changed
counterwave_cli continuum song.wav --out restored/ --approve all          # restore: every stage checked against the Musical DNA
counterwave_cli budget song.wav song_clean.wav                            # how much of each kind of change was spent
counterwave_cli clean song.wav out.wav --preset gentle --budget           # stage-by-stage budget audit of the preset
counterwave_cli validate results/ --split held-out --criteria validation/criteria_v1.json   # independent validation report
counterwave_cli validate-real song.wav song_restored.wav                  # real song: detectors before/after, DNA, budget
counterwave_cli diagnose song.wav --say "the cymbals sound fake" --out diag/        # describe it in your own words
counterwave_cli diagnose song.wav --say "there is clicking" --out fixed/ --restore  # ... and repair exactly what was found
counterwave_cli dna song.wav --out dna_folder/                             # what the guard protects, plus the protection map
counterwave_cli clean-stems out_folder/ vocals.wav drums.wav bass.wav other.wav --preset gentle
counterwave_cli stems   "Fingertips stems/" --preset gentle                # whole song as 12-13 stems (folder); or drag the folder onto STEMS_GENTLE_CLEAN.bat
counterwave_cli stems   "Fingertips stems/" --ai-rebuild all            # same, AI Rebuild on every stem that has a model (needs AI_PACK)
counterwave_cli ai-rebuild "Song (Guitar).wav"                          # AI Rebuild one stem; the model is picked from the name
counterwave_cli ai-check                                                # is the AI pack there, which stem types can it do
counterwave_cli decrackle song.wav                         # report dense crackle (add an output file to repair)
counterwave_cli dethump song.wav fixed.wav --difference removed.wav  # smooth pops / short thumps
counterwave_cli denoise song.wav                                      # report a steady hiss/static floor (repairs only a confirmed one)
counterwave_cli defizz  song.wav                                      # report high-frequency band flicker ("fizz")
counterwave_cli declip  song.wav fixed.wav                            # hard clipping (A-SPADE); output may exceed 0 dBFS (32-bit float)
counterwave_cli stereo  song.wav                                      # polarity / channel delay / out-of-phase bass, width, mono loss
counterwave_cli air     song.wav                                      # report a hard treble cutoff; with an output, adds a SYNTHESISED top band
counterwave_cli hum     song.wav fixed.wav --difference removed.wav   # mains hum / whine / steady generator tones, fitted and subtracted
counterwave_cli warble  song.wav                                      # report "watery" harmonics on held notes (vibrato is not counted)
counterwave_cli lab lab_output/                           # rerun the measured benchmark
counterwave_cli clean song.wav out.wav --preset deep --ledger ledger/   # plus one residual WAV per stage
counterwave_cli compete compete_output/ [--quick]          # competition lab: methods vs ground truth, raw JSON/CSV + report
```

**Windows, no typing:** the Windows download contains `GENTLE_CLEAN.bat` and `DEEP_CLEAN.bat`. Drag a WAV onto
one of them; the cleaned song, its DIFFERENCE file and a report appear next to the original. `CONTINUUM_RESTORE.bat`
does the same with HEM Continuum (only where defects were found, every stage checked against the Musical DNA): the
results go into a `<song>_CONTINUUM` folder next to the original.

## Build
```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
build/counterwave_qa_harness --report-dir qa_report --dump qa_report/crosscheck
python3 reference_python/verify_reference.py --qa-dump qa_report/crosscheck
```
Needs CMake 3.25+, a C++23 compiler (GCC 13, Clang 18, or MSVC 17.8+), and optionally Python 3 with NumPy + SciPy
for the independent reference test. No other dependencies.

See `docs/STATUS.md` for an honest phase-by-phase status and `reports/phase_FGH_report.md` for measured results.

## License
© 2026 Steven Reliford / The Hybrid Elite Mafia. **All rights reserved.** The code is public to view only; see [LICENSE](LICENSE).
