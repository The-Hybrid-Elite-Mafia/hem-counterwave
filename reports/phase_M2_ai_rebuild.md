# Phase M, part 2: AI Rebuild, built in as an option (2026-12-13)

Phase M part 1 (`phase_M_neural_investigation.md`) measured the xlance-msr restoration models in a sandbox and kept
CounterWave pure DSP. Steven then listened to the vocal result (`2_VOCAL_AI_REPAIRED_30s.mp3`) and called it
"perfect". He asked for it as an option, and then for the same thing on instrument stems. This report covers that build.

## What was built

- **`engines/neural/AiRebuild.{h,cpp}`**: CounterWave's own C++ around the networks. It covers:
  - a torch-compatible STFT/ISTFT (n_fft 2048, periodic Hann, centre with reflect padding, packed layout (1, 2050, T, 2));
  - a Kaiser windowed-sinc polyphase resampler;
  - 10 s chunks with a 1 s linear crossfade, counted at each model's rate;
  - the recipe chain, plus two safety catches.
- **`engines/neural/OrtModel.cpp`**: ONNX Runtime 1.32.0 (MIT, pinned by SHA-256). The runtime is loaded at run time from
  the `AI_PACK` folder and is never linked in, so the programs start and work without it.
- **The networks**: each one's spectral core was exported to ONNX (opset 17). The STFT stays outside the network, in C++.
- **Recipes**, taken from the original project's `ans.py`. Every stem is de-noised first (Mel-band RoFormer, hop 441,
  44.1 kHz), then gets its instrument's restoration model(s):

  | Stem labels | Models after de-noise |
  |---|---|
  | Vocals, Lead Vocals, Backing Vocals | vocal (44.1 k), then de-reverb (dropped when it comes out more than 10 dB quieter) |
  | Guitar | guitar (44.1 k) |
  | Bass, 808 | bass (44.1 k) |
  | Keyboard, Keys, Piano | keys (44.1 k) |
  | Synth | synth 1 (44.1 k), then synth 2 (48 k) |
  | Strings, Brass, Woodwinds, Orchestra | orchestral 1 (44.1 k), then orchestral 2 (48 k) |
  | Drums | drums 1 (44.1 k), then drums 2 (48 k) |
  | Percussion | percussion 1 (44.1 k), then percussion 2 (48 k) |
  | FX or unknown labels | no AI; normal cleaning |

- **Safety catch (new)**: if the AI output is more than 10 dB quieter than the stem, the model did not recognise its
  instrument and removed it. The AI result is then thrown away and that stem gets the normal cleaning. This was found
  on a real stem; see the Keys row below.
- **Where it can be used**:
  - CLI `ai-rebuild <stem.wav> [--type auto|vocals|guitar|...]`
  - `ai-vocal` (alias for `ai-rebuild --type vocals`)
  - `stems <folder> --ai-rebuild all|vocals|guitar,bass,...`
  - `ai-check`, which reports whether the pack loads and which stem types it can rebuild
  - Studio, stem mode: an **AI REBUILD** on/off card, **off by default**. The AI result does not depend on the preset,
    so it is computed once per stem and shared by the Gentle and Deep renders. Each AI stem, its DIFFERENCE file and a
    report go to `<folder>/HEM_AI_REBUILD/`.

## Checks

| Check | Result |
|---|---|
| ONNX core vs original PyTorch forward (each of the 14 models, random audio) | core-vs-full error 1e-12 to 4e-8. ONNX-vs-torch error 1e-7 to 2e-5, on output scales of 0.04 to 183. |
| C++ chain vs NumPy+ONNX reference (real Fingertips vocal, 30 s) | -57 dB difference |
| C++ chain vs the PyTorch output Steven heard | -35 dB in the song. The first second differs because the original code faded the start in from silence (bug fixed here). |
| C++ chain vs NumPy reference on a chain with a 48 kHz model (Strings) | -31 dB. Not a bug: the single 48 kHz step matches to -141 dB on identical input. Upstream, the C++ and SciPy resamplers differ by -62 to -65 dB, and this model turns that into up to -31 dB at its output, mostly in quiet passages. Two SciPy filter settings already differ by -47.5 dB between themselves. The original code used a third resampler (librosa soxr), so there is no single exact target. |
| Unit tests (`tests/integration/test_ai_rebuild.cpp`, 8 cases) | STFT round trip 3e-8; torch scaling and layout; resampler round trip -109 dB, aliasing -89 dB; chunking exact including the first second; recipe chains exact with fake models; both guards; stem-session bookkeeping 1e-16 |
| Studio tests (2 cases) | AI results computed once for both renders; a stem the AI wipes out falls back to normal cleaning; switching off clears renders; missing pack reported |

## Real stems (30 s each; CPU, 4 cores)

Fingertips stems are from 1:10 to 1:40. The Freedom Flame (FF) Drums, Bass and Percussion stems were downloaded from Steven's Suno
library (free WAV downloads).

| Stem | AI change re stem | Where the change is (re stem band) | Time | Verdict from the numbers |
|---|---|---|---|---|
| Fingertips lead Vocals (part 1) | -16.4 dB | all bands | 259 s | the result Steven called perfect |
| Fingertips Backing Vocals | -9.3 dB | 150 Hz to 1 kHz most (-9 dB), highs -22 to -24 dB. De-reverb removed the voice and was dropped by its guard. | 227 s | real re-render, like the lead |
| Fingertips Guitar (acoustic) | -15.0 dB | below 150 Hz (-11 dB); above 10 kHz -26 dB | 139 s | re-render; mostly takes out low boom |
| Fingertips Strings | -23.0 dB | below 150 Hz -14 dB, 4-10 kHz -16 dB | 264 s | moderate change |
| Fingertips Synth | -39.4 dB | 1-4 kHz -23 dB | 227 s | light touch |
| Fingertips Bass | -50.7 dB | 1-4 kHz -2 dB (very little energy there) | 141 s | almost untouched |
| FF 808 Bass | -56.3 dB | 4-10 kHz -31 dB | 139 s | almost untouched |
| FF Drums | -50.7 dB | flat, -43 to -53 dB | 232 s | almost untouched |
| FF Percussion (mostly quiet section) | -48.0 dB | flat | 261 s | almost untouched |
| Fingertips Keyboard (harp-like part) | output -98.8 dBFS from -29.3 | everything | 136 s | **the Keys model deleted it**. Now caught by the safety catch: normal cleaning is used |

Speed: about 4.5x to 9x slower than real time on 4 sandbox cores. On a 20-core desktop expect roughly 1x to 2x real time
per stem. All AI stems for a 4-minute 12-stem song will take a while, which is why the Studio computes each one only once.

Listening files: `/mnt/project-files/counterwave/ai_rebuild_instruments/`, with BEFORE, AI REBUILD and WHAT THE AI
CHANGED for each stem. Near-untouched stems have their difference boosted, and the boost is in the file name.

## The AI pack

There are 14 model files: `denoise.onnx` and `dereverb.onnx` (914 MB each), plus 12 instrument models (206 MB each). That
is about 4.3 GB in total. Add the ONNX Runtime library and, on Windows, the Visual C++ runtime DLLs next to it (Microsoft
allows these files to ship alongside a program). The pack goes in a folder named `AI_PACK` next to the program.

## Licence caveat (unchanged)

The xlance-msr code and weights are MIT licensed. They were trained on MoisesDB, which is non-commercial. Resolve this before
any commercial release.
