#!/usr/bin/env python3
"""Independent numerical verification of the HEM CounterWave C++ core.

Runs cw_refdump, then recomputes every quantity with NumPy / SciPy using separately
written code (no shared implementation with the C++), and compares.

Usage: verify_reference.py <path-to-cw_refdump> <work-dir>
Exit code 0 only if every check passes.
"""
import json
import subprocess
import sys
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.linalg import solve_toeplitz

FAILURES = []
RESULTS = {}


def check(name, ok, detail):
    RESULTS[name] = {"pass": bool(ok), "detail": detail}
    print(("PASS " if ok else "FAIL ") + name + ": " + detail)
    if not ok:
        FAILURES.append(name)


def load(d, name):
    return np.fromfile(d / name, dtype="<f8")


def burg_reference(segments, p):
    """Burg's method written from the textbook recursion, vectorised with NumPy.
    Works on a list of independent segments (errors summed over segments)."""
    f = [np.array(s, dtype=float) for s in segments if len(s) > p]
    b = [s.copy() for s in f]
    a = np.array([1.0])
    for m in range(1, p + 1):
        num = sum(np.dot(fs[m:], bs[m - 1:-1]) for fs, bs in zip(f, b))
        den = sum(np.dot(fs[m:], fs[m:]) + np.dot(bs[m - 1:-1], bs[m - 1:-1]) for fs, bs in zip(f, b))
        k = -2.0 * num / den
        a = np.concatenate([a, [0.0]])
        a = a + k * a[::-1]
        for i in range(len(f)):
            fo, bo = f[i].copy(), b[i].copy()
            f[i][m:] = fo[m:] + k * bo[m - 1:-1]
            b[i][m:] = bo[m - 1:-1] + k * fo[m:]
    return a


def lsar_reference(x, a, start, length):
    """LSAR via an explicit prediction-error matrix and least squares (numpy.linalg.lstsq):
    minimise sum_n (sum_k a_k x[n-k])^2 over the missing samples, using every row n whose
    support lies inside the signal and touches the gap."""
    p = len(a) - 1
    N = len(x)
    miss = list(range(start, start + length))
    rows = [n for n in range(max(p, start), min(N - 1, start + length - 1 + p) + 1)]
    A = np.zeros((len(rows), length))
    rhs = np.zeros(len(rows))
    for r, n in enumerate(rows):
        for k in range(p + 1):
            idx = n - k
            if start <= idx < start + length:
                A[r, idx - start] += a[k]
            else:
                rhs[r] -= a[k] * x[idx]
    sol, *_ = np.linalg.lstsq(A, rhs, rcond=None)
    return sol


def main():
    exe, work = sys.argv[1], Path(sys.argv[2])
    work.mkdir(parents=True, exist_ok=True)
    subprocess.run([exe, str(work)], check=True)
    x = load(work, "input.f64")
    p = 24

    # 1) autocorrelation
    r_ref = np.array([np.dot(x[k:], x[:len(x) - k]) for k in range(p + 1)])
    r_cpp = load(work, "autocorr.f64")
    err = np.max(np.abs(r_ref - r_cpp)) / r_ref[0]
    check("autocorrelation", err < 1e-12, f"max rel err {err:.2e}")

    # 2) Levinson-Durbin vs SciPy Toeplitz solver
    a_ref = np.concatenate([[1.0], solve_toeplitz(r_ref[:p], -r_ref[1:p + 1])])
    a_cpp = load(work, "levinson_a.f64")
    err = np.max(np.abs(a_ref - a_cpp))
    check("levinson_vs_scipy_solve_toeplitz", err < 1e-8, f"max abs err {err:.2e}")

    # 3) Burg (single and two-segment)
    a_b = burg_reference([x], p)
    err = np.max(np.abs(a_b - load(work, "burg_a.f64")))
    check("burg_single_segment", err < 1e-9, f"max abs err {err:.2e}")
    a_b2 = burg_reference([x[:3000], x[3400:]], p)
    err = np.max(np.abs(a_b2 - load(work, "burg2_a.f64")))
    check("burg_two_segments", err < 1e-9, f"max abs err {err:.2e}")

    # 4) prediction errors (numpy convolution)
    a_cpp_b = load(work, "burg_a.f64")
    ef_ref = np.convolve(x, a_cpp_b)[:len(x)]
    ef_ref[:p] = 0.0
    eb_ref = np.zeros_like(x)
    eb_ref[:len(x) - p] = np.correlate(x, a_cpp_b, mode="valid")
    err_f = np.max(np.abs(ef_ref - load(work, "fwd_err.f64")))
    err_b = np.max(np.abs(eb_ref - load(work, "bwd_err.f64")))
    check("forward_prediction_error", err_f < 1e-12, f"max abs err {err_f:.2e}")
    check("backward_prediction_error", err_b < 1e-12, f"max abs err {err_b:.2e}")

    # 5) LSAR vs explicit least squares, using models re-estimated independently by burg_reference
    gaps = load(work, "lsar_gaps.f64").reshape(-1, 2).astype(int)
    est = load(work, "lsar_est.f64")
    models = load(work, "lsar_models.f64").reshape(-1, 21)
    off = 0
    for gi, (start, length) in enumerate(gaps):
        ctx = 400
        c0, c1 = max(0, start - ctx), min(len(x), start + length + ctx)
        segs = [s for s in (x[c0:start], x[start + length:c1]) if len(s) > 0]
        a_py = burg_reference(segs, 20)
        model_err = np.max(np.abs(a_py - models[gi]))
        ref = lsar_reference(x, a_py, start, length)
        e = np.max(np.abs(ref - est[off:off + length]))
        scale = max(1e-12, np.max(np.abs(ref)))
        check(f"lsar_gap_{start}_{length}", e / scale < 1e-6 and model_err < 1e-9,
              f"max abs err {e:.2e} (rel {e / scale:.2e}), model err {model_err:.2e}")
        off += length

    # 6) FFT power spectrum vs numpy.fft.rfft
    n = 2048
    w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)
    ps_ref = np.abs(np.fft.rfft(x[:n] * w)) ** 2
    ps_cpp = load(work, "power_spectrum.f64")
    err = np.max(np.abs(ps_ref - ps_cpp)) / np.max(ps_ref)
    check("power_spectrum_vs_numpy_rfft", err < 1e-12, f"max rel err {err:.2e}")

    # 7) WAV files read by SciPy
    sig = np.stack([x[:4096], -0.5 * x[:4096]], axis=1)
    for name, scale, dtype in (("pcm16", 32768.0, np.int16), ("pcm24", 8388608.0, np.int32)):
        rate, data = wavfile.read(work / f"wav_{name}.wav")
        expect = np.clip(np.rint(sig * scale), -scale, scale - 1)
        got = data.astype(np.float64)
        if name == "pcm24":
            got = got / 256.0  # SciPy left-justifies 24-bit samples into int32
        ok = rate == 48000 and data.shape == sig.shape and np.array_equal(got, expect)
        check(f"wav_{name}_scipy_read", ok, f"rate {rate}, shape {data.shape}")
    rate, data = wavfile.read(work / "wav_float32.wav")
    ok = rate == 48000 and data.dtype == np.float32 and np.array_equal(data, sig.astype(np.float32))
    check("wav_float32_scipy_read", ok, f"rate {rate}, dtype {data.dtype}")

    (work / "python_reference_results.json").write_text(json.dumps(
        {"numpy": np.__version__, "results": RESULTS}, indent=2))
    print(f"\n{len(RESULTS) - len(FAILURES)}/{len(RESULTS)} independent reference checks passed")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
