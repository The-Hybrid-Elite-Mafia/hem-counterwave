# v1.2.0: Space Reclaim (14), Transient Forge (15), resonance note gate

Built 2026-12-14. Every number below was measured in this build. "Lab" means synthetic material with a known clean
original, so the error can be measured exactly. "Real song" means a Suno WAV with no clean original: there, only what
changed can be measured, not whether it is better. Neither new module has been judged by ear yet.

## 1. Resonance stage: held notes are no longer cut (Fingertips 3:36, 2016 Hz)

**Problem (v1.1.1 budget audit).** The dynamic resonance stage cut a held sung note's partial at 2016 Hz around 3:36
by 3.3 dB (Gentle) and 4.6 dB (Deep) over a 4 s phrase. That was the one budget item left over in Gentle Clean.

**Change.** A steady peak is now spared when it reads as a partial of a harmonic series in most of its flagged
frames. To count as a partial, both neighbouring partials must be present as clear peaks (within 0.6%, at least 8 dB
above the spectrum 4 bins either side, and no more than 24 dB under the peak), plus at least one more partial. A lone
ringing line (room mode, codec ring, filter whistle) has no such family and is still cut.

| Check | v1.1.1 | v1.2.0 |
|---|---|---|
| Lab whistle at 3150 Hz in a mix, error reduced (Gentle / Deep) | 2.9 / 5.4 dB | 2.9 / 5.4 dB |
| Clean voice / plucks / mix, stage 4 change | below -40 dB | below -40 dB |
| Fingertips Gentle Clean, full correction budget | 1 item over (2016 Hz phrase) | **every item kept** |
| Fingertips Deep Clean, 2016 Hz phrase item | 4.56 dB (over) | gone |

Deep Clean on Fingertips is still over budget on its sibilance burst allowance (top end 1.00 dB, worst phrase band
4.27 dB near 8 kHz at 0:24), the same as v1.1.1. That is the stronger preset's deliberate extra cut on harsh "s" bursts.

Two earlier versions of the gate were rejected because they also spared the lab whistle, which a dense mix lines up
with by chance: one counted any local maximum within 1.5%, and one required only that neighbouring partials exist.

## 2. 14 SPACE RECLAIM (`cw.dereverb`), off unless switched on

**What it does.** It turns down sound that is decorrelated between left and right, which is what a room or reverb
adds. Dry sound placed in the stereo field, attacks, and everything below 120 Hz are kept. It only offers a repair when
the song's tails are clearly more diffuse than its onsets. Mono songs are report-only.

**Lab** (a known room: T60 1.2 s, discrete early reflections, diffuse tail; target = dry mix plus the first 48 ms):

| Test | Result |
|---|---|
| Late-reverb error, seed 11 | -1.85 → -3.66 dB (an ideal oracle mask reaches about -6.2 dB) |
| Late-reverb error, seed 23 | -1.73 → -3.77 dB |
| Dry, coherent mix | not changed at all |
| 40%-wide dry part (double-tracked style) | not offered; forced, it changes the song by -14.2 dB |
| Mono | report only |

**Real songs** (no clean original):

| Song | Room decay (T60) | Tail / onset coherence | Verdict |
|---|---|---|---|
| Different Devils (v6.1) | 0.95 s (measured) | 0.50 / 0.56 | room reverb, meant to be there: no repair offered |
| Fingertips | 1.54 s (measured) | 0.56 / 0.63 | room reverb, meant to be there: no repair offered |

Forced on Different Devils (`--set force=1`), it removes -16.8 dB re song. That is a clearly audible drier sound, not a
repair of a defect. 30 s previews are in `/mnt/project-files/counterwave/v1.2.0_space_reclaim/`.

**Limit.** It cannot tell reverb from deliberately wide parts. That is why it is opt-in: rack module 14 power,
`continuum --reverb`, or `counterwave_cli dereverb`.

## 3. 15 TRANSIENT FORGE (`cw.transient`), off unless switched on

**What it does.** It finds hits whose attack is smeared, meaning sound that swells in over 5 ms or more before the hit
(pre-echo, AI blur), and turns only that swell down to the level before it. The hit itself and everything after it are
never touched. Gains are never above 1, so nothing is added and no new hit can appear. Harmonic-percussive separation
decides what counts as a hit, so held notes never do.

A separate, subjective **enhancement** (`enhance_db`, default 0) lifts attacks and is kept under the input's peak.
It is labelled as an enhancement and Continuum never proposes it.

**Lab** (kick / snare / hats at 120 BPM under a held voice; every hit smeared by a known 25 ms anticausal pre-echo
kernel at -6 dB; error measured above 200 Hz):

| Test | Seed 11 | Seed 23 |
|---|---|---|
| Smeared hits found | 19 of 30 | 17 of 30 |
| Smear error in the 30 ms before each hit | -24.6 → -27.2 dB re song | -25.0 → -26.8 dB re song |
| Error everywhere else | unchanged | unchanged |
| First 3 ms of every hit (attack) | unchanged (+0.00 dB) | — |
| Hit bodies (3-100 ms after each hit) | not changed | — |
| Hit peaks moved | 0 of 30 | — |

On the clean versions of the drums, mix, voice, plucks and hi-hats it called **nothing** smeared and changed nothing.

**Deliberately cautious.** Repairing closer to each hit removes more smear (-3.4 to -3.7 dB) but starts eating the
hit's first millisecond (+1.1 to +3.7 dB more error there). This build gives that up and never touches a hit. Low-band
smear of a long 808 or kick body is not repaired: the separation treats a long low tone as held sound.

**Real songs** (no clean original; full song, strength 100%):

| Song | Attacks found | Called smeared | Change re song | Time |
|---|---|---|---|---|
| Fingertips | 720 | 387 (286 above 6 kHz) | -35.3 dB | 69 s |
| Different Devils (v6.1) | 750 | 104 (73 above 6 kHz) | -34.7 dB | 76 s |

Most finds are hi-hats above 6 kHz. Some hats and shakers swell on purpose, so these finds are **unconfirmed until
listened to**. 30 s previews (original, repaired, and what was removed at +20 dB) are in
`/mnt/project-files/counterwave/v1.2.0_transient_forge/`.

## 4. Continuum and Windows

* New Continuum slots, in order: ... denoise, **dereverb**, **transient**, defizz ... Both new slots are not even scanned
  unless switched on (`Settings::allowReverbReduction` / `allowTransientRepair`; rack modules 14 / 15; CLI `--reverb` /
  `--transients`). AUTO RESTORE therefore uses them only when their power buttons are on.
* Hum slot (v1.1.1 Windows fix): MSVC's Hum Null grouper reported the lab's mains lines as separate steady tones.
  Lines at 50/100/150 Hz (60/120/180 Hz) now count under either label. Full 60 s lab: clean songs still change by only
  -40.9 / -41.5 dB, and the injected hum is now removed on Linux too (seed 202 SDR gain +1.48 → +1.88 dB). The
  benchmark's independent budget audit marks the damaged lab songs "over" because removing the hum lowers the 50 Hz
  band by more than 1 dB. Continuum's own guard credits real defect lines and kept the stage.
