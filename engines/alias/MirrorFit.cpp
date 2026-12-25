// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "engines/alias/MirrorFit.h"

#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <numbers>
#include <numeric>
#include <thread>

namespace cw::alias {
namespace {

using C = std::complex<double>;
constexpr double kTwoPi = 2.0 * std::numbers::pi;
constexpr double kMinOldRate = 7000.0;   // below that the "lower part" is too narrow to say anything
constexpr int kRounds = 4;               // copies k = +-1 .. +-12 are fitted in rounds of three: 1-3, 4-6, 7-9, 10-12
constexpr int kSmooth[] = {6, 24, 80};   // the gain of a copy is a straight line over +-140, 560 or 1900 Hz: whichever explains the other half of the song best
constexpr double kSearchSec = 10.0;      // part of the song used to find the old rate
constexpr double kWorthFitting = 0.003;  // share of the cells the first copies must explain for a rate to be looked at closer
constexpr double kFitSec = 60.0;         // part of the song used for the fit itself
constexpr double kSameGain = 0.9;         // rates that fold to the same places: one that explains this share of the best one is as good a name for it
constexpr double kKnownShare = 0.3;      // a known converter is tried when it explains at least this much of what free gains explain ...
constexpr double kKnownSure = 0.95;      // ... and from here on taken without trying free gains against it
// The rates songs, samples and AI models are made at. Only these are considered: with any rate allowed, one in four raw synth tunes has some odd shift under which its overtones line up.
constexpr double kUsual[] = {8000.0, 11025.0, 12000.0, 16000.0, 22050.0, 24000.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0};
constexpr double kOtherTime = 1.37;      // seconds, see findRate step 4
constexpr std::size_t kTries = 5;        // candidates compared by fitting
constexpr double kAlone = 5.0;           // the rate must explain this many times more than any unrelated one
constexpr double kBeyond = 0.2;          // ... and more than any shift no converter makes, by this share of itself and by kMinExplained at least, see findRate step 5
constexpr double kMaxGain = 1.05;        // a copy is never louder than what it is a copy of (or the copy would be the original)
constexpr double kMinExplained = 0.03;    // share of the level-equalised cells the copies must explain
constexpr double kQuiet = 1e-9;          // cells 90 dB under the average cell of their frame do not count more than that
constexpr double kLocalProof = 0.15;     // ... and must explain over +-250 Hz to be used there. Fainter copies are masked by the music around them, and there chance matches live: the overtones of a held note
                                         // often land within a few Hz of a copy (0.01 made two near-clean voice stems 12 to 15 dB worse)
constexpr double kSourceFloor = 1e-5;     // an error 50 dB under the source of a copy is no error
constexpr double kFloorDb = -70.0;       // copies quieter than this re the song are left alone

C times(const C& a, const C& b) { return {a.real() * b.real() - a.imag() * b.imag(), a.real() * b.imag() + a.imag() * b.real()}; }
C conjTimes(const C& a, const C& b) { return {a.real() * b.real() + a.imag() * b.imag(), a.real() * b.imag() - a.imag() * b.real()}; } // conj(a) b

std::size_t fftFor(double fs) {
    std::size_t n = 2048;
    while (static_cast<double>(n) < 1500.0 * fs / 48000.0) n *= 2;
    return n;
}
double wrap(double hz, double fs) { return hz - fs * std::round(hz / fs); } // to -fs/2 .. fs/2

// The copies that differ from the song itself and from each other after folding at fs.
std::vector<int> ordersFor(double fo, double fs, int from, int to) {
    std::vector<int> ks;
    std::vector<double> seen{0.0};
    for (int a = 1; a <= to; ++a)
        for (int k : {a, -a}) {
            const double r = wrap(k * fo, fs);
            const bool dup = std::any_of(seen.begin(), seen.end(), [&](double s) { return std::fabs(wrap(s - r, fs)) < 1.0; });
            if (dup) continue;
            seen.push_back(r);
            if (a >= from) ks.push_back(k);
        }
    return ks;
}

// ---- one pass over the song: Y and the shifted copies R_k, frame by frame
struct Frames {
    double fs, fo;
    std::size_t n, hop, bins;
    std::vector<int> ks;
    std::vector<int> pos; // the positive orders that need an FFT
    stft::FftPlan plan;
    std::vector<double> win;
    std::vector<std::vector<C>> R; // [index in pos]
    std::vector<C> Y;
    double origin = 0.0; // sample 0 of the signal is this sample of the song (the turning of the copies runs on the song's clock)
    Frames(double fsIn, double foIn, std::vector<int> k, double originIn) : fs(fsIn), fo(foIn), n(fftFor(fsIn)), hop(n / 4), bins(n / 2 + 1), ks(std::move(k)), plan(n), win(stft::hannPeriodic(n)), Y(n), origin(originIn) {
        for (int q : ks) if (std::find(pos.begin(), pos.end(), std::abs(q)) == pos.end()) pos.push_back(std::abs(q));
        R.assign(pos.size(), std::vector<C>(n));
    }
    // frame f covers samples [f*hop - (n - hop), ...)
    // `from`: take what is copied from this signal instead (a test: copies belong to one moment)
    void load(const std::vector<double>& x, std::size_t f, const std::vector<double>* from = nullptr) {
        const auto a = static_cast<std::ptrdiff_t>(f * hop) - static_cast<std::ptrdiff_t>(n - hop);
        for (std::size_t i = 0; i < n; ++i) {
            const auto s = a + static_cast<std::ptrdiff_t>(i);
            Y[i] = s >= 0 && s < static_cast<std::ptrdiff_t>(x.size()) ? C(x[static_cast<std::size_t>(s)], from ? (*from)[static_cast<std::size_t>(s)] : 0.0) * win[i] : C(0);
        }
        for (std::size_t p = 0; p < pos.size(); ++p) {
            const double cyc = std::fmod(static_cast<double>(pos[p]) * fo / fs, 1.0); // cycles per sample
            C u = std::polar(1.0, kTwoPi * std::fmod(static_cast<double>(pos[p]) * std::fmod(fo * ((static_cast<double>(a) + origin) / fs), 1.0), 1.0));
            const C step = std::polar(1.0, kTwoPi * cyc);
            for (std::size_t i = 0; i < n; ++i) {
                R[p][i] = (from ? Y[i].imag() : Y[i].real()) * u;
                u = times(u, step);
            }
            plan.forward(R[p]);
        }
        if (from) for (auto& v : Y) v = v.real();
        plan.forward(Y);
    }
    C copy(int k, std::size_t bin) const {
        const auto p = static_cast<std::size_t>(std::find(pos.begin(), pos.end(), std::abs(k)) - pos.begin());
        return k > 0 ? R[p][bin] : std::conj(R[p][(n - bin) % n]);
    }
    // where the copy k at this bin comes from (signed Hz)
    double sourceHz(int k, std::size_t bin) const { return wrap(static_cast<double>(bin) * fs / static_cast<double>(n) - k * fo, fs); }
    bool active(int k, std::size_t bin) const {
        const double s = std::fabs(sourceHz(k, bin)), bw = fs / static_cast<double>(n);
        return s < 0.5 * fo - 2.0 * bw && std::fabs(s - static_cast<double>(bin) * bw) > 4.0 * bw; // not the song itself
    }
};

constexpr std::size_t kMaxActive = 6; // copies that can land on one bin in one round
struct Cell { // normal equations of one bin, one half of the song
    std::array<C, kMaxActive * kMaxActive> A{};
    std::array<C, kMaxActive> b{};
    double e = 0.0; // level-equalised energy: about the number of cells
};

bool solve(std::vector<C>& A, std::vector<C>& b, std::size_t m) { // Hermitian positive, Gauss with pivoting
    for (std::size_t c = 0; c < m; ++c) {
        std::size_t p = c;
        for (std::size_t r = c + 1; r < m; ++r) if (std::norm(A[r * m + c]) > std::norm(A[p * m + c])) p = r;
        if (!(std::norm(A[p * m + c]) > 0.0)) return false;
        if (p != c) { for (std::size_t j = 0; j < m; ++j) std::swap(A[p * m + j], A[c * m + j]); std::swap(b[p], b[c]); }
        for (std::size_t r = c + 1; r < m; ++r) {
            const C g = A[r * m + c] / A[c * m + c];
            if (g == C(0)) continue;
            for (std::size_t j = c; j < m; ++j) A[r * m + j] -= times(g, A[c * m + j]);
            b[r] -= times(g, b[c]);
        }
    }
    for (std::size_t c = m; c-- > 0;) {
        for (std::size_t j = c + 1; j < m; ++j) b[c] -= times(A[c * m + j], b[j]);
        b[c] /= A[c * m + c];
    }
    return true;
}

struct FitOne { // one channel
    std::vector<std::array<int, kMaxActive>> act; // order per bin and slot, 0 = none
    std::vector<Cell> half[2];
};

FitOne gather(const std::vector<double>& x, Frames& F, std::size_t f0, std::size_t f1, const std::vector<double>* from = nullptr) {
    FitOne out;
    out.act.assign(F.bins, {});
    for (std::size_t k = 0; k < F.bins; ++k) {
        std::size_t m = 0;
        for (int q : F.ks) if (m < kMaxActive && F.active(q, k)) out.act[k][m++] = q;
    }
    out.half[0].assign(F.bins, {});
    out.half[1].assign(F.bins, {});
    const std::size_t block = std::max<std::size_t>(8, static_cast<std::size_t>(F.fs / static_cast<double>(F.hop)));
    std::vector<double> P(F.bins + 1), slow(F.bins, 0.0);
    for (std::size_t f = f0; f < f1; ++f) {
        F.load(x, f, from);
        const auto& T = F.Y;
        P[0] = 0.0;
        for (std::size_t k = 0; k < F.bins; ++k) P[k + 1] = P[k] + std::norm(T[k]);
        auto& H = out.half[(f / block) % 2];
        for (std::size_t k = 1; k + 1 < F.bins; ++k) {
            if (out.act[k][0] == 0) continue;
            const std::size_t lo = k > 16 ? k - 16 : 0, hi = std::min(F.bins, k + 17);
            // the level around the cell, not of the cell: cells where the copies happen to cancel must not count more
            const double here = (P[hi] - P[lo]) / static_cast<double>(hi - lo);
            slow[k] = f == f0 ? here : 0.8 * slow[k] + 0.2 * here;
            const double p = std::max(here, slow[k]) + kQuiet * P[F.bins] / static_cast<double>(F.bins);
            if (!(p > 1e-14)) continue; // digital silence says nothing
            Cell& c = H[k];
            std::array<C, kMaxActive> r{};
            std::size_t m = 0;
            double src = 0.0;
            for (; m < kMaxActive && out.act[k][m] != 0; ++m) { r[m] = F.copy(out.act[k][m], k); src += std::norm(r[m]); }
            const double w = 1.0 / (p + kSourceFloor * src); // an error 50 dB under the source is no error
            for (std::size_t i = 0; i < m; ++i) {
                c.b[i] += w * conjTimes(r[i], T[k]);
                for (std::size_t j = 0; j < m; ++j) c.A[i * kMaxActive + j] += w * conjTimes(r[i], r[j]);
            }
            c.e += w * std::norm(T[k]);
        }
    }
    return out;
}

// Gains per bin: a straight line in frequency over +-smooth bins, from the given halves.
std::vector<std::array<C, kMaxActive>> gains(const FitOne& f, bool useA, bool useB, int smooth) {
    const std::size_t bins = f.act.size();
    std::vector<std::array<C, kMaxActive>> G(bins);
    const auto step = static_cast<std::size_t>(std::max(1, smooth / 6)); // smooth curves need not be solved at every bin
    std::vector<char> solved(bins, 0);
    std::size_t run = 0;
    for (std::size_t k = 0; k < bins; ++k) {
        if (k == 0 || f.act[k] != f.act[k - 1]) run = k;
        if ((k - run) % step != 0 && k + 1 < bins && f.act[k + 1] == f.act[k]) continue; // not on the grid, not the last of its run
        solved[k] = 1;
        std::size_t m = 0;
        while (m < kMaxActive && f.act[k][m] != 0) ++m;
        if (m == 0) continue;
        const std::size_t M = 2 * m;
        std::vector<C> A(M * M), b(M);
        for (int d = -smooth; d <= smooth; ++d) {
            const auto q = static_cast<std::ptrdiff_t>(k) + d;
            if (q < 0 || q >= static_cast<std::ptrdiff_t>(bins)) continue;
            const auto& aq = f.act[static_cast<std::size_t>(q)];
            const double t = 1.0 - std::abs(d) / static_cast<double>(smooth + 1), u = d / static_cast<double>(smooth);
            std::array<std::ptrdiff_t, kMaxActive> at{}; // where my copies sit at the neighbour
            for (std::size_t i = 0; i < m; ++i) {
                at[i] = -1;
                for (std::size_t j = 0; j < kMaxActive; ++j) if (aq[j] == f.act[k][i]) at[i] = static_cast<std::ptrdiff_t>(j);
            }
            for (int h = 0; h < 2; ++h) {
                if ((h == 0 && !useA) || (h == 1 && !useB)) continue;
                const Cell& c = f.half[h][static_cast<std::size_t>(q)];
                for (std::size_t i = 0; i < m; ++i) {
                    if (at[i] < 0) continue;
                    const auto ai = static_cast<std::size_t>(at[i]);
                    b[i] += t * c.b[ai];
                    b[m + i] += t * u * c.b[ai];
                    for (std::size_t j = 0; j < m; ++j) {
                        if (at[j] < 0) continue;
                        const C v = t * c.A[ai * kMaxActive + static_cast<std::size_t>(at[j])];
                        A[i * M + j] += v;
                        A[i * M + m + j] += u * v;
                        A[(m + i) * M + j] += u * v;
                        A[(m + i) * M + m + j] += u * u * v;
                    }
                }
            }
        }
        double tr = 0.0;
        for (std::size_t i = 0; i < M; ++i) tr += A[i * M + i].real();
        if (!(tr > 0.0)) continue;
        for (std::size_t i = 0; i < M; ++i) A[i * M + i] += 1.0 + 1e-9 * tr; // 1 cell of doubt: an (almost) empty source gives no gain
        if (!solve(A, b, M)) continue;
        for (std::size_t i = 0; i < m; ++i) if (std::abs(b[i]) <= kMaxGain) G[k][i] = b[i];
    }
    for (std::size_t k = 0, last = 0; k < bins; ++k) {
        if (solved[k]) { last = k; continue; }
        std::size_t next = k + 1;
        while (!solved[next]) ++next;
        const double w = static_cast<double>(k - last) / static_cast<double>(next - last);
        for (std::size_t i = 0; i < kMaxActive; ++i) G[k][i] = (1.0 - w) * G[last][i] + w * G[next][i];
    }
    return G;
}

// How much of the weighted energy of one half the given gains take away, per bin.
std::vector<double> gainOn(const FitOne& f, const std::vector<std::array<C, kMaxActive>>& G, int h) {
    std::vector<double> v(f.act.size(), 0.0);
    for (std::size_t k = 0; k < v.size(); ++k) {
        const Cell& c = f.half[h][k];
        C lin = 0, quad = 0;
        for (std::size_t i = 0; i < kMaxActive && f.act[k][i] != 0; ++i) {
            lin += conjTimes(G[k][i], c.b[i]);
            for (std::size_t j = 0; j < kMaxActive && f.act[k][j] != 0; ++j) quad += conjTimes(G[k][i], times(c.A[i * kMaxActive + j], G[k][j]));
        }
        v[k] = 2.0 * lin.real() - quad.real();
    }
    return v;
}

// Exact fo from the way the phase of copy 1 drifts between chunks of the song.
double refineRate(const AudioBuffer& x, double origin, double fo, std::size_t f0, std::size_t f1, int rounds) {
    constexpr std::size_t chunk = 24;
    for (int round = 0; round < rounds; ++round) {
        Frames F(x.sampleRate(), fo, {1}, origin);
        const std::size_t nc = (f1 - f0) / chunk;
        if (nc < 2) return fo;
        std::vector<C> B(nc * F.bins * static_cast<std::size_t>(x.channels()));
        std::vector<double> P(F.bins + 1);
        for (int c = 0; c < x.channels(); ++c)
            for (std::size_t q = 0; q < nc; ++q)
                for (std::size_t t = 0; t < chunk; ++t) {
                    F.load(x.channel(c), f0 + q * chunk + t);
                    P[0] = 0.0;
                    for (std::size_t k = 0; k < F.bins; ++k) P[k + 1] = P[k] + std::norm(F.Y[k]);
                    for (std::size_t k = 3; k + 3 < F.bins; ++k)
                        if (F.active(1, k)) {
                            const double p = (P[k + 3] - P[k - 2]) / 5.0;
                            if (p > 1e-14) B[(static_cast<std::size_t>(c) * nc + q) * F.bins + k] += conjTimes(F.R[0][k], F.Y[k]) / p;
                        }
                }
        double delta = 0.0; // Hz still to add
        const double T = static_cast<double>(chunk * F.hop) / x.sampleRate();
        for (std::size_t lag = 1; lag < nc; lag *= 2) {
            C s = 0;
            for (std::size_t c = 0; c < static_cast<std::size_t>(x.channels()); ++c)
                for (std::size_t q = 0; q + lag < nc; ++q)
                    for (std::size_t k = 0; k < F.bins; ++k) s += conjTimes(B[(c * nc + q) * F.bins + k], B[(c * nc + q + lag) * F.bins + k]);
            const double predicted = kTwoPi * delta * T * static_cast<double>(lag);
            delta += std::arg(s * std::polar(1.0, -predicted)) / (kTwoPi * T * static_cast<double>(lag));
        }
        fo += delta;
        if (std::fabs(fo - std::round(fo)) < 0.02) return std::round(fo); // rates are whole numbers
    }
    return fo;
}

// The mirrors a song shows: for every sum of two frequencies, cells mirrored about half of it are multiplied and added up over 3 kHz (coarse sum from the bins, fine from the turning rate, known modulo the
// frame rate). Strongest first, 250 Hz apart. A converter's copies give a sharp line, overtones of steady notes give many.
std::vector<double> mirrorSums(const AudioBuffer& x, std::size_t most) {
    std::vector<double> out;
    const double fs = x.sampleRate();
    const std::size_t n = fftFor(fs), hop = n / 4, bins = n / 2 + 1, L = 64, Z = 128;
    const double bw = fs / static_cast<double>(n);
    const auto s0 = static_cast<std::size_t>(kMinOldRate / bw);
    const std::size_t s1 = 2 * (bins - 1 - static_cast<std::size_t>(700.0 / bw));
    const std::size_t g = 3, D = static_cast<std::size_t>(3000.0 / bw);
    const std::size_t total = x.frames() / hop;
    if (total < L || s1 <= s0) return out;
    const std::size_t segs = std::min<std::size_t>(std::max<std::size_t>(1, total / L), 80);
    const std::size_t W0 = s1 - s0;
    std::vector<double> P(W0 * Z, 0.0), pre(bins + 1);
    const auto win = stft::hannPeriodic(n);
    const stft::FftPlan plan(n), pz(Z);
    std::vector<C> z(n), W(bins), c(W0 * L), f(Z);
    bool any = false;
    for (std::size_t sg = 0; sg < segs; ++sg) {
        const std::size_t start = segs == 1 ? 0 : sg * (total - L) / (segs - 1);
        std::fill(c.begin(), c.end(), C(0));
        for (int ch = 0; ch < x.channels(); ++ch)
            for (std::size_t t = 0; t < L; ++t) {
                const std::size_t a = (start + t) * hop;
                for (std::size_t i = 0; i < n; ++i) z[i] = a + i < x.frames() ? x.channel(ch)[a + i] * win[i] : 0.0;
                plan.forward(z);
                pre[0] = 0.0;
                for (std::size_t k = 0; k < bins; ++k) pre[k + 1] = pre[k] + std::norm(z[k]);
                if (!(pre[bins] > 1e-12)) continue;
                any = true;
                for (std::size_t k = 0; k < bins; ++k) {
                    const std::size_t lo = k > 16 ? k - 16 : 0, hi = std::min(bins, k + 17);
                    const double r = std::sqrt((pre[hi] - pre[lo]) / static_cast<double>(hi - lo)) + 1e-7;
                    W[k] = z[k] / std::max(std::abs(z[k]), r);
                }
                for (std::size_t s = s0; s < s1; ++s) {
                    const std::size_t mid = s / 2, odd = s & 1;
                    C q = 0;
                    for (std::size_t d = g; d <= D && mid + d + odd < bins - 2 && mid > d + 40; ++d) q += times(W[mid + d + odd], W[mid - d]);
                    c[(s - s0) * L + t] += q;
                }
            }
        for (std::size_t s = 0; s < W0; ++s) {
            std::fill(f.begin(), f.end(), C(0));
            std::copy(c.begin() + static_cast<std::ptrdiff_t>(s * L), c.begin() + static_cast<std::ptrdiff_t>((s + 1) * L), f.begin());
            pz.forward(f);
            for (std::size_t k = 0; k < Z; ++k) P[s * Z + k] += std::norm(f[k]);
        }
    }
    if (!any) return out;
    const double rate = fs / static_cast<double>(hop);
    struct Peak { double score, hz; };
    std::vector<Peak> all;
    for (std::size_t s = 0; s < W0; ++s) {
        const double* p = P.data() + s * Z;
        const auto k = static_cast<std::size_t>(std::max_element(p, p + Z) - p);
        const double a = std::sqrt(p[(k + Z - 1) % Z]), b = std::sqrt(p[k]), d = std::sqrt(p[(k + 1) % Z]), den = a - 2.0 * b + d;
        const double r = (static_cast<double>(k) + (den < 0.0 ? 0.5 * (a - d) / den : 0.0)) / static_cast<double>(Z) * rate;
        const double coarse = static_cast<double>(s + s0) * bw;
        all.push_back({p[k], r + std::round((coarse - r) / rate) * rate});
    }
    std::sort(all.begin(), all.end(), [](const Peak& a, const Peak& b) { return a.score != b.score ? a.score > b.score : a.hz < b.hz; });
    for (const auto& p : all) {
        if (out.size() >= most || !(p.score > 0.0)) break;
        if (std::none_of(out.begin(), out.end(), [&](double h) { return std::fabs(h - p.hz) < 250.0; })) out.push_back(p.hz);
    }
    return out;
}

// Which bins may use their gains: those where, over +-250 Hz, one half of the song predicts the other.
std::vector<char> proven(const std::vector<double>& per, const FitOne& f, double fs) {
    const std::size_t bins = per.size(), r = static_cast<std::size_t>(250.0 * 2.0 * static_cast<double>(bins - 1) / fs);
    std::vector<double> pre(bins + 1, 0.0), pe(bins + 1, 0.0);
    for (std::size_t k = 0; k < bins; ++k) {
        pre[k + 1] = pre[k] + per[k];
        pe[k + 1] = pe[k] + f.half[0][k].e + f.half[1][k].e;
    }
    std::vector<char> ok(bins, 0);
    for (std::size_t b = 0; b < bins; ++b) {
        const std::size_t lo = b > r ? b - r : 0, hi = std::min(bins, b + r + 1);
        ok[b] = pre[hi] - pre[lo] > kLocalProof * (pe[hi] - pe[lo]);
    }
    return ok;
}
struct Judged { // held-out: what the gains fitted on one half of `from` take away from the other half of `on`, where they are proven
    double gain = 0.0;
    int smooth = kSmooth[0];
    std::vector<char> ok; // per bin; all 0 when nothing holds
};
Judged heldOut(const FitOne& from, const FitOne& on, double fs) {
    Judged best;
    best.ok.assign(on.act.size(), 0);
    for (int smooth : kSmooth) {
        auto v = gainOn(on, gains(from, false, true, smooth), 0);
        const auto vb = gainOn(on, gains(from, true, false, smooth), 1);
        for (std::size_t k = 0; k < v.size(); ++k) v[k] += vb[k];
        auto ok = proven(v, on, fs);
        double sum = 0.0;
        for (std::size_t k = 0; k < v.size(); ++k) if (ok[k]) sum += v[k];
        if (sum > best.gain) best = {sum, smooth, std::move(ok)};
    }
    return best;
}
double cellsOf(const FitOne& f) {
    double e = 0.0;
    for (const auto& h : f.half) for (const auto& c : h) e += c.e;
    return e;
}

double energy(const AudioBuffer& x) {
    double e = 0.0;
    for (int c = 0; c < x.channels(); ++c)
        for (double v : x.channel(c)) e += v * v;
    return e;
}

// ---- the usual bad converters: what they do is known, so their copies need no estimate of a gain per frequency
double sinc(double u) { return std::fabs(u) < 1e-12 ? 1.0 : std::sin(std::numbers::pi * u) / (std::numbers::pi * u); }
struct Converter {
    const char* name;
    std::vector<double> H; // response at 0, 1/kPerRate, 2/kPerRate ... of the old rate
    static constexpr int kPerRate = 128;
    double at(double rates) const {
        const double p = std::fabs(rates) * kPerRate;
        const auto i = static_cast<std::size_t>(p);
        return i + 1 < H.size() ? H[i] + (p - static_cast<double>(i)) * (H[i + 1] - H[i]) : 0.0;
    }
};
const std::vector<Converter>& converters() {
    static const std::vector<Converter> all = [] {
        std::vector<Converter> v;
        const std::size_t N = static_cast<std::size_t>((3 * kRounds + 1) * Converter::kPerRate);
        auto add = [&](const char* name, double reach, const std::function<double(double)>& h) { // response of a symmetric kernel, h(u), |u| < reach old samples
            Converter c{name, std::vector<double>(N)};
            constexpr int per = 96;
            const int m = static_cast<int>(reach * per);
            for (std::size_t q = 0; q < N; ++q) {
                double sum = 0.0;
                for (int i = 0; i < m; ++i) { const double u = (i + 0.5) / per; sum += h(u) * std::cos(kTwoPi * static_cast<double>(q) / Converter::kPerRate * u); }
                c.H[q] = 2.0 * sum / per;
            }
            v.push_back(std::move(c));
        };
        Converter near{"nearest sample", std::vector<double>(N)}, line{"straight line", std::vector<double>(N)};
        for (std::size_t q = 0; q < N; ++q) {
            near.H[q] = sinc(static_cast<double>(q) / Converter::kPerRate);
            line.H[q] = near.H[q] * near.H[q];
        }
        v.push_back(std::move(near));
        v.push_back(std::move(line));
        add("cubic", 2.0, [](double u) { return u < 1.0 ? 1.5 * u * u * u - 2.5 * u * u + 1.0 : -0.5 * u * u * u + 2.5 * u * u - 4.0 * u + 2.0; });
        add("4-point polynomial", 2.0, [](double u) { return u < 1.0 ? (1.0 - u) * (1.0 + u) * (2.0 - u) / 2.0 : (1.0 - u) * (2.0 - u) * (3.0 - u) / 6.0; });
        for (double w : {2.0, 3.0, 4.0, 6.0, 8.0}) add("short sinc", w, [w](double u) { return sinc(u) * (0.5 + 0.5 * std::cos(std::numbers::pi * u / w)); });
        return v;
    }();
    return all;
}
// Gain of copy k at a source frequency for a known converter; the copies of one conversion share one unknown start phase.
C converterGain(const Converter& c, double fo, int k, double sourceHz, double phase) {
    const double r = sourceHz / fo, h = c.at(r);
    return std::fabs(h) > 1e-3 ? c.at(r + k) / h * std::polar(1.0, k * phase) : C(0);
}
struct KnownFit { const Converter* c = nullptr; double phase = 0.0, gain = 0.0, top = 0.0; };
KnownFit fitConverter(const FitOne& f, const Frames& F) {
    KnownFit best;
    // The size of the copies is left open here: loud copies also lie in the source, which makes them look smaller than they are.
    // `top`: how far up the old recording had sound of its own, re the old rate. What lies above that is copies already, not a source.
    for (const auto& c : converters()) for (double top : {0.5, 0.48, 0.46, 0.44, 0.42, 0.4, 0.36}) {
        // lin(phase) = Re sum_k e^{-ik p} B_k, quad(phase) = sum_{k,j} e^{i(j-k)p} Q_{j-k}: gather B and Q once
        std::array<C, 7> B{};
        std::array<C, 13> Q{};
        for (std::size_t b = 0; b < f.act.size(); ++b) {
            std::array<double, kMaxActive> g{};
            for (std::size_t i = 0; i < kMaxActive && f.act[b][i] != 0; ++i)
                if (const double src = F.sourceHz(f.act[b][i], b); std::fabs(src) <= top * F.fo) g[i] = converterGain(c, F.fo, f.act[b][i], src, 0.0).real();
            for (int h = 0; h < 2; ++h) {
                const Cell& cell = f.half[h][b];
                for (std::size_t i = 0; i < kMaxActive; ++i) {
                    if (g[i] == 0.0) continue;
                    B[static_cast<std::size_t>(f.act[b][i] + 3)] += g[i] * cell.b[i];
                    for (std::size_t j = 0; j < kMaxActive; ++j)
                        if (g[j] != 0.0) Q[static_cast<std::size_t>(f.act[b][j] - f.act[b][i] + 6)] += g[i] * g[j] * cell.A[i * kMaxActive + j];
                }
            }
        }
        auto value = [&](double p) {
            double lin = 0.0, quad = 0.0;
            for (int k = -3; k <= 3; ++k) lin += times(std::polar(1.0, -k * p), B[static_cast<std::size_t>(k + 3)]).real();
            for (int d = -6; d <= 6; ++d) quad += times(std::polar(1.0, d * p), Q[static_cast<std::size_t>(d + 6)]).real();
            const double size = quad > 0.0 ? std::clamp(lin / quad, 0.0, 1.2) : 0.0;
            return size < 0.3 ? 0.0 : 2.0 * size * lin - size * size * quad;
        };
        double p = 0.0, v = 0.0;
        for (int i = 0; i < 180; ++i) if (const double t = value(kTwoPi * i / 180.0); t > v) { v = t; p = kTwoPi * i / 180.0; }
        for (double step = kTwoPi / 360.0; step > 1e-6; step *= 0.5)
            for (double q : {p - step, p + step}) if (const double t = value(q); t > v) { v = t; p = q; }
        if (v > best.gain) best = {&c, p, v, top};
    }
    return best;
}

// The copies of y one set of gains describes. One thread per channel.
AudioBuffer render(const AudioBuffer& y, double origin, double oldRate, const std::vector<ImageGain>& images, int most = 1000) {
    AudioBuffer out(y.channels(), y.frames(), y.sampleRate());
    std::vector<int> ks;
    for (const auto& g : images) if (std::abs(g.k) <= most && std::find(ks.begin(), ks.end(), g.k) == ks.end()) ks.push_back(g.k);
    if (ks.empty()) return out;
    auto one = [&](int c) {
        Frames F(y.sampleRate(), oldRate, ks, origin);
        const std::size_t frames = y.frames() / F.hop + 5;
        std::vector<C> Z(F.n);
        double w2 = 0.0; // overlap sum of the squared window: constant for hop n/4
        for (std::size_t i = 0; i < F.n; i += F.hop) w2 += F.win[i] * F.win[i];
        auto& o = out.channel(c);
        for (std::size_t f = 0; f < frames; ++f) {
            F.load(y.channel(c), f);
            std::fill(Z.begin(), Z.end(), C(0));
            for (const auto& g : images) {
                if (g.channel != c || std::abs(g.k) > most) continue;
                for (std::size_t k = 1; k + 1 < F.bins; ++k)
                    if (g.gain[k] != std::complex<float>()) Z[k] += times(C(g.gain[k]), F.copy(g.k, k));
            }
            for (std::size_t k = 1; k + 1 < F.bins; ++k) Z[F.n - k] = std::conj(Z[k]);
            F.plan.inverse(Z);
            const auto a = static_cast<std::ptrdiff_t>(f * F.hop) - static_cast<std::ptrdiff_t>(F.n - F.hop);
            for (std::size_t i = 0; i < F.n; ++i) {
                const auto s = a + static_cast<std::ptrdiff_t>(i);
                if (s >= 0 && s < static_cast<std::ptrdiff_t>(o.size())) o[static_cast<std::size_t>(s)] += Z[i].real() * F.win[i] / w2;
            }
        }
    };
    std::vector<std::thread> pool;
    for (int c = 1; c < y.channels(); ++c) pool.emplace_back(one, c);
    one(0);
    for (auto& t : pool) t.join();
    return out;
}

AudioBuffer minus(const AudioBuffer& a, const AudioBuffer& b) {
    AudioBuffer y = a;
    for (int c = 0; c < y.channels(); ++c)
        for (std::size_t i = 0; i < y.frames(); ++i) y.channel(c)[i] -= b.channel(c)[i];
    return y;
}
// x = s + copies(s) solved for s by going round: loud copies also lie in the part they are copies of.
AudioBuffer solveKnown(const AudioBuffer& x, double origin, const MirrorModel& m) {
    AudioBuffer s = x;
    for (int i = 0; i < 3; ++i) s = minus(x, render(s, origin, m.oldRate, m.known, 3));
    return minus(x, render(s, origin, m.oldRate, m.known));
}

std::size_t secondsHop(double fs, std::size_t hop) { return std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(fs / static_cast<double>(hop)))); }
// For every second: how many cells got quieter from a to b, each cell counted between -1 (louder) and 1 (gone).
std::vector<double> quieterPerSecond(const std::vector<double>& a, const std::vector<double>& b, double fs) {
    const std::size_t n = fftFor(fs), hop = n / 2, bins = n / 2 + 1, frames = a.size() / hop + 1, per = secondsHop(fs, hop);
    const auto win = stft::hannPeriodic(n);
    const stft::FftPlan plan(n);
    std::vector<C> z(n);
    std::vector<double> P(bins + 1, 0.0), Q(bins + 1, 0.0), help(frames / per + 1, 0.0);
    for (std::size_t f = 0; f < frames; ++f) {
        for (std::size_t i = 0; i < n; ++i) { const std::size_t s = f * hop + i; z[i] = s < a.size() ? C(a[s], b[s]) * win[i] : C(0); } // two real signals in one FFT
        plan.forward(z);
        for (std::size_t k = 0; k < bins; ++k) {
            const C u = z[k], v = std::conj(z[(n - k) % n]);
            P[k + 1] = P[k] + 0.25 * std::norm(u + v);
            Q[k + 1] = Q[k] + 0.25 * std::norm(u - v);
        }
        const double quiet = kQuiet * P[bins] / static_cast<double>(bins);
        for (std::size_t k = 0; k < bins; k += 5) {
            const std::size_t hi = std::min(bins, k + 5);
            const double pa = P[hi] - P[k] + quiet, pb = Q[hi] - Q[k] + quiet;
            if (pa + pb > 1e-13) help[f / per] += (pa - pb) / std::max(pa, pb);
        }
    }
    return help;
}

std::vector<FitOne> gatherAll(const AudioBuffer& y, double origin, double fo, const std::vector<int>& orders, std::size_t f0, std::size_t f1, const AudioBuffer* from = nullptr) {
    std::vector<FitOne> ch(static_cast<std::size_t>(y.channels()));
    auto one = [&](int c) {
        Frames F(y.sampleRate(), fo, orders, origin);
        ch[static_cast<std::size_t>(c)] = gather(y.channel(c), F, f0, f1, from ? &from->channel(c) : nullptr);
    };
    std::vector<std::thread> pool;
    for (int c = 1; c < y.channels(); ++c) pool.emplace_back(one, c);
    one(0);
    for (auto& t : pool) t.join();
    return ch;
}

// Both channels in one: a sample-rate change treats left and right alike.
FitOne pool(const std::vector<FitOne>& all) {
    FitOne p = all.front();
    for (std::size_t c = 1; c < all.size(); ++c)
        for (int h = 0; h < 2; ++h)
            for (std::size_t k = 0; k < p.act.size(); ++k) {
                Cell& a = p.half[h][k];
                const Cell& b = all[c].half[h][k];
                for (std::size_t i = 0; i < a.A.size(); ++i) a.A[i] += b.A[i];
                for (std::size_t i = 0; i < a.b.size(); ++i) a.b[i] += b.b[i];
                a.e += b.e;
            }
    return p;
}

// Copies with freely fitted gains, taken out of y in rounds. Returns what the first round explains; `total` = energy taken out so far.
double fitFree(AudioBuffer& y, double origin, MirrorModel& m, double& total) {
    const double fs = y.sampleRate();
    const std::size_t frames = y.frames() / (m.fftSize / 4) + 3;
    double explained = 0.0;
    for (int round = 0; round < kRounds; ++round) {
        const auto orders = ordersFor(m.oldRate, fs, 3 * round + 1, 3 * round + 3);
        if (orders.empty()) break;
        const auto ch = gatherAll(y, origin, m.oldRate, orders, 0, frames);
        const FitOne both = pool(ch);
        const std::size_t bins = both.act.size();
        std::vector<ImageGain> images;
        double gained = 0.0, cells = 0.0;
        for (int c = 0; c < y.channels(); ++c) {
            const auto& own = ch[static_cast<std::size_t>(c)];
            // the gains that predict the other half of this channel best: fitted on both channels or on this one, over a narrow or a wide stretch
            Judged win = heldOut(both, own, fs);
            const FitOne* from = &both;
            if (y.channels() > 1)
                if (Judged alone = heldOut(own, own, fs); alone.gain > win.gain) { win = std::move(alone); from = &own; }
            gained += win.gain;
            cells += cellsOf(own);
            const auto G = gains(*from, true, true, win.smooth);
            for (int k : orders) {
                ImageGain g{c, k, std::vector<std::complex<float>>(bins)};
                bool any = false;
                for (std::size_t b = 0; b < bins; ++b)
                    for (std::size_t i = 0; i < kMaxActive && win.ok[b]; ++i)
                        if (own.act[b][i] == k) {
                            g.gain[b] = std::complex<float>(G[b][i]);
                            any = true;
                        }
                if (any) images.push_back(std::move(g));
            }
        }
        if (round == 0) explained = cells > 0.0 ? gained / cells : 0.0;
        if (images.empty()) break;
        const auto img = render(y, origin, m.oldRate, images);
        const double e = energy(img);
        if (total > 0.0 && e < 0.003 * total) break; // 25 dB under what is already out
        total += e;
        y = minus(y, img);
        m.rounds.push_back(std::move(images));
    }
    return explained;
}

// First sample of the loudest stretch of that length (whole seconds). By the root of the energy: one loud drop does not decide alone.
std::size_t loudest(const AudioBuffer& x, double seconds) {
    const auto step = static_cast<std::size_t>(x.sampleRate()), len = static_cast<std::size_t>(seconds);
    if (x.frames() <= len * step) return 0;
    std::vector<double> sec(x.frames() / step + 1, 0.0);
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) sec[i / step] += x.channel(c)[i] * x.channel(c)[i];
    std::size_t from = 0;
    double best = -1.0;
    for (std::size_t q = 0; (q + len) * step <= x.frames(); ++q) {
        double e = 0.0;
        for (std::size_t j = q; j < q + len; ++j) e += std::sqrt(sec[j]);
        if (e > best) { best = e; from = q * step; }
    }
    return from;
}
AudioBuffer part(const AudioBuffer& x, std::size_t from, double seconds) {
    const std::size_t n = std::min(x.frames() - from, static_cast<std::size_t>(seconds) * static_cast<std::size_t>(x.sampleRate()));
    AudioBuffer y(x.channels(), n, x.sampleRate());
    for (int c = 0; c < x.channels(); ++c) std::copy_n(x.channel(c).begin() + static_cast<std::ptrdiff_t>(from), n, y.channel(c).begin());
    return y;
}

// Among the shifts within half a frame rate of fo: the one whose turning fits the song best. What bin and copy have in common is followed over the frames in stripes of 500 Hz, and one long FFT per
// stripe shows how fast it turns.
double bestNear(const AudioBuffer& x, double origin, double fo) {
    const double fs = x.sampleRate();
    Frames F(fs, fo, ordersFor(fo, fs, 1, 1), origin);
    if (F.ks.empty()) return fo;
    const std::size_t frames = x.frames() / F.hop + 3, wide = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(500.0 * static_cast<double>(F.n) / fs))), stripes = F.bins / wide + 1;
    std::size_t Z = 1;
    while (Z < 4 * frames) Z *= 2;
    const stft::FftPlan plan(Z);
    std::vector<double> turning(Z, 0.0), P(F.bins + 1);
    std::vector<std::vector<C>> r(F.ks.size() * stripes, std::vector<C>(Z));
    for (int c = 0; c < x.channels(); ++c) {
        for (auto& v : r) std::fill(v.begin(), v.end(), C(0));
        for (std::size_t f = 0; f < frames; ++f) {
            F.load(x.channel(c), f);
            P[0] = 0.0;
            for (std::size_t k = 0; k < F.bins; ++k) P[k + 1] = P[k] + std::norm(F.Y[k]);
            for (std::size_t q = 0; q < F.ks.size(); ++q)
                for (std::size_t k = 1; k + 1 < F.bins; ++k) {
                    if (!F.active(F.ks[q], k)) continue;
                    const std::size_t lo = k > 16 ? k - 16 : 0, hi = std::min(F.bins, k + 17);
                    const double p = (P[hi] - P[lo]) / static_cast<double>(hi - lo) + kQuiet * P[F.bins] / static_cast<double>(F.bins);
                    if (!(p > 1e-14)) continue;
                    const C s = F.copy(F.ks[q], k), v = conjTimes(s, F.Y[k]) / (p + kSourceFloor * std::norm(s));
                    r[q * stripes + k / wide][f] += F.ks[q] > 0 ? v : std::conj(v);
                }
        }
        for (auto& v : r) {
            plan.forward(v);
            for (std::size_t i = 0; i < Z; ++i) turning[i] += std::norm(v[i]);
        }
    }
    const auto k = static_cast<std::size_t>(std::max_element(turning.begin(), turning.end()) - turning.begin());
    const double a = std::sqrt(turning[(k + Z - 1) % Z]), b = std::sqrt(turning[k]), d = std::sqrt(turning[(k + 1) % Z]), den = a - 2.0 * b + d;
    double at = static_cast<double>(k) + (den < 0.0 ? 0.5 * (a - d) / den : 0.0);
    if (at > 0.5 * static_cast<double>(Z)) at -= static_cast<double>(Z);
    return fo + at * fs / static_cast<double>(F.hop) / static_cast<double>(Z);
}

// The usual rate whose copies are in the song, or 0. Looks at the loudest 10 seconds.
double findRate(const AudioBuffer& song, double songOrigin) {
    const double fs = song.sampleRate();
    const std::size_t from = loudest(song, kSearchSec);
    const AudioBuffer x = part(song, from, kSearchSec);
    const double origin = songOrigin + static_cast<double>(from);
    const std::size_t frames = x.frames() / (fftFor(fs) / 4) + 3;
    struct Try { double fo, share; }; // share of the cells its copies explain (held out)
    std::vector<Try> tries;
    for (double fo : kUsual)
        if (fo <= 2.2 * fs && std::fabs(wrap(fo, fs)) > 1.0) tries.push_back({fo, 0.0});
    // 1. every usual rate, first copies only
    std::atomic<std::size_t> next{0};
    auto screen = [&] {
        for (std::size_t i = next++; i < tries.size(); i = next++) {
            Frames F(fs, tries[i].fo, ordersFor(tries[i].fo, fs, 1, 1), origin);
            std::vector<FitOne> ch;
            for (int c = 0; c < x.channels(); ++c) ch.push_back(gather(x.channel(c), F, 0, frames));
            const FitOne f = pool(ch);
            const double cells = cellsOf(f);
            tries[i].share = cells > 0.0 ? heldOut(f, f, fs).gain / cells : 0.0;
        }
    };
    std::vector<std::thread> crew;
    for (unsigned t = 1; t < std::clamp(std::thread::hardware_concurrency(), 1u, 4u); ++t) crew.emplace_back(screen);
    screen();
    for (auto& t : crew) t.join();
    std::sort(tries.begin(), tries.end(), [](const Try& a, const Try& b) { return a.share != b.share ? a.share > b.share : a.fo < b.fo; });
    // 2. the best of them with three orders of copies. (A rate that is off by half a hertz explains nothing: the phase of its copies turns between the two halves.)
    auto fit = [&](double fo, const AudioBuffer* other = nullptr) -> Try {
        const Frames F(fs, fo, ordersFor(fo, fs, 1, 3), origin);
        const FitOne f = pool(gatherAll(x, origin, fo, F.ks, 0, frames, other));
        const double cells = cellsOf(f);
        return {fo, cells > 0.0 ? std::max(heldOut(f, f, fs).gain, fitConverter(f, F).gain) / cells : 0.0};
    };
    std::vector<Try> fitted;
    Try best{0.0, 0.0};
    for (const auto& t : tries) {
        if (fitted.size() >= kTries || t.share < kWorthFitting) break;
        fitted.push_back(fit(t.fo));
        if (fitted.back().share > best.share) best = fitted.back();
    }
    if (!(best.share > kMinExplained)) return 0.0;
    // 3. Rates that differ by the new rate, or are its mirror (44100 and 92100 at 48000), put their copies in the same places and explain about the same:
    // the best of all names the family, and in the family a low rate goes before a high one.
    double rate = best.fo;
    for (const auto& t : fitted)
        if (t.share >= kSameGain * best.share && std::fabs(std::fabs(wrap(t.fo, fs)) - std::fabs(wrap(best.fo, fs))) < 0.05) rate = std::min(rate, t.fo);
    // 4. Raw synth waves (chip tunes, drones) have overtones that line up under many shifts by accident. A converter has one: no unrelated shift may come near it.
    const double grid = static_cast<double>(std::gcd(std::llround(rate), std::llround(fs))); // all copies of copies of a crude converter lie on multiples of this (300 Hz for 44100 at 48000)
    const auto related = [&](double fo) {
        if (std::fabs(fo - grid * std::round(fo / grid)) < 3.0) return true;
        for (int j = 1; j <= 4; ++j)
            for (int k = 1; k <= 3 * kRounds; ++k) // the lines of the strongest copies are wide when the music is short hits
                if (std::fabs(std::fabs(wrap(j * fo, fs)) - std::fabs(wrap(k * rate, fs))) < (j == 1 && k <= 3 ? 100.0 : 3.0)) return true;
        return false;
    };
    const auto rival = [&](const Try& t) { return !related(t.fo) && t.share * kAlone > best.share; };
    if (std::any_of(fitted.begin(), fitted.end(), rival)) return 0.0;
    // A drone held on a note that fits the rate has that one shift too. But a copy belongs to its moment, and a drone matches what it was 1.4 seconds ago just as well.
    AudioBuffer ago = x;
    for (int c = 0; c < x.channels(); ++c) std::rotate(ago.channel(c).begin(), ago.channel(c).begin() + static_cast<std::ptrdiff_t>(std::min(x.frames() / 3, static_cast<std::size_t>(kOtherTime * fs))), ago.channel(c).end());
    if (fit(rate, &ago).share * kAlone > best.share) return 0.0;
    int looked = 0;
    for (double sum : mirrorSums(x, 12)) {
        if (related(sum) || looked >= 4) continue;
        ++looked;
        const double exact = refineRate(x, origin, sum, 0, frames, 1);
        if (exact >= kMinOldRate && !related(exact) && rival(fit(exact))) return 0.0;
    }
    // 5. A click is a copy of itself under every shift, and so is a dry tick of a drum machine or the first moment of a note, as long as the shift makes whole turns from one to the next. Songs on an
    // exact tempo (90 BPM, or anything on round times) do that for the usual rates by accident. Then they do it for shifts no converter makes as well: round ones, and the ones that suit this song best.
    const double most = best.share - std::max(kMinExplained, kBeyond * best.share);
    for (double off : {100.0, 1100.0, 1200.0}) if (fit(rate + off).share > most) return 0.0;
    for (double off : {-200.0, 200.0}) if (fit(bestNear(x, origin, rate + off)).share > most) return 0.0;
    return rate;
}

} // namespace

MirrorModel fitMirrors(const AudioBuffer& song) {
    MirrorModel m;
    const double fs = song.sampleRate();
    if (!(energy(song) > 0.0)) return m;
    // the fit looks at up to a minute from the loudest stretch of the song
    const std::size_t from = loudest(song, kFitSec);
    const AudioBuffer x = part(song, from, kFitSec);
    const double origin = static_cast<double>(from), songE = energy(x);
    if (!(songE > 0.0)) return m;
    const std::size_t hop = fftFor(fs) / 4, frames = x.frames() / hop + 3;
    m.oldRate = findRate(x, origin);
    if (!(m.oldRate > 0.0)) return m;
    m.fftSize = fftFor(fs);
    AudioBuffer y = x;
    double total = 0.0;
    KnownFit known;
    bool sure = false;
    {   // a converter whose damage is known? Then all its copies are known, also the ones that lie under the music.
        const Frames F(fs, m.oldRate, ordersFor(m.oldRate, fs, 1, 3), origin);
        const FitOne both = pool(gatherAll(x, origin, m.oldRate, F.ks, 0, frames));
        const double open = heldOut(both, both, fs).gain;
        known = fitConverter(both, F);
        const double cells = cellsOf(both);
        if (known.c && (known.gain < kKnownShare * open || known.gain < kMinExplained * cells)) known.c = nullptr;
        sure = known.c && known.gain >= kKnownSure * open;
        if (known.c) {
            for (int k : ordersFor(m.oldRate, fs, 1, 3 * kRounds)) {
                ImageGain g{0, k, std::vector<std::complex<float>>(F.bins)};
                for (std::size_t b = 0; b < F.bins; ++b)
                    if (F.active(k, b) && std::fabs(F.sourceHz(k, b)) <= known.top * m.oldRate) g.gain[b] = std::complex<float>(converterGain(*known.c, m.oldRate, k, F.sourceHz(k, b), known.phase));
                for (g.channel = 0; g.channel < x.channels(); ++g.channel) m.known.push_back(g);
            }
            y = solveKnown(x, origin, m);
            total = energy(minus(x, y));
            m.converter = known.c->name;
            m.explained = known.gain / cells;
        }
    }
    const double rest = fitFree(y, origin, m, total);
    if (!known.c) m.explained = rest;
    if (known.c && !sure) { // which way makes the song quieter in more places?
        MirrorModel other;
        other.oldRate = m.oldRate;
        other.fftSize = m.fftSize;
        AudioBuffer z = x;
        double taken = 0.0, now = 0.0, then = 0.0;
        other.explained = fitFree(z, origin, other, taken);
        for (int c = 0; c < x.channels(); ++c) {
            for (double v : quieterPerSecond(x.channel(c), y.channel(c), fs)) now += v;
            for (double v : quieterPerSecond(x.channel(c), z.channel(c), fs)) then += v;
        }
        if (then > now) { m = std::move(other); total = taken; }
    }
    m.imageDb = total > 0.0 ? 10.0 * std::log10(total / songE) : -200.0;
    m.found = m.explained > kMinExplained && m.imageDb >= kFloorDb;
    return m;
}

AudioBuffer removeMirrors(const AudioBuffer& x, const MirrorModel& m) {
    const double fs = x.sampleRate();
    if ((m.known.empty() && m.rounds.empty()) || m.fftSize == 0 || m.fftSize != fftFor(fs)) return x;
    AudioBuffer y = m.known.empty() ? x : solveKnown(x, 0.0, m);
    for (const auto& images : m.rounds) y = minus(y, render(y, 0.0, m.oldRate, images));
    // Only where it helps: a second of the song whose cells do not get quieter keeps its original sound (a part that was added later, or a stretch without the fault).
    const std::size_t n = m.fftSize, hop = n / 2, per = secondsHop(fs, hop);
    for (int c = 0; c < x.channels(); ++c) {
        const auto& a = x.channel(c);
        auto& b = y.channel(c);
        const auto help = quieterPerSecond(a, b, fs);
        const std::size_t len = per * hop, fade = len / 4;
        for (std::size_t i = 0; i < a.size(); ++i) {
            const std::size_t at = i > n / 2 ? i - n / 2 : 0, q = std::min(at / len, help.size() - 1), in = at - q * len; // a frame speaks for its middle
            double w = help[q] > 0.0 ? 1.0 : 0.0;
            if (in < fade && q > 0) w += ((help[q - 1] > 0.0 ? 1.0 : 0.0) - w) * (1.0 - static_cast<double>(in) / static_cast<double>(fade));
            if (w < 1.0) b[i] = a[i] + w * (b[i] - a[i]);
        }
    }
    return y;
}

} // namespace cw::alias
