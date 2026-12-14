# Phase Q: HEM Continuum full-song coordination (spec Section 9)

Version 0.10.0. Library `core/continuum/Continuum.{h,cpp}`, command `counterwave_cli continuum`.

## What it does

1. **Scan (changes nothing).** Every engine looks at the whole song: clipping, clicks (Impulse Zero), crackle,
   pulses/thumps, hum and steady tones (Hum Null), noise floor, fizz, the spectral cleanup (haze, sibilance,
   resonance), warble (Harmonic Integrity), stereo/phase and the air band. The Musical DNA of the original is measured
   at the same time.
2. **Plan.** One action per engine that found something it would repair, each with its scale (microscopic: single
   clicks; local: phrases and regions; global: the whole song), its correction class (A-F, Phase O), where in the song
   it acts (time regions and the share of the song), what it changes, what it keeps and what it estimates or
   synthesises. Engines that found only report-only or protected findings abstain and say why. Generative actions
   (the air rebuild) are never proposed unless generative reconstruction is allowed (`--generative`).
3. **Maps.** Three full-song time-frequency maps on the Musical DNA grid (1/3-octave bands, about 11 ms frames):
   suspected corruption (where the proposed actions act, in their band), musical protection (the DNA mask: transients,
   voiced harmonics, bass) and confidence / safe-to-correct weight (corruption x (1 - protection)).
4. **Approval gate.** Nothing runs until actions are approved (`--approve all` or a list of ids). The plan carries a
   SHA-256 fingerprint of the samples; a plan made for different audio is refused.
5. **Restore, one approved action at a time, in a fixed order** (declip, declick, decrackle, dethump, hum, denoise,
   defizz, spectral, warble, stereo, air):
   - the engine re-detects on the *current* audio (an earlier stage may already have fixed the problem: then it says
     "nothing left to repair");
   - its full correction is blended in with a **time-varying strength curve** w(n): 1 where the engine found
     defects (plus a margin: 5 ms for clicks, 50 ms for regions), raised-cosine ramps around them (5 ms / 50 ms),
     0 elsewhere, times the master strength; global findings (steady hum) get one constant weight. Overlapping events
     take the maximum, never a sum. The curve is continuous; its per-sample step is at most strength x pi/(2 x ramp);
   - the result is checked against the **original's** Musical DNA (cumulative, so damage cannot creep in over several
     stages). If it fails: protected regions are restored (exact STFT gate), then the stage is backed off to 70, 50,
     35, 25% of its curve. If it still fails it is **rejected** and **Continuum stops**: the later stages are marked
     "not run" and the song keeps every stage that passed;
   - every kept stage goes into the CounterWave ledger (Phase O), so its residual is a file of its own and the sum of
     the residuals is verified against output - original.

## Verification

- 6 new tests (`tests/integration/test_continuum.cpp`), all pass:
  - trajectory values (flat part, ramp mid-points, file edges, overlaps take the maximum, strength scale);
  - analysis never changes the audio; nothing approved, an unknown action, a wrong fingerprint and a bad strength are
    all refused;
  - full restore on a lab song with clicks, a 50/100/150 Hz hum family at -35 dB and haze in the second half only:
    SNR 23.9 -> 26.0 dB, every stage kept, final Musical DNA passes, ledger verifies and reproduces the output;
  - weight curve continuity bound;
  - stop rule: with an impossible timbre limit the first stage is rejected, the later ones are "not run", the result
    equals the ledger;
  - the air rebuild on a 12 kHz band-limited song is found and reported but not proposed (and cannot be approved)
    until generative reconstruction is allowed.
- New NumPy reference check `continuum_trajectory` (independent re-implementation): max error 0. Total 29/29.

## Real song: Fingertips (Suno, 232.8 s, full mix)

`counterwave_cli continuum mix.wav --out plan` (scan only): 3 min 27 s on the 4-core sandbox.

| Action | Found | Plan |
|---|---|---|
| Clipping | nothing | no action |
| Clicks | 5 findings, 3 to repair | 2:41.63, 3:04.35 |
| Crackle | 75 findings, 65 to repair | 36 short regions, 0.4% of the song |
| Pulses/thumps | 2 | 2:41.63 (same spot as a click) |
| Hum / steady tones | 11 findings, 2 to repair | whole song, constant (the faint 25 Hz-grid tones from phase K) |
| Noise floor, fizz, air | report-only | no action |
| Haze / sibilance / resonance | 111 regions | 12.1% of the song, mean strength 10% |
| Warble | 4 | 0:00-0:01.1, 2:19.9-2:21.1, 3:46.9-3:49.1 |
| Stereo | nothing | no action |

Maps: suspected corruption 9.4% of the time-frequency map, musical protection 46.9%, safe-to-correct weight 6.3%.

`--approve all`: 8 min 13 s including the scan. Stage results:

| Stage | Outcome | Change re song |
|---|---|---|
| Clicks | kept | -80.4 dB |
| Crackle | kept | -74.2 dB |
| Pulses | nothing left to repair after the earlier stages | - |
| Hum / steady tones | kept, protected regions restored | -40.6 dB |
| Haze / sibilance / resonance | kept, protected regions restored, backed off to 70% | -38.8 dB |
| Warble | kept, protected regions restored | -26.9 dB (in 4 short regions) |

Final Musical DNA: all 21 checks pass (closest: low/mid/high balance 0.70 dB, limit 0.75). Drum top-end attack loss
3.7% (limit 25%), timbre 1.24 dB (limit 1.5). Ledger sum check: max error 6.9e-18.

Compared with the Gentle Clean preset on the same song (which fails three DNA checks: top-end drum attacks 41.5% lost,
timbre 2.15 dB near 6.4 kHz, balance 1.24 dB), Continuum works only where something was found and passes every check.

**Watch item: warble.** The warble stage made the largest single change (-26.9 dB re song, peaks around -14 dBFS in
its residual) in three short places. It passed every DNA check, but warble flags on real Suno songs are still
unconfirmed by ear (phase K). Listen to `stage_5_warble_RESIDUAL_boosted_+12dB.mp3`; if it is musical content, the
warble detector needs tightening before it goes into a default chain. `--skip warble` removes it.

## Honest limits

- On the lab song the spectral cleanup removes almost as much from the clean first half as from the hazy second
  half (about 2 dB more where the haze is on Linux, 0 dB on the Windows build, where the lab material differs in its
  last bits). The Gentle haze and sibilance stages themselves barely tell this lab
  haze from clean music; Continuum can only follow what they change. Improving the haze detector is engine work for
  a later phase.
- On clean lab material decrackle still proposes repairs on plucked notes and the spectral cleanup still proposes
  regions (engine false alarms; the DNA check keeps the damage within limits but does not remove these proposals).
- Run time: a full scan of a 4-minute song is about 3.5 minutes; scan plus full restore about 8 minutes on 4 cores.
- The order of actions is fixed. Section 9 also asks for dependency-aware reordering and per-region strength
  budgets; strength budgets are phase R.
- Command line only; the studio window does not show the plan or the maps yet (phase U full pass).

## [MODIFIED FILES] (verified Phase P code)

`core/preservation/MusicalDna.cpp`. **What changed and why:** removing a steady hum was counted as attack and bass
damage (even the exact clean signal failed the check), which would have made Continuum reject correct hum removal.
(a) an onset now also needs its band energy to rise at least 3 dB over two frames earlier; (b) the bass check only
judges frames at least 15 dB above the band's 10th-percentile level; (c) attack loss is the smaller of the flux-based
loss and the band-energy-rise loss, with one frame of tolerance. All Musical DNA tests still pass, and the Phase P
Fingertips results were re-measured: Gentle top-end attack loss 41.5% (was 43.5%), Deep 55.8% (was 58.6%), timbre and
balance unchanged; both guarded versions still pass every check.
