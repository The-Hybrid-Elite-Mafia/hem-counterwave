# Software bill of materials (core 0.1.0)

| Component | Version | License | Use |
|---|---|---|---|
| HEM CounterWave first-party code | 0.1.0 | Proprietary (Hybrid Elite Mafia) | everything in this repo |
| C++ standard library | toolchain | toolchain | runtime |

No third-party libraries are compiled in. The test harness is first-party.
The optional reference check uses Python 3, NumPy 2.5.3 and SciPy 1.18.1 at test time only. They are not shipped.
