# HEM-AG-0001: Zero-crossing tick buzz on sustained sub bass

**Status:** unconfirmed, report-only (2026-12-11). Detected and listed by CounterWave declick ("Impulse Zero"), but not
repaired by default: after hearing the repaired clip and a meter comparison, the producer judged the original fine
("there was no buzz in the originals"). The repair still exists and can be switched on with the declick parameter
`repair_zc_ticks = 1`.
**Evidence:** one confirmed occurrence. This is a single example, not yet a statistic.

## Where it was found
- Song: "FUCK YOUR INDUSTRY", Suno WAV (16-bit, 48 kHz, stereo), created 2026-06-08.
- 153.3 to 154.2 s, both channels. The producer listened and called it "horrible", real corruption.
- Clean comparison from the same song: a fast roll at 7.9 to 8.4 s, confirmed clean by ear.
- Excerpts used as regression tests: `tests/data/real_suno/`.

## What it is (measured)
While an almost pure 808 sub note sustains (44 Hz, the band below 150 Hz carries about 95% of the level),
a very short tick (about 0.5 ms, broadband above 2 kHz) fires **at both zero crossings of every bass cycle**.

| Measurement (Python and C++ agree) | Corrupted burst 153.3-154.2 s | Clean roll 7.8-8.45 s |
|---|---|---|
| Tick rate | 78-87 per second, about 2 x 44 Hz | about 62 per second, not tied to the bass pitch |
| Ticks at bass phase (30 degree bins) | two clusters, about +110 and -80 degrees (half a cycle apart) | one cluster, +30 to +90 degrees |
| Full-cycle locking R1 | 0.03-0.13 | 0.54 (all ticks), 0.98 (detector events) |
| Half-cycle locking R2 | 0.80-0.97 | 0.67 |
| Fingerprint found anywhere else in the song | no (whole 2:37 scanned) | n/a |

R1 = |mean(e^{j phase})|, R2 = |mean(e^{j 2 phase})|, phase = analytic-signal phase of the band below 150 Hz at each tick.
Ticks at both polarities of the bass give a high R2 and a low R1.

## What did NOT separate them
Tried and rejected on this pair: the ~23 ms spacing (both bursts have it), per-tick waveform shape, tick
duration and decay, spectral balance above 10 kHz, low-band continuity across each tick, spectral change
across each tick, and stereo coincidence. All overlapped between the clean roll and the corrupted burst.

## Likely mechanism (hypothesis, not proven)
A tick at every zero crossing of a low tone is the classic signature of a waveform-dependent nonlinearity
(crossover-type distortion), or of a generator/codec error that recurs at the same point of each cycle.
Which one Suno has here is not known.

## Detector (engines/declick/ZeroCrossTicks.cpp)
300 ms windows, 100 ms hop, per channel. Flag a window only if all of these hold:
1. band below 150 Hz carries at least 85% of the window's RMS;
2. that band has a clear fundamental between 30 and 150 Hz (autocorrelation peak at least 0.5);
3. at least 8 ticks above 2 kHz, each at least 6 x the window's robust high-band level;
4. tick rate within 25% of 2 x fundamental;
5. R2 at least 0.60 and R1 at most 0.35.
Every tick in a flagged region becomes a repair event (0.4 ms before to 1.0 ms after its peak), kind `zc-tick`,
repaired with the same LSAR interpolation as clicks. All other samples stay bit-identical.

## Measured repair result (full song, strength 100%)
- Ticks at least 15 x the original high-band level, 153.33-154.2 s: L 19 to 0, R 18 to 0.
- Ticks at least 10 x: L 35 to 5, R 32 to 4. High band (>2 kHz) level in the burst: about 4.3 dB lower.
- The fingerprint no longer fires on the repaired audio. The clean roll is untouched (0 samples changed).
- Weak ticks remain. Whether the burst now sounds clean has **not** been confirmed by ear yet.

## Checked for false alarms (no HEM-AG-0001 regions found)
"We have just begun" (Suno WAV, 4:23), "Circle Jerk Boys 18" (Suno MP3), CounterWave demo mixes, and the
synthetic lab (voice, plucks, hi-hats, mix at 44.1/48/96 kHz; lab numbers unchanged).
