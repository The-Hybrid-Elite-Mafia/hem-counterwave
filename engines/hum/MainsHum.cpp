// Copyright (c) 2026 Steven Reliford / The Hybrid Elite Mafia. All rights reserved.
#include "engines/hum/MainsHum.h"

#include "core/numerics/Fft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <map>
#include <numbers>
#include <numeric>

namespace cw::hum {
namespace {
using cplx = std::complex<double>;
using Real = std::vector<double>;
using Cplx = std::vector<cplx>;
using Mask = std::vector<unsigned char>;

constexpr double kPi = std::numbers::pi, kTwoPi = 2.0 * std::numbers::pi;
constexpr double kRate = 2000.0;                     // everything is measured on a 2 kHz copy of the channel
constexpr double kMidWin = 0.40, kMidHop = 0.05;     // the working track: 0.4 s Hann, 20 values a second
constexpr double kFastWin = 0.045, kFastHop = 0.005; // the fast track: short gaps and the exact time of an edit
constexpr int kSlowN = 60;                           // slow smoothing: 3 s of the working track
constexpr double kMaxLineHz = 620.0;                 // lines are looked for up to here
constexpr std::array<double, 6> kDetune{-12.5, -8.5, -5.5, 5.5, 8.5, 12.5}; // the music beside a line, Hz

double median(Real v) { // the mean of the two middle values when the count is even
    if (v.empty()) return 0.0;
    const std::size_t n = v.size(), h = n / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(h), v.end());
    double m = v[h];
    if (n % 2 == 0) m = 0.5 * (m + *std::max_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(h)));
    return m;
}
double percentile(Real v, double q) { // linear between the two nearest values
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double pos = q / 100.0 * static_cast<double>(v.size() - 1);
    const auto i = static_cast<std::size_t>(pos);
    const double u = pos - static_cast<double>(i);
    return v[i] + u * (v[std::min(i + 1, v.size() - 1)] - v[i]);
}
Real magnitudes(const Cplx& z) {
    Real a(z.size());
    for (std::size_t i = 0; i < z.size(); ++i) a[i] = std::abs(z[i]);
    return a;
}
Real picked(const Real& v, const Mask& on) {
    Real o;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (on[i]) o.push_back(v[i]);
    return o;
}
// The next value of a phase that is followed without jumps of a whole turn.
double unwrapStep(double current, double previousRaw, double raw) {
    const double dd = raw - previousRaw;
    double m = std::fmod(dd + kPi, kTwoPi);
    if (m < 0.0) m += kTwoPi;
    m -= kPi;
    if (m == -kPi && dd > 0.0) m = kPi;
    return current + m;
}

// A Hann window without its zero ends.
Real hannInner(int n) {
    Real w(static_cast<std::size_t>(n));
    for (int j = 0; j < n; ++j) w[static_cast<std::size_t>(j)] = 0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(j + 1) / static_cast<double>(n + 1));
    return w;
}

// Hann-weighted running mean over n values (odd), counting only where `mask` is set.
template <class V>
std::vector<V> hsmooth(const std::vector<V>& v, int nIn, const Real* mask = nullptr) {
    const int n = std::max(3, nIn | 1), h = n / 2;
    const Real w = hannInner(n);
    const auto L = static_cast<std::ptrdiff_t>(v.size());
    std::vector<V> out(v.size());
    for (std::ptrdiff_t i = 0; i < L; ++i) {
        V num{};
        double den = 0.0;
        for (std::ptrdiff_t d = std::max<std::ptrdiff_t>(-h, -i); d <= std::min<std::ptrdiff_t>(h, L - 1 - i); ++d) {
            const auto j = static_cast<std::size_t>(i + d);
            const double wj = w[static_cast<std::size_t>(h + d)] * (mask ? (*mask)[j] : 1.0);
            num += wj * v[j];
            den += wj;
        }
        out[static_cast<std::size_t>(i)] = num / std::max(den, 1e-9);
    }
    return out;
}

// The same, but a straight line is fitted inside every window, so the ends of a stretch are not pulled towards its middle.
Cplx lsmooth(const Cplx& v, int nIn, const Real* mask = nullptr) {
    const int n = std::max(5, nIn | 1), h = n / 2;
    const Real w = hannInner(n);
    const auto L = static_cast<std::ptrdiff_t>(v.size());
    Cplx out(v.size());
    for (std::ptrdiff_t i = 0; i < L; ++i) {
        double s0 = 0.0, s1 = 0.0, s2 = 0.0;
        cplx t0 = 0.0, t1 = 0.0;
        for (std::ptrdiff_t d = std::max<std::ptrdiff_t>(-h, -i); d <= std::min<std::ptrdiff_t>(h, L - 1 - i); ++d) {
            const auto j = static_cast<std::size_t>(i + d);
            const double wj = w[static_cast<std::size_t>(h + d)] * (mask ? (*mask)[j] : 1.0), u = static_cast<double>(d);
            s0 += wj;
            s1 += wj * u;
            s2 += wj * u * u;
            t0 += wj * v[j];
            t1 += wj * u * v[j];
        }
        const double den = s0 * s2 - s1 * s1;
        out[static_cast<std::size_t>(i)] = den > 1e-6 * std::max(s0 * s2, 1e-12) ? (s2 * t0 - s1 * t1) / den : t0 / std::max(s0, 1e-9);
    }
    return out;
}

// Straight lines through the points (at[i], value[i]), the ends held: one value for every index below L.
Real throughPoints(std::size_t L, const std::vector<std::size_t>& at, const Real& value) {
    Real o(L, 0.0);
    if (at.empty()) return o;
    std::size_t k = 0;
    for (std::size_t i = 0; i < L; ++i) {
        if (i <= at.front()) { o[i] = value.front(); continue; }
        if (i >= at.back()) { o[i] = value.back(); continue; }
        while (at[k + 1] < i) ++k;
        const double u = static_cast<double>(i - at[k]) / static_cast<double>(at[k + 1] - at[k]);
        o[i] = value[k] + u * (value[k + 1] - value[k]);
    }
    return o;
}

double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 200; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-17 * sum) break;
    }
    return sum;
}

// The channel at 2 kHz, in step with the original (no delay). Kaiser-windowed low-pass, 10 periods of the slower rate
// to either side (the filter scipy.signal.resample_poly uses, so the lab numbers carry over).
Real toWorkingRate(const Real& x, double sr) {
    const long long a = std::llround(sr), b = static_cast<long long>(kRate);
    const long long g = std::gcd(a, b), up = b / g, down = a / g;
    if (up == 1 && down == 1) return x;
    const long long big = std::max(up, down), half = 10 * big, taps = 2 * half + 1;
    Real h(static_cast<std::size_t>(taps));
    const double cutoff = 1.0 / static_cast<double>(big), i0b = besselI0(5.0);
    double sum = 0.0;
    for (long long j = 0; j < taps; ++j) {
        const double t = static_cast<double>(j - half), r = t / static_cast<double>(half);
        const double s = t == 0.0 ? 1.0 : std::sin(kPi * cutoff * t) / (kPi * cutoff * t);
        const double win = besselI0(5.0 * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
        h[static_cast<std::size_t>(j)] = cutoff * s * win;
        sum += h[static_cast<std::size_t>(j)];
    }
    for (double& v : h) v *= static_cast<double>(up) / sum;
    const auto N = static_cast<long long>(x.size());
    const long long nOut = (N * up + down - 1) / down;
    Real y(static_cast<std::size_t>(nOut), 0.0);
    for (long long m = 0; m < nOut; ++m) {
        const long long c = m * down + half; // tap index of input sample n is c - n * up
        const long long lowest = c - (taps - 1);
        const long long nLo = lowest <= 0 ? 0 : (lowest + up - 1) / up, nHi = std::min(N - 1, c / up);
        double acc = 0.0;
        for (long long n = nLo; n <= nHi; ++n) acc += x[static_cast<std::size_t>(n)] * h[static_cast<std::size_t>(c - n * up)];
        y[static_cast<std::size_t>(m)] = acc;
    }
    return y;
}

// The 2 kHz copy, and its level and phase at one frequency over time (peak level; the result is in step with the input).
struct Demod {
    Real xd;
    mutable Cplx scratch;

    static std::size_t count(std::size_t n, double hop) {
        const auto step = static_cast<std::size_t>(std::lround(hop * kRate));
        return (n + step - 1) / step;
    }
    Cplx track(double f, double win, double hop) const {
        const std::size_t n = xd.size();
        const int N = std::max(3, static_cast<int>(std::lround(win * kRate)) | 1), h = N / 2;
        const auto step = static_cast<std::size_t>(std::lround(hop * kRate));
        const Real w = hannInner(N);
        Real cum(static_cast<std::size_t>(N) + 1, 0.0);
        for (int j = 0; j < N; ++j) cum[static_cast<std::size_t>(j) + 1] = cum[static_cast<std::size_t>(j)] + w[static_cast<std::size_t>(j)];
        scratch.resize(n);
        const double om = -kTwoPi * f / kRate;
        const cplx rot = std::polar(1.0, om);
        cplx ph = 1.0;
        for (std::size_t i = 0; i < n; ++i) {
            if ((i & 255) == 0) ph = std::polar(1.0, std::fmod(om * static_cast<double>(i), kTwoPi));
            scratch[i] = xd[i] * ph;
            ph *= rot;
        }
        Cplx out(count(n, hop));
        const auto hh = static_cast<std::size_t>(h);
        for (std::size_t j = 0; j < out.size(); ++j) {
            const std::size_t i = j * step, lo = i >= hh ? i - hh : 0, hi = std::min(n - 1, i + hh);
            cplx acc = 0.0;
            for (std::size_t t = lo; t <= hi; ++t) acc += scratch[t] * w[t + hh - i];
            out[j] = 2.0 * acc / (cum[hi + hh - i + 1] - cum[lo + hh - i]);
        }
        return out;
    }
};

struct Lines {
    double nominal = 0.0, f0 = 0.0;
    std::vector<int> ks;
};

// Which multiples of 50 and of 60 Hz stand out of the whole song's spectrum as sharp lines, and where exactly.
std::vector<Lines> findLines(const Demod& dm) {
    const std::size_t n = dm.xd.size();
    std::size_t nfft = 1;
    while (nfft < 4 * n) nfft <<= 1;
    Cplx X(nfft, 0.0);
    for (std::size_t i = 0; i < n; ++i) X[i] = dm.xd[i] * (0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(n - 1)));
    (void)fft::forward(X);
    const double df = kRate / static_cast<double>(nfft);
    const auto top = static_cast<std::size_t>((kMaxLineHz + 8.0) / df) + 2;
    Real mag(top);
    for (std::size_t i = 0; i < top; ++i) mag[i] = std::abs(X[i]);
    Cplx().swap(X);
    auto bin = [&](double f) { return static_cast<std::size_t>(std::max(0.0, f / df)); };

    struct Cand { int k; double f, r; };
    std::vector<Lines> fams;
    for (double f0 : {50.0, 60.0}) {
        std::vector<Cand> c;
        for (int k = 1; k <= static_cast<int>(kMaxLineHz / f0); ++k) {
            const double kf = k * f0, half = std::min(0.25 * k, 1.0);
            const std::size_t lo = bin(kf - half), hi = bin(kf + half) + 1;
            std::size_t i = lo;
            for (std::size_t j = lo; j < hi; ++j)
                if (mag[j] > mag[i]) i = j;
            Real fl(mag.begin() + static_cast<std::ptrdiff_t>(bin(kf - 6.0)), mag.begin() + static_cast<std::ptrdiff_t>(bin(kf - half - 0.8)));
            fl.insert(fl.end(), mag.begin() + static_cast<std::ptrdiff_t>(bin(kf + half + 0.8)), mag.begin() + static_cast<std::ptrdiff_t>(bin(kf + 6.0)));
            const double r = mag[i] / (median(std::move(fl)) + 1e-12);
            if (!(r >= 6.0) || !(mag[i] * 4.0 / static_cast<double>(n) > 3.1622776601683795e-5)) continue; // 6 times the music, over -90 dBFS
            double delta = 0.0; // the peak between the bins: a parabola through the log levels
            if (i > 0 && i + 1 < mag.size() && mag[i - 1] > 0.0 && mag[i + 1] > 0.0 && mag[i - 1] <= mag[i] && mag[i + 1] <= mag[i]) {
                const double la = std::log(mag[i - 1]), lb = std::log(mag[i]), lc = std::log(mag[i + 1]), den = la - 2.0 * lb + lc;
                if (den < 0.0) delta = std::clamp(0.5 * (la - lc) / den, -0.5, 0.5);
            }
            c.push_back({k, (static_cast<double>(i) + delta) * df, r});
        }
        if (c.empty()) continue;
        // The family's fundamental. Every line proposes one (its frequency / its harmonic number); the proposal most lines
        // agree with wins, a low harmonic among them. Lines count by how clearly they stand out, not by how high they
        // are: counted by height, one music partial at 549.6 Hz outvoted the hum's own 50, 100 and 150 Hz (2026-12-23).
        // Among the lines that agree, the higher ones place the fundamental more exactly: their weighted median.
        auto fits = [](const Cand& q, double fh) { return std::fabs(q.f - q.k * fh) <= 0.02 * q.k + 0.03; };
        double bestWeight = 0.0, proposal = 0.0;
        for (const auto& p : c) {
            double w = 0.0;
            bool lowOne = false;
            for (const auto& q : c)
                if (fits(q, p.f / p.k)) { w += std::log(q.r); lowOne |= q.k <= 3; }
            if (lowOne && w > bestWeight) { bestWeight = w; proposal = p.f / p.k; }
        }
        if (!(bestWeight > 0.0)) continue; // hum has a low harmonic
        std::vector<std::pair<double, double>> est;
        double total = 0.0;
        for (const auto& q : c)
            if (fits(q, proposal)) {
                est.push_back({q.f / q.k, q.k * std::log(q.r)});
                total += q.k * std::log(q.r);
            }
        std::sort(est.begin(), est.end());
        double fh = est.back().first, run = 0.0;
        for (const auto& [e, w] : est) {
            run += w;
            if (run >= 0.5 * total) { fh = e; break; }
        }
        for (const auto& q : c)
            if (fits(q, proposal) && !fits(q, fh)) fh = proposal; // the median may not lose a line that agreed
        Lines fam{f0, fh, {}};
        for (const auto& q : c)
            if (fits(q, fh)) fam.ks.push_back(q.k);
        if (!fam.ks.empty() && std::fabs(fh - f0) <= 0.25) fams.push_back(std::move(fam));
    }
    if (fams.size() == 2) { // a line both families claim (300 Hz, 600 Hz) goes to the one with more lines
        const std::size_t big = fams[0].ks.size() >= fams[1].ks.size() ? 0 : 1, small = 1 - big;
        std::vector<int> keep;
        for (int k : fams[small].ks) {
            bool shared = false;
            for (int j : fams[big].ks) shared |= std::fabs(k * fams[small].f0 - j * fams[big].f0) < 0.6;
            if (!shared) keep.push_back(k);
        }
        fams[small].ks = std::move(keep);
    }
    std::vector<Lines> out;
    for (auto& f : fams)
        if (std::any_of(f.ks.begin(), f.ks.end(), [](int k) { return k <= 3; })) out.push_back(std::move(f)); // hum has a low harmonic
    std::stable_sort(out.begin(), out.end(), [](const Lines& p, const Lines& q) { return p.ks.size() > q.ks.size(); });
    return out;
}

struct Event {
    double from = 0.0, to = 0.0;
    int kind = 0; // 0 rest, 1 late start, 2 early end
};

std::vector<std::pair<std::size_t, std::size_t>> runsOf(const Mask& b) {
    std::vector<std::pair<std::size_t, std::size_t>> r;
    for (std::size_t i = 0; i < b.size();) {
        if (!b[i]) { ++i; continue; }
        std::size_t j = i;
        while (j < b.size() && b[j]) ++j;
        r.push_back({i, j});
        i = j;
    }
    return r;
}

MainsFamily analyzeFamily(const Demod& dm, double nominal, double fh, std::vector<int> ks, double T) {
    MainsFamily R;
    R.nominal = nominal;
    R.f0 = fh;
    R.rate = 1.0 / kMidHop;
    R.lines = ks;
    std::sort(R.lines.begin(), R.lines.end());

    std::map<int, Cplx> m;
    std::map<int, std::array<Cplx, 6>> beside; // the music beside each line
    std::map<int, Real> nz;
    for (int k : ks) {
        m[k] = dm.track(k * fh, kMidWin, kMidHop);
        for (std::size_t d = 0; d < kDetune.size(); ++d) beside[k][d] = dm.track(k * fh + kDetune[d], kMidWin, kMidHop);
        Real q(m[k].size());
        for (std::size_t i = 0; i < q.size(); ++i) {
            Real six(6);
            for (std::size_t d = 0; d < 6; ++d) six[d] = std::abs(beside[k][d][i]);
            q[i] = median(std::move(six));
        }
        nz[k] = std::move(q);
    }
    const std::size_t L = m[ks[0]].size();
    if (L < 40) { R.why = "too short"; return R; }
    Real tm(L);
    for (std::size_t i = 0; i < L; ++i) tm[i] = static_cast<double>(i) * kMidHop;

    std::map<int, double> snr;
    for (int k : ks) snr[k] = median(magnitudes(hsmooth(m[k], kSlowN))) / (median(nz[k]) + 1e-12);
    std::stable_sort(ks.begin(), ks.end(), [&](int p, int q) { return snr[p] > snr[q]; });
    // A peak in the whole song's spectrum is not yet a tone that is there all the time. Over three minutes many weak exact
    // partials of the song itself show as peaks on the 50 / 60 Hz grid (400, 500 and 600 Hz in a lab song, at 1.1 to 1.2
    // times the music beside them), and judged as members they made real hum on a clean 50 Hz line a "played note"
    // (2026-12-23). A member stands twice over the music beside it on the working track; the strongest one always stays.
    while (ks.size() > 1 && snr[ks.back()] < 2.0) ks.pop_back();
    R.lines = ks;
    std::sort(R.lines.begin(), R.lines.end());
    for (int k : R.lines) R.lineSnr.push_back(snr[k]);
    const std::vector<int> top(ks.begin(), ks.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(3, ks.size())));
    std::vector<int> lowk = ks; // the two lowest clear lines
    std::stable_sort(lowk.begin(), lowk.end(), [&](int p, int q) { return std::pair(snr[p] < 4.0, p) < std::pair(snr[q] < 4.0, q); });
    lowk.resize(std::min<std::size_t>(2, lowk.size()));

    // ---- phase jumps (a new note, or an edit), seen where the line is calm
    std::vector<std::pair<double, double>> steps;
    for (int k : lowk) {
        const double A0 = percentile(magnitudes(hsmooth(m[k], kSlowN)), 70.0);
        const Cplx& mm = m[k];
        const Real& nzk = nz[k];
        auto mean = [&](std::size_t a, std::size_t b) { // [a, b)
            cplx s = 0.0;
            for (std::size_t i = a; i < b; ++i) s += mm[i];
            return s / static_cast<double>(std::max<std::size_t>(1, b - a));
        };
        for (std::size_t i = 10; i + 10 < L; ++i) {
            const cplx p = mean(i - 9, i - 2), q = mean(i + 3, i + 10);
            if (!(std::min(std::abs(p), std::abs(q)) > 0.6 * A0)) continue;
            if (!(*std::max_element(nzk.begin() + static_cast<std::ptrdiff_t>(i - 9), nzk.begin() + static_cast<std::ptrdiff_t>(i + 10)) < 0.25 * A0)) continue;
            const double d = std::fabs(std::arg(q * std::conj(p)));
            const std::size_t a = i >= 25 ? i - 25 : 0, b = std::min(L, i + 26);
            const double noisy = *std::max_element(nzk.begin() + static_cast<std::ptrdiff_t>(a), nzk.begin() + static_cast<std::ptrdiff_t>(b)) / A0;
            const double d2 = std::fabs(std::arg(mean(i + 3, b) * std::conj(mean(a, i - 2)))); // a real restart stays restarted
            if (d > 0.4 + 0.1 * k + 4.0 * noisy && d2 > 0.6 * d) steps.push_back({tm[i], d});
        }
    }
    std::sort(steps.begin(), steps.end());
    Real st;
    for (const auto& [t0, d] : steps)
        if (st.empty() || t0 - st.back() > 0.6) st.push_back(t0);
    if (!st.empty()) { // the exact time of each, from the fast track of the lowest clear line
        const Cplx zf = dm.track(lowk[0] * fh, kFastWin, kFastHop);
        for (double& ts : st) {
            cplx ca = 0.0, cb = 0.0;
            int na = 0, nb = 0;
            std::vector<std::size_t> w;
            for (std::size_t j = 0; j < zf.size(); ++j) {
                const double t = static_cast<double>(j) * kFastHop;
                if (t > ts - 0.75 && t < ts - 0.4) { ca += zf[j]; ++na; }
                if (t > ts + 0.4 && t < ts + 0.75) { cb += zf[j]; ++nb; }
                if (t > ts - 0.4 && t < ts + 0.4) w.push_back(j);
            }
            if (na == 0 || nb == 0 || w.empty()) continue;
            ca /= static_cast<double>(na);
            cb /= static_cast<double>(nb);
            double after = 0.0;
            for (std::size_t j : w) after += std::norm(zf[j] - cb);
            double before = 0.0, best = 1e300;
            std::size_t at = w.front();
            for (std::size_t j : w) {
                before += std::norm(zf[j] - ca);
                after -= std::norm(zf[j] - cb);
                if (before + after < best) { best = before + after; at = j; }
            }
            ts = static_cast<double>(at) * kFastHop;
        }
    }
    Real edges{0.0};
    edges.insert(edges.end(), st.begin(), st.end());
    edges.push_back(T + 1.0);
    std::vector<std::pair<std::size_t, std::size_t>> segs; // index ranges of the stretches between jumps
    for (std::size_t e = 0; e + 1 < edges.size(); ++e) {
        std::size_t lo = 0, hi = 0;
        while (lo < L && tm[lo] < edges[e]) ++lo;
        hi = lo;
        while (hi < L && tm[hi] < edges[e + 1]) ++hi;
        segs.push_back({lo, hi});
    }
    Real clean(L, 1.0); // the working track is smeared across a jump
    for (double ts : st)
        for (std::size_t i = 0; i < L; ++i)
            if (std::fabs(tm[i] - ts) < 0.26) clean[i] = 0.0;

    auto segSmooth = [&](const Cplx& v, int n, const Real& mask) {
        Real use(L);
        for (std::size_t i = 0; i < L; ++i) {
            double s = 0.0;
            for (std::size_t j = i >= 5 ? i - 5 : 0; j <= std::min(L - 1, i + 5); ++j) s += mask[j];
            use[i] = i >= 5 && i + 5 < L && s > 10.5 ? std::min(mask[i], clean[i]) : 0.0;
        }
        Cplx out(L, 0.0);
        for (const auto& [lo, hi] : segs) {
            if (hi <= lo) continue;
            const Cplx part(v.begin() + static_cast<std::ptrdiff_t>(lo), v.begin() + static_cast<std::ptrdiff_t>(hi));
            const Real pm(use.begin() + static_cast<std::ptrdiff_t>(lo), use.begin() + static_cast<std::ptrdiff_t>(hi));
            const Cplx r = lsmooth(part, n, &pm);
            std::copy(r.begin(), r.end(), out.begin() + static_cast<std::ptrdiff_t>(lo));
        }
        return out;
    };
    // every stretch's own starting phase, as a unit phasor
    auto stretchPhase = [&](const Cplx& Sk, const Mask& onb) {
        Cplx out(L, 1.0);
        for (const auto& [lo, hi] : segs) {
            cplx z = 0.0;
            bool any = false;
            for (std::size_t i = lo; i < hi; ++i)
                if (onb[i]) { z += Sk[i]; any = true; }
            if (any)
                for (std::size_t i = lo; i < hi; ++i) out[i] = std::polar(1.0, std::arg(z));
        }
        return out;
    };

    // ---- the drift all harmonics share (harmonic h turns h times as far), and where the tone sounds
    Real th(L, 0.0), on(L, 1.0);
    Mask onb(L, 1);
    std::map<int, double> jit, A;
    std::map<int, Cplx> S;
    for (int k : ks) jit[k] = 0.0;
    auto turnedBack = [&](const Cplx& v, int k) {
        Cplx o(L);
        for (std::size_t i = 0; i < L; ++i) o[i] = v[i] * std::polar(1.0, -static_cast<double>(k) * th[i]);
        return o;
    };
    auto onCount = [&] { return static_cast<std::size_t>(std::count(onb.begin(), onb.end(), 1)); };
    for (int it = 0; it < 4; ++it) {
        for (int k : ks) {
            S[k] = segSmooth(turnedBack(m[k], k), kSlowN, on);
            const Real a = magnitudes(S[k]);
            A[k] = it ? median(picked(a, onb)) : percentile(a, 70.0);
        }
        Real pm(L, 0.0); // 1 = the tone is there, 0 = it is not; from the strongest lines
        double ws = 0.0;
        for (int k : top) {
            const double g = snr[k] * snr[k];
            for (std::size_t i = 0; i < L; ++i) {
                const cplx unit = S[k][i] / (std::abs(S[k][i]) + 1e-12);
                pm[i] += g * (m[k][i] * std::polar(1.0, -static_cast<double>(k) * th[i]) * std::conj(unit)).real() / (A[k] + 1e-12);
            }
            ws += g;
        }
        for (double& v : pm) v /= ws;
        const double nrel = median(nz[top[0]]) / (A[top[0]] + 1e-12);
        const Real sm = hsmooth(pm, static_cast<int>(std::clamp(8.0 * (nrel / 0.15) * (nrel / 0.15), 5.0, static_cast<double>(kSlowN))));
        for (std::size_t i = 0; i < L; ++i) {
            onb[i] = sm[i] > 0.5;
            on[i] = onb[i] ? 1.0 : 0.0;
        }
        if (onCount() < 20) break;
        Real num(L, 0.0);
        double den = 0.0;
        std::map<int, Real> phs;
        for (int k : ks) {
            Real ph(L, 0.0);
            for (const auto& [lo, hi] : segs) {
                std::vector<std::size_t> sel;
                cplx z = 0.0;
                for (std::size_t i = lo; i < hi; ++i)
                    if (onb[i]) { sel.push_back(i); z += S[k][i]; }
                if (sel.size() <= 2) continue;
                const cplx ref = std::polar(1.0, std::arg(z));
                double cur = 0.0, prev = 0.0;
                for (std::size_t q = 0; q < sel.size(); ++q) {
                    const double raw = std::arg(S[k][sel[q]] * std::conj(ref));
                    cur = q ? unwrapStep(cur, prev, raw) : raw;
                    prev = raw;
                    ph[sel[q]] = cur;
                }
            }
            const double kk = static_cast<double>(k), inv = 1.0 / std::min(snr[k], 30.0);
            const double w = 1.0 / (inv * inv / (kk * kk) + jit[k] * jit[k]) / (kk * kk);
            for (std::size_t i = 0; i < L; ++i) num[i] += w * kk * ph[i];
            den += w * kk * kk;
            phs[k] = std::move(ph);
        }
        Cplx dth(L);
        for (std::size_t i = 0; i < L; ++i) dth[i] = num[i] / den;
        const double live = static_cast<double>(onCount());
        for (int k : ks) {
            double e = 0.0;
            for (std::size_t i = 0; i < L; ++i)
                if (onb[i]) e += (phs[k][i] / k - dth[i].real()) * (phs[k][i] / k - dth[i].real());
            jit[k] = std::sqrt(e / live);
        }
        const Cplx slow = segSmooth(dth, 30, on);
        std::vector<std::size_t> at;
        Real val;
        for (std::size_t i = 0; i < L; ++i)
            if (onb[i]) {
                th[i] += slow[i].real();
                at.push_back(i);
                val.push_back(th[i]);
            }
        th = throughPoints(L, at, val); // held through places where the tone is off
    }
    R.onSec = static_cast<double>(onCount()) * kMidHop;
    if (R.onSec < 4.0) {
        R.why = "no steady line long enough";
        return R;
    }
    for (int k : ks) {
        S[k] = segSmooth(turnedBack(m[k], k), kSlowN, on);
        A[k] = median(picked(magnitudes(S[k]), onb));
    }

    // ---- rests, a late start, an early end
    std::vector<Event> ev;
    {
        Mask off(L);
        for (std::size_t i = 0; i < L; ++i) off[i] = !onb[i];
        for (const auto& [a, b] : runsOf(off))
            if (static_cast<double>(b - a) * kMidHop >= 0.25) ev.push_back({tm[a], tm[std::min(b, L - 1)], a == 0 ? 1 : b == L ? 2 : 0});
    }
    // ---- short gaps on the fast track, only counted where the line is calm around them
    const std::size_t F = Demod::count(dm.xd.size(), kFastHop);
    auto midAt = [&](const Real& v, std::size_t j) { // the working track's value at fast index j
        const std::size_t i = j / 10;
        if (i + 1 >= L) return v[L - 1];
        const double u = static_cast<double>(j % 10) / 10.0;
        return (1.0 - u) * v[i] + u * v[i + 1];
    };
    Mask onf(F);
    for (std::size_t j = 0; j < F; ++j) onf[j] = midAt(on, j) > 0.5;
    std::vector<std::pair<double, double>> gaps;
    Mask dip(F, 1); // every clear line under 0.3 of its level at the same moment, whatever its phase
    Cplx z0;        // the strongest line on the fast track, drift and starting phase taken out (1 = the tone as modelled)
    for (std::size_t q = 0; q < std::min<std::size_t>(2, top.size()); ++q) {
        const int k = top[q];
        const Cplx sp = stretchPhase(S[k], onb);
        Real ang(L);
        for (std::size_t i = 0; i < L; ++i) {
            const double raw = std::arg(sp[i]);
            ang[i] = i ? unwrapStep(ang[i - 1], std::arg(sp[i - 1]), raw) : raw;
        }
        const Cplx zf = dm.track(k * fh, kFastWin, kFastHop);
        Cplx z(F);
        Mask low(F);
        for (std::size_t j = 0; j < F; ++j) {
            z[j] = zf[j] * std::polar(1.0, -static_cast<double>(k) * midAt(th, j) - midAt(ang, j)) / A[k];
            low[j] = z[j].real() < 0.3 && onf[j];
            if (q == 0 || snr[k] >= 8.0) dip[j] = dip[j] && std::abs(zf[j]) < 0.3 * A[k];
        }
        if (q == 0) z0 = z;
        for (const auto& [a, b] : runsOf(low)) {
            if (b - a < 2) continue;
            const std::size_t lo = a >= 60 ? a - 60 : 0, hi = std::min(F, b + 60);
            Real dev;
            for (std::size_t j = lo; j + 12 < a; ++j)
                if (onf[j]) dev.push_back(std::abs(z[j] - 1.0));
            for (std::size_t j = std::min(hi, b + 12); j < hi; ++j)
                if (onf[j]) dev.push_back(std::abs(z[j] - 1.0));
            if (dev.size() < 20) continue;
            double qmax = 0.0, pmin = 1e300;
            for (std::size_t j = a; j < b; ++j) {
                qmax = std::max(qmax, std::fabs(z[j].imag()));
                pmin = std::min(pmin, z[j].real());
            }
            if (median(std::move(dev)) < 0.25 && qmax < 0.3 && pmin < 0.15) gaps.push_back({static_cast<double>(a) * kFastHop, static_cast<double>(b - 1) * kFastHop});
        }
    }
    std::sort(gaps.begin(), gaps.end());
    std::vector<std::pair<double, double>> mg;
    for (const auto& g : gaps) {
        if (!mg.empty() && g.first - mg.back().second < 0.15) mg.back().second = std::max(mg.back().second, g.second);
        else mg.push_back(g);
    }
    // Level dips. The test above compares with the phase the tone had before, so a note that comes back at a new phase
    // after a short gap is not a "gap" to it. Where the phase jump went unseen as well (the note's own on and off disturb
    // the tracks beside the line), the jump was smoothed into something that looks like drift: two of three restarts of
    // a 100 Hz bass with 0.1 s gaps were missed that way and the bass was removed as hum (-37.9 dB, QA gate 9,
    // 2026-12-23). A dip in level needs no phase. Measured there: the gaps between notes dip for 85 to 110 ms; music
    // passing over a weak hum line dips it for 5 to 25 ms. So 40 ms and more is a break; a shorter dip is one when a
    // clear tone comes back at another phase. Drift is then only measured well away from such a break.
    struct Break {
        double from = 0.0, to = 0.0;
        bool phaseKept = false; // the tone came back at the phase it had: nothing was smoothed across it
    };
    std::vector<Break> breaks;
    for (const auto& g : mg) breaks.push_back({g.first, g.second, true});
    for (const auto& [a, b] : runsOf(dip)) {
        if (b - a < 2) continue;
        const double from = static_cast<double>(a) * kFastHop, to = static_cast<double>(b - 1) * kFastHop;
        if (std::any_of(mg.begin(), mg.end(), [&](const auto& g) { return from < g.second + 0.15 && to > g.first - 0.15; })) continue;
        bool isBreak = b - a >= 8;
        if (!isBreak && snr[top[0]] >= 20.0) {
            cplx pa = 0.0, pb = 0.0;
            int na = 0, nb = 0;
            for (std::size_t j = a >= 30 ? a - 30 : 0; j + 6 < a; ++j) { pa += z0[j]; ++na; }
            for (std::size_t j = b + 6; j < std::min(F, b + 30); ++j) { pb += z0[j]; ++nb; }
            if (na >= 8 && nb >= 8) {
                pa /= static_cast<double>(na);
                pb /= static_cast<double>(nb);
                isBreak = std::abs(pa) > 0.5 && std::abs(pb) > 0.5 && std::fabs(std::arg(pb * std::conj(pa))) > 0.6;
            }
        }
        if (isBreak) breaks.push_back({from, to, false});
    }
    std::sort(breaks.begin(), breaks.end(), [](const Break& p, const Break& q) { return p.from < q.from; });
    std::erase_if(breaks, [&](const Break& g) { return std::any_of(ev.begin(), ev.end(), [&](const Event& e) { return e.from - 0.3 <= g.from && g.from <= e.to + 0.3; }); });
    mg.clear();
    for (const Break& g : breaks) mg.push_back({g.from, g.to});
    // a rest right at a phase jump is one event, not two
    std::erase_if(ev, [&](const Event& e) { return e.kind == 0 && std::any_of(st.begin(), st.end(), [&](double s) { return e.from - 0.5 <= s && s <= e.to + 0.5; }); });
    for (const Event& e : ev) {
        R.rests += e.kind == 0;
        R.lateStart |= e.kind == 1;
        R.earlyEnd |= e.kind == 2;
    }
    R.shortGaps = static_cast<int>(mg.size());
    R.restarts = static_cast<int>(st.size());

    // ---- does the level move in step with the tone, as a played note's does? (music beside the line moves both ways)
    double asym = 0.0;
    for (std::size_t q = 0; q < std::min<std::size_t>(2, top.size()); ++q) {
        const int k = top[q];
        if (q > 0 && snr[k] < 4.0) continue; // a second line the music covers says what the music does, not the tone
        const Cplx sp = stretchPhase(S[k], onb);
        double ei = 0.0, eq = 0.0;
        for (std::size_t i = 0; i < L; ++i) {
            if (!onb[i]) continue;
            const cplx d = m[k][i] * std::polar(1.0, -static_cast<double>(k) * th[i]) * std::conj(sp[i]) / A[k] - 1.0;
            ei += d.real() * d.real();
            eq += d.imag() * d.imag();
        }
        const double live = static_cast<double>(onCount());
        asym = std::max(asym, ei / live - 1.5 * eq / live);
    }
    R.playedNote = asym;
    // ---- slow level steadiness, from independent looks 1.5 s apart
    const int k0 = top[0];
    {
        Real lv;
        for (std::size_t i = 0; i < L; i += 30)
            if (onb[i]) lv.push_back(20.0 * std::log10(std::abs(S[k0][i]) / (A[k0] + 1e-12) + 1e-9));
        if (lv.size() > 2) {
            const double mean = std::accumulate(lv.begin(), lv.end(), 0.0) / static_cast<double>(lv.size());
            double e = 0.0;
            for (double v : lv) e += (v - mean) * (v - mean);
            R.levelSpreadDb = std::sqrt(e / static_cast<double>(lv.size()));
        } else {
            R.levelSpreadDb = 9.0;
        }
    }
    auto slowBeside = [&](int k, std::size_t d) { return median(picked(magnitudes(segSmooth(turnedBack(beside[k][d], k), kSlowN, on)), onb)); };
    R.levelSpreadLimitDb = 1.0 + 3.0 * 8.7 * (slowBeside(k0, 4) / (A[k0] + 1e-12)) / std::numbers::sqrt2;

    // ---- pitch drift: exact like a synth, or wandering like the mains? Measured inside every unbroken stretch.
    Real ton, thon;
    for (std::size_t i = 0; i < L; ++i)
        if (onb[i]) { ton.push_back(tm[i]); thon.push_back(th[i]); }
    // Not measured: the first 0.2 s, 0.2 s around a phase jump, a rest or a gap, and 1.5 s around a break where the tone
    // may have come back at another phase (that far the slow smoothing carries a jump into its neighbourhood).
    std::vector<std::pair<double, double>> skip{{-1.0, 0.2}};
    for (double t0 : st) skip.push_back({t0 - 0.2, t0 + 0.2});
    for (const Event& e : ev) skip.push_back({e.from - 0.2, e.to + 0.2});
    for (const Break& g : breaks) {
        const double mid = 0.5 * (g.from + g.to);
        skip.push_back(g.phaseKept ? std::pair(mid - 0.2, mid + 0.2) : std::pair(g.from - 1.5, g.to + 1.5));
    }
    std::vector<int> stretchOf(ton.size(), -1); // -1 = not measured; else which unbroken stretch the moment belongs to
    int stretches = 0;
    {
        int last = -2;
        for (std::size_t i = 0; i < ton.size(); ++i) {
            int passed = 0;
            bool out = false;
            for (const auto& [lo, hi] : skip) {
                out |= ton[i] >= lo && ton[i] < hi;
                passed += hi <= ton[i];
            }
            if (out) continue;
            if (passed != last) { ++stretches; last = passed; }
            stretchOf[i] = stretches - 1;
        }
    }
    std::vector<std::pair<double, double>> runEps; // seconds, rms drift
    double rate = 0.0, epsSum = 0.0;
    std::size_t epsN = 0;
    for (int c = 0; c < stretches; ++c) {
        Real tx, ty;
        for (std::size_t i = 0; i < ton.size(); ++i)
            if (stretchOf[i] == c) { tx.push_back(ton[i]); ty.push_back(thon[i]); }
        const double sec = static_cast<double>(tx.size()) * kMidHop;
        if (sec < 5.0) continue;
        const double n = static_cast<double>(tx.size());
        const double mx = std::accumulate(tx.begin(), tx.end(), 0.0) / n, my = std::accumulate(ty.begin(), ty.end(), 0.0) / n;
        double sxy = 0.0, sxx = 0.0;
        for (std::size_t i = 0; i < tx.size(); ++i) { sxy += (tx[i] - mx) * (ty[i] - my); sxx += (tx[i] - mx) * (tx[i] - mx); }
        const double slope = sxy / sxx;
        Real r(tx.size()), g(tx.size());
        double e = 0.0;
        for (std::size_t i = 0; i < tx.size(); ++i) { r[i] = ty[i] - (my + slope * (tx[i] - mx)); e += r[i] * r[i]; }
        for (std::size_t i = 0; i < r.size(); ++i)
            g[i] = std::fabs(i == 0 ? (r[1] - r[0]) / kMidHop : i + 1 == r.size() ? (r[i] - r[i - 1]) / kMidHop : (r[i + 1] - r[i - 1]) / (2.0 * kMidHop));
        runEps.push_back({sec, std::sqrt(e / n)});
        rate = std::max(rate, percentile(std::move(g), 95.0));
        epsSum += e;
        epsN += tx.size();
    }
    const double eps = epsN ? std::sqrt(epsSum / static_cast<double>(epsN)) : 0.0;
    double sig2 = 0.0; // how exactly the music beside the lines lets the shared phase be measured
    for (int k : ks) {
        const double sk = 0.5 * (slowBeside(k, 1) + slowBeside(k, 4)) / (A[k] * std::numbers::sqrt2 + 1e-12), kk = static_cast<double>(k);
        sig2 += kk * kk / (std::max(sk, 1e-6) * std::max(sk, 1e-6));
    }
    const double sig = 1.0 / std::sqrt(sig2);
    double cons = 0.0, wsum = 0.0; // and how well the harmonics agree on it
    int clearLines = 0;
    for (int k : ks) {
        if (snr[k] < 4.0) continue;
        ++clearLines;
        const Cplx sp = stretchPhase(S[k], onb);
        double e = 0.0;
        for (std::size_t i = 0; i < L; ++i)
            if (onb[i]) {
                const double r = std::arg(S[k][i] * std::conj(sp[i])) / k;
                e += r * r;
            }
        cons += snr[k] * snr[k] * e / static_cast<double>(onCount());
        wsum += snr[k] * snr[k];
    }
    cons = wsum > 0.0 ? std::sqrt(cons / wsum) : 9.0;
    const double unc = std::max(sig, cons);
    R.driftRad = eps;
    R.noiseRad = unc;
    R.besideRad = sig;
    R.clearLines = clearLines;
    R.rateRadPerSec = rate;
    bool allRunsDrift = !runEps.empty();
    for (const auto& [sec, e] : runEps) allRunsDrift &= sec < 8.0 || e >= 0.012;
    const bool mains = eps >= 0.02 && eps >= 4.0 * unc && rate < 0.3 && allRunsDrift && (clearLines >= 2 || (eps >= 0.05 && eps >= 8.0 * sig));
    const bool exact = !mains && eps < 0.012 && unc < 0.012;

    // ---- verdict
    char buf[200];
    if (asym > 0.04) {
        R.verdict = MainsVerdict::Note;
        R.why = "its level moves like a played note";
    } else if (st.size() >= 2) {
        R.verdict = MainsVerdict::Note;
        std::snprintf(buf, sizeof buf, "it restarts at new phases (%zu times)", st.size());
        R.why = buf;
    } else if (mg.size() + static_cast<std::size_t>(R.rests) >= 3) {
        R.verdict = MainsVerdict::Note;
        std::snprintf(buf, sizeof buf, "it rests %zu times", mg.size() + static_cast<std::size_t>(R.rests));
        R.why = buf;
    } else if (R.levelSpreadDb > R.levelSpreadLimitDb) {
        R.verdict = MainsVerdict::Note;
        std::snprintf(buf, sizeof buf, "its level is not steady (%.1f dB)", R.levelSpreadDb);
        R.why = buf;
    } else if (rate >= 0.3) {
        R.verdict = MainsVerdict::Note;
        R.why = "its phase moves too fast for mains";
    } else if (mains) {
        R.verdict = MainsVerdict::Hum;
        std::snprintf(buf, sizeof buf, "steady level, pitch drifts like the mains (%.3f rad, noise %.3f)", eps, unc);
        R.why = buf;
    } else if (exact) {
        R.verdict = MainsVerdict::Exact;
        R.why = "steady tone, pitch exact like a synth: could be a held bass, left alone";
    } else {
        R.verdict = MainsVerdict::Unsure;
        std::snprintf(buf, sizeof buf, "cannot track it well enough to be sure, left alone (drift %.3f rad, noise %.3f)", eps, unc);
        R.why = buf;
    }
    if (R.verdict != MainsVerdict::Hum) return R;

    // ---- what the removal subtracts: every harmonic that stands 5 standard errors clear over the time the hum is on
    R.on.resize(L);
    for (std::size_t i = 0; i < L; ++i) R.on[i] = onb[i] ? 1.0f : 0.0f;
    R.cuts = st;
    R.gaps = mg;
    const int kmax = static_cast<int>(std::floor(std::min(kMaxLineHz * 1.45, kRate * 0.45) / fh));
    for (int k = 1; k <= kmax; ++k) {
        const bool line = m.count(k) > 0, strong = line && snr[k] >= 20.0;
        const Cplx D = turnedBack(line ? m[k] : dm.track(k * fh, kMidWin, kMidHop), k);
        for (std::size_t si = 0; si < segs.size(); ++si) {
            std::vector<std::size_t> sel;
            Cplx Dc;
            for (std::size_t i = segs[si].first; i < segs[si].second; ++i)
                if (onb[i]) { sel.push_back(i); Dc.push_back(D[i]); }
            if (sel.size() < 40) continue;
            const Cplx Bs = lsmooth(Dc, kSlowN);
            Cplx ind; // independent looks
            if (Bs.size() > static_cast<std::size_t>(kSlowN))
                for (std::size_t j = kSlowN / 4; j < Bs.size(); j += kSlowN / 2) ind.push_back(Bs[j]);
            else
                ind.push_back(Bs[Bs.size() / 2]);
            cplx C = 0.0;
            for (const cplx& v : ind) C += v;
            C /= static_cast<double>(ind.size());
            double se = std::abs(C);
            if (ind.size() >= 4) {
                double e = 0.0;
                for (const cplx& v : ind) e += std::norm(v - C);
                se = std::sqrt(e / static_cast<double>(ind.size())) / std::sqrt(static_cast<double>(ind.size() - 1));
            }
            if (std::abs(C) < 5.0 * se || std::abs(C) < 1e-5) continue;
            MainsTone t;
            t.harmonic = k;
            t.stretch = static_cast<int>(si);
            if (strong) { // a clear line follows its own slow level and phase
                Real a(Bs.size()), p(Bs.size());
                for (std::size_t j = 0; j < Bs.size(); ++j) {
                    a[j] = std::abs(Bs[j]);
                    const double raw = std::arg(Bs[j]);
                    p[j] = j ? unwrapStep(p[j - 1], std::arg(Bs[j - 1]), raw) : raw;
                }
                t.amp = throughPoints(L, sel, a);
                t.phase = throughPoints(L, sel, p);
            } else { // a weak or masked one: one level and phase for the whole stretch
                t.amp.assign(L, std::abs(C));
                t.phase.assign(L, std::arg(C));
            }
            for (std::size_t i = 0; i < L; ++i) t.phase[i] += static_cast<double>(k) * th[i];
            R.tones.push_back(std::move(t));
        }
    }
    return R;
}

// A Hann window with its zero ends, running total, normalised to 1 at the end.
Real rampTable(int n) {
    Real c(static_cast<std::size_t>(n));
    double s = 0.0;
    for (int j = 0; j < n; ++j) {
        s += n > 1 ? 0.5 - 0.5 * std::cos(kTwoPi * static_cast<double>(j) / static_cast<double>(n - 1)) : 1.0;
        c[static_cast<std::size_t>(j)] = s;
    }
    for (double& v : c) v /= s;
    return c;
}
double rampAt(const Real& c, std::ptrdiff_t j) { return j < 0 ? 0.0 : j >= static_cast<std::ptrdiff_t>(c.size()) ? 1.0 : c[static_cast<std::size_t>(j)]; }
// The smoothed share of [from, to) (sample indices) at sample i; from < 0 or to < 0 = open on that side.
double softShare(const Real& c, std::ptrdiff_t from, std::ptrdiff_t to, std::ptrdiff_t i) {
    const auto h = static_cast<std::ptrdiff_t>(c.size() / 2);
    const double hi = to < 0 ? 1.0 : rampAt(c, h + to - 1 - i), lo = from <= 0 ? 0.0 : rampAt(c, h + from - 1 - i);
    return hi - lo;
}
} // namespace

const char* mainsVerdictName(MainsVerdict v) {
    switch (v) {
        case MainsVerdict::Hum: return "hum";
        case MainsVerdict::Note: return "note";
        case MainsVerdict::Exact: return "exact";
        case MainsVerdict::Unsure: return "unsure";
        default: return "none";
    }
}

std::vector<int> MainsFamily::removed() const {
    std::vector<int> r;
    for (const auto& t : tones)
        if (std::find(r.begin(), r.end(), t.harmonic) == r.end()) r.push_back(t.harmonic);
    std::sort(r.begin(), r.end());
    return r;
}

std::vector<MainsFamily> findMainsHum(const std::vector<double>& x, double sampleRate) {
    std::vector<MainsFamily> out;
    if (!(sampleRate >= 8000.0) || static_cast<double>(x.size()) < kMainsMinSec * sampleRate) return out;
    Demod dm;
    dm.xd = toWorkingRate(x, sampleRate);
    const double T = static_cast<double>(x.size()) / sampleRate;
    for (const auto& fam : findLines(dm)) out.push_back(analyzeFamily(dm, fam.nominal, fam.f0, fam.ks, T));
    return out;
}

std::vector<double> renderMainsHum(const MainsFamily& f, std::size_t frames, double sr, const std::vector<int>* only) {
    std::vector<double> y(frames, 0.0);
    if (f.tones.empty() || f.on.empty() || frames == 0) return y;
    const std::size_t L = f.on.size();
    const double per = sr / f.rate; // samples per value of the working track
    auto firstAtOrAfter = [&](double sec) { return static_cast<std::ptrdiff_t>(std::ceil(sec * sr - 1e-9)); };

    // the stretches between edits, cross-faded over 6 ms
    const Real edit = rampTable(static_cast<int>(0.006 * sr) | 1);
    std::vector<std::ptrdiff_t> bound{0};
    for (double c : f.cuts) bound.push_back(std::max<std::ptrdiff_t>(1, firstAtOrAfter(c)));
    bound.push_back(-1);

    for (const auto& t : f.tones) {
        if (only && std::find(only->begin(), only->end(), t.harmonic) == only->end()) continue;
        if (t.amp.size() != L || t.phase.size() != L) continue;
        const auto si = static_cast<std::size_t>(t.stretch);
        if (si + 1 >= bound.size()) continue;
        const std::ptrdiff_t from = bound[si], to = bound[si + 1];
        const bool whole = bound.size() == 2;
        const double w0 = kTwoPi * static_cast<double>(t.harmonic) * f.f0 / sr; // radians per sample
        for (std::size_t j = 0;; ++j) {
            const auto i0 = static_cast<std::size_t>(std::ceil(static_cast<double>(j) * per - 1e-9));
            if (i0 >= frames) break;
            const std::size_t i1 = std::min(frames, static_cast<std::size_t>(std::ceil(static_cast<double>(j + 1) * per - 1e-9)));
            const std::size_t ja = std::min(j, L - 1), jb = std::min(j + 1, L - 1);
            const double a0 = t.amp[ja], da = (t.amp[jb] - a0) / per, p0 = t.phase[ja], dp = (t.phase[jb] - p0) / per;
            const double u0 = static_cast<double>(i0) - static_cast<double>(j) * per;
            cplx c = std::polar(1.0, std::fmod(w0 * static_cast<double>(i0), kTwoPi) + p0 + dp * u0);
            const cplx rot = std::polar(1.0, w0 + dp);
            double a = a0 + da * u0;
            for (std::size_t i = i0; i < i1; ++i) {
                y[i] += (whole ? 1.0 : softShare(edit, from, to, static_cast<std::ptrdiff_t>(i))) * a * c.real();
                c *= rot;
                a += da;
            }
        }
    }

    // only where the hum sounds: off in rests and short gaps, with 20 ms fades
    Mask g(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        const double pos = static_cast<double>(i) / per;
        const auto j = static_cast<std::size_t>(pos);
        if (j + 1 >= L) { g[i] = f.on[L - 1] > 0.5f; continue; }
        const double u = pos - static_cast<double>(j);
        g[i] = (1.0 - u) * f.on[j] + u * f.on[j + 1] > 0.5;
    }
    for (const auto& [a, b] : f.gaps) {
        const auto p = static_cast<std::size_t>(std::max(0.0, a - 0.01) * sr), q = std::min(frames, static_cast<std::size_t>((b + 0.01) * sr));
        for (std::size_t i = p; i < q; ++i) g[i] = 0;
    }
    const Real fade = rampTable(static_cast<int>(0.02 * sr) | 1);
    const auto reach = static_cast<std::ptrdiff_t>(fade.size() / 2) + 1, n = static_cast<std::ptrdiff_t>(frames);
    std::vector<float> gate(frames, 0.0f);
    for (const auto& [a, b] : runsOf(g)) {
        const auto from = static_cast<std::ptrdiff_t>(a), to = b == frames ? -1 : static_cast<std::ptrdiff_t>(b);
        const std::ptrdiff_t lo = std::max<std::ptrdiff_t>(0, from - reach), hi = to < 0 ? n : std::min(n, to + reach);
        for (std::ptrdiff_t i = lo; i < hi; ++i) gate[static_cast<std::size_t>(i)] += static_cast<float>(softShare(fade, from, to, i));
    }
    for (std::size_t i = 0; i < frames; ++i) y[i] *= static_cast<double>(gate[i]);
    return y;
}

} // namespace cw::hum
