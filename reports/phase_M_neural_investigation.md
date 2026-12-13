# Phase M: optional neural reconstruction, investigation (2026-12-13)

> **Update 2026-12-13:** after hearing the vocal result Steven chose to keep it as an option, then asked for instruments too. It is now built in as the optional **AI Rebuild** (off by default); see `phase_M2_ai_rebuild.md`. The "stays pure DSP" decision below still holds for the default chain.

Spec Section 35, Phase M: "Investigate optional neural inverse-problem reconstruction." Neural repair must stay optional and off by default,
must run locally with no cloud, and anything it synthesizes must be labelled as synthesized (Sections 22, 30, 38).

## Candidates found (checked against the repositories and model cards, Dec 2026)

| Model | What it does | Licence | Size / hardware | Fit for CounterWave |
|---|---|---|---|---|
| NVIDIA A2SB (Audio-to-Audio Schrodinger Bridge) | bandwidth extension, inpainting (gap fill) of music | weights: NVIDIA OneWay **Non-Commercial**; training code: NVIDIA Source Code Licence, non-commercial | large diffusion model, GPU | non-commercial only; cannot ship in a product |
| RESTORE (Sept 2026) | 78rpm-style restoration: noise, clicks, thumps, plus regenerated top end, via HTDemucs | code **CC BY-NC 4.0** (checkpoint licence not stated) | GPU; CPU "works, slower" | non-commercial; targets old records, not AI artifacts |
| CQT-Diff (Aalto, ICASSP 2023) | bandwidth extension, inpainting, declipping | not confirmed | trained on solo piano (MAESTRO); authors warn of worse results on other material | out of domain for Suno songs |
| BABE (Aalto) | blind bandwidth extension | MIT (model card) | trained on piano and chorales | out of domain |
| **xlance-msr** (top system, Music Source Restoration Challenge 2025) | restores each stem (vocals, guitar, bass, drums, keys, synth, orchestra, percussion) from a degraded mix: denoise, dereverb, separation | code MIT, checkpoints MIT (Hugging Face card) | 4.5 GB in total (200 MB per instrument, plus two 913 MB shared models); built for an RTX 4090 GPU | best fit (stem-based like our Phase L), but see licence caveats |

## Caveats on the best candidate (xlance-msr)

- Training data: MoisesDB, which is published under non-commercial terms (Hugging Face mirror: CC BY-NC-SA 4.0; GitHub: "ncrlc"), and RawStems, whose licence I could not confirm. Whether MIT weights trained on non-commercial data may be used commercially is an open legal question. Resolve it before any commercial release.
- The pipeline also uses third-party community checkpoints (BS-RoFormer SW, dereverb and denoise models from the MSST project), each with its own terms.
- What the challenge measured is restoration of mastering-style damage (EQ, compression, reverb, codec), not Suno-specific artifacts. Winner score: 4.46 dB Multi-Mel-SNR, MOS 3.47 out of 5. That's a real improvement, but far from transparent.
- Measured here (Steven approved the sandbox test on 2026-12-13). Results are below.

## Measurements (xlance-msr vocal chain: denoise, then vocal restoration, then dereverb; CPU, 4 cores, torch 2.7.1)

| Test | Result |
|---|---|
| Speed | 30 s of stereo 48 kHz vocal took 207 s of processing (about 7x slower than real time). A 4-minute vocal would take about 28 min; 12 stems would take hours on CPU. |
| Real Fingertips vocal (30 s from 1:00) | Level kept (-20.2 to -20.7 dBFS), no time shift, but the vocal itself changes: the difference is **-10.8 dB re the vocal**, spread over every band (-9 to -21 dB). Our DSP chain changes this vocal by -31.9 dB, and our safety limit for vocal body is -30 dB. The AI version is a re-synthesis, not a light repair. Reverb tails between phrases go from -85 to -95 dBFS (dereverb). |
| Same vocal plus known hiss at -25 dB | The hiss is removed almost completely: the output matches the AI's own output on the clean vocal to 33.6 dB. But it is only 10.8 dB away from the original vocal, against 25 dB for the hissy input. So by "closeness to the original performance" it is **worse** than leaving the hiss in. |
| CounterWave lab voice (synthetic, with clicks or hiss) | Output was **silence (-93 dBFS)**. The model did not recognise the synthetic voice as a vocal and deleted it. Our DSP declick raised the same file from 24.0 to 27.0 dB SNR. |

What this means: the model is a strong hiss and reverb remover for material it recognises, but it rewrites the performance and can delete what it doesn't recognise.
That's the opposite of CounterWave's rule to preserve the original performance. It could only ever be an explicitly approved "generative reconstruction" mode,
with its full difference exposed. It's also too slow on CPU for 12-stem songs.

Listening files (30 s, from 1:00 of Fingertips): 1_VOCAL_ORIGINAL, 2_VOCAL_AI_REPAIRED, 3_WHAT_THE_AI_CHANGED, 4_VOCAL_WITH_ADDED_HISS, 5_AI_FROM_HISSY_VOCAL.

## Recommendation

1. Do not ship or require any neural model now. Every mandatory CounterWave function stays pure DSP (already true).
2. Keep neural repair as an optional, user-installed add-on, gated by an explicit approval, with its output always labelled as synthesized and exposed as a difference signal.
3. Measured: do not integrate xlance-msr now. It fails the preservation limit (-10.8 dB vs -30 dB), it is about 7x slower than real time on CPU, it deletes material it doesn't recognise, and its training data has non-commercial terms. Revisit if a permissively trained, preservation-friendly model appears. Any future add-on would run through ONNX Runtime (MIT), off by default, behind the generative-reconstruction approval gate.

Sources: github.com/NVIDIA/diffusion-audio-restoration, huggingface.co/nvidia/audio_to_audio_schrodinger_bridge, github.com/MelissaChen15/restore,
arxiv.org/abs/2609.28683, github.com/eloimoliner/CQTdiff, arxiv.org/abs/2210.15228, huggingface.co/Eloimoliner/babe,
github.com/ModistAndrew/xlance-msr, huggingface.co/chenxie95/xlance-msr-ckpt, arxiv.org/abs/2601.04343 (MSR Challenge summary),
arxiv.org/abs/2510.10995 (MSRBench), github.com/moises-ai/moises-db, huggingface.co/datasets/wearemusicai/moisesdb.
