# HEM CounterWave — User Manual

HEM CounterWave (Omega Continuum) restores finished songs, especially AI-generated (Suno) songs and their stems:
clicks, pops, crackle, thumps, clipping, hiss, hum and whine, "watery" held notes, stereo
problems, shimmer / haze and harsh sibilance. It runs **completely offline**: nothing is uploaded, nothing is
downloaded, and your original files are never changed.

## 1. Installing

**Installer (recommended).** Run `HEM_CounterWave_<version>_Setup_x64.exe`. It installs for your Windows user only
(no administrator password), into its own folder, `%LOCALAPPDATA%\Programs\HEM CounterWave <version>`, and adds:
* a Start menu entry **HEM CounterWave Studio <version>** (and this manual),
* optionally a desktop shortcut,
* optionally **Open with → HEM CounterWave Studio <version>** for WAV, FLAC and MP3 files (your normal player stays the default).

From 1.3.2 on, every version installs next to the ones you already have and leaves them alone. The window title shows the version.

Windows SmartScreen may warn that the publisher is unknown (the program is not code-signed yet): choose
**More info → Run anyway**. To remove it: Windows Settings → Apps → HEM CounterWave <version> → Uninstall. The uninstaller
removes only the program; songs and results you saved stay where they are.

**Portable zip.** Unzip `HEM_CounterWave_<version>_windows_x64.zip` anywhere and run `HEM_CounterWave_Studio.exe`.
Nothing needs installing; the Visual C++ runtime is built in.

Needs Windows 10 or 11 (64-bit) and an OpenGL 3 graphics driver. Plan on about 4 GB of free memory for a 4-minute
song (more for stem folders).

## 2. The start screen

1. Press **OPEN SONG** (or drop a WAV, FLAC or MP3 on the window). Nothing is changed yet.
2. Press **FIX MY SONG**. The app scans the song, fixes what it finds, checks the result and saves a new file next to your song. The bar shows how far
   it is; the time left shows as soon as the app can work it out. **STOP** ends it after the step that is running, and nothing is saved.
3. Read what it did, and the name of the new file. If the song was already clean it says so, and says whether a new file was saved.
4. Press **BEFORE** and **AFTER** to compare. The song goes on from the same spot, and both play at the same loudness, so the louder one does not win
   just for being louder. This is for listening only: the saved file keeps its own level.
5. **OPEN FOLDER** shows the new file.

If the app's own check found something you should hear for yourself, it says so in orange, with the times. Click a time (or the small orange mark on
the song) and it plays from one second before that spot. Then flip between BEFORE and AFTER there.

Keys: **Space** play / pause, **1** BEFORE, **2** AFTER, **Home** start, **←/→** jump 5 seconds.

**ADVANCED** (top right) opens the full screen with every module, plan, report and test. **SIMPLE SCREEN** there brings you back.
Everything is drawn to fit your window and your Windows zoom. A name that is too long ends in "..."; point at it to read all of it.

## 3. The restoration workspace (ADVANCED)

**Nothing is processed when you open a song** (zero state).

**One press: AUTO RESTORE** (toolbar, top right; the same as FIX MY SONG). Open a song, press AUTO RESTORE and walk away. It scans the song,
switches on every repair the scan proposes, restores (every stage still checked against the Musical DNA and the
correction budget), measures the result and saves `<song>_RESTORED.wav`, `<song>_DIFFERENCE.wav` and the reports next
to the song. The button shows AUTO 1/4, 2/4, 3/4 while it runs; press it again to stop after the current step. If
the scan finds nothing, the song is left alone and nothing is written. The status line at the bottom says how many
repairs were kept. Big buttons and one press make it easy to drive from a phone through remote desktop.

Doing it by hand, step by step:

1. **IMPORT** a song (WAV, FLAC or MP3), or drop it on the window.
2. **ANALYZE** scans the whole song with every engine. A 4-minute song takes a few minutes. The song is not changed.
   The **ARTIFACT MAP** (amber: where defects were found), **MUSICAL PROTECTION** (what must be kept) and
   **CONFIDENCE** lanes fill in, and the **RESTORATION PLAN** lists every proposed repair.
3. Choose what to fix, any of three ways:
   * tick plan lines, or press **APPROVE ALL**;
   * describe what you hear in the **DIAGNOSTIC ASSISTANT** ("the cymbals sound fake", "there is clicking") and press
     **ASK**, then **APPLY SUGGESTION**;
   * set modules by hand in the **RESTORATION ENGINE RACK** (power button + strength slider). Modules marked
     **NOT BUILT** have no engine yet, and modules marked **OFF IN THIS VERSION** did not repair well enough to be let
     near a song; neither can be switched on (section 7 lists them). If you switch on 15 or 26, or tick "Allow generative" for 06, AFTER the scan, RESTORE asks you to press ANALYZE again first, because
     those modules have not measured the song yet.
     **08 SIBILANCE ZERO** turns down harsh S, T and CH sounds on a vocal stem and in a full mix. In a mix it has to tell the
     singer from the hi-hats. It does that best when the hats are panned away from the singer. With hats in the middle it
     has less to go on and may leave some S sounds as they are. The vocal stem always gives the best result.
     **15 TRANSIENT FORGE** (smeared attacks) is also off unless you switch it on before ANALYZE. It looks for drum and
     instrument hits whose attack is smeared: sound that swells in over 5 ms or more before the hit (pre-echo, AI
     blur). It turns only that swell down to the level just before it. The hit itself and everything after it are never
     touched, so timing and groove stay exactly as they were. It is cautious on purpose: in the lab it finds about
     six in ten smeared hits and removes part of the smear, and it found no smear at all in clean material.
     **19 CODEC RECOVERY** runs **COMB GUARD**: it looks for a comb filter inside each channel (the song plus a copy
     of itself a few milliseconds later, which sounds hollow or "phasey") and, only when it is sure, undoes it
     exactly. It is part of the normal scan. None of the Suno songs tested so far had one.
     **18 ALIAS GUARD** looks for a bad sample-rate change: a song made at, say, 32 kHz and brought up without a proper
     filter carries mirrored copies of itself in the top end (gritty, metallic, not following the key). When it can prove
     one, it names the old rate and subtracts the copies. The fault must run through the song; if only one instrument has
     it, repair that stem. Lo-fi samplers make this sound on purpose: switch the module off if you want to keep it. It is
     part of the normal scan.
     **20 DYNAMIC INTEGRITY** looks for moments where the whole channel suddenly drops in level (4 to 26 dB, 25 to 300
     ms) and comes back, as after a bad file join, and turns exactly those moments back up. Gates, chops, tremolo and
     side-chain pumping are left alone, and so is one instrument that gets softer by itself. It needs notes that run on
     through the drop: it finds nothing in drums or hats alone, and it can miss a drop that starts or ends right under a
     drum hit. It is part of the normal scan.
     **13 SPECTRAL SURGEON** repairs only the boxes you draw in the SPECTRAL SURGERY tab; see "Drawing repairs" below.
     **26 MASTER & FINISH** runs the **GLUE BUS**: a mix-bus compressor with a 2-band dynamic EQ, for "depth" and glue.
     It is a finish, not a repair, so it is off unless you switch it on (also `continuum --glue`). The slider is the
     wet mix; by default it aims for 2 dB of gain reduction on the loud parts, 2:1, 30 ms attack, AUTO release,
     side-chain high-pass at 90 Hz, then sets the loudness back to the original's and keeps every peak at or under
     the original's peak, so it never wins a comparison by being louder. Musical DNA reports its dynamics change
     instead of rejecting it. Every control (ratio, attack, release, AUTO / AUTO 2, side-chain filter, LOW THD,
     feedback, colour, mix, stereo mode, dynamic EQ) is on the command line: `counterwave_cli glue in.wav out.wav
     --set ratio=4 --set attack=3 ...`.
   The **HEM CONTINUUM** knob is the master strength. The **MUSICAL DNA PROTECTION** switches keep vocals, drums,
   instruments, dynamics, stereo image and intentional effects from being damaged.
4. **RESTORE**. Every stage is checked against the song's Musical DNA and a correction budget; a stage that would
   harm the music is backed off or rejected, and the report says so, including how much of each repair the checks
   left in ("about 30% of the proposed change remains"). Since 1.3.1 the checks give each repair credit for the
   defect it found: the change inside the clicks, clipped spots, thumps, hum lines or hiss floor the
   engine measured is counted as the repair, and only what it changes outside that is judged as possible damage
   (the report says "52% of its change is inside the defect it found"). A rejected stage is skipped and the later
   stages still run.
5. Compare: **MONITOR A ORIGINAL / B RESTORED / Δ DIFFERENCE** (keys **1 / 2 / 3**; switching keeps the same spot).
   **S** on a rack module plays only what that module changed. **UNDO / REDO** step through the last 3 restores.
6. **VALIDATE** measures the restored song against the original. **EXPORT** writes `<song>_RESTORED.wav`,
   `<song>_DIFFERENCE.wav` and the reports next to the song.

Keys: **Space** play/pause, **1/2/3** A/B/Δ, **Home** start, **L** loop, **←/→** jump 5 seconds (the ⏮ / ⏭ buttons jump to the previous / next detected defect),
**Ctrl+Z / Ctrl+Y** undo/redo. Shift-drag on the waveform to set a loop.

**Drawing repairs (13 SPECTRAL SURGEON).** For one noise you can see: a squeak, a phone beep, a chair, a whistle.

1. Open the **SPECTRAL SURGERY** tab and zoom in on the noise with the mouse wheel. The picture gets sharper as you zoom in.
2. Switch **DRAW BOXES** on and drag a box around the noise, a little larger than it is. The first box switches module 13 on.
3. Pick the tool. **TURN DOWN** brings what sticks out down to the level of the sound around it and keeps the rest; try it first.
   **REBUILD** throws away what sticks out and makes it again from the sound before and after (boxes up to 4 seconds).
4. **ANALYZE** (once per song), then **RESTORE**. Compare with A / B / Δ. **LOOP BOX** plays the box over and over.

Drag a box to move it, its edges to resize it, **Delete** removes the selected one. Blue = turn down, orange = rebuild, grey = the module or
the master is off. Nothing outside a box is changed. Boxes belong to the song: a new song starts without any.

What it cannot do: bring back a drum hit or a word that was under the noise. Under a singing voice it only helps when the noise is about as
loud as the voice there; a quieter noise is better left alone. In the pauses between words it works well.

Tabs under the analysis view: **ANALYSIS** (lanes, spectrogram, maps), **SPECTRAL SURGERY** (draw repairs on the spectrogram),
**WAVEFORM**, **STEM VIEW**, **COMPETITION LAB**, **LISTENING LAB** (blind tests, section 5) and **REPORTS** (plan,
result, validation, assistant, versions).

**COMPETITION LAB** runs the algorithm competition inside the program: **RUN QUICK TEST** (a few seconds) or **RUN
FULL TEST** (about 10 minutes; **STOP** ends it and keeps nothing). Competing click-repair and click-detection methods
are scored on test material where the clean original is known: accuracy, damage to clean audio, failures, worst case
and speed. The simplest method that meets every objective wins; if none does, the program keeps its defaults. The
results are saved in a `CounterWave_Competition_<time>` folder next to the song (**OPEN RESULTS FOLDER**). Below the
results, the **VALIDATION STATUS** table lists every engine: green = passed the independent held-out validation,
amber = restricted, grey = experimental or not validated yet.

The **DIFFERENCE** file is exactly what was removed. It usually sounds like "robot / dial-up" noise with no words;
that is normal and shows that the music itself was left alone.

## 4. Quick Clean, stems and AI Rebuild

**QUICK CLEAN** (top right) opens the one-click screen: press RENDER on **Gentle Clean** or **Deep Clean**, switch
BEFORE / GENTLE / DEEP / what each removed with keys 1-5, then SAVE FILES. **RESTORATION WORKSPACE** goes back.

**Stem folders.** Drop a folder of separated stems (for example the 12-13 Suno stems of one song) on the window.
Every stem is cleaned, then the song is rebuilt from the original mix minus what was removed (Suno stems do not add
up exactly to the mix, so the mix is never rebuilt from the stems alone).

**AI Rebuild (optional, off by default).** Neural models re-render vocals, guitar, strings, keys and synths stem by
stem. They are not included (about 4.3 GB). Copy the `.onnx` model files into the `AI_PACK` folder next to the
program, open a stem folder and switch AI REBUILD on. It is slow (minutes per stem) and fully offline. The models
were trained on a non-commercial dataset: check their licence before selling music processed with them.

## 5. Listening Lab (blind tests)

The LISTENING LAB tab runs a blind test for you:
* **ABX** — can you hear any difference? Listen to A, B and X, then say whether X is A or B.
* **PREFERENCE** — which of two versions sounds better (or no difference)? You can type what you heard.
* **MUSHRA** — rate every version 0-100 against the original. A hidden copy of the original and a dull 3.5 kHz
  "anchor" are mixed in to check the listening.

Versions are played at the same loudness and from the same spot; labels stay hidden until the end and answers cannot
be changed. **SAVE RESULTS** writes `<song>_LISTENING_*.json / .csv / .txt` next to the song. A Suno song has no
clean original, so a result means "audible" or "preferred", not "closer to the original recording".

## 6. Drag-and-drop tools (no typing)

In the program folder:
* `GENTLE_CLEAN.bat`, `DEEP_CLEAN.bat` — drag a WAV on it; cleaned song, DIFFERENCE and report appear next to it.
* `CONTINUUM_RESTORE.bat` — full HEM Continuum restore into `<song>_CONTINUUM`.
* `STEMS_GENTLE_CLEAN.bat`, `STEMS_DEEP_CLEAN.bat` — drag a stem folder on it.
* `BENCHMARK.bat` — drag songs on it (or double-click) to benchmark Gentle, Deep and Continuum on lab songs with a
  known clean original plus your songs. Takes 1-2 hours; writes `CounterWave_Benchmark\BENCHMARK_REPORT.md`.

`counterwave_cli.exe` does everything from a command prompt; run it without arguments for the full list.

## 7. What it does not do (yet)

* Rack modules marked NOT BUILT have no engine of their own: 12 VOCAL RECONSTRUCT (the AI vocal rebuild works on a
  vocal stem in a stem folder instead), 22 STEM SURGERY (stem folders are cleaned on the QUICK CLEAN screen) and 24 GENERATIVE LAB
  (AI Rebuild works on stem folders).
* 16 GAP RECOVERY is marked PART OF 01: it has no control of its own. Whenever 01 IMPULSE ZERO is on, every hole a click
  leaves in both channels is filled by the method that does best on the sound next to it.
* Two modules are marked OFF IN THIS VERSION and cannot be switched on. **They were not fixed.** 04 FIZZ ERASER is parked
  until it can be tested on a real fizzy song; 14 SPACE RECLAIM (reverb) is dropped, because it did not remove enough of the
  reverb. Their code is still there.
* No ASIO driver or live input processing; playback uses the Windows audio system.
* No project save/load: export the files you want to keep.
* Engines are tuned on test material and a handful of real songs. Results on your songs are measured and reported,
  never promised; listen to the DIFFERENCE file and use the Listening Lab.

## 8. Troubleshooting

* **The window does not open / is black:** update the graphics driver (OpenGL 3 needed).
* **No sound:** check the Windows default playback device; the program follows it.
* **The program stops or Windows becomes very slow on long songs or stem folders:** memory is short. Close other
  programs; a 12-stem folder needed about 11 GB in testing (roughly 1 GB per stem).
* **The AI REBUILD card says the AI pack or a model is missing:** copy the `.onnx` files into `AI_PACK` next to the
  program; `counterwave_cli ai-check` lists what it found.

© 2026 Steven Reliford / The Hybrid Elite Mafia. All rights reserved. Third-party licences: `LICENSES\` and
`THIRD_PARTY_NOTICES.md`.
