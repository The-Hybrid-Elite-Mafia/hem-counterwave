# Scratch test programs

Hand tools, not part of the build or the gates. They make their own sounds. Build from the repo root.

Since 2026-12-23 the engine no longer uses `SteadyHum` for this (see `engines/hum/MainsHum.h` and
`reports/hum_null_mains_2026-12-23.md`). `same_phase_bass` and `hum_random` below still call `findSteadyHum` directly, so
they show the old method's faults, not the engine's. The engine's own cases are in `tests/integration/test_mains_hum.cpp`.

`g++ -std=c++23 -O2 -I. tests/scratch/<name>.cpp engines/hum/SteadyHum.cpp -o <name> -lpthread` for the first two.

- `same_phase_bass`: grid bass with no hum. **Hum Null fails this today**: 60 Hz notes with short gaps are taken as hum.
- `hum_random N mix.f32 [same]`: random basses and hums in a full mix. The mix comes from `counterwave_qa_harness --gates 7 --dump <dir>` (`10_..._full-mix_clean.f32`). Random phases: no bass eaten. With `same` (every note on the same phase): sustained notes with gaps of 0.02 to 0.2 s are eaten, 30 of 30.
- `room_random`: random wide parts and rooms, prints how sure Space Reclaim is. Includes `KeepGate.cpp`, so link the other `tests/qa_harness` objects except `KeepGate` and the main file, plus the core libraries.
- `room_evidence song.wav...` and `room_time song.wav`: the same score, and the run time, on a WAV. Link `cw_core`.
