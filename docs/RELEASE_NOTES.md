# HEM CounterWave release notes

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

Known limits: see `USER_MANUAL.md` section 6 and `STATUS.md`. No independent listening panel has evaluated the
results yet; the program is not code-signed.
