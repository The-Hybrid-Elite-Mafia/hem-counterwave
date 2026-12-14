# Phase R: HEM Full-Song Correction Budget (spec Section 11)

Version 0.11.0. Library `core/budget/CorrectionBudget.{h,cpp}`; command `counterwave_cli budget`; on by default in
`continuum`; `clean --budget` (audit, report only); `stems --budget` (per-stem guard).

## What it measures

Every check compares the processed song with the **untouched original** (never only with the previous stage), so
damage cannot creep in a little at a time. Each item has a limit; "spent" = measured / limit.

| Kind of change (Section 11) | Item(s) | Scale | Normal limit | Strict |
|---|---|---|---|---|
| Sample amplitude | samples largely replaced (change above -10 dB re the local 50 ms level) | samples | 1% | 0.4% |
| | longest run of such samples (gaps under 5 ms merged) | events | 120 ms | 60 ms |
| Frequency distribution | level change of any 1/3-octave band, 40 Hz-16 kHz | bands | 1 dB | 0.6 dB |
| | same, any band in any 4 s phrase | phrases | 3 dB | 2 dB |
| | top end (> 4 kHz) turned down (progressive dullness) | bands | 1 dB | 0.6 dB |
| Instrumental balance | low / mid / high change relative to the whole | song | 0.75 dB | 0.5 dB |
| Harmonic energy | energy in the original's tonal peaks | song | 0.5 dB | 0.3 dB |
| Non-harmonic energy | everything else (noise, breath, haze, room) | song | 3 dB | 2 dB |
| Harmonic synthesis | new tonal content not in the original (frame and long-term spectra) | song | -40 dB re song | -50 |
| Transients | onset strength lost (2 ms envelope rise at the original's onsets) | song / phrases | 1.5 / 3 dB | 1 / 2 dB |
| Stereo coherence | side/mid ratio and inter-channel correlation change, 4 band groups | song | 1 dB / 0.05 | 0.5 dB / 0.03 |
| Phase | energy-weighted RMS phase deviation | song / phrases | 10 / 20 deg | 6 / 12 deg |
| Loudness | integrated loudness (ITU-R BS.1770-4) | song | 0.5 LU | 0.3 LU |
| | any phrase's loudness change relative to the song's (artificial dynamics) | phrases | 1 LU | 0.7 LU |
| Dynamic range | loudness range LRA (EBU Tech 3342) | song | 1 LU | 0.5 LU |
| Vocal intelligibility | 1 - correlation of 315 Hz-4 kHz band envelopes over time | bands | 0.02 | 0.01 |
| Vocal smoothing | loss of envelope movement in those bands | bands | 1 dB | 0.5 dB |
| Repeated HF attenuation | stages that each turned > 4 kHz down by more than 0.1 dB | history | 2 | 1 |
| Repeated harmonic synthesis | stages that each added new tonal content above -50 dB re song | history | 1 | 1 |

Stems scale: `stems --budget normal|strict` gives every stem its own budget (after the Musical DNA guard when both are
on): kept as is, or backed off to 70 / 50 / 35 / 25%, or the original stem kept.

Overlaps: from the CounterWave ledger, a later stage that re-cut or undid what an earlier stage changed is reported
with the share of its own change that falls there; more than half = "combined processing not beneficial".

Allowed defect lines: a hum / steady-tone stage declares the lines it removes (each fitted tone +-30 Hz). Those lines
are left out of the spectral items and of the sample / event items (the change is re-synthesised without them,
exact overlap-add) from then on. Without this the budget blocked hum removal in quiet passages, where the hum is most
of the signal.

## Verification

- 11 new budget tests + 1 new Continuum test, all pass. They check the BS.1770-4 coefficients and the 997 Hz
  calibration (-3.010 LUFS), LRA on stepped noise (10.0 LU), that an untouched song spends nothing, that each
  prevention rule fires on its own damage and not on the others (3 dB treble shelf, 4 all-pass sections, side x 1.4,
  +1 dB, attack softening, added tones), strict vs normal, repeated treble cuts (third stage over), progressive dullness
  (many 0.25 dB cuts go over at stage 6), repeated synthesis, the hum-line allowance (a quiet passage: 20.25% of
  samples "replaced" without it, 0.006% with it), the guard's back-off, the ledger audit and overlap judgement, and
  that Continuum rejects a stage that cannot meet the budget and stops, and runs without it when it is off.
- 3 new NumPy/SciPy reference checks (32/32 total): K-weighting at 44.1/48/96 kHz (exact; 48 kHz matches the published
  coefficients to 9e-16), integrated loudness and LRA (max error 7e-15), phase deviation and band levels.

## Real song: Fingertips (Suno, 232.8 s)

`budget` takes about 5 s per comparison on the 4-core sandbox.

Gentle and Deep, audited stage by stage (`clean --budget`):

| | Gentle | Deep |
|---|---|---|
| After haze/shimmer | within budget (top end -0.02 dB) | within budget (top end -0.04 dB) |
| After sibilance | **over**: top end -1.21 dB from this stage alone | **over**: top end -1.57 dB |
| Whole chain | band 2.07 dB (near 6.4 kHz), worst phrase 6.1 dB (8 kHz at 0:24), top end 1.23 dB, balance 1.22 dB, longest repair 220 ms | band 2.76 dB, worst phrase 9.6 dB, top end 1.61 dB, balance 1.6 dB, stereo width 1.2 dB, longest repair 232 ms |

**Finding:** on this song the dullness comes from the **sibilance stage**, not from the haze stage. The haze stage
alone stays well inside the budget. The sibilance stage cuts 4.5-12 kHz wherever it decides a consonant is too
bright. This fits the hollow S/T/CH sound Steven heard at the end of sung lines in the Difference files. The presets
are unchanged (his decision: tune after the whole app is built). This is the first thing to tune.

Overlap: sibilance re-cut what haze had changed in 6.6% (Gentle) / 9.9% (Deep) of the places it acted. That is 13-15%
of its own change, so the combination still adds mostly new work.

With the Phase P Musical DNA guard, Gentle and Deep come to about 1.2 dB band change, with a 4.6-4.9 dB worst phrase.
That is still just over budget.

Phase Q's Continuum result (no budget) is over on three items:
- longest repair: 1.06 s, from the warble stage;
- band change: 1.19 dB near 6.4 kHz;
- one phrase: 3.33 dB near 317 Hz at 3:48, which is inside a warble region.

Continuum with the budget (`continuum --approve all`, 12.4 min):

| Stage | Outcome | Change re song |
|---|---|---|
| Clicks | kept | -80.4 dB |
| Crackle | kept | -74.2 dB |
| Pulses | nothing left to repair | - |
| Hum / steady tones | kept, protected regions restored | -40.6 dB |
| Haze / sibilance / resonance | kept, protected regions restored, backed off to 25% | -47.7 dB |
| Warble | **rejected**: over the correction budget at every strength (longest change 1.01 s) | - |

Final: Musical DNA all 21 checks kept; correction budget kept; ledger exact. The budget removed the warble stage, which
was the Phase Q watch item. (The run counted the hum stage as a "synthesis" stage at -58.7 dB re song under the
first stage threshold of -60 dB; the threshold is now -50 dB. The outcome does not change.)

## Honest limits

- The limits are engineering values, not yet confirmed by blind listening.
- Phrases are fixed 4 s sections, not detected musical phrases.
- New tonal content buried in a dense mix (below about -45 dB re song) is not detectable.
- The overlap "beneficial" judgement is about repeated work. It does not measure whether the combination sounds
  better.
- The budget makes Continuum slower: each try is now judged by both the Musical DNA and the budget.
- The studio window does not show the budget yet (phase U).

## [MODIFIED FILES] (verified earlier phases)

- `core/continuum/Continuum.{h,cpp}`: a stage try now passes only if the Musical DNA is kept **and** the correction
  budget is not exceeded. It uses the same mask, back-off, reject and stop path as before. The hum stage declares its
  lines. The result carries the final budget and the overlap findings. `Settings::budget = Off` gives exactly the
  Phase Q behaviour.
- `apps/cli/main.cpp`: new options and commands only (`budget`, `continuum --budget`, `clean --budget`, `stems --budget`).
