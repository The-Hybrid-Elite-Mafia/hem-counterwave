#!/usr/bin/env python3
"""Independent numerical verification of the HEM CounterWave C++ core.

Runs cw_refdump, then recomputes every quantity with NumPy / SciPy using separately
written code (no shared implementation with the C++), and compares.

Usage: verify_reference.py <path-to-cw_refdump> <work-dir>
       verify_reference.py --qa-dump <counterwave_qa_harness crosscheck dir>
The --qa-dump mode recomputes, in float64 NumPy/SciPy, every metric the QA harness wrote into manifest.json for its
dumped signals (planar float32 .f32 files) and compares.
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


def hermite_reference(x, start, length):
    """Cubic Hermite through x[start-1] and x[start+length] with second-order one-sided end slopes,
    evaluated with numpy.polynomial on the absolute sample axis."""
    i0, i1 = start - 1, start + length
    m0 = (3 * x[i0] - 4 * x[i0 - 1] + x[i0 - 2]) / 2
    m1 = (-3 * x[i1] + 4 * x[i1 + 1] - x[i1 + 2]) / 2
    # Solve for the cubic c0 + c1 t + c2 t^2 + c3 t^3 matching values and slopes at t = i0 and t = i1.
    M = np.array([[1, i0, i0**2, i0**3], [1, i1, i1**2, i1**3], [0, 1, 2 * i0, 3 * i0**2], [0, 1, 2 * i1, 3 * i1**2]], dtype=float)
    c = np.linalg.solve(M, np.array([x[i0], x[i1], m0, m1]))
    t = np.arange(start, start + length, dtype=float)
    return np.polynomial.polynomial.polyval(t, c)


def janssen_reference(x, start, length, order, ctx, iterations=8):
    """Iterative AR interpolation: Burg on the whole frame including the current estimate, then
    explicit least squares over every prediction-error row of the frame; repeated."""
    ctx = max(ctx, 4 * order)
    f0, f1 = max(0, start - ctx), min(len(x), start + length + ctx)
    y = np.array(x[f0:f1], dtype=float)
    gs, F = start - f0, f1 - f0
    y[gs:gs + length] = 0.0
    p = min(order, (F - length) // 4)
    for _ in range(iterations):
        a = burg_reference([y], p)
        A = np.zeros((F - p, length))
        rhs = np.zeros(F - p)
        for r, n in enumerate(range(p, F)):
            for k in range(p + 1):
                idx = n - k
                if gs <= idx < gs + length:
                    A[r, idx - gs] += a[k]
                else:
                    rhs[r] -= a[k] * y[idx]
        y[gs:gs + length] = np.linalg.lstsq(A, rhs, rcond=None)[0]
    return y[gs:gs + length]


def omp_reference(x, start, length):
    """Orthogonal matching pursuit with an explicit twice-overcomplete DCT matrix."""
    F = 128
    while F < 8 * length and F < 1024:
        F *= 2
    centre = start + length // 2
    f0 = max(0, centre - F // 2)
    f0 = min(f0, len(x) - F)
    n = np.arange(F)[:, None]
    k = np.arange(2 * F)[None, :]
    D = np.cos(np.pi * (2 * n + 1) * k / (4 * F))
    known = np.array([i for i in range(F) if not (start <= f0 + i < start + length)])
    Dk = D[known]
    norms = np.linalg.norm(Dk, axis=0)
    target = x[f0 + known]
    resid = target.copy()
    kmax = min(len(known) // 4, 96)
    stop = 1e-3 * np.dot(target, target)
    sel, coef = [], np.zeros(0)
    while len(sel) < kmax and np.dot(resid, resid) > stop:
        c = np.abs(Dk.T @ resid) / norms
        c[sel] = -1.0
        sel.append(int(np.argmax(c)))
        coef = np.linalg.lstsq(Dk[:, sel], target, rcond=None)[0]
        resid = target - Dk[:, sel] @ coef
    gap_rows = np.arange(start - f0, start - f0 + length)
    return D[np.ix_(gap_rows, sel)] @ coef


def hampel_events_reference(y, K=8.0, half=16, pad=2, merge=8, max_click=96, min_peak=0.001):
    """Hampel score on the first difference with a sliding median window, grouped into padded events."""
    N = len(y)
    d = np.zeros(N)
    d[1:] = np.diff(y)
    floor = max(1e-12, 0.05 * 1.4826 * np.median(np.abs(d[1:])))
    score = np.zeros(N)
    for i in range(1, N):
        w = d[max(1, i - half):min(N, i + half + 1)]
        med = np.median(w) if len(w) % 2 == 1 else np.sort(w)[len(w) // 2]
        dev = np.abs(w - med)
        mad = np.median(dev) if len(dev) % 2 == 1 else np.sort(dev)[len(dev) // 2]
        score[i] = abs(d[i] - med) / max(floor, 1.4826 * mad)
    events = []
    n = 0
    while n < N:
        if score[n] <= K:
            n += 1
            continue
        s, last = n, n
        n += 1
        while n < N and n <= last + merge + 1:
            if score[n] > K:
                last = n
            n += 1
        ps, pe = max(0, s - pad), min(N - 1, last + pad)
        if np.max(np.abs(y[ps:pe + 1])) < min_peak:
            continue
        if events and events[-1][0] + events[-1][1] + merge >= ps:
            st = events[-1][0]
            events[-1] = (st, max(events[-1][0] + events[-1][1], pe + 1) - st)
        else:
            events.append((ps, pe - ps + 1))
    return events


def conflicts_reference(x, residuals, n=2048, thr_db=-60.0):
    """Independent tile-overlap count: Hann frames fully inside the signal (last one aligned to the end),
    numpy.fft.rfft, tiles where a stage acted, and the direction of two stages' changes there."""
    N = len(x)
    hop = n // 2
    starts = list(range(0, N - n + 1, hop))
    if starts[-1] != N - n:
        starts.append(N - n)
    w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)
    S = len(residuals)
    thr = 10 ** (thr_db / 10)
    acted_b = np.zeros((S, S)); undo = np.zeros((S, S)); rep = np.zeros((S, S))
    e_undo = np.zeros((S, S)); e_rep = np.zeros((S, S))
    in_e = 0.0
    for st in starts:
        X = np.fft.rfft(x[st:st + n] * w)
        fe = np.sum(np.abs(X) ** 2)
        in_e += fe
        R = [np.fft.rfft(r[st:st + n] * w) for r in residuals]
        xe = np.maximum(np.abs(X) ** 2, 1e-8 * fe / len(X) + 1e-30)
        for b in range(1, S):
            eb = np.abs(R[b]) ** 2
            ab = eb > thr * xe
            for a in range(b):
                ea = np.abs(R[a]) ** 2
                acted_b[a, b] += np.sum(ab)
                both = ab & (ea > thr * xe)
                cosv = np.real(R[a] * np.conj(R[b]))[both] / np.sqrt(ea[both] * eb[both])
                undo[a, b] += np.sum(cosv < -0.5); e_undo[a, b] += np.sum(eb[both][cosv < -0.5])
                rep[a, b] += np.sum(cosv > 0.5); e_rep[a, b] += np.sum(eb[both][cosv > 0.5])
    out = []
    for a in range(S):
        for b in range(a + 1, S):
            if acted_b[a, b] <= 0:
                continue
            for kind, cnt, en in ((0, undo[a, b], e_undo[a, b]), (1, rep[a, b], e_rep[a, b])):
                frac = cnt / acted_b[a, b]
                edb = 10 * np.log10(en / in_e) if en > 0 else -400.0
                if frac >= 0.01 and edb >= -70.0:
                    out.append((a + 1, b + 1, kind, frac))
    return out


def yin_reference(x, fs, min_hz=60.0, max_hz=1000.0, threshold=0.15):
    """YIN (de Cheveigne & Kawahara 2002) with direct sums: difference function, cumulative mean
    normalisation, first dip below the threshold followed down to its minimum, parabolic refinement."""
    n = len(x)
    W = n // 2
    tau_max = min(int(np.floor(fs / min_hz)), W)
    tau_min = max(2, int(np.floor(fs / max_hz)))
    d = np.zeros(tau_max + 2)
    d[0] = 1.0
    running = 0.0
    for tau in range(1, tau_max + 2):
        if tau + W > n:
            break
        diff = np.sum((x[:W] - x[tau:tau + W]) ** 2)
        running += diff
        d[tau] = diff * tau / running if running > 0 else 1.0
    last = min(tau_max, n - W)
    tau = 0
    t = tau_min
    while t <= last:
        if d[t] < threshold:
            while t + 1 <= last and d[t + 1] < d[t]:
                t += 1
            tau = t
            break
        t += 1
    if tau == 0:
        tau = tau_min + int(np.argmin(d[tau_min:last + 1]))
    shift = 0.0
    if 1 <= tau and tau + 1 <= last:
        den = d[tau - 1] - 2 * d[tau] + d[tau + 1]
        if abs(den) > 1e-12:
            s = 0.5 * (d[tau - 1] - d[tau + 1]) / den
            if abs(s) < 1:
                shift = s
    return fs / (tau + shift), d[tau]


def third_octave_bands(fs):
    bands = []
    k = 0
    while True:
        c = 25.0 * 2.0 ** (k / 3.0)
        hi = c * 2.0 ** (1.0 / 6.0)
        if hi > fs / 2:
            break
        bands.append((c * 2.0 ** (-1.0 / 6.0), c, hi))
        k += 1
    return bands


def frames_of(x, n, hop):
    N = len(x)
    T = (N - 1 + hop - 1) // hop + 1
    pad = np.concatenate([np.zeros(n // 2), x, np.zeros(n + hop * 2)])
    return np.array([pad[f * hop: f * hop + n] for f in range(T)])  # frame f centred on sample f*hop


def dna_features_reference(L, R, fs, n, hop):
    w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)
    XL = np.fft.rfft(frames_of(L, n, hop) * w, axis=1)
    XR = np.fft.rfft(frames_of(R, n, hop) * w, axis=1)
    M = 0.5 * (XL + XR)
    P = np.abs(M) ** 2
    f = np.arange(n // 2 + 1) * fs / n
    bands = third_octave_bands(fs)
    bandE = np.zeros((P.shape[0], len(bands)))
    for b, (lo, c, hi) in enumerate(bands):
        sel = (f >= lo) & (f < hi) & (np.arange(len(f)) > 0)
        bandE[:, b] = P[:, sel].sum(axis=1)
    groups = np.where(f < 250, 0, np.where(f < 2000, 1, np.where(f < 8000, 2, 3)))
    st = np.zeros((P.shape[0], 12))
    for g in range(4):
        sel = (groups == g) & (np.arange(len(f)) > 0)
        st[:, 3 * g] = (np.abs(XL[:, sel]) ** 2).sum(axis=1)
        st[:, 3 * g + 1] = (np.abs(XR[:, sel]) ** 2).sum(axis=1)
        st[:, 3 * g + 2] = (XL[:, sel] * np.conj(XR[:, sel])).real.sum(axis=1)
    mag = np.abs(M)
    prev = np.vstack([np.zeros((1, mag.shape[1])), mag[:-1]])
    rise = np.maximum(0.0, mag - prev)
    cls = np.where(f < 200, 0, np.where(f < 4000, 1, 2))
    flux = np.zeros((P.shape[0], 3))
    for c in range(3):
        sel = (cls == c) & (np.arange(len(f)) > 0)
        flux[:, c] = rise[:, sel].sum(axis=1)
    chroma = np.zeros((P.shape[0], 12))
    for k in range(len(f)):
        if 55.0 <= f[k] <= 5000.0:
            pc = int(np.round(12 * np.log2(f[k] / 440.0)))
            chroma[:, pc % 12] += mag[:, k]
    return bandE, st, flux, chroma


def protection_reference(x, cand, mask, fs, n, hop):
    """y = x + WOLA[(1 - p) * STFT(cand - x)] with periodic Hann analysis and synthesis windows."""
    w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)
    N = len(x)
    d = cand - x
    T = mask.shape[0]
    f = np.arange(n // 2 + 1) * fs / n
    bands = third_octave_bands(fs)
    bidx = np.zeros(len(f), dtype=int)
    for k, fk in enumerate(f):
        if fk < bands[0][0]:
            bidx[k] = 0
            continue
        bidx[k] = len(bands) - 1
        for b, (lo, c, hi) in enumerate(bands):
            if fk < hi:
                bidx[k] = b
                break
    acc = np.zeros(N + n * 2)
    nrm = np.zeros(N + n * 2)
    pad = np.concatenate([np.zeros(n // 2), d, np.zeros(n + hop * 2)])
    for fr in range(T):
        seg = pad[fr * hop: fr * hop + n] * w
        S = np.fft.rfft(seg) * (1.0 - mask[fr, bidx])
        out = np.fft.irfft(S, n)
        acc[fr * hop: fr * hop + n] += out * w
        nrm[fr * hop: fr * hop + n] += w * w
    acc = acc[n // 2: n // 2 + N]
    nrm = nrm[n // 2: n // 2 + N]
    return x + acc / nrm


def trajectory_reference(events, n, margin, ramp, strength):
    """Continuum weight curve: 1 on [start - margin, end + margin), raised-cosine ramps of 'ramp' samples outside,
    maximum over events (overlaps never add up), times strength."""
    i = np.arange(n, dtype=np.float64)
    w = np.zeros(n)
    for s, e in events:
        a, b = s - margin, e + margin
        v = np.zeros(n)
        v[(i >= a) & (i < b)] = 1.0
        up = (i >= a - ramp) & (i < a)
        v[up] = 0.5 - 0.5 * np.cos(np.pi * (i[up] - (a - ramp)) / ramp)
        dn = (i >= b) & (i < b + ramp)
        v[dn] = 0.5 - 0.5 * np.cos(np.pi * ((b + ramp) - i[dn]) / ramp)
        w = np.maximum(w, v)
    return w * min(max(strength, 0.0), 1.0)


def kweight_reference(fs):
    """BS.1770-4 K-weighting through the bilinear transform with pre-warping (independent re-implementation)."""
    G, Q, fc = 3.999843853973347, 0.7071752369554196, 1681.974450955533
    K = np.tan(np.pi * fc / fs)
    Vh = 10.0 ** (G / 20.0)
    Vb = Vh ** 0.4996667741545416
    a0 = 1.0 + K / Q + K * K
    shelf_b = np.array([(Vh + Vb * K / Q + K * K), 2.0 * (K * K - Vh), (Vh - Vb * K / Q + K * K)]) / a0
    shelf_a = np.array([1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0])
    Q, fc = 0.5003270373238773, 38.13547087602444
    K = np.tan(np.pi * fc / fs)
    a0 = 1.0 + K / Q + K * K
    hp_b = np.array([1.0, -2.0, 1.0])
    hp_a = np.array([1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0])
    return shelf_b, shelf_a, hp_b, hp_a


def loudness_reference(chans, fs):
    """Integrated loudness (BS.1770-4) and loudness range (EBU Tech 3342) from 100 ms mean-square bins."""
    from scipy.signal import lfilter
    sb, sa, hb, ha = kweight_reference(fs)
    L = int(round(0.1 * fs))
    nb = len(chans[0]) // L
    bins = np.zeros(nb)
    for x in chans:
        y = lfilter(hb, ha, lfilter(sb, sa, x))
        bins += (y[: nb * L] ** 2).reshape(nb, L).mean(axis=1)
    lk = lambda z: np.where(z > 0, -0.691 + 10 * np.log10(np.maximum(z, 1e-300)), -400.0)
    blocks = np.array([bins[i:i + 4].mean() for i in range(nb - 3)])
    g1 = blocks[lk(blocks) > -70]
    rel = lk(g1.mean()) - 10
    g2 = blocks[(lk(blocks) > -70) & (lk(blocks) > rel)]
    integ = float(lk(g2.mean()))
    st = np.array([bins[i:i + 30].mean() for i in range(nb - 29)])
    s1 = st[lk(st) > -70]
    rel = lk(s1.mean()) - 20
    l = np.sort(lk(st[(lk(st) > -70) & (lk(st) > rel)]))
    pct = lambda p: np.interp(p * (len(l) - 1), np.arange(len(l)), l)
    return integ, float(pct(0.95) - pct(0.10))


def phase_and_bands_reference(xs, ys, fs, n=2048):
    hop = n // 2
    N = len(xs[0])
    T = N // hop + 1
    w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)
    pad = n
    num = den = 0.0
    K = n // 2 + 1
    hz = np.arange(K) * fs / n
    centres = []
    k = 0
    while True:
        c = 25.0 * 2 ** (k / 3)
        if c * 2 ** (1 / 6) > min(20000.0, fs / 2):
            break
        centres.append(c)
        k += 1
    centres = np.array(centres)
    lo, hi = centres * 2 ** (-1 / 6), centres * 2 ** (1 / 6)
    band_of = np.full(K, -1)
    for b in range(len(centres)):
        band_of[(hz >= lo[b]) & (hz < hi[b]) & (band_of < 0)] = b
    ex = np.zeros(len(centres))
    ey = np.zeros(len(centres))
    for x, y in zip(xs, ys):
        xp = np.concatenate([np.zeros(pad), x, np.zeros(pad)])
        yp = np.concatenate([np.zeros(pad), y, np.zeros(pad)])
        for t in range(T):
            s0 = t * hop - n // 2 + pad
            X = np.fft.rfft(xp[s0:s0 + n] * w)
            Y = np.fft.rfft(yp[s0:s0 + n] * w)
            Px, Py = np.abs(X) ** 2, np.abs(Y) ** 2
            m = (Px > 1e-6 * Px.max()) & (Py > 0)
            ww = np.minimum(Px, Py)[m]
            d = np.angle(Y[m] * np.conj(X[m]))
            num += np.sum(ww * d * d)
            den += np.sum(ww)
            sel = band_of >= 0
            np.add.at(ex, band_of[sel], Px[sel])
            np.add.at(ey, band_of[sel], Py[sel])
    phase = np.degrees(np.sqrt(num / den))
    judged = (centres >= 40) & (centres <= 16500) & (ex >= 1e-5 * ex.max())
    db = np.full(len(centres), np.nan)
    db[judged] = 10 * np.log10(ey[judged] / ex[judged])
    return phase, centres, db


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

    # 8) Phase N contenders
    pn = load(work, "pn_gaps.f64").reshape(-1, 2).astype(int)
    off = 0
    for start, length in pn:
        for name, fname, ref in (("hermite", "pn_hermite.f64", hermite_reference(x, start, length)),
                                 ("janssen", "pn_janssen.f64", janssen_reference(x, start, length, 16, 300)),
                                 ("sparse_dct_omp", "pn_sparse.f64", omp_reference(x, start, length))):
            got = load(work, fname)[off:off + length]
            e = np.max(np.abs(ref - got))
            scale = max(1e-12, np.max(np.abs(ref)))
            check(f"{name}_gap_{start}_{length}", e / scale < 1e-6, f"max abs err {e:.2e} (rel {e / scale:.2e})")
        off += length
    ev_ref = hampel_events_reference(load(work, "pn_spiky.f64"))
    ev_cpp = [tuple(int(v) for v in pair) for pair in load(work, "pn_hampel_events.f64").reshape(-1, 2)]
    check("hampel_events", ev_ref == ev_cpp, f"python {ev_ref} vs C++ {ev_cpp}")

    # 9) Phase O CounterWave Core: residual arithmetic, rollback and conflict counts
    cx, cy = load(work, "cw_x.f64"), load(work, "cw_y.f64")
    res = load(work, "cw_residuals.f64").reshape(-1, len(cx))
    err = np.max(np.abs(cx + res.sum(axis=0) - cy))
    check("counterwave_residual_sum", err <= 1e-12 * max(1.0, np.max(np.abs(cx))), f"max |x + sum r - y| = {err:.2e} over {res.shape[0]} stages")
    rb = load(work, "cw_rollback_B.f64")
    err = np.max(np.abs(rb - (cx + res[0] + res[1] + res[2])))
    check("counterwave_rollback_class_B", err <= 1e-12, f"max abs err {err:.2e}")
    ref = conflicts_reference(cx, list(res))
    got = [tuple(v) for v in load(work, "cw_conflicts.f64").reshape(-1, 4)]
    same = len(ref) == len(got) and all(int(r[0]) == int(g[0]) and int(r[1]) == int(g[1]) and int(r[2]) == int(g[2]) and abs(r[3] - g[3]) < 1e-9
                                        for r, g in zip(ref, got))
    check("counterwave_conflicts", same, f"python {[(a, b, k, round(float(f), 4)) for a, b, k, f in ref]} vs C++ {[(int(a), int(b), int(k), round(float(f), 4)) for a, b, k, f in got]}")

    # 10) Phase P Musical DNA: YIN, frame features, protection gate
    yin_in = load(work, "dna_yin_in.f64")
    f0_ref, ap_ref = yin_reference(yin_in, 48000.0)
    f0_cpp, ap_cpp = load(work, "dna_yin_out.f64")
    check("dna_yin_pitch", abs(f0_ref - f0_cpp) <= 1e-6 * f0_ref and abs(ap_ref - ap_cpp) < 1e-9 and abs(f0_ref - 196.5) < 0.5,
          f"python {f0_ref:.6f} Hz (aperiodicity {ap_ref:.2e}) vs C++ {f0_cpp:.6f} Hz ({ap_cpp:.2e}); true 196.5 Hz")
    meta = load(work, "dna_meta.f64").astype(int)
    n, hop, T, NB = meta
    L, R = load(work, "dna_l.f64"), load(work, "dna_r.f64")
    bandE, st, flux, chroma = dna_features_reference(L, R, 48000.0, n, hop)
    ok = bandE.shape == (T, NB)
    def rel(a, b):
        return float(np.max(np.abs(a - b)) / max(1e-30, np.max(np.abs(a))))
    e1 = rel(bandE, load(work, "dna_bandE.f64").reshape(T, NB)) if ok else 1.0
    e2 = rel(st, load(work, "dna_stereo.f64").reshape(T, 12)) if ok else 1.0
    e3 = rel(flux, load(work, "dna_flux.f64").reshape(T, 3)) if ok else 1.0
    e4 = rel(chroma, load(work, "dna_chroma.f64").reshape(T, 12)) if ok else 1.0
    check("dna_frame_features", ok and max(e1, e2, e3, e4) < 1e-5,
          f"{T} frames x {NB} bands; max rel err band {e1:.1e}, stereo {e2:.1e}, flux {e3:.1e}, chroma {e4:.1e} (single-precision storage)")
    mask = load(work, "dna_mask.f64").reshape(T, NB)
    prot_ref = protection_reference(L, load(work, "dna_cand_l.f64"), mask, 48000.0, n, hop)
    err = np.max(np.abs(prot_ref - load(work, "dna_prot_l.f64")))
    check("dna_protection_gate", err < 1e-12, f"max abs err {err:.2e}")

    # 11) Phase Q Continuum: strength trajectory
    ev = load(work, "ct_events.f64").astype(int).reshape(-1, 2)
    traj_ref = trajectory_reference(ev, 1000, 25, 60, 0.8)
    err = np.max(np.abs(traj_ref - load(work, "ct_traj.f64")))
    check("continuum_trajectory", err < 1e-12, f"max abs err {err:.2e} over {len(ev)} events")

    # 12) Phase R correction budget
    kw = load(work, "bud_kw.f64").reshape(3, 2, 5)
    errs = []
    for i, f in enumerate((44100.0, 48000.0, 96000.0)):
        sb, sa, hb, ha = kweight_reference(f)
        errs.append(np.max(np.abs(kw[i, 0] - np.concatenate([sb, sa[1:]]))))
        errs.append(np.max(np.abs(kw[i, 1] - np.concatenate([hb, ha[1:]]))))
    pub = np.array([1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585])
    e_pub = np.max(np.abs(kw[1, 0] - pub))
    check("budget_k_weighting", max(errs) < 1e-12 and e_pub < 1e-9,
          f"44.1/48/96 kHz max err {max(errs):.1e}; 48 kHz shelf vs BS.1770-4 published {e_pub:.1e}")
    xl, xr, yl, yr = (load(work, f"bud_{n}.f64") for n in ("xl", "xr", "yl", "yr"))
    out = load(work, "bud_out.f64")
    ix, rx = loudness_reference([xl, xr], 48000.0)
    iy, ry = loudness_reference([yl, yr], 48000.0)
    e = max(abs(ix - out[0]), abs(iy - out[1]), abs(rx - out[2]), abs(ry - out[3]))
    check("budget_loudness_and_range", e < 1e-9,
          f"python {ix:.4f}/{iy:.4f} LUFS, LRA {rx:.3f}/{ry:.3f} LU vs C++ {out[0]:.4f}/{out[1]:.4f}, {out[2]:.3f}/{out[3]:.3f}; max err {e:.1e}")
    ph, hz, db = phase_and_bands_reference([xl, xr], [yl, yr], 48000.0)
    db_cpp = load(work, "bud_band_db.f64")
    same_judged = np.array_equal(np.isnan(db), np.isnan(db_cpp))
    e_db = np.nanmax(np.abs(db - db_cpp)) if same_judged else 1.0
    check("budget_phase_and_bands", abs(ph - out[4]) < 1e-6 * max(1.0, ph) and same_judged and e_db < 1e-4,
          f"phase python {ph:.6f} vs C++ {out[4]:.6f} deg; {int(np.sum(~np.isnan(db)))} bands judged, max band err {e_db:.1e} dB (single-precision band store)")

    # 13) Phase S validation metrics (independent re-implementations; true peak against SciPy's polyphase resampler)
    from scipy.signal import resample_poly
    from scipy.stats import wilcoxon, binomtest
    vx = [load(work, "val_xl.f64"), load(work, "val_xr.f64")]
    vy = [load(work, "val_yl.f64"), load(work, "val_yr.f64")]
    vo = load(work, "val_out.f64")
    X, Y = np.stack(vx), np.stack(vy)
    sdr = 10 * np.log10(np.sum(X ** 2) / np.sum((X - Y) ** 2))
    si = []
    for s_, e_ in zip(vx, vy):
        t_ = (np.dot(s_, e_) / np.dot(s_, s_)) * s_
        si.append(10 * np.log10(np.sum(t_ ** 2) / np.sum((e_ - t_) ** 2)))
    si = float(np.mean(si))
    def spec(v):
        n, hop = 2048, 512
        w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)
        T = (len(v) - n) // hop + 1
        fr = np.stack([v[t * hop:t * hop + n] * w for t in range(T)])
        return np.abs(np.fft.rfft(fr, axis=1)) ** 2
    lsd_acc, used, num, den = 0.0, 0, 0.0, 0.0
    for a_, b_ in zip(vx, vy):
        P, Q = spec(a_), spec(b_)
        gmax = P.max()
        for t in range(P.shape[0]):
            fmax = P[t].max()
            if fmax < 1e-8 * gmax or fmax <= 0:
                continue
            fl = 1e-10 * fmax
            lsd_acc += np.sqrt(np.mean((10 * np.log10(P[t] + fl) - 10 * np.log10(Q[t] + fl)) ** 2))
            used += 1
        num += np.sum((np.sqrt(P) - np.sqrt(Q)) ** 2)
        den += np.sum(P)
    lsd, sc = lsd_acc / used, np.sqrt(num / den)
    e_basic = max(abs(sdr - vo[0]), abs(si - vo[1]), abs(lsd - vo[2]) / max(1.0, lsd), abs(sc - vo[3]))
    check("validation_sdr_sisdr_lsd", e_basic < 1e-9,
          f"SDR {sdr:.4f}/{vo[0]:.4f} dB, SI-SDR {si:.4f}/{vo[1]:.4f} dB, LSD {lsd:.4f}/{vo[2]:.4f} dB, SC {sc:.5f}/{vo[3]:.5f}; max err {e_basic:.1e}")
    tp = 20 * np.log10(max(np.max(np.abs(resample_poly(ch, 4, 1))) for ch in vy))
    check("validation_true_peak", abs(tp - vo[4]) < 0.1 and vo[4] > 20 * np.log10(max(np.max(np.abs(ch)) for ch in vy)) - 1e-9,
          f"SciPy 4x polyphase {tp:.3f} dBTP vs C++ {vo[4]:.3f} dBTP (different filters: 0.1 dB allowed)")
    li, _ = loudness_reference(vy, 48000.0)
    check("validation_loudness", abs(li - vo[5]) < 1e-9, f"python {li:.5f} vs C++ {vo[5]:.5f} LUFS")
    pa, pb = load(work, "val_pa.f64"), load(work, "val_pb.f64")
    dd = pb - pa
    wp = wilcoxon(dd, zero_method="wilcox", correction=True, method="approx").pvalue
    npos, nneg = int(np.sum(dd > 0)), int(np.sum(dd < 0))
    sp = binomtest(npos, npos + nneg, 0.5).pvalue
    check("validation_wilcoxon_and_sign_test", abs(wp - vo[6]) < 1e-9 and abs(sp - vo[7]) < 1e-9 and npos == vo[8] and nneg == vo[9],
          f"Wilcoxon p SciPy {wp:.6g} vs C++ {vo[6]:.6g}; sign test p {sp:.6g} vs {vo[7]:.6g}; +{npos}/-{nneg}")

    (work / "python_reference_results.json").write_text(json.dumps(
        {"numpy": np.__version__, "results": RESULTS}, indent=2))
    print(f"\n{len(RESULTS) - len(FAILURES)}/{len(RESULTS)} independent reference checks passed")
    return 1 if FAILURES else 0


# ---------------------------------------------------------------- QA harness cross-check (--qa-dump)

def _kweight_sos(fs):
    """BS.1770-4 K-weighting at any rate: analogue prototype (high shelf + RLB high-pass), bilinear with pre-warping,
    written from the published prototype parameters (independently of the C++ code)."""
    from scipy.signal import tf2sos
    f0, gain_db, q = 1681.974450955533, 3.999843853973347, 0.7071752369554196
    k = np.tan(np.pi * f0 / fs)
    vh = 10.0 ** (gain_db / 20.0)
    vb = vh ** 0.4996667741545416
    a0 = 1.0 + k / q + k * k
    shelf_b = np.array([vh + vb * k / q + k * k, 2.0 * (k * k - vh), vh - vb * k / q + k * k]) / a0
    shelf_a = np.array([a0, 2.0 * (k * k - 1.0), 1.0 - k / q + k * k]) / a0
    f1, q1 = 38.13547087602444, 0.5003270373238773
    k1 = np.tan(np.pi * f1 / fs)
    a1 = 1.0 + k1 / q1 + k1 * k1
    hp_b = np.array([1.0, -2.0, 1.0])
    hp_a = np.array([a1, 2.0 * (k1 * k1 - 1.0), 1.0 - k1 / q1 + k1 * k1]) / a1
    return np.vstack([tf2sos(shelf_b, shelf_a), tf2sos(hp_b, hp_a)])


def _lufs(chans, fs):
    from scipy.signal import sosfilt
    sos = _kweight_sos(fs)
    y = [sosfilt(sos, c) for c in chans]
    block, hop = int(round(0.4 * fs)), int(round(0.1 * fs))
    n = len(chans[0])
    if n < block:
        return -np.inf
    starts = np.arange(0, n - block + 1, hop)
    z = np.zeros(len(starts))
    for c in y:
        cs = np.concatenate([[0.0], np.cumsum(c * c)])
        z += (cs[starts + block] - cs[starts]) / block
    loud = -0.691 + 10.0 * np.log10(np.maximum(z, 1e-300))
    g = loud > -70.0
    if not g.any():
        return -np.inf
    rel = -0.691 + 10.0 * np.log10(np.mean(z[g])) - 10.0
    g2 = g & (loud > rel)
    return -0.691 + 10.0 * np.log10(np.mean(z[g2])) if g2.any() else -np.inf


def _true_peak(chans):
    from scipy.signal import resample_poly
    return 20.0 * np.log10(max(np.max(np.abs(resample_poly(c, 4, 1))) for c in chans) + 1e-300)


def _true_peak_spec(chans):
    """The harness's published interpolator, rebuilt from its spec with NumPy/SciPy: 129-tap sinc cut at the original
    Nyquist, Kaiser window beta 8, 4x, centred (output sample 4k is input sample k)."""
    from scipy.signal import upfirdn
    m = np.arange(129) - 64
    h = np.sinc(m / 4.0) * np.kaiser(129, 8.0)
    peak = 0.0
    for c in chans:
        y = upfirdn(h, np.asarray(c, dtype=np.float64), up=4)[64:64 + 4 * len(c)]
        peak = max(peak, float(np.max(np.abs(y))))
    return 20.0 * np.log10(peak + 1e-300)


def _bark_power(chans, fs):
    edges = np.array([20, 100, 200, 300, 400, 510, 630, 770, 920, 1080, 1270, 1480, 1720, 2000, 2320, 2700, 3150, 3700,
                      4400, 5300, 6400, 7700, 9500, 12000, 15500], dtype=float)
    n = 1 << int(np.ceil(np.log2(0.085 * fs)))
    hop = n // 2
    w = 0.5 - 0.5 * np.cos(2.0 * np.pi * np.arange(n) / n)
    psd = np.zeros(n // 2 + 1)
    N = len(chans[0])
    for c in chans:
        s = 0
        while True:
            seg = np.zeros(n)
            m = max(0, min(n, N - s))
            seg[:m] = c[s:s + m]
            psd += np.abs(np.fft.rfft(seg * w)) ** 2
            if s + n >= N:
                break
            s += hop
    f = np.arange(n // 2 + 1) * fs / n
    band = np.zeros(len(edges) - 1)
    idx = np.searchsorted(edges, f, side="right") - 1
    ok = (idx >= 0) & (idx < len(band))
    np.add.at(band, idx[ok], psd[ok])
    return edges, band


def _bark_error(ref, test, fs):
    edges, a = _bark_power(ref, fs)
    _, b = _bark_power(test, fs)
    total = a.sum()
    errs = []
    for i in range(len(a)):
        if edges[i + 1] > fs / 2.0 or a[i] <= total * 1e-9:
            continue
        errs.append(abs(10.0 * np.log10(max(b[i], 1e-300) / a[i])))
    return (max(errs), float(np.mean(errs))) if errs else (0.0, 0.0)


def _thdn(chans, fs, f0):
    fund = resid = 0.0
    for c in chans:
        N = len(c)
        t = np.arange(N // 10, N - N // 10, dtype=float)
        x = c[N // 10:N - N // 10]
        A = np.column_stack([np.sin(2 * np.pi * f0 / fs * t), np.cos(2 * np.pi * f0 / fs * t), np.ones_like(t)])
        coef, *_ = np.linalg.lstsq(A, x, rcond=None)
        f = A[:, :2] @ coef[:2]
        fund += np.sum(f * f)
        resid += np.sum((x - f - coef[2]) ** 2)
    return 10.0 * np.log10(resid / fund)


def _db(v):
    return 10.0 * np.log10(v) if v > 0 else -400.0


def qa_dump_main(d):
    d = Path(d)
    man = json.loads((d / "manifest.json").read_text())
    sigs = {}
    for e in man["signals"]:
        raw = np.fromfile(d / e["file"], dtype="<f4").astype(np.float64)
        sigs[e["name"]] = raw.reshape(e["channels"], e["frames"])
    check("qa_manifest_has_signals", len(sigs) >= 3, f"{len(sigs)} dumped signals")
    worst = {}

    def cmp(key, py, cpp, tol, rel=False):
        err = abs(py - cpp) / max(abs(cpp), 1e-30) if rel else abs(py - cpp)
        worst[key + "#"] = max(worst.get(key + "#", 0.0), err)
        return err <= tol

    bad = []
    for e in man["signals"]:
        x, fs, m = sigs[e["name"]], float(e["sample_rate"]), e["cpp"]
        name = e["name"]
        finite = bool(np.all(np.isfinite(x)))
        if finite == m["has_nan_or_inf"]:
            bad.append(f"{name}: has_nan_or_inf")
        if not finite:
            continue
        energy = float(np.sum(x * x))
        checks = [
            ("rms_db", _db(energy / x.size), m["rms_db"], 1e-6),
            ("peak_dbfs", 20 * np.log10(np.max(np.abs(x)) + 1e-300), m["peak_dbfs"], 1e-6),
            ("lufs", _lufs(list(x), fs), m["lufs"], 1e-6),
            ("dc", float(np.max(np.abs(np.mean(x, axis=1)))), m["dc"], 1e-9),
        ]
        if x.shape[0] >= 2:
            L, R = x[0] - x[0].mean(), x[1] - x[1].mean()
            den = np.sqrt(np.sum(L * L) * np.sum(R * R))
            checks.append(("correlation", float(np.sum(L * R) / den) if den > 0 else 1.0, m["correlation"], 1e-6))
        if "thdn_db" in m:
            checks.append(("thdn_db", _thdn(list(x), fs, m["thdn_hz"]), m["thdn_db"], 1e-4))
        if "ref" in m:
            r = sigs[m["ref"]]
            de = float(np.sum((r - x) ** 2))
            er = float(np.sum(r * r))
            checks.append(("sdr_db", _db(er / de) if de > 0 else 400.0, m["sdr_db"], 1e-6))
            checks.append(("null_db", _db(de / er), m["null_db"], 1e-6))
            bmax, bmean = _bark_error(list(r), list(x), fs)
            checks.append(("bark_max_db", bmax, m["bark_max_db"], 1e-6))
            checks.append(("bark_mean_db", bmean, m["bark_mean_db"], 1e-6))
        for key, py, cpp, tol in checks:
            if not (np.isfinite(py) and np.isfinite(cpp)):
                if not (np.isinf(py) and np.isinf(cpp)):
                    bad.append(f"{name}.{key}: python {py} vs C++ {cpp}")
                continue
            if not cmp(key, py, cpp, tol):
                bad.append(f"{name}.{key}: python {py:.9g} vs C++ {cpp:.9g}")
        # true peak: (1) the same interpolator rebuilt from its spec (129-tap Kaiser-8 sinc, 4x) must agree to 1e-6 dB;
        # (2) SciPy's own polyphase resampler (a different filter) as a sanity check: 0.25 dB, since two valid
        # interpolators differ by up to ~0.15 dB on sharp, near-Nyquist peaks (a declipped waveform); never under the
        # sample peak
        tps = _true_peak_spec(list(x))
        tp = _true_peak(list(x))
        if not (abs(tps - m["true_peak_dbtp"]) <= 1e-6 and abs(tp - m["true_peak_dbtp"]) <= 0.25
                and m["true_peak_dbtp"] >= m["peak_dbfs"] - 1e-9):
            bad.append(f"{name}.true_peak_dbtp: spec filter {tps:.6f} / SciPy polyphase {tp:.4f} vs C++ {m['true_peak_dbtp']:.6f}")
        worst["true_peak_dbtp#"] = max(worst.get("true_peak_dbtp#", 0.0), abs(tps - m["true_peak_dbtp"]))
        worst["true_peak_vs_polyphase_db#"] = max(worst.get("true_peak_vs_polyphase_db#", 0.0), abs(tp - m["true_peak_dbtp"]))
    summary = ", ".join(f"{k[:-1]} {v:.1e}" for k, v in sorted(worst.items()) if k.endswith("#"))
    check("qa_harness_metrics_match_float64_numpy_scipy", not bad,
          (f"{len(man['signals'])} signals; largest differences: {summary}") if not bad else "; ".join(bad[:12]))
    (d / "python_qa_crosscheck.json").write_text(json.dumps({"numpy": np.__version__, "results": RESULTS, "mismatches": bad}, indent=2))
    print(f"\n{len(RESULTS) - len(FAILURES)}/{len(RESULTS)} QA harness cross-checks passed")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--qa-dump":
        sys.exit(qa_dump_main(sys.argv[2]))
    sys.exit(main())
