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
| Janssen iterative AR interpolation (`engines/declick/GapCandidates.cpp`, competitor) | Janssen, Veldhuis & Vries 1986 (above), iterative form | Cited from memory. Our version fits Burg instead of the paper's autocorrelation method (measured better, see `reports/phase_N_competition_lab.md`). Checked against an independent NumPy loop. |
| Sparse DCT gap reconstruction (competitor) | Y.C. Pati, R. Rezaiifar, P.S. Krishnaprasad, "Orthogonal matching pursuit," Asilomar 1993; A. Adler et al., "Audio inpainting," IEEE TASLP 2012 | Cited from memory, not re-read. Single-frame form only. Checked against an explicit-matrix NumPy OMP. |
| Hampel outlier detector (competitor) | F.R. Hampel, JASA 1974; R.K. Pearson, IEEE TCST 2002 (Hampel filter) | Cited from memory. Checked against a NumPy sliding-median version. |
| Cubic Hermite interpolation, second-derivative MAD detector (competitors) | Standard numerical methods | Exactness tested on quadratics / isolated spikes. |
| Per-gap holdout referee (`GapArbiter.cpp`) | **Our own design** (holdout validation applied per gap) | Not from a paper. Measured in the competition lab. |

Not yet researched or implemented: Oudre impulsive-noise work, A-SPADE/S-SPADE, social sparsity, multi-frame audio inpainting, CQT-Diff, Schrödinger-bridge restoration, ITU/EBU loudness standards.
