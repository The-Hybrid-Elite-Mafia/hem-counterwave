#include "tests/qa_harness/SignalMetrics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace qa {
namespace {
constexpr double kFloorDb = -400.0;
double toDb(double powerRatio) { return powerRatio > 0.0 ? 10.0 * std::log10(powerRatio) : kFloorDb; }

double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    const double q = x * x / 4.0;
    for (int k = 1; k < 60; ++k) {
        term *= q / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
        if (term < 1e-17 * sum) break;
    }
    return sum;
}

// 4x interpolator: 129-tap windowed sinc (Kaiser beta 8), cut-off at the original Nyquist. Built once.
constexpr int kOver = 4, kHalfTaps = 64, kTaps = 2 * kHalfTaps + 1;
const std::array<double, kTaps>& interpolator() {
    static const std::array<double, kTaps> h = [] {
        std::array<double, kTaps> t{};
        const double beta = 8.0, i0b = besselI0(beta);
        for (int j = 0; j < kTaps; ++j) {
            const double m = static_cast<double>(j - kHalfTaps);
            const double xs = m / kOver;
            const double sinc = m == 0.0 ? 1.0 : std::sin(kPi * xs) / (kPi * xs);
            const double r = m / kHalfTaps;
            t[static_cast<std::size_t>(j)] = sinc * besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
        }
        return t;
    }();
    return h;
}

struct Biquad {
    double b0, b1, b2, a1, a2;
};
// ITU-R BS.1770-4 K-weighting for any sample rate (the analogue prototype's published parameters, bilinear transform
// with pre-warping; at 48 kHz this reproduces the coefficients printed in the Recommendation).
std::array<Biquad, 2> kWeighting(double fs) {
    std::array<Biquad, 2> k{};
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan(kPi * f0 / fs), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        k[0] = {(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0, 2.0 * (K * K - 1.0) / a0,
                (1.0 - K / Q + K * K) / a0};
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan(kPi * f0 / fs), a0 = 1.0 + K / Q + K * K;
        k[1] = {1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
    return k;
}

std::vector<double> filterK(const std::vector<float>& x, double fs) {
    const auto k = kWeighting(fs);
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) y[i] = x[i];
    for (const auto& b : k) {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (double& v : y) {
            const double o = b.b0 * v + b.b1 * x1 + b.b2 * x2 - b.a1 * y1 - b.a2 * y2;
            x2 = x1; x1 = v; y2 = y1; y1 = o; v = o;
        }
    }
    return y;
}

std::vector<double> hann(std::size_t n) {
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(n));
    return w;
}
} // namespace

std::size_t nextPow2(std::size_t n) {
    std::size_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

void fft(std::vector<std::complex<double>>& a, bool inverse) {
    const std::size_t n = a.size();
    if (n < 2) return;
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * kPi / static_cast<double>(len) * (inverse ? 1.0 : -1.0);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (std::size_t j = 0; j < len / 2; ++j) {
                // recompute the twiddle exactly every 64 steps so long transforms keep double precision
                if ((j & 63) == 0 && j) w = std::polar(1.0, ang * static_cast<double>(j));
                const auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inverse)
        for (auto& v : a) v /= static_cast<double>(n);
}

double energy(const Signal& x) {
    double s = 0.0;
    for (const auto& c : x.ch)
        for (float v : c) s += static_cast<double>(v) * v;
    return s;
}

double diffEnergy(const Signal& a, const Signal& b) {
    double s = 0.0;
    const int C = std::min(a.channels(), b.channels());
    const std::size_t N = std::min(a.frames(), b.frames());
    for (int c = 0; c < C; ++c)
        for (std::size_t i = 0; i < N; ++i) {
            const double d = static_cast<double>(a[c][i]) - b[c][i];
            s += d * d;
        }
    return s;
}

double rmsDb(const Signal& x) {
    const double n = static_cast<double>(x.frames()) * x.channels();
    return n > 0 ? toDb(energy(x) / n) : kFloorDb;
}

double peakDbfs(const Signal& x) {
    double p = 0.0;
    for (const auto& c : x.ch)
        for (float v : c) p = std::max(p, std::fabs(static_cast<double>(v)));
    return p > 0.0 ? 20.0 * std::log10(p) : kFloorDb;
}

double truePeakDbtp(const Signal& x) {
    const auto& h = interpolator();
    double peak = 0.0;
    for (const auto& c : x.ch) {
        const long N = static_cast<long>(c.size());
        // y[n] = sum_k x[k] h[n - 4k + c], n = 0 .. 4N-1 (the interpolator is centred, so y[4k] == x[k])
        for (long n = 0; n < kOver * N; ++n) {
            double acc = 0.0;
            const long kLo = std::max(0L, (n - kHalfTaps + kOver - 1) / kOver);
            const long kHi = std::min(N - 1, (n + kHalfTaps) / kOver);
            for (long k = kLo; k <= kHi; ++k) acc += static_cast<double>(c[static_cast<std::size_t>(k)]) * h[static_cast<std::size_t>(n - kOver * k + kHalfTaps)];
            peak = std::max(peak, std::fabs(acc));
        }
    }
    return peak > 0.0 ? 20.0 * std::log10(peak) : kFloorDb;
}

double integratedLufs(const Signal& x) {
    const double fs = x.sampleRate;
    const std::size_t block = static_cast<std::size_t>(std::llround(0.4 * fs)), hop = static_cast<std::size_t>(std::llround(0.1 * fs));
    if (x.frames() < block || x.channels() == 0) return -std::numeric_limits<double>::infinity();
    std::vector<std::vector<double>> y;
    for (const auto& c : x.ch) y.push_back(filterK(c, fs));
    // power per block, summed over channels (weights 1.0)
    std::vector<double> z;
    std::vector<std::vector<double>> cum;
    for (const auto& c : y) {
        std::vector<double> s(c.size() + 1, 0.0);
        for (std::size_t i = 0; i < c.size(); ++i) s[i + 1] = s[i] + c[i] * c[i];
        cum.push_back(std::move(s));
    }
    for (std::size_t s = 0; s + block <= x.frames(); s += hop) {
        double p = 0.0;
        for (const auto& c : cum) p += (c[s + block] - c[s]) / static_cast<double>(block);
        z.push_back(p);
    }
    auto loud = [](double p) { return -0.691 + 10.0 * std::log10(std::max(p, 1e-300)); };
    double sum = 0.0;
    std::size_t n = 0;
    for (double p : z)
        if (loud(p) > -70.0) { sum += p; ++n; }
    if (n == 0) return -std::numeric_limits<double>::infinity();
    const double rel = loud(sum / static_cast<double>(n)) - 10.0;
    sum = 0.0;
    n = 0;
    for (double p : z)
        if (loud(p) > -70.0 && loud(p) > rel) { sum += p; ++n; }
    return n ? loud(sum / static_cast<double>(n)) : -std::numeric_limits<double>::infinity();
}

double dcOffset(const Signal& x) {
    double worst = 0.0;
    for (const auto& c : x.ch) {
        double m = 0.0;
        for (float v : c) m += v;
        if (!c.empty()) worst = std::max(worst, std::fabs(m / static_cast<double>(c.size())));
    }
    return worst;
}

double thdnDb(const Signal& x, double f0) {
    double fund = 0.0, resid = 0.0;
    const std::size_t N = x.frames(), a = N / 10, b = N - N / 10;
    const double w = 2.0 * kPi * f0 / x.sampleRate;
    for (const auto& c : x.ch) {
        // normal equations of the 3-parameter fit [sin, cos, 1]
        double S[3][3] = {}, R[3] = {};
        for (std::size_t i = a; i < b; ++i) {
            const double t = static_cast<double>(i), v[3] = {std::sin(w * t), std::cos(w * t), 1.0};
            for (int p = 0; p < 3; ++p) {
                R[p] += v[p] * c[i];
                for (int q = 0; q < 3; ++q) S[p][q] += v[p] * v[q];
            }
        }
        // Gaussian elimination (3x3)
        double M[3][4];
        for (int p = 0; p < 3; ++p) {
            for (int q = 0; q < 3; ++q) M[p][q] = S[p][q];
            M[p][3] = R[p];
        }
        for (int p = 0; p < 3; ++p) {
            int piv = p;
            for (int r = p + 1; r < 3; ++r)
                if (std::fabs(M[r][p]) > std::fabs(M[piv][p])) piv = r;
            for (int q = 0; q < 4; ++q) std::swap(M[p][q], M[piv][q]);
            if (std::fabs(M[p][p]) < 1e-300) return kFloorDb;
            for (int r = 0; r < 3; ++r) {
                if (r == p) continue;
                const double f = M[r][p] / M[p][p];
                for (int q = p; q < 4; ++q) M[r][q] -= f * M[p][q];
            }
        }
        const double cs = M[0][3] / M[0][0], cc = M[1][3] / M[1][1], c0 = M[2][3] / M[2][2];
        for (std::size_t i = a; i < b; ++i) {
            const double t = static_cast<double>(i);
            const double f = cs * std::sin(w * t) + cc * std::cos(w * t);
            const double r = c[i] - f - c0;
            fund += f * f;
            resid += r * r;
        }
    }
    return fund > 0.0 ? toDb(resid / fund) : kFloorDb;
}

double sdrDb(const Signal& ref, const Signal& test) {
    const double e = diffEnergy(ref, test);
    return e > 0.0 ? toDb(energy(ref) / e) : 400.0;
}

double nullResidualDb(const Signal& ref, const Signal& test) {
    const double r = energy(ref);
    return r > 0.0 ? toDb(diffEnergy(ref, test) / r) : kFloorDb;
}

double correlation(const Signal& x) {
    if (x.channels() < 2) return 1.0;
    const auto& L = x[0];
    const auto& R = x[1];
    const double n = static_cast<double>(L.size());
    if (n == 0) return 1.0;
    double ml = 0, mr = 0;
    for (std::size_t i = 0; i < L.size(); ++i) { ml += L[i]; mr += R[i]; }
    ml /= n;
    mr /= n;
    double sll = 0, srr = 0, slr = 0;
    for (std::size_t i = 0; i < L.size(); ++i) {
        const double a = L[i] - ml, b = R[i] - mr;
        sll += a * a;
        srr += b * b;
        slr += a * b;
    }
    if (sll <= 0.0 || srr <= 0.0) return (sll <= 0.0 && srr <= 0.0) ? 1.0 : 0.0;
    return slr / std::sqrt(sll * srr);
}

bool hasNanOrInf(const Signal& x) {
    for (const auto& c : x.ch)
        for (float v : c)
            if (!std::isfinite(v)) return true;
    return false;
}

std::vector<double> barkBandEdgesHz() {
    return {20, 100, 200, 300, 400, 510, 630, 770, 920, 1080, 1270, 1480, 1720, 2000, 2320, 2700, 3150, 3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500};
}

std::vector<double> barkBandPower(const Signal& x) {
    const auto edges = barkBandEdgesHz();
    std::vector<double> band(edges.size() - 1, 0.0);
    const std::size_t n = nextPow2(static_cast<std::size_t>(0.085 * x.sampleRate)), hop = n / 2;
    if (x.frames() == 0) return band;
    const auto w = hann(n);
    std::vector<double> psd(n / 2 + 1, 0.0);
    std::vector<std::complex<double>> buf(n);
    for (const auto& c : x.ch) {
        for (std::size_t s = 0; s < std::max<std::size_t>(1, x.frames()); s += hop) {
            for (std::size_t i = 0; i < n; ++i) buf[i] = s + i < c.size() ? c[s + i] * w[i] : 0.0;
            fft(buf, false);
            for (std::size_t k = 0; k <= n / 2; ++k) psd[k] += std::norm(buf[k]);
            if (s + n >= x.frames()) break;
        }
    }
    for (std::size_t k = 0; k <= n / 2; ++k) {
        const double f = static_cast<double>(k) * x.sampleRate / static_cast<double>(n);
        for (std::size_t b = 0; b + 1 < edges.size(); ++b)
            if (f >= edges[b] && f < edges[b + 1]) { band[b] += psd[k]; break; }
    }
    return band;
}

BarkError barkErrorDb(const Signal& ref, const Signal& test, double fromHz, double toHz) {
    BarkError r;
    const auto edges = barkBandEdgesHz();
    const auto a = barkBandPower(ref), b = barkBandPower(test);
    double total = 0.0;
    for (double v : a) total += v;
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (edges[i + 1] <= fromHz || edges[i] >= toHz || edges[i + 1] > ref.sampleRate / 2.0) continue;
        if (a[i] <= total * 1e-9) continue;
        const double e = std::fabs(10.0 * std::log10(std::max(b[i], 1e-300) / a[i]));
        sum += e;
        ++r.bands;
        if (e > r.maxDb) { r.maxDb = e; r.worstBandHz = 0.5 * (edges[i] + edges[i + 1]); }
    }
    r.meanDb = r.bands ? sum / r.bands : 0.0;
    return r;
}

double loudnessMatchGainDb(const Signal& ref, const Signal& test) {
    const double a = integratedLufs(ref), b = integratedLufs(test);
    if (!std::isfinite(a) || !std::isfinite(b)) return 0.0;
    return a - b;
}

Signal withGainDb(const Signal& x, double gainDb) {
    Signal y = x;
    const double g = std::pow(10.0, gainDb / 20.0);
    for (auto& c : y.ch)
        for (float& v : c) v = static_cast<float>(v * g);
    return y;
}

TransferResult transferFromSweep(const Signal& in, const Signal& out, double /*f1*/, double /*f2*/, double fromHz, double toHz) {
    TransferResult r;
    if (bitIdentical(in, out)) return r;
    const std::size_t n = nextPow2(2 * in.frames());
    std::vector<std::complex<double>> X(n), Y(n);
    for (std::size_t i = 0; i < in.frames(); ++i) { X[i] = in[0][i]; Y[i] = out[0][i]; }
    fft(X, false);
    fft(Y, false);
    double maxX = 0.0;
    for (const auto& v : X) maxX = std::max(maxX, std::norm(v));
    const double eps = maxX * 1e-10; // Kirkeby regularisation
    std::vector<std::complex<double>> H(n), h(n);
    for (std::size_t k = 0; k < n; ++k) H[k] = Y[k] * std::conj(X[k]) / (std::norm(X[k]) + eps);
    h = H;
    fft(h, true);
    std::size_t pk = 0;
    for (std::size_t i = 0; i < n; ++i)
        if (std::abs(h[i]) > std::abs(h[pk])) pk = i;
    r.latencySamples = static_cast<double>(pk > n / 2 ? static_cast<long>(pk) - static_cast<long>(n) : static_cast<long>(pk));
    // 1/6-octave smoothed magnitude and group delay in the band
    const double fs = in.sampleRate;
    auto bin = [&](double f) { return static_cast<std::size_t>(std::llround(f / fs * static_cast<double>(n))); };
    auto magAt = [&](double f) {
        const std::size_t a = bin(f * std::pow(2.0, -1.0 / 12.0)), b = std::max(a + 1, bin(f * std::pow(2.0, 1.0 / 12.0)));
        double s = 0.0;
        for (std::size_t k = a; k < b; ++k) s += std::norm(H[k]);
        return 10.0 * std::log10(std::max(s / static_cast<double>(b - a), 1e-300));
    };
    const double ref = magAt(1000.0);
    double gdMin = 1e300, gdMax = -1e300;
    for (double f = std::max(fromHz, 20.0); f <= std::min(toHz, 0.45 * fs); f *= std::pow(2.0, 1.0 / 6.0)) {
        r.magDevDb = std::max(r.magDevDb, std::fabs(magAt(f) - ref));
        const std::size_t k = bin(f);
        if (k == 0 || k + 1 >= n / 2) continue;
        // group delay from the phase slope across +-4 bins, after removing the bulk latency
        const double dw = 2.0 * kPi * 8.0 / static_cast<double>(n);
        const double ph = std::arg(H[k + 4] * std::conj(H[k - 4]));
        const double gd = -ph / dw / fs * 1000.0 - r.latencySamples / fs * 1000.0;
        gdMin = std::min(gdMin, gd);
        gdMax = std::max(gdMax, gd);
    }
    r.groupDelaySpreadMs = gdMax > gdMin ? gdMax - gdMin : 0.0;
    return r;
}

double twinToneImdDb(const Signal& x, double f1, double f2) {
    if (x.frames() < 64) return kFloorDb;
    std::size_t n = nextPow2(x.frames());
    if (n > x.frames()) n /= 2;
    std::vector<std::complex<double>> X(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = 2.0 * kPi * static_cast<double>(i) / static_cast<double>(n);
        const double w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
        X[i] = x[0][i] * w;
    }
    fft(X, false);
    const double fs = x.sampleRate;
    auto level = [&](double f) {
        if (f <= 0.0 || f >= fs / 2.0) return 0.0;
        const long k = std::lround(f / fs * static_cast<double>(n));
        double m = 0.0;
        for (long j = k - 4; j <= k + 4; ++j)
            if (j > 0 && j < static_cast<long>(n / 2)) m = std::max(m, std::norm(X[static_cast<std::size_t>(j)]));
        return m;
    };
    const double tones = 0.5 * (level(f1) + level(f2));
    const double prod = std::max({level(f2 - f1), level(2 * f1 - f2), level(2 * f2 - f1)});
    return tones > 0.0 ? toDb(prod / tones) : kFloorDb;
}

long bestLag(const Signal& a, const Signal& b, long maxLag) {
    const std::size_t n = nextPow2(a.frames() + b.frames());
    std::vector<std::complex<double>> A(n), B(n);
    for (std::size_t i = 0; i < a.frames(); ++i) A[i] = a[0][i];
    for (std::size_t i = 0; i < b.frames(); ++i) B[i] = b[0][i];
    fft(A, false);
    fft(B, false);
    for (std::size_t k = 0; k < n; ++k) A[k] = std::conj(A[k]) * B[k];
    fft(A, true);
    long best = 0;
    double bv = -1e300;
    for (long l = -maxLag; l <= maxLag; ++l) {
        const auto idx = static_cast<std::size_t>(l >= 0 ? l : static_cast<long>(n) + l);
        if (A[idx].real() > bv) { bv = A[idx].real(); best = l; }
    }
    return best;
}

// ---- independent warble meter ----
// Lock-in: A held test note's exact phase is known (f0, its vibrato), so each harmonic is shifted to 0 Hz with the
// UNDAMAGED note's own phase and low-passed (25 ms Hann). What is left turning is the damage: rms frequency error in
// cents, median over harmonics 2..16. Vibrato that a repair flattens shows up here as error too.
double lockInCents(const Signal& y, double f0, double vibCents) {
    const double fs = y.sampleRate;
    auto frames = [fs](double sec) { return static_cast<std::size_t>(std::llround(sec * fs)); };
    const std::size_t N = y.frames(), W = frames(0.025), hop = frames(0.004);
    std::vector<double> phi(N), win(W);
    double p = 0.0;
    for (std::size_t i = 0; i < N; ++i) {
        p += 2.0 * kPi * f0 * std::pow(2.0, vibCents / 1200.0 * std::sin(2.0 * kPi * 5.2 * static_cast<double>(i) / fs)) / fs;
        phi[i] = p;
    }
    for (std::size_t i = 0; i < W; ++i) win[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (static_cast<double>(i) + 0.5) / static_cast<double>(W));
    std::vector<double> per;
    for (int h = 2; h <= 16; ++h) {
        std::complex<double> prev{0.0, 0.0};
        double s = 0.0;
        std::size_t n = 0;
        for (std::size_t a = frames(0.3); a + W + frames(0.3) < N; a += hop) {
            std::complex<double> z{0.0, 0.0};
            for (std::size_t i = 0; i < W; ++i) z += win[i] * static_cast<double>(y[0][a + i]) * std::polar(1.0, -h * phi[a + i]);
            if (std::abs(prev) > 0.0 && std::abs(z) > 0.0) {
                const double hz = std::arg(z * std::conj(prev)) / (2.0 * kPi * static_cast<double>(hop) / fs);
                const double cents = 1200.0 * std::log2(std::max(0.5, 1.0 + hz / (h * f0)));
                s += cents * cents;
                ++n;
            }
            prev = z;
        }
        per.push_back(std::sqrt(s / static_cast<double>(std::max<std::size_t>(1, n))));
    }
    std::nth_element(per.begin(), per.begin() + static_cast<long>(per.size() / 2), per.end());
    return per[per.size() / 2];
}


} // namespace qa
