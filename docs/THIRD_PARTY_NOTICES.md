# Third-party notices

HEM CounterWave is © 2026 Steven Reliford / The Hybrid Elite Mafia, all rights reserved (see `LICENSE.txt`).
It includes or ships the following third-party components. Their full licence texts are in the `LICENSES` folder
(and, for ONNX Runtime, in `AI_PACK`).

| Component | Version | Licence | Where it is used | Licence file |
|---|---|---|---|---|
| miniaudio (David Reid) | 0.11.26 | Public domain (Unlicense) or MIT No Attribution | studio: WAV / MP3 / FLAC decoding, audio output | `LICENSES/miniaudio_LICENSE.txt` |
| Dear ImGui (Omar Cornut) | 1.91.9b | MIT | studio window | `LICENSES/DearImGui_LICENSE.txt` |
| Roboto Medium font (Google, via Dear ImGui) | from Dear ImGui 1.91.9b | Apache 2.0 | studio text (compiled in) | `LICENSES/Roboto_font_Apache-2.0.txt` |
| GLFW | 3.4 | zlib | studio window, OpenGL context, drag and drop | `LICENSES/GLFW_LICENSE.txt` |
| ONNX Runtime (Microsoft) | 1.32.0 | MIT (plus its own third-party notices) | optional AI Rebuild only; loaded from `AI_PACK` at run time, never linked | `AI_PACK/ONNXRUNTIME_LICENSE.txt`, `AI_PACK/ONNXRUNTIME_ThirdPartyNotices.txt` |
| Microsoft Visual C++ runtime DLLs | toolset version | Microsoft Visual C++ Redistributable licence | `AI_PACK` only, needed by ONNX Runtime | Microsoft redistributable terms |

Not shipped, optional:
* **xlance-msr models** (AI Rebuild `.onnx` files, added by the user): weights released under MIT by their authors,
  but trained on MoisesDB, which is licensed for non-commercial use. Check before commercial use of AI Rebuild output.
* **Inno Setup** builds the installer; it is a build tool and no part of it is installed except its standard
  uninstaller.
* **Python, NumPy, SciPy**: used only by the developer reference tests, not shipped.
