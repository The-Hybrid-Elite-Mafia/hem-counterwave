# Software bill of materials (1.1.1)

| Component | Version | Licence | Use | Shipped |
|---|---|---|---|---|
| HEM CounterWave first-party code | 1.1.1 | All rights reserved, Steven Reliford / The Hybrid Elite Mafia | everything in this repo | yes |
| C++ standard library (MSVC static CRT on Windows) | toolchain | toolchain | runtime | compiled in |
| miniaudio | 0.11.26 (git tag) | Public domain (Unlicense) or MIT-0 | studio: WAV/MP3/FLAC decoding, audio output (WASAPI on Windows) | compiled in |
| Dear ImGui | v1.91.9b (git tag) | MIT | studio window | compiled in |
| Roboto Medium font (ships with Dear ImGui) | from Dear ImGui v1.91.9b | Apache 2.0 | studio text | compiled in |
| GLFW | 3.4 (git tag) | zlib | studio window, OpenGL context, drag and drop | compiled in |
| OpenGL | system driver | system | studio drawing | no |
| ONNX Runtime | 1.32.0 (official release archive, SHA-256 pinned in CMake) | MIT | optional AI Rebuild, loaded at run time from `AI_PACK` by absolute path | yes (`AI_PACK`) |
| Visual C++ runtime DLLs (msvcp140, vcruntime140, ...) | MSVC toolset | Microsoft redistributable | needed by ONNX Runtime only | yes (`AI_PACK`) |
| xlance-msr ONNX models | exported from chenxie95/xlance-msr-ckpt | MIT weights; trained on MoisesDB (non-commercial) | optional AI Rebuild | no (user adds them) |
| Inno Setup | 6.x | Inno Setup licence | builds the Windows installer | uninstaller stub only |

The core library (`cw_core`), the command-line tool and `counterwave_tests` use no third-party code.
The studio libraries are downloaded once by CMake `FetchContent` at configure time from the pinned tags above; their
licence texts are copied into `LICENSES/` and shipped (see `THIRD_PARTY_NOTICES.md`).
Nothing is downloaded or contacted when the programs run: the source contains no network code (no sockets, HTTP or
WinHTTP/WinINet calls; checked in phase X). Build with `-DCW_BUILD_STUDIO=OFF` to skip the studio libraries.
The optional reference check uses Python 3, NumPy and SciPy at test time only. They are not shipped.
