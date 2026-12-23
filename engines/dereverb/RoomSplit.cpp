#include "engines/dereverb/RoomSplit.h"

#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <numbers>
#include <vector>

namespace cw::dereverb {
namespace {

using cplx = std::complex<double>;

struct Map { // frames x bins
    std::size_t T = 0, F = 0;
    std::vector<float> v;
    Map(std::size_t t, std::size_t f) : T(t), F(f), v(t * f, 0.0f) {}
};

// Separable smoothing with a raised-cosine kernel of 2r+1 points; the edges repeat their last value.
std::vector<double> kernel(std::size_t r) {
    std::vector<double> k(2 * r + 1);
    double s = 0.0;
    for (std::size_t i = 0; i < k.size(); ++i) {
        k[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i + 1) / static_cast<double>(2 * r + 2));
        s += k[i];
    }
    for (double& x : k) x /= s;
    return k;
}
void smooth(Map& m, std::size_t rt, std::size_t rf) {
    const std::size_t T = m.T, F = m.F;
    if (T == 0 || F == 0) return;
    if (rf > 0) {
        const auto k = kernel(rf);
        std::vector<double> row(F + 2 * rf);
        for (std::size_t t = 0; t < T; ++t) {
            float* r = &m.v[t * F];
            for (std::size_t i = 0; i < row.size(); ++i) row[i] = r[std::min(F - 1, i > rf ? i - rf : 0)];
            for (std::size_t f = 0; f < F; ++f) {
                double s = 0.0;
                for (std::size_t j = 0; j < k.size(); ++j) s += k[j] * row[f + j];
                r[f] = static_cast<float>(s);
            }
        }
    }
    if (rt > 0) {
        const auto k = kernel(rt);
        const std::vector<float> in = m.v;
        std::vector<double> acc(F);
        for (std::size_t t = 0; t < T; ++t) {
            std::fill(acc.begin(), acc.end(), 0.0);
            for (std::size_t j = 0; j < k.size(); ++j) {
                const std::size_t q = std::min(T - 1, t + j > rt ? t + j - rt : 0);
                const float* r = &in[q * F];
                for (std::size_t f = 0; f < F; ++f) acc[f] += k[j] * r[f];
            }
            for (std::size_t f = 0; f < F; ++f) m.v[t * F + f] = static_cast<float>(acc[f]);
        }
    }
}

// exp for the balance weights: within 2e-4 of std::exp for -87 < x <= 0, and plain arithmetic, so the loop over the
// balances runs several at a time and gives the same bits on every compiler.
inline float fastExp(float x) {
    const float y = x * 1.44269504f + 127.0f;
    const auto i = static_cast<std::int32_t>(y); // y > 0
    const float f = y - static_cast<float>(i);
    const float m = 1.0f + f * (0.695799f + f * (0.224940f + f * 0.0792043f));
    return std::bit_cast<float>(i << 23) * m;
}

struct Spec {
    std::size_t T = 0, F = 0;
    std::vector<std::complex<float>> X[2];
};
Spec analyse(const AudioBuffer& in, std::size_t n, std::size_t hop) {
    Spec s;
    s.T = stft::frameCount(in.frames(), n, hop);
    s.F = n / 2 + 1;
    for (int c = 0; c < 2; ++c) {
        s.X[c].resize(s.T * s.F);
        stft::forEachFrame(in.channel(c), n, hop, [&](std::size_t t, const std::vector<cplx>& X) {
            for (std::size_t f = 0; f < s.F; ++f) s.X[c][t * s.F + f] = std::complex<float>(X[f]);
        });
    }
    return s;
}
// Resynthesis: the change is applied to the exact spectrum of the input, so an untouched cell stays exact.
AudioBuffer synthesise(const AudioBuffer& in, std::size_t n, std::size_t hop, const Spec& change) {
    AudioBuffer out = in;
    for (int c = 0; c < 2; ++c)
        out.channel(c) = stft::transform(in.channel(c), n, hop, [&](std::size_t t, std::vector<cplx>& X) {
            if (t >= change.T) return;
            for (std::size_t f = 0; f < change.F; ++f) X[f] -= cplx(change.X[c][t * change.F + f]);
        });
    return out;
}

// Step 1 at one window length.
AudioBuffer panSplitAt(const AudioBuffer& in, std::size_t n) {
    constexpr std::size_t J = 48;       // balances: 180 degrees in 3.75 degree steps
    constexpr double sharp = 1.3;       // few sources: the learned balances are sharpened a little every pass
    constexpr double shareAll = 0.3;    // ... and mixed with those of the whole spectrum
    constexpr double trust = 3.0;       // how much one cell's own evidence counts
    constexpr int passes = 8;
    constexpr float takeOut = 0.85f;    // a little less than the room level found, so an uncertain cell keeps its music
    const std::size_t hop = n / 4;
    Spec s = analyse(in, n, hop);
    const std::size_t T = s.T, F = s.F, N = T * F;
    if (N == 0) return in;
    Map A(T, F), B(T, F), C(T, F), ph(T, F);
    for (std::size_t i = 0; i < N; ++i) {
        A.v[i] = std::norm(s.X[0][i]);
        B.v[i] = std::norm(s.X[1][i]);
        C.v[i] = s.X[0][i].real() * s.X[1][i].real() + s.X[0][i].imag() * s.X[1][i].imag();
    }
    for (Map* m : {&A, &B, &C}) smooth(*m, 3, 2);
    for (std::size_t i = 0; i < N; ++i) {
        const double a = A.v[i], b = B.v[i], c = C.v[i];
        ph.v[i] = static_cast<float>(1.5 * std::max(0.0, 0.5 * (a + b) - std::sqrt(0.25 * (a - b) * (a - b) + c * c)));
    }
    smooth(ph, 6, 3);
    float cs2[J], sn2[J], sc[J];
    for (std::size_t j = 0; j < J; ++j) {
        const double th = std::numbers::pi * static_cast<double>(j) / static_cast<double>(J);
        cs2[j] = static_cast<float>(std::cos(th) * std::cos(th));
        sn2[j] = static_cast<float>(std::sin(th) * std::sin(th));
        sc[j] = static_cast<float>(std::sin(th) * std::cos(th));
    }
    // frequency ranges for the learned balances: about 24 of equal width in log frequency
    std::vector<std::size_t> band(F, 0);
    std::size_t bands = 1;
    for (std::size_t f = 0; f < F; ++f) {
        band[f] = f < 4 ? 0 : 1 + static_cast<std::size_t>(23.0 * std::log(static_cast<double>(f) / 4.0) / std::log(static_cast<double>(F) / 4.0));
        bands = std::max(bands, band[f] + 1);
    }
    std::vector<double> prior(bands * J, 1.0 / static_cast<double>(J));
    std::vector<float> lp(bands * J);
    std::vector<float> d1(N), d2(N); // the projection onto the line: [d1 d2; d2 1-d1]
    constexpr float tiny = 1e-20f;
    for (int p = 0; p < passes; ++p) {
        for (std::size_t i = 0; i < lp.size(); ++i) lp[i] = static_cast<float>(std::log(prior[i] + 1e-6));
        std::vector<double> w(bands * J, 1e-9);
        for (std::size_t t = 0; t < T; ++t)
            for (std::size_t f = 0; f < F; ++f) {
                const std::size_t i = t * F + f;
                const float inv = static_cast<float>(trust) / (ph.v[i] + tiny);
                const float a = A.v[i] * inv, b = B.v[i] * inv, c = 2.0f * C.v[i] * inv;
                const float* q = &lp[band[f] * J];
                float e[J], mx = -1e30f;
                for (std::size_t j = 0; j < J; ++j) {
                    e[j] = q[j] - (a * sn2[j] + b * cs2[j] - c * sc[j]);
                    mx = std::max(mx, e[j]);
                }
                for (std::size_t j = 0; j < J; ++j) e[j] = fastExp(std::max(e[j] - mx, -30.0f));
                float sum = 0.0f;
                for (std::size_t j = 0; j < J; ++j) sum += e[j];
                const float inform = std::min((A.v[i] + B.v[i]) / (ph.v[i] + tiny), 20.0f) / sum;
                double* wb = &w[band[f] * J];
                float x1 = 0.0f, x2 = 0.0f;
                for (std::size_t j = 0; j < J; ++j) {
                    wb[j] += e[j] * inform;
                    x1 += e[j] * cs2[j];
                    x2 += e[j] * sc[j];
                }
                d1[i] = x1 / sum;
                d2[i] = x2 / sum;
            }
        std::vector<double> all(J, 0.0);
        for (std::size_t b = 0; b < bands; ++b) {
            double z = 0.0;
            for (std::size_t j = 0; j < J; ++j) z += w[b * J + j];
            double z2 = 0.0;
            for (std::size_t j = 0; j < J; ++j) z2 += prior[b * J + j] = std::pow(w[b * J + j] / z, sharp);
            for (std::size_t j = 0; j < J; ++j) all[j] += (prior[b * J + j] /= z2) / static_cast<double>(bands);
        }
        for (std::size_t b = 0; b < bands; ++b)
            for (std::size_t j = 0; j < J; ++j) prior[b * J + j] = (1.0 - shareAll) * prior[b * J + j] + shareAll * all[j];
        // the room level across the line
        for (std::size_t i = 0; i < N; ++i) {
            const auto l = s.X[0][i], r = s.X[1][i];
            ph.v[i] = std::norm(l - (d1[i] * l + d2[i] * r)) + std::norm(r - (d2[i] * l + (1.0f - d1[i]) * r));
        }
        if (p + 1 < passes) smooth(ph, 6, 3);
    }
    smooth(ph, 6, 1);
    for (std::size_t i = 0; i < N; ++i) {
        const auto l = s.X[0][i], r = s.X[1][i];
        const auto pl = d1[i] * l + d2[i] * r, pr = d2[i] * l + (1.0f - d1[i]) * r;
        const float e = std::norm(pl) + std::norm(pr);
        const float g = e > 0.0f ? std::max(0.0f, 1.0f - takeOut * ph.v[i] / (e + tiny)) : 0.0f;
        s.X[0][i] = l - g * pl; // what is taken out
        s.X[1][i] = r - g * pr;
    }
    return synthesise(in, n, hop, s);
}

// Solves the Hermitian positive definite system R g = b (two right-hand sides) in place.
void solveHermitian(std::vector<cplx>& R, std::vector<cplx>& b, std::size_t n) {
    for (std::size_t j = 0; j < n; ++j) {
        double d = R[j * n + j].real();
        for (std::size_t k = 0; k < j; ++k) d -= std::norm(R[j * n + k]);
        d = std::sqrt(std::max(d, 1e-300));
        R[j * n + j] = d;
        for (std::size_t i = j + 1; i < n; ++i) {
            double re = R[i * n + j].real(), im = R[i * n + j].imag();
            const cplx *x = &R[i * n], *y = &R[j * n];
            for (std::size_t k = 0; k < j; ++k) {
                re -= x[k].real() * y[k].real() + x[k].imag() * y[k].imag();
                im -= x[k].imag() * y[k].real() - x[k].real() * y[k].imag();
            }
            R[i * n + j] = {re / d, im / d};
        }
    }
    for (std::size_t c = 0; c < 2; ++c) {
        for (std::size_t i = 0; i < n; ++i) {
            cplx s = b[i * 2 + c];
            for (std::size_t k = 0; k < i; ++k) s -= R[i * n + k] * b[k * 2 + c];
            b[i * 2 + c] = s / R[i * n + i].real();
        }
        for (std::size_t i = n; i-- > 0;) {
            cplx s = b[i * 2 + c];
            for (std::size_t k = i + 1; k < n; ++k) s -= std::conj(R[k * n + i]) * b[k * 2 + c];
            b[i * 2 + c] = s / R[i * n + i].real();
        }
    }
}

// How strongly the prediction is held back at a frequency. Notes repeat, so in the bass and low mids a song predicts itself
// and a free prediction would take music for room; higher up the past of a cell says little but its room. A song with
// little room gives a poorer estimate and is held back more, most of all below 400 Hz.
double holdAt(double hz, double room) {
    constexpr std::array<std::array<double, 2>, 5> table{{{100.0, 0.1}, {200.0, 0.5}, {400.0, 0.5}, {1000.0, 0.01}, {2500.0, 0.001}}};
    constexpr double tunedAt = 0.275; // the room share the table was tuned at
    double h = hz >= table.back()[0] ? table.back()[1] : table.front()[1];
    for (std::size_t i = 0; i + 1 < table.size(); ++i)
        if (hz >= table[i][0] && hz < table[i + 1][0])
            h = table[i][1] * std::pow(table[i + 1][1] / table[i][1], std::log(hz / table[i][0]) / std::log(table[i + 1][0] / table[i][0]));
    return h / std::pow(tunedAt, 1.5) * std::pow(tunedAt / room, hz < 400.0 ? 3.0 : 1.5);
}

// Step 2: song minus the tail predicted from its own past, weighted by the dry level found so far.
AudioBuffer predictTail(const AudioBuffer& in, const AudioBuffer& dry, double room, std::size_t n) {
    constexpr std::size_t K = 40, D = 3, M = 2 * K; // taps per channel, first tap 3 hops (32 ms) back
    const std::size_t hop = n / 4;
    const Spec y = analyse(in, n, hop), z = analyse(dry, n, hop);
    const std::size_t T = y.T, F = y.F;
    Spec tail;
    tail.T = T;
    tail.F = F;
    for (auto& x : tail.X) x.assign(T * F, {});
    if (T <= D + K) return in;
    const std::size_t stride = 1 + T / 3000; // the room does not change: a long song is sampled
    std::vector<double> prior(M);
    for (std::size_t k = 0; k < K; ++k) prior[k] = prior[K + k] = std::pow(10.0, 2.4 * static_cast<double>(k) / static_cast<double>(K));
    std::vector<cplx> R(M * M), b(M * 2);
    std::vector<float> ar(M), ai(M);
    for (std::size_t f = 0; f < F; ++f) {
        const double hold = holdAt(static_cast<double>(f) * in.sampleRate() / static_cast<double>(n), room);
        double mx = 0.0;
        std::vector<double> lam(T);
        for (std::size_t t = 0; t < T; ++t) {
            lam[t] = 0.5 * (std::norm(cplx(z.X[0][t * F + f])) + std::norm(cplx(z.X[1][t * F + f])));
            mx = std::max(mx, lam[t]);
        }
        if (!(mx > 1e-14)) continue;
        auto row = [&](std::size_t t) {
            for (std::size_t c = 0; c < 2; ++c)
                for (std::size_t k = 0; k < K; ++k) {
                    const std::complex<float> v = t >= D + k ? y.X[c][(t - D - k) * F + f] : std::complex<float>(0.0f);
                    ar[c * K + k] = v.real();
                    ai[c * K + k] = v.imag();
                }
        };
        std::vector<float> Rr(M * M, 0.0f), Ri(M * M, 0.0f);
        std::fill(b.begin(), b.end(), cplx(0.0));
        for (std::size_t t = D; t < T; t += stride) {
            row(t);
            const auto w = static_cast<float>(1.0 / std::max(lam[t], 1e-5 * mx));
            for (std::size_t i = 0; i < M; ++i) {
                const float xr = w * ar[i], xi = -w * ai[i];
                float *pr = &Rr[i * M], *pi = &Ri[i * M];
                for (std::size_t j = 0; j <= i; ++j) {
                    pr[j] += xr * ar[j] - xi * ai[j];
                    pi[j] += xr * ai[j] + xi * ar[j];
                }
                for (std::size_t c = 0; c < 2; ++c) b[i * 2 + c] += cplx(xr, xi) * cplx(y.X[c][t * F + f]);
            }
        }
        double tr = 0.0;
        for (std::size_t i = 0; i < M; ++i) tr += Rr[i * M + i];
        if (!(tr > 0.0)) continue;
        for (std::size_t i = 0; i < M; ++i) {
            for (std::size_t j = 0; j <= i; ++j) R[i * M + j] = {Rr[i * M + j], Ri[i * M + j]};
            R[i * M + i] += hold * prior[i] * tr / static_cast<double>(M);
        }
        solveHermitian(R, b, M);
        for (std::size_t t = D; t < T; ++t) {
            row(t);
            for (std::size_t c = 0; c < 2; ++c) {
                double sr = 0.0, si = 0.0;
                for (std::size_t i = 0; i < M; ++i) {
                    const cplx g = b[i * 2 + c];
                    sr += ar[i] * g.real() - ai[i] * g.imag();
                    si += ar[i] * g.imag() + ai[i] * g.real();
                }
                tail.X[c][t * F + f] = {static_cast<float>(sr), static_cast<float>(si)};
            }
        }
    }
    return synthesise(in, n, hop, tail);
}

std::size_t windowFor(double sr, double at48k) {
    std::size_t n = 256;
    while (static_cast<double>(n) * 1.42 < at48k * sr / 48000.0) n *= 2;
    return n;
}

AudioBuffer average(AudioBuffer a, const AudioBuffer& b) {
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) a.channel(c)[i] = 0.5 * (a.channel(c)[i] + b.channel(c)[i]);
    return a;
}

// Nonnegative least squares by coordinate descent, few unknowns.
template <std::size_t P> std::array<double, P> fitNonNegative(const std::vector<std::array<double, P>>& A, const std::vector<double>& y) {
    std::array<std::array<double, P>, P> G{};
    std::array<double, P> h{}, c{};
    for (std::size_t t = 0; t < A.size(); ++t)
        for (std::size_t i = 0; i < P; ++i) {
            h[i] += A[t][i] * y[t];
            for (std::size_t j = 0; j < P; ++j) G[i][j] += A[t][i] * A[t][j];
        }
    for (int it = 0; it < 2000; ++it)
        for (std::size_t i = 0; i < P; ++i) {
            if (!(G[i][i] > 0.0)) continue;
            double g = h[i];
            for (std::size_t j = 0; j < P; ++j) g -= G[i][j] * c[j];
            c[i] = std::max(0.0, c[i] + g / G[i][i]);
        }
    return c;
}
} // namespace

namespace {
// How much of the wide part is one fixed filter of the dry sound? For each frequency a filter of 24 hops (a quarter second)
// from the dry channels to the wide part is fitted on three quarters of the excerpt and judged on the quarter it has not
// seen, four times. A room is such a filter. Two players, detuned oscillators or a moving chorus are not, however well
// their levels move together. Energy explained / energy, 0..1, over 280 Hz to 8 kHz.
struct Explained { double got = 0.0, of = 0.0; };
Explained explainedByFilter(const Spec& X, const Spec& D, double sr, std::size_t n) {
    constexpr std::size_t K = 24, M = 2 * K, folds = 4;
    Explained r;
    const std::size_t T = X.T, F = X.F;
    if (T < 6 * K) return r;
    const auto k0 = static_cast<std::size_t>(280.0 * static_cast<double>(n) / sr), k1 = std::min(F, static_cast<std::size_t>(8000.0 * static_cast<double>(n) / sr));
    std::vector<double> e(F, 0.0);
    double total = 0.0;
    for (std::size_t f = k0; f < k1; ++f) {
        for (std::size_t t = 0; t < T; ++t)
            for (int c = 0; c < 2; ++c) e[f] += std::norm(X.X[c][t * F + f] - D.X[c][t * F + f]);
        total += e[f];
    }
    // the strongest frequencies, enough to judge by
    std::vector<std::size_t> pick;
    for (std::size_t f = k0; f < k1; ++f)
        if (e[f] > 0.0) pick.push_back(f);
    std::sort(pick.begin(), pick.end(), [&](std::size_t a, std::size_t b) { return e[a] > e[b]; });
    if (pick.size() > 48) pick.resize(48);
    std::vector<std::vector<cplx>> R(folds, std::vector<cplx>(M * M)), b(folds, std::vector<cplx>(M * 2));
    std::vector<cplx> row(M), Rs(M * M), bs(M * 2);
    for (std::size_t f : pick) {
        for (auto& m : R) std::fill(m.begin(), m.end(), cplx(0.0));
        for (auto& m : b) std::fill(m.begin(), m.end(), cplx(0.0));
        auto fill = [&](std::size_t t) {
            for (std::size_t c = 0; c < 2; ++c)
                for (std::size_t k = 0; k < K; ++k) row[c * K + k] = t >= k ? cplx(D.X[c][(t - k) * F + f]) : cplx(0.0);
        };
        auto wide = [&](std::size_t t, std::size_t c) { return cplx(X.X[c][t * F + f] - D.X[c][t * F + f]); };
        for (std::size_t t = 0; t < T; ++t) {
            fill(t);
            const std::size_t q = t * folds / T;
            for (std::size_t i = 0; i < M; ++i) {
                const cplx a = std::conj(row[i]);
                for (std::size_t j = 0; j <= i; ++j) R[q][i * M + j] += a * row[j];
                for (std::size_t c = 0; c < 2; ++c) b[q][i * 2 + c] += a * wide(t, c);
            }
        }
        for (std::size_t q = 0; q < folds; ++q) {
            std::fill(Rs.begin(), Rs.end(), cplx(0.0));
            std::fill(bs.begin(), bs.end(), cplx(0.0));
            for (std::size_t p = 0; p < folds; ++p) {
                if (p == q) continue;
                for (std::size_t i = 0; i < Rs.size(); ++i) Rs[i] += R[p][i];
                for (std::size_t i = 0; i < bs.size(); ++i) bs[i] += b[p][i];
            }
            double tr = 0.0;
            for (std::size_t i = 0; i < M; ++i) tr += Rs[i * M + i].real();
            if (!(tr > 0.0)) continue;
            for (std::size_t i = 0; i < M; ++i) Rs[i * M + i] += 0.02 * tr / static_cast<double>(M);
            solveHermitian(Rs, bs, M);
            const std::size_t from = (q * T + folds - 1) / folds + (q > 0 ? K : 0), to = std::min(T, ((q + 1) * T + folds - 1) / folds);
            for (std::size_t t = from; t < to; ++t) {
                fill(t);
                for (std::size_t c = 0; c < 2; ++c) {
                    cplx y = 0.0;
                    for (std::size_t i = 0; i < M; ++i) y += row[i] * bs[i * 2 + c];
                    const cplx w = wide(t, c);
                    r.of += std::norm(w);
                    r.got += std::norm(w) - std::norm(w - y);
                }
            }
        }
    }
    return r;
}
} // namespace

RoomEvidence roomEvidence(const AudioBuffer& in) {
    RoomEvidence ev;
    if (in.channels() != 2) return ev;
    const double fs = in.sampleRate();
    const std::size_t N = in.frames(), len = std::min(N, static_cast<std::size_t>(15.0 * fs)), n = windowFor(fs, 2048.0), hop = n / 4;
    if (len < 8 * n) return ev;
    const std::size_t parts = N >= 3 * len ? 3 : 1;
    double wideAll = 0.0, dryAll = 0.0, weight = 0.0, follows = 0.0, late = 0.0, got = 0.0, of = 0.0;
    for (std::size_t p = 0; p < parts; ++p) {
        const std::size_t at = parts == 1 ? (N - len) / 2 : static_cast<std::size_t>((0.2 + 0.3 * static_cast<double>(p)) * static_cast<double>(N - len));
        AudioBuffer x(2, len, fs);
        for (int c = 0; c < 2; ++c) std::copy_n(in.channel(c).begin() + static_cast<std::ptrdiff_t>(at), len, x.channel(c).begin());
        const AudioBuffer dry = panSplit(x);
        const Spec X = analyse(x, n, hop), D = analyse(dry, n, hop);
        auto cell = [&](std::size_t i, bool wide) {
            double e = 0.0;
            for (int c = 0; c < 2; ++c) e += std::norm(wide ? X.X[c][i] - D.X[c][i] : D.X[c][i]);
            return e;
        };
        double wideSum = 0.0, drySum = 0.0;
        for (std::size_t i = 0; i < X.T * X.F; ++i) { wideSum += cell(i, true); drySum += cell(i, false); }
        wideAll += wideSum;
        dryAll += drySum;
        if (!(wideSum > 0.0) || !(drySum > 0.0)) continue;
        const auto ex = explainedByFilter(X, D, fs, n);
        got += ex.got;
        of += ex.of;
        // 12 ranges from 280 Hz to 21 kHz: level of the wide part = now + a little later (up to 21 ms) + decaying tails
        constexpr std::size_t P = 7;
        for (int b = 0; b < 12; ++b) {
            const double r = std::pow(75.0, 1.0 / 12.0);
            const auto k0 = static_cast<std::size_t>(280.0 * std::pow(r, b) * static_cast<double>(n) / fs);
            const auto k1 = std::min(X.F, static_cast<std::size_t>(280.0 * std::pow(r, b + 1) * static_cast<double>(n) / fs));
            std::vector<double> w(X.T, 0.0), d(X.T, 0.0);
            double ws = 0.0, ds = 0.0;
            for (std::size_t t = 0; t < X.T; ++t) {
                for (std::size_t k = k0; k < k1; ++k) { w[t] += cell(t * X.F + k, true); d[t] += cell(t * X.F + k, false); }
                ws += w[t];
                ds += d[t];
            }
            if (ws < 1e-4 * wideSum || ds < 1e-7 * drySum) continue;
            const double mean = ws / static_cast<double>(X.T);
            std::vector<std::array<double, P>> A(X.T), Aw(X.T);
            std::vector<double> yw(X.T);
            std::array<double, 4> tail{};
            const double t60[4] = {0.25, 0.5, 1.0, 2.0};
            for (std::size_t t = 0; t < X.T; ++t) {
                A[t][0] = d[t];
                A[t][1] = t >= 1 ? d[t - 1] : 0.0;
                A[t][2] = t >= 2 ? d[t - 2] : 0.0;
                for (std::size_t q = 0; q < 4; ++q) {
                    const double g = std::pow(10.0, -6.0 * static_cast<double>(hop) / fs / t60[q]);
                    tail[q] = g * tail[q] + (1.0 - g) * (t >= 3 ? d[t - 3] : 0.0);
                    A[t][3 + q] = tail[q];
                }
                const double s = 1.0 / (w[t] + 0.03 * mean);
                for (std::size_t i = 0; i < P; ++i) Aw[t][i] = s * A[t][i];
                yw[t] = s * w[t];
            }
            const auto c = fitNonNegative<P>(Aw, yw);
            double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0, all = 0, lt = 0;
            for (std::size_t t = 0; t < X.T; ++t) {
                double fit = 0.0, l = 0.0;
                for (std::size_t i = 0; i < P; ++i) { fit += c[i] * A[t][i]; if (i >= 3) l += c[i] * A[t][i]; }
                all += fit;
                lt += l;
                const double a = std::log(w[t] + 1e-3 * mean), q = std::log(fit + 1e-3 * mean);
                sa += a; sb += q; saa += a * a; sbb += q * q; sab += a * q;
            }
            const double m = static_cast<double>(X.T), va = saa - sa * sa / m, vb = sbb - sb * sb / m;
            follows += ws * (va > 1e-9 && vb > 1e-9 ? (sab - sa * sb / m) / std::sqrt(va * vb) : 0.0);
            late += ws * (all > 0.0 ? lt / all : 0.0);
            weight += ws;
        }
    }
    ev.roomShare = dryAll > 0.0 ? 2.0 * wideAll / dryAll : 0.0;
    if (weight > 0.0) { ev.follows = follows / weight; ev.late = late / weight; }
    if (of > 0.0) ev.filtered = std::max(0.0, got / of);
    return ev;
}

AudioBuffer panSplit(const AudioBuffer& in) {
    if (in.channels() != 2 || in.frames() == 0) return in;
    return average(panSplitAt(in, windowFor(in.sampleRate(), 8192.0)), panSplitAt(in, windowFor(in.sampleRate(), 4096.0)));
}

AudioBuffer splitRoom(const AudioBuffer& in, RoomStats* stats) {
    if (in.channels() != 2 || in.frames() == 0) return in;
    AudioBuffer dry = panSplit(in);
    double out = 0.0, kept = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) {
            const double d = in.channel(c)[i] - dry.channel(c)[i];
            out += d * d;
            kept += dry.channel(c)[i] * dry.channel(c)[i];
        }
    const double room = kept > 0.0 ? 2.0 * out / kept : 0.0; // half of it lies along the line
    int passes = 0;
    if (room >= kPredictFrom)
        for (; passes < 1; ++passes) dry = panSplit(predictTail(in, dry, room, windowFor(in.sampleRate(), 2048.0)));
    if (stats) { stats->roomShare = room; stats->tailPasses = passes; }
    return dry;
}

} // namespace cw::dereverb
