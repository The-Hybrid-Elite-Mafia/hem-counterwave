# Phase U: HEM professional interface (full restoration workspace)

Version 0.14.0. Spec Sections 29 (HEM interface), 30 (zero state), 22 (operating modes), 38 (no dummy controls).
Target: Steven's mockup `ui_target/steven_target_layout_2026-12-13.jpg`.

## What was built

`HEM_CounterWave_Studio` now opens on the **restoration workspace** (`apps/studio/RestorationView.*`), drawn to the
mockup's layout, with every control wired to `apps/studio/RestorationModel.*` (no GUI code, covered by `studio_tests`).

| Mockup area | What it does now | Wired to |
|---|---|---|
| Header: HEM crown, COUNTERWAVE / OMEGA CONTINUUM | branding, version | - |
| IMPORT / ANALYZE / REVIEW PLAN / RESTORE / COMPARE / EXPORT | open song; full-song scan; plan text; run restore; A/B toggle; write files | session, `continuum::analyze`, `execute`, `exportAll` |
| UNDO / REDO (spec Section 29 list) | step through the last 3 restores; past the first = original | `RestorationModel::undo/redo` |
| Restoration Engine Rack (27) | power, strength slider, %, S (solo) per module; BYPASS ALL, RESET (ZERO-STATE), MODULE PRESETS | per-slot strength in `continuum::Settings::slotStrength`; solo = that stage's residual from the CounterWave ledger |
| A ORIGINAL / B RESTORED / C DIFFERENCE lanes | waveforms of the real tracks (difference scaled up, scale printed) | session + model overviews |
| Spectrogram with Hz and dB scales | measured spectrogram of A, B or C (dB re a full-scale sine) | `apps/studio/SpectrumImage.*` |
| ARTIFACT MAP / MUSICAL PROTECTION / CONFIDENCE | the plan's corruption / protection / confidence masks, plus exact event regions | `Plan::corruption/protection/confidence` |
| Tabs: ANALYSIS, SPECTRAL SURGERY, WAVEFORM, STEM VIEW, COMPETITION LAB, LISTENING LAB, REPORTS | see "Honest limits" | |
| Transport: previous / stop / play / next, loop, time, follow, A/B | previous / next jump between detected defects (5 s without a plan) | `PlaybackEngine` |
| HEM CONTINUUM knob + ANALYZE / PLAN / RESTORE / VALIDATE | master strength (module 27); validate = real-song validation | `validation::validateRealSong` |
| Restoration Plan checklist | one line per engine with amount and "(Use: 01, 02)"; tick = approve + power its modules; APPROVE ALL | `setPlanLineApproved` |
| Diagnostic Assistant | type what you hear, ASK, APPLY SUGGESTION | `diagnostics::diagnose` (phase T) |
| Musical DNA Protection (6 switches) | each switch guards a group of Musical DNA criteria; off = those checks no longer stop a stage | `dna.overrides.disabled` |
| INPUT meters + INPUT GAIN | original song at the play position x input gain (idle when stopped) | `PlaybackEngine::inputMeters` (new) |
| MONITOR A / B / Δ | what you hear | `PlaybackEngine` sources |
| OUTPUT meters + OUTPUT GAIN | what leaves the program | `PlaybackEngine::meters` |
| LOUDNESS / TRUE PEAK | integrated LUFS, LRA, true peak of A and B (whole file) | `budget::integratedLoudness`, `loudnessRange`, `validation::truePeakDbtp` |
| Status bar CPU / RAM / MODE | measured process CPU and memory; mode from the real state | `platform::ResourceSampler` (new) |

The previous screen is kept as **QUICK CLEAN** (Gentle / Deep, stems, AI Rebuild): button top right, and back.

## Zero state (Section 30)

On launch and on every new song: every module off at 0%, master 0%, input / output gain 0 dB, generative off,
all DNA guards on, nothing analysed or processed, meters idle. **[CHANGED BEHAVIOUR]** Importing no longer starts the
Gentle / Deep renders on the Quick Clean screen either: the user presses RENDER (spec: "never automatically process
newly imported audio"). The only thing computed on import is the display spectrogram, which reads the song and never
changes it.

## Honest limits (Section 38)

- **11 rack modules are NOT BUILT** and cannot be switched on: 12 Vocal Reconstruct (AI vocal rebuild exists for stems
  only), 13 Spectral Surgeon, 14 Space Reclaim, 15 Transient Forge, 16 Gap Recovery (built into 01, no own control),
  18 Alias Guard, 19 Codec Recovery, 20 Dynamic Integrity, 22 Stem Surgery (stems: Quick Clean screen), 24 Generative
  Lab (AI Rebuild: stems), 26 Master & Finish (mastering is never automatic). Each row's tooltip says why.
- Modules sharing one engine are linked and always show the same setting: 05 / 08 / 23 (spectral cleanup), 11 / 21
  (stereo). 25 CounterWave Core is always on (records, never changes audio). 27 is the Continuum master.
- **Spectral Surgery** tab: view and listen only; drawing repairs on the spectrogram is not built.
- **Competition Lab** tab shows the measured phase S validation table; running a new competition is command-line only.
- **Listening Lab** tab: blind A/B with hidden labels is not built (phase W).
- **Stem View** tab opens stem folders on the Quick Clean screen; the rack works on one stereo mix.
- No microphone input for the assistant (typing only). No ASIO / WASAPI exclusive yet. No project save / load yet
  (Section 31): exports are the persistence for now.
- Undo keeps 3 restores; each holds a full restored song plus its per-stage residuals in RAM.

## Verification

- New tests: `spectrum_image_reads_a_sine_at_its_level_and_band` (-6 dBFS sine reads -6 dB +-1.5 in the right band at
  44.1 / 48 / 96 kHz), `spectrum_image_of_a_difference_and_edge_cases`, `playback_input_meters_read_the_original_with_input_gain`,
  `continuum_per_slot_strength_scales_and_validates` (0% = bit-identical, other slots unaffected, bad values refused),
  undo / redo / spectrum checks added to `restoration_full_workflow_on_clicks`. Earlier: rack honesty, zero state, full
  workflow (analyze, diagnose, apply, restore, solo, validate, half strength changes less, export, new song resets).
- CI: second screenshot of the workspace after a real analysis (`studio_workspace.ppm`).
- Fingertips (232.8 s, 48 kHz) in the new screen: see `reports/phase_U/` screenshots.

## [MODIFIED FILES] / [WHAT CHANGED & WHY]

- `apps/studio/PlaybackEngine.*`: sources Restored, RestoredDifference, Solo; input / output gain (0 dB bit-exact);
  input meters. Needed by the workspace. Existing sources unchanged (tests pass).
- `apps/studio/StudioSession.*`: `originalAudio()`, `songSerial()`; restored / solo slots cleared on a new song.
- `core/continuum/Continuum.*`: `Settings::slotStrength` (per-slot strength, missing = 1, validated). Default output
  unchanged.
- `apps/studio/StudioApp.cpp`: hosts both screens; no auto render on import; automation flags `--workspace`,
  `--analyze`, `--preset`, `--restore`, `--diagnose`, `--tab`, `--source`, `--spectrum`. Quick Clean drawing unchanged
  apart from the RESTORATION WORKSPACE button and the help text.
- `apps/studio/Platform.*`: measured CPU / RAM (`psapi` on Windows).
- New: `RestorationModel.*`, `RestorationView.*`, `SpectrumImage.*`, tests above.
