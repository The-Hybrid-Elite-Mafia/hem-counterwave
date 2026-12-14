# Phase P: HEM Musical DNA Protection System (spec Section 10)

Version 0.9.0. Library `core/preservation/MusicalDna`, command line `dna`, `dna-check`, `clean --dna`, `stems --dna`.
Off unless asked for: Gentle Clean and Deep Clean are unchanged.

## What it does

The Musical DNA is measured once on the **original** recording. Every candidate correction is then judged against it.

| Check (id) | What is measured | Full-mix limit |
|---|---|---|
| intelligibility | STOI-style: correlation of 1/3-octave band envelopes, 150-4500 Hz, 384 ms segments (simplified: no clipping step) | loss ≤ 0.02 |
| pitch | YIN f0 on the mid signal, frames clearly pitched in the original (aperiodicity < 0.2), octave errors folded, 95th percentile | ≤ 10 cents |
| voicing | share of the original's pitched frames that lose their pitch (aperiodicity ≥ 0.35) | ≤ 5% |
| vibrato | pitch movement around a ±0.125 s trend, per voiced stretch (0.4-1 s, no note jumps), 95th percentile of the change | ≤ 5 cents |
| formant | gain-free 1/3-octave envelope shape, 200-5000 Hz, pitched frames | ≤ 1 dB |
| attack_low / mid / high | positive spectral flux at the original's attacks (< 200 Hz, 200-4000 Hz, > 4 kHz), share missing, ±1 frame, gain-free | 15 / 15 / 25% |
| bass | 31-200 Hz level over 3 frames, gain-free | ≤ 0.5 dB |
| timing | largest lag of normalised block cross-correlation (24 blocks of 65,536 samples, ±20 ms) | ≤ 0.5 ms |
| tempo | onset-autocorrelation beat period, candidate searched within ±10% of the original | ≤ 1% |
| harmony | 12-bin chroma cosine similarity | loss ≤ 0.02 |
| dynamics_range / contour | loudness range (10th-95th percentile of 0.4 s levels) / gain-free level contour | 0.5 / 1 dB |
| stereo_level / corr | per band group (< 250, 250-2k, 2k-8k, > 8k Hz) level difference and correlation, groups within 20 dB of the frame's strongest | 1 dB / 0.05 |
| ambience | energy of decay tails (15-45 dB below the previous 0.5 s peak, away from attacks) | ≤ 1 dB |
| distortion_crest / texture | crest factor of loud frames / 1-8 kHz spectral flatness of loud, dense frames (flatness > -12 dB) | 0.5 / 1 dB |
| timbre | gain-free long-term 1/3-octave shape, bands within 30 dB of the strongest | ≤ 1.5 dB |
| balance | low / mid / high energy shares | ≤ 0.75 dB |
| user_protected | change inside user-protected regions, re the original there | ≤ -40 dB |

**Profiles** (from stem names: Vocals, Backing Vocals → Vocals; Drums, Percussion → Drums; Bass, 808 → Bass; Guitar;
Keyboard / Piano → Keys; Synth, FX → Synth; Strings, Brass, Woodwinds → Orchestral; anything else → Full mix) choose which
checks apply and how tight they are (for example vocals: pitch 5 cents, formants 0.75 dB, intelligibility 0.01; drums:
attacks 8-10%, timing 0.2 ms, no pitch checks).

**Protected-region mask** (time × 1/3-octave band, 0..1): attacks (frames t-1..t+2 in the attack's band range),
the harmonics of pitched frames up to 5 kHz, bass below 200 Hz where the bass plays. The strength of each part comes
from the profile. User `--protect` regions set 1, `--allow` regions set 0 (protect wins).

**Guard**: try the correction as is → with the protected regions restored (exact STFT gate, `y = x + (1-p)·c`) →
at 70, 50, 35, 25, 18 and 12.5% of that → keep the original. **Choice** (`dna-check`): any candidate that fails is
rejected however much artifact it removes; the best passing one wins; if none passes the original is kept.

**User overrides**: `--protect 12.5-14[@2000-8000]`, `--allow 30-31` (full-band allow regions are not judged),
`--dna-off id,id`, `--dna-limit id=value`.

## Independent checks (NumPy, `reference_python/verify_reference.py`, 28/28 pass)

| Check | Result |
|---|---|
| dna_yin_pitch | YIN with direct sums in Python vs C++ (FFT): 196.500706 Hz both, aperiodicity equal to 1e-9; true 196.5 Hz |
| dna_frame_features | band energies, stereo sums, flux, chroma of 48 frames x 30 bands: max relative error 3.9e-8 (single-precision storage) |
| dna_protection_gate | protection with a varying mask vs a NumPy WOLA re-implementation: max error 5.6e-17 |

## Lab results (`tests/integration/test_musical_dna.cpp`, 10 cases)

Lab music with digital haze injected at -40 dB (the haze is the defect; the clean signal is the ground truth):

- **Removing exactly the injected haze passes every check** (mix and voice material). Closest check: stereo width at 8%
  of its limit (mix), drum top attacks at 73% (voice).
- **Rejected**: transient smoothing (attacks lose 29-44%), folding to mono (stereo width), a 1 ms delay (timing),
  a 6 kHz low-pass (drum top attacks lose 58-93%, timbre), +20 cents (pitch measured 20 ± 3 cents), vibrato ironed
  out (17.1 cents of pitch movement lost against a 3-cent limit), a low-mid tilt (formant / timbre).
- **Not rejected**: a -3 dB overall level change (level is tracked by the correction budget, Section 11).
- **Choice**: of "do nothing", "haze removal" and "4 kHz low-pass" (the low-pass removes the most haze), haze removal is
  chosen and the low-pass is rejected; when only damaging candidates are offered, none is chosen.
- **Guard**: a passing correction comes back bit-identical; a transient-smoothing correction was backed off to 70% with
  the protected regions restored, and the result passes.
- **Protection gate**: mask 0 returns the candidate bit-identical, mask 1 the original (< 1e-12), mask 0.25 exactly 75% of
  the correction (< 1e-12).
- **Overrides**: a protected region measures -82 dB of change after the guard (limit -40 dB); disabled checks are not
  judged, custom limits are used, unknown check names are refused.
- Feature extraction gives identical numbers on 1 and 4 threads.

## Real song: "Fingertips" (Suno, 232.8 s, 48 kHz stereo)

DNA of the mix: 59% of active frames clearly pitched, 556 / 446 / 562 attacks (kick-bass / pick / drum top), tempo
estimate 64.5 BPM, loudness range 12.0 dB, stereo correlation 0.71, 75 stretches of vibrato, mask covers 47.9%.

**Finding: both presets dull the top end and soften some hi-hat attacks.** Without the guard:

| | Gentle | Deep |
|---|---|---|
| drum top attacks, 95th percentile lost | 43.5% | 58.6% |
| (median / 90th percentile) | 0% / 27.6% | 0% / 46.4% |
| timbre (largest change, near 6.4 kHz) | 2.15 dB | 2.86 dB |
| low/mid/high balance | 1.24 dB | 1.63 dB |

An independent SciPy check (Welch spectra, `/tmp` script, not part of the build) confirms it: Deep lowers the 5-12.5 kHz
third-octaves by 1.9-2.9 dB and Gentle by 1.4-2.2 dB, with nothing below 4 kHz touched. This is the sibilance and haze
stages acting on cymbals and air as well as on artifacts. 90% of attacks are untouched; about 1 in 10 loses more than a
quarter of its bite.

With the guard (`--dna mix`):

| | Gentle | Deep |
|---|---|---|
| guard action | protected regions restored | protected regions restored, 70% strength |
| drum top attacks lost | 4.8% | 5.1% |
| timbre near 6.4 kHz | 1.23 dB | 1.23 dB |
| balance | 0.70 dB | 0.71 dB |
| 5-12.5 kHz change (SciPy) | 0.8-1.25 dB | 0.8-1.25 dB |
| run time (whole song) | 71 s | 125 s (with ledger) |

The ledger records the guard as its own stage (residual -34.9 dB re song for Deep; sum check passes, error 2.8e-17). The
overlap check shows what it did: it partly undid the haze stage in 84% of the places that stage acted and the sibilance
stage in 17%.

**12 stems with the guard** (`stems --dna auto`, Gentle; 14.3 min with 1 stem at a time on this 16 GB box):

| Stem (profile) | Guard |
|---|---|
| Vocals (Vocals) | 3 of 17 checks failed (worst: top-end attacks, i.e. consonants); protected regions restored, then passes (timbre at 94% of its limit) |
| Backing Vocals (Vocals) | 3 of 17 failed (worst: timbre); backed off to 50% with protected regions restored |
| Guitar (Guitars) | 1 of 17 failed (top-end attacks); protected regions restored |
| Keyboard (Keys) | 1 of 14 failed (top-end attacks); protected regions restored |
| Synth (Synth) | 1 of 16 failed (grit texture); backed off to 70% with protected regions restored |
| Bass, Drums, Percussion, Strings, FX | kept as is |
| Brass, Woodwinds | silent, passed through |

Listening files: `/mnt/project-files/counterwave/phase_P/fingertips_dna_guard/` (Gentle and Deep with the guard, what the
guard put back with a listen boost, the stem rebuilt mix with the guard, and the JSON reports).

## Bug found and fixed during the real run

The first stem run rejected the bass, guitar and vocal corrections at every strength on "timing". Cause: on steady,
swelling notes the raw cross-correlation peaks one period away from lag 0. Fix: each lag is normalised by the
candidate's own energy at that lag, and a shift must beat lag 0 by 0.005 in correlation. Regression test
`dna_timing_check_is_not_fooled_by_sustained_notes` (a swelling 55 Hz note: tiny change → 0 ms; 0.5 ms delay →
0.5 ± 0.05 ms).

## Limits (honest)

- The limits are engineering starting values calibrated on the lab and on one real song. They are not yet confirmed by
  blind listening (Phase W). Whether a 2 dB cut at 6-12 kHz is "damage" is ultimately an ear decision.
- The DNA is measured on the recording as it is, defects included. Checks only look at bands and frames within 20-30 dB
  of the music, on the assumption that artifacts are quieter than the music; an artifact as loud as the music would be
  protected as if it were music.
- Pitch, vibrato and formants come from one YIN track of the mid signal: in a dense mix they follow the dominant pitched
  part (usually the lead vocal), not every instrument.
- A whole-song level change is not counted as damage here (Section 11's budget will track loudness).
- Each guard try re-analyses the candidate: about 5 s per try for a 4-minute stereo song on 4 cores.
- Not done: studio controls (DNA toggles in the target layout), the guard inside the per-stage back-off loop.
