# v1.1.1 tuning pass: Continuum on clean material, sibilance top-end dulling

Steven's request (2026-12-14): make HEM Continuum stop changing clean material and stop losing SDR on the full-length
lab benchmark, and make the Gentle / Deep sibilance stage stop dulling 4-12 kHz on real songs. Then re-run the
benchmark, the correction budget audit and the validation suite and show exact before / after numbers.

"Before" is v1.0.0 / v1.1.0 (identical engines). "After" is this commit. Same machine, same files, same commands.

## [MODIFIED FILES]

| File | What changed and why |
|---|---|
| `core/continuum/Continuum.cpp` | The `hum` slot only proposes repairs for a real mains hum family (fundamental within 0.3 Hz of 50 or 60 Hz, with at least one family member at 1-3 x f0). Lone steady tones and "families" built from sustained notes stay report-only in Continuum. Cause found: on lab seed 201 Hum Null built a 67.6 Hz "family" out of 270 / 541 / 1081 Hz notes, on seed 202 a 60.19 Hz one from 241 / 723 / 1204 Hz, and notching them cost 3.8 dB SDR and changed the clean song at -23.5 dB. The `cw.hum` engine itself and the CLI `hum` command are unchanged. |
| `engines/clean/CleanStages.h/.cpp` | `sibilanceGains`: cut = ratio x excess, capped at maxCutDb (was 1 x excess, max 12 dB); optional per-bin shaping (a bin is cut only by as much as it stands above its own usual level); new budget self-limit (`limitSibilanceToBudget`): the finished cut is scaled down until no 1/3-octave band from 4 to 16.5 kHz loses more than 2.4 dB in any 4 s phrase or 0.6 dB over the whole song, and the whole 4-16.5 kHz top end no more than 0.6 dB. Burst credit: up to N dB extra is allowed when that much of a band's energy is the sibilant bursts themselves. Old defaults reproduce the old output exactly. |
| `engines/clean/AutoChain.h/.cpp` | New `ChainSettings` fields and preset values. Gentle: threshold 6 dB, ratio 0.5, max 6 dB, shaped, limits 0.6 / 2.4 dB, burst credit 0. Deep: threshold 5 dB (was 4), ratio 0.35, max 5 dB, shaped, limits 0.6 / 2.4 dB, burst credit 2 dB. |
| `tests/integration/test_autochain.cpp` | Sibilance test: Gentle must now reduce heavy lab sibilance by > 0.3 dB (was > 2 dB), Deep still by > 2 dB. Reason: on that clip the bursts ARE most of the top end, so Gentle's new top-end limit only lets it take the edge off. Hi-hat and outside-burst checks unchanged. |
| `CMakeLists.txt`, `README.md`, `docs/SBOM.md`, `docs/RELEASE_NOTES.md` | Version 1.1.1. |

Safety rails untouched: Musical DNA, Correction Budget, residual ledger, zero-strength defaults, approval gate.

## 1. HEM Continuum on the full-length lab benchmark (180 s, `bench --seeds 201,202`)

| Seed | SDR gain before | SDR gain after | Clean song changed before | Clean song changed after |
|---|---|---|---|---|
| 201 | -3.00 dB | **+1.47 dB** | -24.0 dB | **-40.0 dB** |
| 202 | -4.69 dB | **+1.48 dB** | -21.2 dB | **-42.1 dB** |

Continuum is now the best of the three methods on both lab songs (Gentle +1.01, Deep +0.68 / +0.81). On the clean
songs it now proposes decrackle + spectral + warble (warble is then rejected by the budget); hum is no longer proposed.
DNA 20/20 and budget pass on all four lab runs.

Held-out validation (`validate --split held-out`, criteria v1 frozen): Continuum SDR gain 1.01 dB [0.56, 1.45] ->
1.08 dB [0.56, 1.60]; change to clean material -34.7 dB -> -37.9 dB. The frozen gate is -60 dB, so Continuum stays
**restricted** (unchanged status). All other module statuses unchanged.

## 2. Sibilance stage, full Fingertips song (232.8 s, `clean --budget`, normal limits)

| Item (limit) | Gentle before | Gentle after | Deep before | Deep after |
|---|---|---|---|---|
| Top end above 4 kHz turned down (1 dB) | 1.23 OVER | **0.38 ok** | 1.61 OVER | 1.00 OVER (at the limit) |
| Any band, whole song (1 dB) | 2.07 @ 6.4 kHz OVER | **0.60 ok** | 2.76 OVER | 1.63 OVER |
| Any band in any phrase (3 dB) | 6.09 @ 8 kHz OVER | 3.28 @ 2 kHz OVER* | 9.6 @ 8 kHz OVER | 4.56 @ 2 kHz OVER* |
| Low / mid / high balance (0.75 dB) | 1.22 OVER | **0.38 ok** | 1.60 OVER | 1.00 OVER |
| Longest single repair (120 ms) | 220 ms OVER | **28 ms ok** | 232 ms OVER | 216 ms OVER |
| Sibilance stage alone, top end | -1.21 dB | **-0.36 dB** | -1.57 dB | -0.96 dB |

\* The worst phrase moved from 8 kHz (sibilance) to 2016 Hz at 3:36, which is the resonance stage, not sibilance
(the budget is kept right after the sibilance stage). Not tuned in this pass.

Gentle Clean is now inside the budget on everything it was asked about. Deep Clean is gentler than before but
still over: it keeps a 2 dB burst credit so that a song really full of harsh "s" sounds can still be fixed (lab test:
Deep reduces heavy sibilance by 2.6 dB; Gentle by 0.6 dB).

## 3. Real songs, full benchmark (`bench --song`), Continuum rows

| Song | Detector events before -> after | Change re song | Budget |
|---|---|---|---|
| Fingertips, before | 78 -> 54 | -39.8 dB | over |
| Fingertips, after | 78 -> 56 | -49.0 dB | **pass**, DNA 21/21 |
| WHB, before | 197 -> 131 | -38.7 dB | over |
| WHB, after | 197 -> 153 | -37.9 dB | **pass** |

Trade-off: Continuum now removes fewer detector events on real songs because the hum stage no longer notches
sustained notes.

## 4. New real song: "Different Devils" (Suno v6.1, 242.6 s)

Gentle: sibilance stage top end -0.07 dB, budget kept everywhere. Deep: -0.11 dB, budget kept except longest repair
121 ms (limit 120). Continuum: 4 stages kept (declick, decrackle, dethump, spectral), -34.7 dB re song, DNA 21/21,
budget kept. Previews: `/mnt/project-files/counterwave/different_devils_v61/`.

## Tests

`counterwave_tests` 169 cases / 23,584 checks, 0 failed. `studio_tests` 36 cases / 460 checks, 0 failed.
