# Phase X: robustness, security and stability

Shipped with phases V, W and Y (1.0.0). Spec Sections 24 (I/O safety), 33 (security / privacy), 34 (performance).

## Malformed files (security)

`tests/integration/test_robustness.cpp`:

| Test | What it does | Result |
|---|---|---|
| `robustness_malformed_wav_headers_are_rejected` | every truncation of a valid file (0 .. n-1 bytes); hostile fmt / data / RIFF chunk lengths (0, 1, 15-17, 0x7FFFFFFF, 0xFFFFFFF0, 0xFFFFFFFF); channels 0, sample rate 0, block align 0 (division by zero), 12-bit, missing data chunk, empty and all-zero files | every file is rejected with a message, or read with exactly the bytes present (frames x block align <= file size, all samples finite) |
| `robustness_random_wav_mutations_never_crash` | 30,000 mutated files from 5 valid seeds (16/24/32-bit integer, 32/64-bit float; 1-3 channels): bit flips, random bytes, random 32-bit fields, truncation, junk chunks with random lengths | no crash, no inconsistent parse; both outcomes exercised (> 100 parsed, > 100 rejected) |
| `robustness_edge_case_audio_through_every_path` | empty file, 1 sample, 100 samples, 0.3 s, mono 44.1 kHz, 2 s silence, full-scale DC, full-scale square wave, 8 channels; each through the song analyzer, Deep Clean and HEM Continuum (analyze, approve all, execute) | output has the input's shape and only finite samples, or the path returns a clean error |

All three pass in the normal build (36 s) and under **AddressSanitizer + UndefinedBehaviorSanitizer** (run here and
in CI on every push): no out-of-bounds reads, overflows or undefined behaviour. The WAV reader needed no change: its
chunk walk already bounds every read by the file size and rejects a zero block align.

## Offline guarantee (privacy)

* Source audit: no socket, HTTP, WinHTTP, WinINet, `getaddrinfo` or download calls anywhere in `core/`, `engines/`
  or `apps/`. The only URLs are the pinned third-party archives that CMake fetches **at build time**.
* The programs never contact anything at run time; songs, results and listening answers stay on the computer.

## DLL loading (security)

[MODIFIED FILES] `engines/neural/OrtModel.cpp`
[WHAT CHANGED & WHY] ONNX Runtime is now always loaded by **absolute** path (`std::filesystem::absolute`). A relative
path would let Windows / `dlopen` search other folders, so a planted DLL could be loaded instead (DLL planting).
Behaviour is otherwise unchanged; AI tests pass (46 cases).

## Stability

* Long jobs (analyze, restore, renders, spectrum) run on worker threads; the window stays responsive and shows
  progress. Audio callbacks allocate nothing; listening-test source switches are read once per block.
* The studio refuses to start a second analyze / restore job while one runs ("busy: wait for the current job").
* Resource use is measured (status bar CPU / RAM) and, for the benchmark, peak heap per run (phase V report).

## Not done

* No coverage-guided fuzzer (libFuzzer / AFL) run over MP3 / FLAC decoding; those decoders are miniaudio's
  (widely fuzzed upstream) and only the WAV reader is ours.
* No code signing (SmartScreen will warn on first run).
* No crash reporter (it would conflict with the offline rule); a crash leaves no log.
