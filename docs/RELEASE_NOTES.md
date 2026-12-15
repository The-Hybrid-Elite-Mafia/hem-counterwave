# HEM CounterWave release notes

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

Known limits: see `USER_MANUAL.md` section 6 and `STATUS.md`. No independent listening panel has evaluated the
results yet; the program is not code-signed.
