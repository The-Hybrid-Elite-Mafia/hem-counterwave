#include "core/validation/Validation.h"

#include "core/numerics/Stft.h"
#include "core/project/Sha256.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <numbers>
#include <numeric>
#include <random>
#include <sstream>

namespace cw::validation {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::vector<double> monoOf(const AudioBuffer& x) {
    std::vector<double> m(x.frames(), 0.0);
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) m[i] += x.channel(c)[i];
    const double g = 1.0 / std::max(1, x.channels());
    for (double& v : m) v *= g;
    return m;
}

std::vector<double> hann(std::size_t n) {
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    return w;
}

// Magnitude-squared spectrogram (frames x bins) of one channel; frame t starts at t * hop (zero padded at the end).
std::vector<double> powerSpec(const std::vector<double>& x, std::size_t n, std::size_t hop, std::size_t& frames) {
    const stft::FftPlan plan(n);
    const auto w = hann(n);
    const std::size_t K = n / 2 + 1;
    frames = x.size() >= n ? (x.size() - n) / hop + 1 : 1;
    std::vector<double> P(frames * K, 0.0);
    std::vector<std::complex<double>> buf(n);
    for (std::size_t t = 0; t < frames; ++t) {
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t s = t * hop + i;
            buf[i] = {s < x.size() ? x[s] * w[i] : 0.0, 0.0};
        }
        plan.forward(buf);
        for (std::size_t k = 0; k < K; ++k) P[t * K + k] = std::norm(buf[k]);
    }
    return P;
}

// Biquad helpers for the loudness meter.
struct Bq {
    double b0, b1, b2, a1, a2;
};
void runBq(std::vector<double>& x, const Bq& q) {
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (double& v : x) {
        const double y = q.b0 * v + q.b1 * x1 + q.b2 * x2 - q.a1 * y1 - q.a2 * y2;
        x2 = x1;
        x1 = v;
        y2 = y1;
        y1 = y;
        v = y;
    }
}

std::string jsonEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) >= 0x20) o += c;
    }
    return o;
}

} // namespace

// ---------------------------------------------------------------- reference metrics

double mse(const AudioBuffer& ref, const AudioBuffer& test) {
    double s = 0.0;
    std::size_t n = 0;
    for (int c = 0; c < ref.channels(); ++c)
        for (std::size_t i = 0; i < ref.frames(); ++i) {
            const double d = ref.channel(c)[i] - test.channel(c)[i];
            s += d * d;
            ++n;
        }
    return n ? s / static_cast<double>(n) : 0.0;
}

double sdrDb(const AudioBuffer& ref, const AudioBuffer& test) {
    double num = 0.0, den = 0.0;
    for (int c = 0; c < ref.channels(); ++c)
        for (std::size_t i = 0; i < ref.frames(); ++i) {
            const double d = ref.channel(c)[i] - test.channel(c)[i];
            num += ref.channel(c)[i] * ref.channel(c)[i];
            den += d * d;
        }
    if (den <= 0.0) return 400.0;
    if (num <= 0.0) return -400.0;
    return 10.0 * std::log10(num / den);
}

double siSdrDb(const AudioBuffer& ref, const AudioBuffer& test) {
    double acc = 0.0;
    int n = 0;
    for (int c = 0; c < ref.channels(); ++c) {
        const auto& s = ref.channel(c);
        const auto& e = test.channel(c);
        double se = 0.0, ss = 0.0;
        for (std::size_t i = 0; i < s.size(); ++i) { se += s[i] * e[i]; ss += s[i] * s[i]; }
        if (ss <= 0.0) continue;
        const double a = se / ss;
        double t = 0.0, r = 0.0;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const double target = a * s[i];
            t += target * target;
            r += (e[i] - target) * (e[i] - target);
        }
        acc += r > 0.0 ? 10.0 * std::log10(t / r) : 400.0;
        ++n;
    }
    return n ? acc / n : 0.0;
}

double regionSdrDb(const AudioBuffer& ref, const AudioBuffer& test, const std::vector<Region>& regions) {
    double num = 0.0, den = 0.0;
    for (const auto& r : regions) {
        if (r.channel < 0 || r.channel >= ref.channels()) continue;
        const auto& a = ref.channel(r.channel);
        const auto& b = test.channel(r.channel);
        for (std::size_t i = r.start; i < std::min(a.size(), r.start + r.length); ++i) {
            num += a[i] * a[i];
            den += (a[i] - b[i]) * (a[i] - b[i]);
        }
    }
    if (den <= 0.0) return 400.0;
    if (num <= 0.0) return -400.0;
    return 10.0 * std::log10(num / den);
}

double logSpectralDistanceDb(const AudioBuffer& ref, const AudioBuffer& test) {
    double acc = 0.0;
    std::size_t used = 0;
    const std::size_t n = 2048, hop = 512, K = n / 2 + 1;
    for (int c = 0; c < ref.channels(); ++c) {
        std::size_t T = 0, T2 = 0;
        const auto P = powerSpec(ref.channel(c), n, hop, T);
        const auto Q = powerSpec(test.channel(c), n, hop, T2);
        double gmax = 0.0;
        for (double v : P) gmax = std::max(gmax, v);
        for (std::size_t t = 0; t < T; ++t) {
            double fmax = 0.0;
            for (std::size_t k = 0; k < K; ++k) fmax = std::max(fmax, P[t * K + k]);
            if (fmax < 1e-8 * gmax || fmax <= 0.0) continue; // frame holds no signal
            const double floor = 1e-10 * fmax;
            double s = 0.0;
            for (std::size_t k = 0; k < K; ++k) {
                const double d = 10.0 * std::log10(P[t * K + k] + floor) - 10.0 * std::log10(Q[t * K + k] + floor);
                s += d * d;
            }
            acc += std::sqrt(s / static_cast<double>(K));
            ++used;
        }
    }
    return used ? acc / static_cast<double>(used) : 0.0;
}

double spectralConvergence(const AudioBuffer& ref, const AudioBuffer& test) {
    double num = 0.0, den = 0.0;
    for (int c = 0; c < ref.channels(); ++c) {
        std::size_t T = 0, T2 = 0;
        const auto P = powerSpec(ref.channel(c), 2048, 512, T);
        const auto Q = powerSpec(test.channel(c), 2048, 512, T2);
        for (std::size_t i = 0; i < P.size(); ++i) {
            const double d = std::sqrt(P[i]) - std::sqrt(Q[i]);
            num += d * d;
            den += P[i];
        }
    }
    return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

std::vector<double> pitchTrack(const AudioBuffer& x) {
    const double fs = x.sampleRate();
    const auto m = monoOf(x);
    const std::size_t L = static_cast<std::size_t>(std::lround(0.04 * fs)), hop = static_cast<std::size_t>(std::lround(0.01 * fs));
    const std::size_t lagMin = static_cast<std::size_t>(std::floor(fs / 1000.0)), lagMax = static_cast<std::size_t>(std::ceil(fs / 60.0));
    if (m.size() < L + lagMax) return {};
    const std::size_t T = (m.size() - L - lagMax) / hop + 1;
    std::vector<double> f0(T, 0.0);
    double gpk = 0.0;
    for (double v : m) gpk = std::max(gpk, std::fabs(v));
    for (std::size_t t = 0; t < T; ++t) {
        const std::size_t a = t * hop;
        double e0 = 0.0;
        for (std::size_t i = 0; i < L; ++i) e0 += m[a + i] * m[a + i];
        if (e0 < 1e-6 * gpk * gpk * static_cast<double>(L)) continue; // silence
        std::vector<double> r(lagMax + 2, 0.0);
        for (std::size_t lag = lagMin; lag <= lagMax + 1; ++lag) {
            double num = 0.0, el = 0.0;
            for (std::size_t i = 0; i < L; ++i) {
                num += m[a + i] * m[a + i + lag];
                el += m[a + i + lag] * m[a + i + lag];
            }
            r[lag] = el > 0.0 ? num / std::sqrt(e0 * el) : 0.0;
        }
        // first strong peak (avoids octave errors from later, equal peaks)
        double best = 0.0;
        std::size_t bl = 0;
        for (std::size_t lag = lagMin + 1; lag <= lagMax; ++lag)
            if (r[lag] > best) { best = r[lag]; bl = lag; }
        if (best < 0.6 || bl == 0) continue;
        for (std::size_t lag = lagMin + 1; lag <= lagMax; ++lag)
            if (r[lag] >= 0.9 * best && r[lag] >= r[lag - 1] && r[lag] >= r[lag + 1]) { bl = lag; break; }
        const double y0 = r[bl - 1], y1 = r[bl], y2 = r[bl + 1];
        const double den = y0 - 2.0 * y1 + y2;
        const double off = den != 0.0 ? 0.5 * (y0 - y2) / den : 0.0;
        f0[t] = fs / (static_cast<double>(bl) + std::clamp(off, -0.5, 0.5));
    }
    return f0;
}

PitchDeviation pitchDeviation(const AudioBuffer& ref, const AudioBuffer& test) {
    PitchDeviation d;
    const auto a = pitchTrack(ref), b = pitchTrack(test);
    std::vector<double> cents;
    std::size_t voicedRef = 0, lost = 0;
    for (std::size_t t = 0; t < std::min(a.size(), b.size()); ++t) {
        if (a[t] <= 0.0) continue;
        ++voicedRef;
        if (b[t] <= 0.0) { ++lost; continue; }
        cents.push_back(std::fabs(1200.0 * std::log2(b[t] / a[t])));
    }
    d.frames = cents.size();
    d.voicingLoss = voicedRef ? static_cast<double>(lost) / static_cast<double>(voicedRef) : 0.0;
    if (!cents.empty()) {
        std::sort(cents.begin(), cents.end());
        d.medianCents = cents[cents.size() / 2];
        d.p95Cents = cents[static_cast<std::size_t>(0.95 * static_cast<double>(cents.size() - 1))];
    }
    return d;
}

double harmonicTrajectoryDeviationDb(const AudioBuffer& ref, const AudioBuffer& test, std::size_t* framesUsed) {
    const double fs = ref.sampleRate();
    const auto f0 = pitchTrack(ref);
    const auto a = monoOf(ref), b = monoOf(test);
    const std::size_t L = static_cast<std::size_t>(std::lround(0.04 * fs)), hop = static_cast<std::size_t>(std::lround(0.01 * fs));
    std::size_t n = 1;
    while (n < 2 * L) n *= 2;
    const stft::FftPlan plan(n);
    const auto w = hann(L);
    std::vector<std::complex<double>> ba(n), bb(n);
    double acc = 0.0;
    std::size_t cnt = 0, frames = 0;
    for (std::size_t t = 0; t < f0.size(); ++t) {
        if (f0[t] <= 0.0) continue;
        std::fill(ba.begin(), ba.end(), std::complex<double>{});
        std::fill(bb.begin(), bb.end(), std::complex<double>{});
        for (std::size_t i = 0; i < L && t * hop + i < a.size(); ++i) {
            ba[i] = {a[t * hop + i] * w[i], 0.0};
            bb[i] = {b[t * hop + i] * w[i], 0.0};
        }
        plan.forward(ba);
        plan.forward(bb);
        std::vector<double> ha, hb;
        for (int h = 1; h <= 8; ++h) {
            const double k = static_cast<double>(h) * f0[t] * static_cast<double>(n) / fs;
            if (k + 2.0 >= static_cast<double>(n / 2)) break;
            const std::size_t kc = static_cast<std::size_t>(std::lround(k));
            double pa = 0.0, pb = 0.0;
            for (std::size_t j = kc - 2; j <= kc + 2; ++j) {
                pa = std::max(pa, std::norm(ba[j]));
                pb = std::max(pb, std::norm(bb[j]));
            }
            ha.push_back(pa);
            hb.push_back(pb);
        }
        if (ha.empty()) continue;
        const double mx = *std::max_element(ha.begin(), ha.end());
        if (!(mx > 0.0)) continue;
        bool used = false;
        for (std::size_t h = 0; h < ha.size(); ++h) {
            if (ha[h] < 1e-6 * mx) continue;
            const double d = 10.0 * std::log10((hb[h] + 1e-12 * mx) / (ha[h] + 1e-12 * mx));
            acc += d * d;
            ++cnt;
            used = true;
        }
        frames += used;
    }
    if (framesUsed) *framesUsed = frames;
    return cnt ? std::sqrt(acc / static_cast<double>(cnt)) : 0.0;
}

namespace {
// Autocorrelation LPC (Levinson-Durbin), own implementation for the validation subsystem.
std::vector<double> lpc(const std::vector<double>& x, int order) {
    std::vector<double> r(static_cast<std::size_t>(order) + 1, 0.0);
    for (int k = 0; k <= order; ++k)
        for (std::size_t i = static_cast<std::size_t>(k); i < x.size(); ++i) r[static_cast<std::size_t>(k)] += x[i] * x[i - static_cast<std::size_t>(k)];
    if (r[0] <= 0.0) return {};
    r[0] *= 1.0 + 1e-9;
    std::vector<double> a(static_cast<std::size_t>(order) + 1, 0.0), tmp;
    a[0] = 1.0;
    double err = r[0];
    for (int i = 1; i <= order; ++i) {
        double acc = r[static_cast<std::size_t>(i)];
        for (int j = 1; j < i; ++j) acc += a[static_cast<std::size_t>(j)] * r[static_cast<std::size_t>(i - j)];
        const double k = -acc / err;
        tmp = a;
        for (int j = 1; j < i; ++j) a[static_cast<std::size_t>(j)] = tmp[static_cast<std::size_t>(j)] + k * tmp[static_cast<std::size_t>(i - j)];
        a[static_cast<std::size_t>(i)] = k;
        err *= 1.0 - k * k;
        if (err <= 0.0) return {};
    }
    return a;
}
} // namespace

double formantDeviationDb(const AudioBuffer& ref, const AudioBuffer& test) {
    const double fs = ref.sampleRate();
    const auto f0 = pitchTrack(ref);
    const auto a = monoOf(ref), b = monoOf(test);
    const std::size_t L = static_cast<std::size_t>(std::lround(0.04 * fs)), hop = static_cast<std::size_t>(std::lround(0.01 * fs));
    const int order = std::min(24, 2 + static_cast<int>(fs / 1000.0));
    const auto w = hann(L);
    std::vector<double> freqs(64);
    for (std::size_t i = 0; i < 64; ++i) freqs[i] = 200.0 * std::pow(5000.0 / 200.0, static_cast<double>(i) / 63.0);
    auto envelope = [&](const std::vector<double>& coef) {
        std::vector<double> e(64);
        for (std::size_t i = 0; i < 64; ++i) {
            std::complex<double> s{0.0, 0.0};
            const double om = 2.0 * std::numbers::pi * freqs[i] / fs;
            for (std::size_t k = 0; k < coef.size(); ++k) s += coef[k] * std::polar(1.0, -om * static_cast<double>(k));
            e[i] = -20.0 * std::log10(std::max(std::abs(s), 1e-12));
        }
        const double mean = std::accumulate(e.begin(), e.end(), 0.0) / 64.0;
        for (double& v : e) v -= mean;
        return e;
    };
    double acc = 0.0;
    std::size_t frames = 0;
    std::vector<double> fa(L), fb(L);
    for (std::size_t t = 0; t < f0.size(); ++t) {
        if (f0[t] <= 0.0) continue;
        for (std::size_t i = 0; i < L; ++i) {
            const std::size_t s = t * hop + i;
            // pre-emphasis then window
            const double pa = s < a.size() ? a[s] - (s ? 0.97 * a[s - 1] : 0.0) : 0.0;
            const double pb = s < b.size() ? b[s] - (s ? 0.97 * b[s - 1] : 0.0) : 0.0;
            fa[i] = pa * w[i];
            fb[i] = pb * w[i];
        }
        const auto ca = lpc(fa, order), cb = lpc(fb, order);
        if (ca.empty() || cb.empty()) continue;
        const auto ea = envelope(ca), eb = envelope(cb);
        double s = 0.0;
        for (std::size_t i = 0; i < 64; ++i) s += (ea[i] - eb[i]) * (ea[i] - eb[i]);
        acc += std::sqrt(s / 64.0);
        ++frames;
    }
    return frames >= 10 ? acc / static_cast<double>(frames) : kNaN;
}

std::vector<std::size_t> onsets(const AudioBuffer& x) {
    const double fs = x.sampleRate();
    const std::size_t step = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.001 * fs)));
    const std::size_t N = x.frames(), M = N / step;
    std::vector<double> e(M, 0.0);
    for (int c = 0; c < x.channels(); ++c) {
        const auto& v = x.channel(c);
        for (std::size_t m = 0; m < M; ++m) {
            double s = 0.0;
            for (std::size_t i = m * step; i < (m + 1) * step; ++i) {
                const double d = i ? v[i] - v[i - 1] : v[i];
                s += d * d;
            }
            e[m] += s;
        }
    }
    std::vector<double> rise(M, 0.0);
    for (std::size_t m = 3; m < M; ++m) rise[m] = std::max(0.0, std::sqrt(e[m]) - std::sqrt(e[m - 3]));
    std::vector<double> sorted = rise;
    std::sort(sorted.begin(), sorted.end());
    const double med = sorted.empty() ? 0.0 : sorted[sorted.size() / 2];
    const double mx = sorted.empty() ? 0.0 : sorted.back();
    const double gate = std::max(4.0 * med, mx * 0.0316); // within 30 dB of the largest rise
    std::vector<std::size_t> out;
    std::size_t last = 0;
    bool any = false;
    for (std::size_t m = 4; m + 1 < M; ++m) {
        if (!(rise[m] > gate && rise[m] >= rise[m - 1] && rise[m] > rise[m + 1])) continue;
        if (any && m - last < 30) continue; // at most one onset per 30 ms
        out.push_back(m * step);
        last = m;
        any = true;
    }
    return out;
}

TransientTiming transientTiming(const AudioBuffer& ref, const AudioBuffer& test, double toleranceMs) {
    TransientTiming r;
    const auto a = onsets(ref), b = onsets(test);
    const double fs = ref.sampleRate();
    const auto tol = static_cast<long long>(std::lround(toleranceMs * 1e-3 * fs));
    r.refOnsets = a.size();
    std::vector<char> used(b.size(), 0);
    double sum = 0.0;
    for (std::size_t on : a) {
        long long best = tol + 1;
        std::size_t bi = 0;
        for (std::size_t j = 0; j < b.size(); ++j) {
            if (used[j]) continue;
            const long long d = std::llabs(static_cast<long long>(b[j]) - static_cast<long long>(on));
            if (d < best) { best = d; bi = j; }
        }
        if (best <= tol) {
            used[bi] = 1;
            ++r.matched;
            const double ms = 1000.0 * static_cast<double>(best) / fs;
            sum += ms;
            r.maxAbsOffsetMs = std::max(r.maxAbsOffsetMs, ms);
        }
    }
    r.extra = static_cast<std::size_t>(std::count(used.begin(), used.end(), 0));
    r.meanAbsOffsetMs = r.matched ? sum / static_cast<double>(r.matched) : 0.0;
    r.missedShare = a.empty() ? 0.0 : 1.0 - static_cast<double>(r.matched) / static_cast<double>(a.size());
    return r;
}

double stereoCoherenceDeviation(const AudioBuffer& ref, const AudioBuffer& test) {
    if (ref.channels() != 2) return 0.0;
    const double fs = ref.sampleRate();
    const std::size_t n = 2048, hop = 1024, K = n / 2 + 1;
    const stft::FftPlan plan(n);
    const auto w = hann(n);
    std::array<std::array<double, 6>, 5> g{}; // groups 0-3 + broadband
    std::vector<std::complex<double>> x0(n), x1(n), y0(n), y1(n);
    const std::size_t T = ref.frames() >= n ? (ref.frames() - n) / hop + 1 : 1;
    for (std::size_t t = 0; t < T; ++t) {
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t s = t * hop + i;
            const bool in = s < ref.frames();
            x0[i] = {in ? ref.channel(0)[s] * w[i] : 0.0, 0.0};
            x1[i] = {in ? ref.channel(1)[s] * w[i] : 0.0, 0.0};
            y0[i] = {in ? test.channel(0)[s] * w[i] : 0.0, 0.0};
            y1[i] = {in ? test.channel(1)[s] * w[i] : 0.0, 0.0};
        }
        plan.forward(x0);
        plan.forward(x1);
        plan.forward(y0);
        plan.forward(y1);
        for (std::size_t k = 1; k < K; ++k) {
            const double hz = static_cast<double>(k) * fs / static_cast<double>(n);
            const std::size_t grp = hz < 250.0 ? 0 : hz < 2000.0 ? 1 : hz < 8000.0 ? 2 : 3;
            for (std::size_t gi : {grp, std::size_t{4}}) {
                auto& q = g[gi];
                q[0] += std::norm(x0[k]);
                q[1] += std::norm(x1[k]);
                q[2] += std::real(x0[k] * std::conj(x1[k]));
                q[3] += std::norm(y0[k]);
                q[4] += std::norm(y1[k]);
                q[5] += std::real(y0[k] * std::conj(y1[k]));
            }
        }
    }
    double worst = 0.0;
    const double tot = g[4][0] + g[4][1];
    for (const auto& q : g) {
        if (q[0] + q[1] < 1e-6 * tot || q[0] <= 0.0 || q[1] <= 0.0 || q[3] <= 0.0 || q[4] <= 0.0) continue;
        const double cx = q[2] / std::sqrt(q[0] * q[1]), cy = q[5] / std::sqrt(q[3] * q[4]);
        worst = std::max(worst, std::fabs(cy - cx));
    }
    return worst;
}

double loudnessLufs(const AudioBuffer& x) {
    const double fs = x.sampleRate();
    // ITU-R BS.1770-4 K-weighting, bilinear transform with pre-warping
    Bq shelf{}, hp{};
    {
        const double G = 3.999843853973347, Q = 0.7071752369554196, fc = 1681.974450955533;
        const double K = std::tan(std::numbers::pi * fc / fs), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        shelf = {(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0, 2.0 * (K * K - 1.0) / a0,
                 (1.0 - K / Q + K * K) / a0};
    }
    {
        const double Q = 0.5003270373238773, fc = 38.13547087602444;
        const double K = std::tan(std::numbers::pi * fc / fs), a0 = 1.0 + K / Q + K * K;
        hp = {1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
    const std::size_t blk = static_cast<std::size_t>(std::lround(0.4 * fs)), hop = static_cast<std::size_t>(std::lround(0.1 * fs));
    if (x.frames() < blk) return -70.0;
    const std::size_t B = (x.frames() - blk) / hop + 1;
    std::vector<double> z(B, 0.0);
    for (int c = 0; c < x.channels(); ++c) {
        std::vector<double> v = x.channel(c);
        runBq(v, shelf);
        runBq(v, hp);
        std::vector<double> pre(v.size() + 1, 0.0);
        for (std::size_t i = 0; i < v.size(); ++i) pre[i + 1] = pre[i] + v[i] * v[i];
        for (std::size_t b = 0; b < B; ++b) z[b] += (pre[b * hop + blk] - pre[b * hop]) / static_cast<double>(blk);
    }
    auto L = [](double ms) { return ms > 0.0 ? -0.691 + 10.0 * std::log10(ms) : -400.0; };
    double s = 0.0;
    std::size_t n = 0;
    for (double v : z)
        if (L(v) > -70.0) { s += v; ++n; }
    if (!n) return -70.0;
    const double rel = L(s / static_cast<double>(n)) - 10.0;
    s = 0.0;
    n = 0;
    for (double v : z)
        if (L(v) > -70.0 && L(v) > rel) { s += v; ++n; }
    return n ? L(s / static_cast<double>(n)) : -70.0;
}

double truePeakDbtp(const AudioBuffer& x) {
    // 4x oversampling: 48-tap Kaiser-windowed (beta 8) sinc per phase.
    constexpr int R = 4, H = 12; // taps per phase = 2H
    std::array<std::array<double, 2 * H>, R> h{};
    auto bessel0 = [](double v) {
        double s = 1.0, t = 1.0;
        for (int k = 1; k < 40; ++k) {
            t *= (v / (2.0 * k)) * (v / (2.0 * k));
            s += t;
        }
        return s;
    };
    const double beta = 8.0;
    for (int p = 0; p < R; ++p)
        for (int j = 0; j < 2 * H; ++j) {
            const double tpos = static_cast<double>(j - H + 1) - static_cast<double>(p) / R; // sample offset
            const double sinc = std::fabs(tpos) < 1e-12 ? 1.0 : std::sin(std::numbers::pi * tpos) / (std::numbers::pi * tpos);
            const double u = tpos / static_cast<double>(H);
            const double win = std::fabs(u) <= 1.0 ? bessel0(beta * std::sqrt(1.0 - u * u)) / bessel0(beta) : 0.0;
            h[static_cast<std::size_t>(p)][static_cast<std::size_t>(j)] = sinc * win;
        }
    double peak = 0.0;
    for (int c = 0; c < x.channels(); ++c) {
        const auto& v = x.channel(c);
        const long long N = static_cast<long long>(v.size());
        for (long long i = 0; i < N; ++i) {
            peak = std::max(peak, std::fabs(v[static_cast<std::size_t>(i)]));
            for (int p = 1; p < R; ++p) {
                double s = 0.0;
                for (int j = 0; j < 2 * H; ++j) {
                    const long long k = i - H + 1 + j;
                    if (k >= 0 && k < N) s += v[static_cast<std::size_t>(k)] * h[static_cast<std::size_t>(p)][static_cast<std::size_t>(j)];
                }
                peak = std::max(peak, std::fabs(s));
            }
        }
    }
    return peak > 0.0 ? 20.0 * std::log10(peak) : -400.0;
}

// ---------------------------------------------------------------- detection scoring

DetectionScore scoreDetections(const std::vector<Region>& truth, const std::vector<Region>& detected, std::size_t tol) {
    DetectionScore s;
    s.truths = truth.size();
    s.detections = detected.size();
    auto touches = [tol](const Region& a, const Region& b) {
        if (a.channel != b.channel) return false;
        const std::size_t a0 = a.start > tol ? a.start - tol : 0, a1 = a.start + a.length + tol;
        return b.start < a1 && b.start + std::max<std::size_t>(1, b.length) > a0;
    };
    std::vector<char> hit(truth.size(), 0);
    for (const auto& d : detected) {
        bool tp = false;
        for (std::size_t i = 0; i < truth.size(); ++i)
            if (touches(truth[i], d)) { tp = true; hit[i] = 1; }
        s.truePositives += tp;
    }
    s.found = static_cast<std::size_t>(std::count(hit.begin(), hit.end(), 1));
    s.precision = s.detections ? static_cast<double>(s.truePositives) / static_cast<double>(s.detections) : 1.0;
    s.recall = s.truths ? static_cast<double>(s.found) / static_cast<double>(s.truths) : 1.0;
    s.f1 = s.precision + s.recall > 0.0 ? 2.0 * s.precision * s.recall / (s.precision + s.recall) : 0.0;
    return s;
}

DetectionScore scoreLines(const std::vector<double>& truthHz, const std::vector<double>& detectedHz, double tolHz) {
    DetectionScore s;
    s.truths = truthHz.size();
    s.detections = detectedHz.size();
    std::vector<char> hit(truthHz.size(), 0);
    for (double d : detectedHz) {
        bool tp = false;
        for (std::size_t i = 0; i < truthHz.size(); ++i)
            if (std::fabs(truthHz[i] - d) <= tolHz) { tp = true; hit[i] = 1; }
        s.truePositives += tp;
    }
    s.found = static_cast<std::size_t>(std::count(hit.begin(), hit.end(), 1));
    s.precision = s.detections ? static_cast<double>(s.truePositives) / static_cast<double>(s.detections) : 1.0;
    s.recall = s.truths ? static_cast<double>(s.found) / static_cast<double>(s.truths) : 1.0;
    s.f1 = s.precision + s.recall > 0.0 ? 2.0 * s.precision * s.recall / (s.precision + s.recall) : 0.0;
    return s;
}

OutsideChange changesOutside(const AudioBuffer& clean, const AudioBuffer& corrupted, const AudioBuffer& restored,
                             const std::vector<Region>& truth, std::size_t guard) {
    OutsideChange o;
    std::vector<std::vector<char>> inside(static_cast<std::size_t>(clean.channels()), std::vector<char>(clean.frames(), 0));
    for (const auto& r : truth) {
        if (r.channel < 0 || r.channel >= clean.channels()) continue;
        const std::size_t a = r.start > guard ? r.start - guard : 0, b = std::min(clean.frames(), r.start + r.length + guard);
        for (std::size_t i = a; i < b; ++i) inside[static_cast<std::size_t>(r.channel)][i] = 1;
    }
    double e = 0.0, ce = 0.0;
    std::size_t outsideN = 0;
    for (int c = 0; c < clean.channels(); ++c)
        for (std::size_t i = 0; i < clean.frames(); ++i) {
            ce += clean.channel(c)[i] * clean.channel(c)[i];
            if (inside[static_cast<std::size_t>(c)][i]) continue;
            ++outsideN;
            const double d = restored.channel(c)[i] - corrupted.channel(c)[i];
            if (d != 0.0) {
                ++o.samples;
                e += d * d;
            }
        }
    o.sampleShare = outsideN ? static_cast<double>(o.samples) / static_cast<double>(outsideN) : 0.0;
    o.energyDbReClean = e > 0.0 && ce > 0.0 ? 10.0 * std::log10(e / ce) : -400.0;
    return o;
}

double correctionEnergyDb(const AudioBuffer& corrupted, const AudioBuffer& restored) {
    double num = 0.0, den = 0.0;
    for (int c = 0; c < corrupted.channels(); ++c)
        for (std::size_t i = 0; i < corrupted.frames(); ++i) {
            const double d = restored.channel(c)[i] - corrupted.channel(c)[i];
            num += d * d;
            den += corrupted.channel(c)[i] * corrupted.channel(c)[i];
        }
    if (num <= 0.0) return -400.0;
    return den > 0.0 ? 10.0 * std::log10(num / den) : 400.0;
}

std::size_t nonFiniteSamples(const AudioBuffer& x) {
    std::size_t n = 0;
    for (int c = 0; c < x.channels(); ++c)
        for (double v : x.channel(c)) n += !std::isfinite(v);
    return n;
}

// ---------------------------------------------------------------- statistics

Summary summarize(const std::vector<double>& in, std::uint64_t seed) {
    Summary s;
    std::vector<double> v;
    for (double x : in)
        if (std::isfinite(x)) v.push_back(x);
    s.n = v.size();
    if (v.empty()) {
        s.mean = s.median = s.sd = s.min = s.max = s.ciLow = s.ciHigh = kNaN;
        return s;
    }
    std::vector<double> sorted = v;
    std::sort(sorted.begin(), sorted.end());
    s.min = sorted.front();
    s.max = sorted.back();
    s.median = sorted.size() % 2 ? sorted[sorted.size() / 2] : 0.5 * (sorted[sorted.size() / 2 - 1] + sorted[sorted.size() / 2]);
    s.mean = std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size());
    double ss = 0.0;
    for (double x : v) ss += (x - s.mean) * (x - s.mean);
    s.sd = v.size() > 1 ? std::sqrt(ss / static_cast<double>(v.size() - 1)) : 0.0;
    // percentile bootstrap of the mean
    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<std::size_t> pick(0, v.size() - 1);
    std::vector<double> means(2000);
    for (auto& m : means) {
        double acc = 0.0;
        for (std::size_t i = 0; i < v.size(); ++i) acc += v[pick(rng)];
        m = acc / static_cast<double>(v.size());
    }
    std::sort(means.begin(), means.end());
    s.ciLow = means[49];    // 2.5th percentile of 2000
    s.ciHigh = means[1949]; // 97.5th
    return s;
}

namespace {
double normalSf(double z) { return 0.5 * std::erfc(z / std::sqrt(2.0)); }
double binomTwoSided(std::size_t k, std::size_t n) {
    // exact two-sided sign test: 2 * P(X <= min(k, n-k)), X ~ Bin(n, 1/2), capped at 1
    if (n == 0) return 1.0;
    const std::size_t m = std::min(k, n - k);
    double p = 0.0;
    double logc = 0.0; // log C(n, 0)
    for (std::size_t i = 0; i <= m; ++i) {
        if (i > 0) logc += std::log(static_cast<double>(n - i + 1)) - std::log(static_cast<double>(i));
        p += std::exp(logc - static_cast<double>(n) * std::log(2.0));
    }
    return std::min(1.0, 2.0 * p);
}
} // namespace

Paired pairedCompare(const std::vector<double>& a, const std::vector<double>& b, std::uint64_t seed) {
    Paired P;
    std::vector<double> d;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        if (std::isfinite(a[i]) && std::isfinite(b[i])) d.push_back(b[i] - a[i]);
    P.n = d.size();
    P.diff = summarize(d, seed);
    std::vector<std::pair<double, int>> nz; // |d|, sign
    for (double x : d) {
        if (x > 0) { ++P.positive; nz.push_back({x, 1}); }
        else if (x < 0) { ++P.negative; nz.push_back({-x, -1}); }
        else ++P.zero;
    }
    P.signP = binomTwoSided(P.positive, P.positive + P.negative);
    const std::size_t n = nz.size();
    if (n == 0) return P;
    std::sort(nz.begin(), nz.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    double wPlus = 0.0, tieTerm = 0.0;
    for (std::size_t i = 0; i < n;) {
        std::size_t j = i;
        while (j < n && nz[j].first == nz[i].first) ++j;
        const double rank = 0.5 * static_cast<double>(i + 1 + j); // average of ranks i+1..j
        const double t = static_cast<double>(j - i);
        tieTerm += t * t * t - t;
        for (std::size_t k = i; k < j; ++k)
            if (nz[k].second > 0) wPlus += rank;
        i = j;
    }
    const double nn = static_cast<double>(n);
    const double mean = nn * (nn + 1.0) / 4.0;
    const double var = nn * (nn + 1.0) * (2.0 * nn + 1.0) / 24.0 - tieTerm / 48.0;
    if (var <= 0.0) return P;
    const double z = (std::fabs(wPlus - mean) - 0.5) / std::sqrt(var); // continuity correction
    P.wilcoxonP = std::min(1.0, 2.0 * normalSf(std::max(0.0, z)));
    return P;
}

// ---------------------------------------------------------------- criteria

namespace {
struct Lexer {
    const std::string& s;
    std::size_t i = 0;
    void ws() {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    }
    bool eat(char c) {
        ws();
        if (i < s.size() && s[i] == c) { ++i; return true; }
        return false;
    }
    std::expected<std::string, std::string> str() {
        ws();
        if (i >= s.size() || s[i] != '"') return std::unexpected("expected a string at " + std::to_string(i));
        ++i;
        std::string o;
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < s.size()) {
                ++i;
                o += s[i] == 'n' ? '\n' : s[i];
            } else {
                o += s[i];
            }
            ++i;
        }
        if (i >= s.size()) return std::unexpected("unterminated string");
        ++i;
        return o;
    }
    std::expected<double, std::string> number() {
        ws();
        const std::size_t a = i;
        while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '-' || s[i] == '+' || s[i] == '.' || s[i] == 'e' || s[i] == 'E')) ++i;
        if (a == i) return std::unexpected("expected a number at " + std::to_string(a));
        try {
            return std::stod(s.substr(a, i - a));
        } catch (...) { return std::unexpected("bad number at " + std::to_string(a)); }
    }
};
} // namespace

std::expected<CriteriaSet, std::string> parseCriteria(const std::string& json) {
    Lexer L{json};
    CriteriaSet cs;
    if (!L.eat('{')) return std::unexpected("criteria: expected '{'");
    bool first = true;
    while (!L.eat('}')) {
        if (!first && !L.eat(',')) return std::unexpected("criteria: expected ','");
        first = false;
        auto key = L.str();
        if (!key) return std::unexpected("criteria: " + key.error());
        if (!L.eat(':')) return std::unexpected("criteria: expected ':'");
        if (*key == "version") {
            auto v = L.str();
            if (!v) return std::unexpected("criteria: " + v.error());
            cs.version = *v;
        } else if (*key == "criteria") {
            if (!L.eat('[')) return std::unexpected("criteria: expected '['");
            bool f2 = true;
            while (!L.eat(']')) {
                if (!f2 && !L.eat(',')) return std::unexpected("criteria: expected ',' between criteria");
                f2 = false;
                if (!L.eat('{')) return std::unexpected("criteria: expected '{' for a criterion");
                Criterion c;
                bool f3 = true;
                while (!L.eat('}')) {
                    if (!f3 && !L.eat(',')) return std::unexpected("criteria: expected ',' in a criterion");
                    f3 = false;
                    auto k = L.str();
                    if (!k) return std::unexpected("criteria: " + k.error());
                    if (!L.eat(':')) return std::unexpected("criteria: expected ':'");
                    if (*k == "threshold") {
                        auto n = L.number();
                        if (!n) return std::unexpected("criteria: " + n.error());
                        c.threshold = *n;
                    } else {
                        auto v = L.str();
                        if (!v) return std::unexpected("criteria: " + v.error());
                        if (*k == "module") c.module = *v;
                        else if (*k == "metric") c.metric = *v;
                        else if (*k == "aggregate") c.aggregate = *v;
                        else if (*k == "op") c.op = *v;
                        else if (*k == "kind") c.kind = *v;
                        else if (*k == "rationale") c.rationale = *v;
                        else return std::unexpected("criteria: unknown key '" + *k + "'");
                    }
                }
                static const char* aggs[] = {"mean", "median", "worst_min", "worst_max", "ci_low", "ci_high"};
                if (std::find(std::begin(aggs), std::end(aggs), c.aggregate) == std::end(aggs))
                    return std::unexpected("criteria: unknown aggregate '" + c.aggregate + "'");
                if (c.op != ">=" && c.op != "<=") return std::unexpected("criteria: op must be >= or <=");
                if (c.module.empty() || c.metric.empty()) return std::unexpected("criteria: module and metric are required");
                cs.criteria.push_back(std::move(c));
            }
        } else {
            return std::unexpected("criteria: unknown top-level key '" + *key + "'");
        }
    }
    if (cs.version.empty()) return std::unexpected("criteria: version is required");
    return cs;
}

std::string toJson(const CriteriaSet& c) {
    std::ostringstream o;
    o << "{\n  \"version\": \"" << jsonEscape(c.version) << "\",\n  \"criteria\": [\n";
    for (std::size_t i = 0; i < c.criteria.size(); ++i) {
        const auto& k = c.criteria[i];
        char th[40];
        std::snprintf(th, sizeof th, "%.10g", k.threshold);
        o << "    {\"module\": \"" << jsonEscape(k.module) << "\", \"metric\": \"" << jsonEscape(k.metric) << "\", \"aggregate\": \""
          << jsonEscape(k.aggregate) << "\", \"op\": \"" << jsonEscape(k.op) << "\", \"threshold\": " << th << ", \"kind\": \""
          << jsonEscape(k.kind) << "\", \"rationale\": \"" << jsonEscape(k.rationale) << "\"}" << (i + 1 < c.criteria.size() ? "," : "") << "\n";
    }
    o << "  ]\n}\n";
    return o.str();
}

std::string criteriaHash(const CriteriaSet& c) { return Sha256::hex(toJson(c)); }

} // namespace cw::validation
