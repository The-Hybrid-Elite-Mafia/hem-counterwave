# Phase I: noise floor, fizz and air engines (first versions)

Measured 2026-12-12, Linux/GCC 13 Release, 48 kHz stereo lab material (`core/lab`). All numbers are printed by
`tests/integration/test_noise_fizz_air.cpp` (INFO lines); test gates sit below them. All three engines follow the engine
contract: bypassed and strength 0 on creation, bit-exact when bypassed or at strength 0, and they only act on events
that they confirmed and the user approved.

Shared new code: `core/numerics/StreamingStft` (frame-at-a-time STFT, max reconstruction error 1.9e-16, so full songs
never hold a whole complex spectrogram). Lab additions in `core/lab/SpectralDefects`: `makeHiss` (white or pink,
optional slow drift), `applyFizz` (band-energy flicker), `applyLowpass` (encoder-style brick wall).

## cw.denoise: steady hiss / static floor
Algorithm: minimum statistics (Martin 2001) per bin, bias factor **measured** on white Gaussian noise (2.373 for the
default setup), music guards (median cap, neighbourhood cap), then three confirmations per bin: stationary over the
song (90th/10th percentile under 6 dB), steady like Gaussian noise (4-bin pooled 75th/25th ratio under 4.5 dB, pure
noise gives 3 dB) and exposed (signal under 2x the floor at least half the time). A floor is reported for repair
only when at least 40% of the bins from 200 Hz to 0.9 x Nyquist confirm it; unconfirmed bins take a smooth floor
interpolated from the confirmed ones. Repair: MMSE log-spectral amplitude (Ephraim & Malah 1985), decision-directed,
gain floor -12 dB.

| Case | Floor true / estimated | Noise removed | Music changed (re music) | Total error |
|---|---|---|---|---|
| white noise alone | -60.00 / -60.03 dBFS | | | |
| pink noise alone | -60.00 / -60.83 dBFS | | | |
| voice + white hiss -30 dB | -50.4 / -50.1 dBFS | 7.1 dB | -43.0 dB | down 6.1 dB |
| voice + pink drifting hiss -35 dB | -54.5 / -56.0 dBFS | 5.5 dB | -50.0 dB | down 5.2 dB |
| plucks + white hiss -30 dB | hidden: abstained, 0 samples changed | | | |
| mix + white hiss -30 dB and -10 dB | hidden: abstained, 0 samples changed | | | |
| clean plucks / hi-hats / mix | no floor confirmed, output bit-identical | | | |

**Known limits.** Hiss under music that never leaves gaps (the lab plucks ring continuously; the lab mix carries a
continuous 16th-note hi-hat bed whose troughs are themselves steady noise) cannot be told apart from the music, so the
engine abstains there: even a hiss only 10 dB under the mix is confirmed in just 25% of the bins. The lab voice has a
constant white noise bed of its own, which the engine correctly reports. A clip needs several seconds (8-10 s worked;
4 s did not confirm) for the floor to be confirmed.

## cw.defizz: high-frequency band flicker
Hypothesis under test: neural-codec resynthesis can make whole 1/3-octave bands above 4 kHz jump from one ~10 ms
window to the next. Detection compares each band-window with the windows one full window before and after (no shared
samples), outside broadband and high-frequency attacks (a hit lifts most bands together; flicker is independent per
band). Chance level is measured on white noise (1.02% of band-windows); fizz is confirmed at 3x chance and at least 1%.
Repair lowers every upward excursion over 1.5 dB toward the neighbours' mean; dips are never filled.

| Material | Fizz index clean | With 4 dB flicker above 5 kHz | Flicker error 4-20 kHz | Change below 3 kHz |
|---|---|---|---|---|
| harmonic voice | 0.55% | 9.16% (confirmed) | down 3.3 dB | -173 dB |
| hi-hats | 0.19% | 3.50% (confirmed) | down 0.55 dB | -131 dB |
| mix | 0.36% | 3.56% (confirmed) | down 0.58 dB | -137 dB |
| plucks | 0.16% | | | |

Forced repair on clean music at full strength (the cost of a wrong approval): voice -60.8 dB, plucks -38.1 dB,
hi-hats -30.8 dB, mix -37.7 dB re music. **Known limit:** on hi-hats most windows sit in an attack's protected zone and
a noise band varies by itself, so little flicker is separable there.

## cw.air: band limit (lost air)
Measurement: long-term spectrum, largest 1/6-octave drop between 4 kHz and 0.98 x Nyquist; a drop of 25 dB or more is
a band limit, its edge is located at the midpoint crossing. Natural roll-off never reached that: voice 21.2 dB
(31 dB/octave harmonic roll-off), plucks 4.7 dB, hi-hats 0.2 dB, mix 3.5 dB. Brick walls at 11 and 16 kHz were found
at 11,027 and 16,020-16,031 Hz on plucks, hi-hats and mix. A limit at or above 19 kHz is report-only.

Optional rebuild (SYNTHESISED, labelled in every report, `estimatesMissingData = true`): spectral band replication of
the octave below the cutoff, slope-extrapolated, 6 dB under the extrapolation by default, phase-coherent shifting,
returned as a separate added signal.

| Material cut at 11 kHz | Log-spectral distance in the lost band | Rebuilt band level re original | Change below 9.9 kHz |
|---|---|---|---|
| hi-hats | 55.3 dB -> 12.1 dB | -6.5 dB | -73.9 dB re music |
| mix | 54.1 dB -> 13.0 dB | -6.1 dB | -80.2 dB re music |

## Real Suno songs (report mode)
| File | Noise floor | Fizz index (chance 1.02%) | Band limit |
|---|---|---|---|
| FUCK YOUR INDUSTRY (WAV 48k) | not confirmed (stationary 0%) | 0.34% / 0.34% | 20.1 kHz (drop 31 dB), report-only |
| We have just begun (WAV 48k) | not confirmed (stationary 0%) | 0.42% / 0.48% | 20.0 kHz (drop 26-28 dB), report-only |
| 64 kb/s MP3 upload (48k) | | | 18.2 kHz (drop 60 dB), rebuild offered |
| two 320 kb/s MP3 uploads (44.1k) | | | 20.2 kHz (drop 55-57 dB), report-only |

So on these songs: no hiss floor, no band flicker above chance, and Suno's own WAVs stop at about 20 kHz. Scan times on
the 4:23 song: noise floor 12 s, fizz and air a few seconds each.

## Not done
None of the three engines is in the Gentle/Deep presets or in the studio window yet (command line only:
`denoise`, `defizz`, `air`). The fizz hypothesis is not confirmed on real material. No listening evaluation yet.
