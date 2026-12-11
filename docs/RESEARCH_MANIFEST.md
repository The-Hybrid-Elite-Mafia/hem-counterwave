# Research manifest

Only sources that the shipped code actually relies on are listed. "Title confirmed" means the
publication was located online on 2026-12-11. It does **not** mean the full paper was re-read against the code.
The implementations were written from the standard equations and checked numerically (see `reference_python/`).

| Method in code | Source | Status |
|---|---|---|
| LSAR gap interpolation (`engines/declick/ArInterpolators.cpp`) | A.J.E.M. Janssen, R.N.J. Veldhuis, L.B. Vries, "Adaptive interpolation of discrete-time signals that can be modeled as autoregressive processes," IEEE Trans. ASSP, 1986 | Title confirmed (research.utwente.nl). Closed form checked against an explicit least-squares solve in NumPy. |
| AR-residual click detection (`ClickDetector.cpp`) | S.V. Vaseghi, P.J.W. Rayner, "Detection and suppression of impulsive noise in speech communication systems," IEE Proceedings, 1990; S.J. Godsill, P.J.W. Rayner, *Digital Audio Restoration*, Springer, 1998 | Vaseghi & Rayner title confirmed. Book cited from memory, chapter numbers not re-checked. The two-sided local-scale normalisation and the multi-pass outlier exclusion are **our own engineering choices**, tuned on the lab, not taken from a paper. |
| Burg AR estimation | J.P. Burg, PhD thesis, Stanford, 1975 | Cited from memory. Implementation checked against an independent NumPy implementation. |
| Levinson–Durbin | Levinson 1947; Durbin 1960 | Standard. Checked against `scipy.linalg.solve_toeplitz`. |
| Forward/backward AR extrapolation (competitor only) | Related to Etter's left/right-sided AR restoration | **Licensing caution:** a US patent exists, "Signal restoration using left-sided and right-sided autoregressive parameters" (US 5,673,210). Our version is a simple crossfade baseline and is **not** the default engine. Patent status needs a proper check before any commercial release. |

Not yet researched or implemented: Oudre impulsive-noise work, A-SPADE/S-SPADE, social sparsity, audio inpainting (Adler et al.), CQT-Diff, Schrödinger-bridge restoration, ITU/EBU loudness standards.
