// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "engines/dropout/LevelDrop.h"

#include "core/numerics/Parallel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>
#include <utility>

namespace cw::dropout {
namespace {
using cd = std::complex<double>;

constexpr double kMinDb = 4.0, kMaxDb = 26.0; // smaller is what mixes and compressors do, larger leaves nothing to bring back
constexpr double kMinSec = 0.025, kMaxSec = 0.3; // a longer quiet stretch is more often a note let go and struck again
constexpr double kBandHz = 750.0, kTopHz = 7500.0;
constexpr double kGapSec = 0.0115;   // left out at an edge: up to 6 ms of ramp and the blur of the band filters
constexpr double kUsable = 2.5;      // dB; a band with a larger margin of error says nothing
constexpr double kSure = 0.8;        // dB; margin of error of a proven edge
constexpr double kCertain = 0.35;    // dB; such an edge may carry a partner that is only likely (a note or a drum hit right at the other edge)
constexpr double kLikely = 1.5;      // dB
// Three ways to be sure. share: of the sound around an edge, what the notes and a straight fade explain. inner: the same behind the edge alone (on a deep drop-out the quiet part would not count otherwise).
// proof: how many times less is left unexplained behind the edges than without a drop-out (geometric mean of both). edge: seconds an edge may last; a longer one is a fade, or a synth that lets a note go.
// err: margin of error of the gain at the less sure edge as the bands tell it, dB (at least two bands); apart: how far the gains that the wave names at the two edges may differ, dB.
struct Rule { double share, inner, proof, edge, err, apart; };
constexpr std::array<Rule, 3> kRules{{{0.95, 0.85, 100.0, 0.008, 99.0, 2.0}, {0.9, 0.7, 30.0, 0.006, 99.0, 2.0}, {0.9, 0.7, 8.0, 0.006, 0.5, 2.0}}};
// The same where one edge was only found by looking for the other.
constexpr std::array<Rule, 3> kSearched{{{0.98, 0.85, 100.0, 0.008, 99.0, 0.7}, {0.98, 0.9, 30.0, 0.005, 99.0, 1.0}, {0.98, 0.985, 60.0, 0.006, 99.0, 1.5}}};
constexpr double kShare = 0.95, kInner = 0.85; // what a good fit reaches
constexpr double kApart = 1.5;       // dB; so far may the wave name another gain than the bands
constexpr double kWaveSays = 10.0;    // independent numbers in the wave around an edge
constexpr double kSpike = 2.0;       // 3 dB
constexpr double kPlain = 300.0;     // an edge this well proven is where it is
constexpr double kAstray = 0.028;    // seconds; so far may a hit lead an edge astray
constexpr double kAhead = 0.015;     // seconds the notes are followed into the drop-out from outside
constexpr double kMiddle = 0.5;      // dB; margin of error with which the middle has to name the gain that the difference of the channels names
constexpr double kBeside = 100.0;    // proof asked for where the other channel is gone by: with it a real drop-out is explained nearly completely
constexpr int kWitness = 5;          // there, an edge with less proof than that has to be heard in this many bands (real ones: 7 and up)
constexpr double kSideFloor = 1e-5;  // -50 dB: what the channels differ by has to be more than rounding
constexpr double kHairDb = 0.3;      // dB; no band is trusted closer than this
constexpr double kRidge = 1e-7;      // -70 dB: what lies under the notes of a band by this much does not count
constexpr int kMaxOrder = 32;
constexpr std::array<double, 3> kOutside{0.1, 0.05, 0.03}, kInside{0.1, 0.03, 0.015}; // seconds learned from on either side

struct Edge { double db = 0.0, err = 99.0; int bands = 0, t = 0, outside = 0, inside = 0; // t: band sample the gap starts at; then how many were learned from
    bool usable() const { return bands > 0; } bool inRange() const { return bands > 0 && db <= -kMinDb && db >= -kMaxDb; }
    bool sure() const { return inRange() && err < kSure; }
    bool certain() const { return inRange() && err < kCertain && bands >= 2; }
    bool likely() const { return inRange() && err < kLikely; } };

// ---- bands ----
struct Bands {
    double rate = 0.0;           // of the band signals
    std::size_t step = 1;        // song samples per band sample
    std::vector<std::vector<cd>> z;
    std::vector<double> floor;   // power under which a band is silent
    int reach = 0;               // band samples either side that make one song sample
    std::vector<std::vector<cd>> back; // what one band sample adds to the song samples from -reach*step to +reach*step around it
    // The other channel, if it is known not to have fallen. What both channels share (a kick, a lead in the middle, a hit right at the edge) then hides nothing: all questions are asked of this channel, at the
    // gain looked for, less the other one. Only there the notes have to run on.
    const Bands* ref = nullptr;
    const cd* other(std::size_t q) const { return ref ? ref->z[q].data() : nullptr; }
    int len() const { return z.empty() ? 0 : static_cast<int>(z[0].size()); }
};
// over: band rate against band width. cut: where the band filters are at half height, against the band rate. floor: power under which a band is silent.
Bands split(const std::vector<double>& x, double fs, double over, double cut, double floor) {
    Bands b;
    b.step = std::max<std::size_t>(1, static_cast<std::size_t>(fs / (over * kBandHz)));
    b.rate = fs / static_cast<double>(b.step);
    const auto n = static_cast<std::size_t>(std::floor(std::min(kTopHz, 0.45 * fs) / kBandHz));
    const std::size_t len = x.size() / b.step + 1;
    const auto half = static_cast<std::ptrdiff_t>(std::ceil(1.5 * fs / (b.rate - kBandHz)));
    std::vector<double> proto(static_cast<std::size_t>(2 * half + 1));
    double sum = 0.0;
    for (std::ptrdiff_t i = -half; i <= half; ++i) { // low-pass, Blackman window
        const double t = static_cast<double>(i) * 2.0 * cut * b.rate / fs, u = std::numbers::pi * static_cast<double>(i) / static_cast<double>(half + 1);
        const double v = (i != 0 ? std::sin(std::numbers::pi * t) / (std::numbers::pi * t) : 1.0) * (0.42 + 0.5 * std::cos(u) + 0.08 * std::cos(2.0 * u));
        proto[static_cast<std::size_t>(i + half)] = v;
        sum += v;
    }
    b.z.resize(n);
    b.floor.assign(n, floor);
    par::forEach(n, [&](std::size_t q) { // every band on its own
        const double w = 2.0 * std::numbers::pi * (static_cast<double>(q) + 0.5) * kBandHz / fs;
        std::vector<double> re(proto.size()), im(proto.size());
        for (std::size_t i = 0; i < proto.size(); ++i) {
            const double a = w * (static_cast<double>(i) - static_cast<double>(half));
            re[i] = proto[i] / sum * std::cos(a);
            im[i] = -proto[i] / sum * std::sin(a);
        }
        std::vector<cd> z(len);
        for (std::size_t j = 0; j < len; ++j) { // not moved down to 0 Hz: a constant phase step from one band sample to the next, which the predictor learns
            const auto mid = static_cast<std::ptrdiff_t>(j * b.step);
            const auto from = std::max<std::ptrdiff_t>(0, mid - half), to = std::min(static_cast<std::ptrdiff_t>(x.size()) - 1, mid + half);
            double r = 0.0, m = 0.0;
            for (auto k = from; k <= to; ++k) {
                const double v = x[static_cast<std::size_t>(k)];
                const auto c = static_cast<std::size_t>(k - mid + half);
                r += re[c] * v;
                m += im[c] * v;
            }
            z[j] = {r, m};
        }
        b.z[q] = std::move(z);
    });
    return b;
}

// Do two edges tell of the same gain?
bool agree(const Edge& a, const Edge& b) {
    const double off = std::fabs(a.db - b.db), err = std::hypot(a.err, b.err);
    if (a.sure() && b.sure()) return off <= std::min(2.5, std::max(1.5, 3.0 * err));
    return ((a.certain() && b.likely()) || (b.certain() && a.likely())) && off <= std::min(2.0, 2.0 * err);
}

Bands forEdges(const std::vector<double>& x, double fs) {
    double song = 0.0;
    for (double v : x) song += v * v;
    return split(x, fs, 1.6, 0.5, std::max(song / static_cast<double>(std::max<std::size_t>(1, x.size())) * 1e-7, 1e-13));
}

// The same bands with filters that add up to the whole, and the way back to the song.
Bands forPlaces(const std::vector<double>& x, double fs, double floor) {
    Bands b = split(x, fs, 2.2, 0.5 / 2.2, floor);
    b.reach = 8;
    const double step = static_cast<double>(b.step), wide = static_cast<double>(b.reach) * step;
    for (std::size_t q = 0; q < b.z.size(); ++q) {
        std::vector<cd> k(2 * static_cast<std::size_t>(b.reach) * b.step + 1);
        const double turn = 2.0 * std::numbers::pi * (static_cast<double>(q) + 0.5) * kBandHz / fs;
        for (std::size_t j = 0; j < k.size(); ++j) {
            const double off = static_cast<double>(j) - wide, d = off / step, c = std::cos(0.5 * std::numbers::pi * d / static_cast<double>(b.reach + 1));
            k[j] = std::polar(1.0, turn * off) * (2.0 * (std::fabs(d) < 1e-9 ? 1.0 : std::sin(std::numbers::pi * d) / (std::numbers::pi * d)) * c * c);
        }
        b.back.push_back(std::move(k));
    }
    return b;
}
// Adds what band sample k of band q, if it is v, puts into the song samples [lo, lo + out.size()).
void addBack(const Bands& b, std::size_t q, int k, cd v, std::ptrdiff_t lo, std::vector<double>& out) {
    const auto& h = b.back[q];
    const std::ptrdiff_t at = (static_cast<std::ptrdiff_t>(k) - b.reach) * static_cast<std::ptrdiff_t>(b.step);
    const auto from = std::max(at, lo), to = std::min(at + static_cast<std::ptrdiff_t>(h.size()), lo + static_cast<std::ptrdiff_t>(out.size()));
    for (auto j = from; j < to; ++j) { const cd& c = h[static_cast<std::size_t>(j - at)]; out[static_cast<std::size_t>(j - lo)] += v.real() * c.real() - v.imag() * c.imag(); }
}

// ---- one edge in one band ----
struct Work { std::vector<cd> r, R, A, a, c, h, M, bc, bh, uc, uh, seg, ref, less; };
bool cholesky(std::vector<cd>& A, int n) {
    auto at = [&](int i, int j) -> cd& { return A[static_cast<std::size_t>(i * n + j)]; };
    for (int j = 0; j < n; ++j) {
        double d = at(j, j).real();
        for (int k = 0; k < j; ++k) d -= std::norm(at(j, k));
        if (!(d > 0.0)) return false;
        d = std::sqrt(d);
        at(j, j) = d;
        for (int i = j + 1; i < n; ++i) {
            double re = at(i, j).real(), im = at(i, j).imag();
            const cd *p = &at(i, 0), *q = &at(j, 0);
            for (int k = 0; k < j; ++k) { // minus p conj(q)
                re -= p[k].real() * q[k].real() + p[k].imag() * q[k].imag();
                im -= p[k].imag() * q[k].real() - p[k].real() * q[k].imag();
            }
            at(i, j) = cd(re / d, im / d);
        }
    }
    return true;
}
void backSolve(const std::vector<cd>& A, int n, std::vector<cd>& b) {
    auto at = [&](int i, int j) { return A[static_cast<std::size_t>(i * n + j)]; };
    auto v = [&](int i) -> cd& { return b[static_cast<std::size_t>(i)]; };
    for (int i = 0; i < n; ++i) { cd s = v(i); for (int k = 0; k < i; ++k) s -= at(i, k) * v(k); v(i) = s / at(i, i).real(); }
    for (int i = n - 1; i >= 0; --i) { cd s = v(i); for (int k = i + 1; k < n; ++k) s -= std::conj(at(k, i)) * v(k); v(i) = s / at(i, i).real(); }
}
// Adds the normal equations of the predictor over x[s, e), forwards and backwards, scaled to a level of 1.
bool learn(const cd* x, int s, int e, int order, Work& w) {
    const int n = order + 1;
    if (e - s <= order) return false;
    auto r = [&](int i, int j) -> cd& { return w.r[static_cast<std::size_t>(i * n + j)]; };
    w.r.assign(static_cast<std::size_t>(n * n), cd{});
    for (int j = 0; j < n; ++j) for (int k = s + order; k < e; ++k) r(0, j) += std::conj(x[k]) * x[k - j];
    for (int i = 1; i < n; ++i) for (int j = i; j < n; ++j) r(i, j) = r(i - 1, j - 1) + std::conj(x[s + order - i]) * x[s + order - j] - std::conj(x[e - i]) * x[e - j];
    if (!(r(0, 0).real() > 0.0)) return false;
    const double k = static_cast<double>(e - s - order) / r(0, 0).real();
    for (int i = 0; i < n; ++i)
        for (int j = i; j < n; ++j) {
            w.R[static_cast<std::size_t>(i * n + j)] += k * r(i, j);
            w.R[static_cast<std::size_t>((order - j) * n + order - i)] += k * r(i, j);
        }
    return true;
}
// Level of x[t + gap, t + gap + right) against x[t - left, t), as the notes that run through the gap tell it.
// fill: also leaves the notes as they run through the gap, at the level of the left side, in w.uc.
// ref: the other channel (Bands::ref), or null. Then the notes are those of x less ref on the left side, and of x at the level of the left side less ref on the right; `guess` is that level for the learning only
// (0: not known yet, learn from the left side alone).
Edge bandEdge(const cd* x, const cd* ref, int t, int gap, int left, int right, int order, Work& w, bool fill = false, double guess = 0.0) {
    const int n = order + 1;
    auto sz = [](int v) { return static_cast<std::size_t>(v); };
    w.R.assign(sz(n * n), cd{});
    if (ref) { // [0, left) and [left + gap, left + gap + right)
        w.less.assign(sz(left + gap + right), cd{});
        for (int k = 0; k < left; ++k) w.less[sz(k)] = x[t - left + k] - ref[t - left + k];
        if (guess > 0.0) for (int k = left + gap; k < left + gap + right; ++k) w.less[sz(k)] = guess * x[t - left + k] - ref[t - left + k];
    }
    const cd* own1 = ref ? w.less.data() : x + (t - left);
    const cd* own2 = own1 + (left + gap);
    const bool l = learn(own1, 0, left, order, w), r = (!ref || guess > 0.0) && learn(own2, 0, right, order, w);
    if (!l && !r && !ref) return {};
    double tr = 0.0;
    for (int i = 1; i < n; ++i) tr += w.R[sz(i * n + i)].real();
    w.A.assign(sz(order * order), cd{});
    w.a.assign(sz(n), cd{});
    w.uc.assign(sz(order), cd{});
    if (l || r) {
        for (int i = 0; i < order; ++i) {
            for (int j = 0; j <= i; ++j) w.A[sz(i * order + j)] = std::conj(w.R[sz((j + 1) * n + i + 1)]);
            w.A[sz(i * order + i)] += kRidge * tr / static_cast<double>(order);
            w.uc[sz(i)] = -std::conj(w.R[sz(i + 1)]);
        }
        if (!cholesky(w.A, order)) return {};
        backSolve(w.A, order, w.uc);
    } // else both channels are the same sample for sample: nothing is left to run on
    w.a[0] = 1.0;
    for (int i = 0; i < order; ++i) w.a[sz(i + 1)] = w.uc[sz(i)];
    // how far the predictor is off by itself, on either side
    auto miss = [&](const cd* y, int count) {
        double v = 0.0;
        for (int k = order; k < count; ++k) { cd q{}; for (int i = 0; i < n; ++i) q += w.a[sz(i)] * y[k - i]; v += std::norm(q); }
        return count > order ? v / static_cast<double>(count - order) : 0.0;
    };
    const double v1 = miss(own1, left), v2 = !ref || guess > 0.0 ? miss(own2, right) : 0.0;
    // the unknowns: the samples of the gap, and the number the right side has to be multiplied by
    const int rows = gap + std::min(order, right);
    w.c.assign(sz(rows), cd{});
    w.h.assign(sz(rows), cd{});
    for (int q = 0; q < rows; ++q)
        for (int i = 0; i < n; ++i) {
            const int m = q - i;
            if (m < 0) { if (-m <= left) w.c[sz(q)] += w.a[sz(i)] * own1[left + m]; }
            else if (m >= gap) {
                w.h[sz(q)] += w.a[sz(i)] * x[t + m];
                if (ref) w.c[sz(q)] -= w.a[sz(i)] * ref[t + m];
            }
        }
    w.M.assign(sz(gap * gap), cd{});
    w.bc.assign(sz(gap), cd{});
    w.bh.assign(sz(gap), cd{});
    for (int i = 0; i < gap; ++i) {
        for (int j = std::max(0, i - order); j <= i; ++j) { cd v{}; for (int q = i; q < rows && q - j <= order; ++q) v += std::conj(w.a[sz(q - i)]) * w.a[sz(q - j)]; w.M[sz(i * gap + j)] = v; }
        w.M[sz(i * gap + i)] += 1e-9;
        for (int q = i; q < rows && q - i <= order; ++q) { w.bc[sz(i)] += std::conj(w.a[sz(q - i)]) * w.c[sz(q)]; w.bh[sz(i)] += std::conj(w.a[sz(q - i)]) * w.h[sz(q)]; }
    }
    if (!cholesky(w.M, gap)) return {};
    w.uc = w.bc;
    w.uh = w.bh;
    backSolve(w.M, gap, w.uc);
    backSolve(w.M, gap, w.uh);
    double cc = 0.0, hh = 0.0, ch = 0.0;
    for (int q = 0; q < rows; ++q) { cc += std::norm(w.c[sz(q)]); hh += std::norm(w.h[sz(q)]); ch += (std::conj(w.h[sz(q)]) * w.c[sz(q)]).real(); }
    for (int i = 0; i < gap; ++i) { cc -= (std::conj(w.bc[sz(i)]) * w.uc[sz(i)]).real(); hh -= (std::conj(w.bh[sz(i)]) * w.uh[sz(i)]).real(); ch -= (std::conj(w.bh[sz(i)]) * w.uc[sz(i)]).real(); }
    if (!(hh > 0.0)) return {};
    const double h = -ch / hh;
    if (!(h > 0.01)) return {};
    if (ref && !(guess > 0.0)) return bandEdge(x, ref, t, gap, left, right, order, w, fill, h); // once more, learning from the inside too
    const double off = std::max(0.0, cc + 2.0 * h * ch + h * h * hh), own = std::max(v1, ref ? v2 : h * h * v2) + 1e-30;
    const double chi = off / (own * static_cast<double>(std::max(1, rows - gap - 1)));
    Edge e;
    e.db = -20.0 * std::log10(h);
    e.err = 8.686 * std::sqrt(0.5 * own * std::max(1.0, chi) / hh) / h;
    e.bands = 1;
    if (fill) {
        for (int i = 0; i < gap; ++i) w.uc[sz(i)] = -(w.uc[sz(i)] + h * w.uh[sz(i)]) + (ref ? ref[t + i] : cd{});
    }
    return e;
}

// ---- one edge, all bands ----
double power(const cd* z, int n) { double v = 0.0; for (int i = 0; i < n; ++i) v += std::norm(z[i]); return v / static_cast<double>(std::max(1, n)); }
// Band samples [from, to) of this channel and of the other one, last one first.
void backwards(const Bands& b, std::size_t q, int from, int to, Work& w) {
    const auto turn = [&](const Bands& of, std::vector<cd>& v) { v.assign(of.z[q].begin() + from, of.z[q].begin() + to); std::reverse(v.begin(), v.end()); };
    turn(b, w.seg);
    if (b.ref) turn(*b.ref, w.ref);
}
// The gap starts at band sample t. `outside`, `inside`: band samples to learn from. in: the drop-out follows the gap; else it lies before it. The answer is always the level inside against outside.
// quick: stops as soon as two bands, and two in three of those that can tell, say that nothing fell.
Edge edgeAt(const Bands& b, int t, int gap, int outside, int inside, bool in, Work& w, bool quick = false) {
    const int left = in ? outside : inside, right = in ? inside : outside;
    if (t - left < 1 || t + gap + right + 1 >= b.len() || inside < 6) return {};
    const int order = std::min(kMaxOrder, 2 * outside / 3);
    std::array<Edge, 16> e{};
    double ws = 0.0, m = 0.0;
    int n = 0, still = 0;
    for (std::size_t q = 0; q < b.z.size(); ++q) {
        const cd* z = b.z[q].data();
        if (power(z + t - left, left) < b.floor[q] || power(z + t + gap, right) < b.floor[q]) continue;
        Edge one;
        if (in) one = bandEdge(z, b.other(q), t, gap, left, right, order, w);
        else { // the same question asked backwards
            backwards(b, q, t - left - 1, t + gap + right + 1, w);
            one = bandEdge(w.seg.data(), b.ref ? w.ref.data() : nullptr, right + 1, gap, right, left, order, w);
        }
        if (!one.usable() || !(one.err < kUsable)) continue;
        const double k = 1.0 / (one.err * one.err + kHairDb * kHairDb);
        ws += k;
        m += k * one.db;
        e[static_cast<std::size_t>(n++)] = one;
        if (one.db - 2.0 * one.err > -kMinDb) ++still;
        if (quick && still >= 2 && 3 * still > 2 * n) return {};
    }
    if (n == 0) return {};
    Edge out;
    out.db = m / ws;
    out.bands = n;
    out.t = t;
    out.outside = outside;
    out.inside = inside;
    double chi = 0.0;
    for (int i = 0; i < n; ++i) { const auto& q = e[static_cast<std::size_t>(i)]; chi += (q.db - out.db) * (q.db - out.db) / (q.err * q.err + kHairDb * kHairDb); }
    out.err = std::sqrt(std::max(1.0, n > 1 ? chi / static_cast<double>(n - 1) : 1.0) / ws);
    return out;
}
// The best answer over all window lengths, with the gap moved by up to two band samples (it has to cover the whole edge). `room`: band samples there are inside the drop-out.
Edge bestNear(const Bands& b, int t, int gap, int room, bool in, Work& w) {
    std::vector<Edge> e;
    int last = -1;
    for (double i : kInside) {
        const int inside = std::min(room, static_cast<int>(i * b.rate));
        if (inside == last) continue;
        last = inside;
        for (double o : kOutside) if (const Edge one = edgeAt(b, t, gap, static_cast<int>(o * b.rate), inside, in, w); one.usable()) e.push_back(one);
    }
    if (e.empty()) return {};
    std::sort(e.begin(), e.end(), [](const Edge& p, const Edge& q) { return p.err < q.err; });
    Edge best = e[0];
    for (int o : {-1, 1, -2, 2}) // only the window lengths that did best
        for (std::size_t k = 0; k < std::min<std::size_t>(3, e.size()); ++k) { const Edge one = edgeAt(b, t + o, gap, e[k].outside, e[k].inside, in, w); if (one.usable() && one.err < best.err) best = one; }
    return best;
}

// Plain level after the gap against before it, dB: the middle one of the bands. With another channel to go by: how far this channel falls against that one.
double levelStep(const Bands& b, int t, int gap, int reach) {
    if (reach < 1 || t - reach < 0 || t + gap + reach >= b.len()) return 0.0;
    std::array<double, 16> d{};
    std::size_t n = 0;
    for (std::size_t q = 0; q < b.z.size(); ++q) {
        const double p = power(&b.z[q][static_cast<std::size_t>(t - reach)], reach), r = power(&b.z[q][static_cast<std::size_t>(t + gap)], reach);
        if (!(p > b.floor[q] && r > b.floor[q])) continue;
        d[n] = 10.0 * std::log10(r / p);
        if (b.ref) {
            const cd* y = b.other(q);
            const double p2 = power(y + t - reach, reach), r2 = power(y + t + gap, reach);
            if (!(p2 > b.floor[q] && r2 > b.floor[q])) continue;
            d[n] -= 10.0 * std::log10(r2 / p2);
        }
        ++n;
    }
    if (n == 0) return 0.0;
    std::sort(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(n));
    return 0.5 * (d[n / 2] + d[(n - 1) / 2]);
}
// Does the plain level fall into the drop-out and come up again? At least a third as far as the notes tell (beating notes and a new one at the edge move the plain level too).
bool heard(const Bands& b, int t, int gap, int room, bool in, double gainDb) {
    const int reach = std::min(room, static_cast<int>(0.02 * b.rate));
    return (in ? 1.0 : -1.0) * levelStep(b, t, gap, reach) <= 0.3 * gainDb;
}

struct EdgeList { std::vector<Edge> in, out; };
EdgeList findEdges(const Bands& b, int gap) {
    const int hop = std::max(1, static_cast<int>(0.0034 * b.rate)), count = b.len() / hop + 1;
    const int look = static_cast<int>(0.02 * b.rate), o1 = static_cast<int>(kOutside[1] * b.rate), i1 = static_cast<int>(0.025 * b.rate), room = static_cast<int>(kInside[0] * b.rate);
    std::vector<std::array<Edge, 2>> at(static_cast<std::size_t>(count));
    constexpr int kTogether = 64;
    par::forEach(static_cast<std::size_t>((count + kTogether - 1) / kTogether), [&](std::size_t stretch) { // every place on its own
        Work w;
        const int a = static_cast<int>(stretch) * kTogether;
        for (int j = a; j < std::min(count, a + kTogether); ++j) {
            const int t = j * hop;
            const double fall = levelStep(b, t, gap, look);
            if (std::fabs(fall) < 1.0) continue;
            for (std::size_t s = 0; s < 2; ++s) {
                if ((s == 0) != (fall < 0.0)) continue;
                const Edge e = edgeAt(b, t, gap, o1, i1, s == 0, w, true);
                if (!e.usable() || e.err > kUsable || e.db - 2.0 * e.err > -kMinDb) continue;
                at[static_cast<std::size_t>(j)][s] = bestNear(b, t, gap, room, s == 0, w);
            }
        }
    });
    EdgeList out;
    for (std::size_t s = 0; s < 2; ++s) { // of neighbours that see the same edge, the surest
        auto& list = s == 0 ? out.in : out.out;
        for (int j = 0; j < count; ++j) {
            const Edge& e = at[static_cast<std::size_t>(j)][s];
            if (!e.likely()) continue;
            if (!list.empty() && e.t - list.back().t <= gap) { if (e.err < list.back().err) list.back() = e; }
            else list.push_back(e);
        }
    }
    return out;
}

// ---- exact times ----
// The middle and the length (song samples) of an edge. How the notes run on without the edge is known in every band; added up they give the wave as it was, and next to it is the wave as it is. What lies
// between them is the way the gain went: a straight line from 1 to the gain of the drop-out, whose middle and length are fitted.
struct Fit {
    double share = 0.0; // of the sound around the edge that such an edge explains
    double inner = 0.0; // the share of the sound inside alone, behind the edge
    double proof = 0.0; // what would be left unexplained there if nothing had fallen, against what is left
    double mid = 0.0, len = 0.0;
    double db = 0.0, err = 99.0; // the gain that fits best, and its margin of error
    double score() const { return len > 0.0 ? std::min(share - kShare, inner - kInner) : -1e9; }
};
// The notes as they would have run on, and the wave as it is, over the edge. Kept as running sums, so that one try of a middle, a length and a gain costs the same however long the piece is.
struct Notes {
    std::vector<double> pd, jpd, pp, jpp, jjpp, ii, dd; // sums of the products of p (as it was), d (as it is, less p) and i (as it is); j: times the place. From outside inwards.
    double lo = 0.0; // song sample of the outermost one
    bool in = true;
    std::size_t count() const { return ii.empty() ? 0 : ii.size() - 1; }
};
Notes gather(std::vector<double> was, std::vector<double> is, std::vector<double> weight, std::ptrdiff_t lo, bool in) {
    Notes n;
    n.in = in;
    const std::size_t count = is.size();
    n.lo = static_cast<double>(lo) + (in ? 0.0 : static_cast<double>(count - 1));
    if (!in) { std::reverse(was.begin(), was.end()); std::reverse(is.begin(), is.end()); std::reverse(weight.begin(), weight.end()); }
    for (auto* v : {&n.pd, &n.jpd, &n.pp, &n.jpp, &n.jjpp, &n.ii, &n.dd}) v->assign(count + 1, 0.0);
    for (std::size_t j = 0; j < count; ++j) {
        const double w = weight.empty() ? 1.0 : weight[j], d = is[j] - was[j], x = static_cast<double>(j), pd = w * was[j] * d, pp = w * was[j] * was[j];
        n.pd[j + 1] = n.pd[j] + pd;
        n.jpd[j + 1] = n.jpd[j] + x * pd;
        n.pp[j + 1] = n.pp[j] + pp;
        n.jpp[j + 1] = n.jpp[j] + x * pp;
        n.jjpp[j + 1] = n.jjpp[j] + x * x * pp;
        n.ii[j + 1] = n.ii[j] + w * is[j] * is[j];
        n.dd[j + 1] = n.dd[j] + w * d * d;
    }
    return n;
}
// The best straight edge with a gain between `low` and `high` (dB).
Fit fitRamp(const Notes& n, double low, double high, double fs) {
    const std::size_t count = n.count();
    if (count < 8 || !(n.ii[count] > 0.0)) return {};
    const double ms = 1e-3 * fs, last = static_cast<double>(count - 1), hLow = std::pow(10.0, low / 20.0) - 1.0, hHigh = std::pow(10.0, high / 20.0) - 1.0;
    struct Side { double h, q, cost; };
    auto cost = [&](double m, double l) { // is = was + h * ramp * was
        const auto a = static_cast<std::size_t>(std::clamp(std::ceil(m - 0.5 * l), 0.0, last + 1.0)), b = std::max(a, static_cast<std::size_t>(std::clamp(std::ceil(m + 0.5 * l), 0.0, last + 1.0)));
        const double u = 1.0 / l, v = 0.5 - m / l;
        const double p = u * (n.jpd[b] - n.jpd[a]) + v * (n.pd[b] - n.pd[a]) + n.pd[count] - n.pd[b];
        const double q = u * u * (n.jjpp[b] - n.jjpp[a]) + 2.0 * u * v * (n.jpp[b] - n.jpp[a]) + v * v * (n.pp[b] - n.pp[a]) + n.pp[count] - n.pp[b];
        const double h = std::clamp(q > 0.0 ? p / q : hLow, hLow, hHigh);
        return Side{h, q, std::max(0.0, n.dd[count] - 2.0 * h * p + h * h * q)};
    };
    double m = 0.5 * last, l = 2.0 * ms;
    Side best = cost(m, l);
    auto tryAt = [&](double m2, double l2) {
        if (m2 < 0.0 || m2 > last || l2 < 1.0 || l2 > last) return false;
        const Side c = cost(m2, l2);
        if (!(c.cost < best.cost)) return false;
        best = c;
        m = m2;
        l = l2;
        return true;
    };
    for (double l0 : {0.1, 1.0, 2.5, 5.0, 9.0}) for (double m0 = 0.0; m0 <= last; m0 += 0.25 * ms) (void)tryAt(m0, l0 * ms);
    for (double scale = 1.0; scale > 0.01; scale *= 0.5)
        for (int again = 0; again < 8; ++again) {
            bool any = false;
            for (double t : {1.0, -1.0}) { any |= tryAt(m + t * 0.5 * ms * scale, l); any |= tryAt(m, l + t * ms * scale); }
            if (!any) break;
        }
    Fit f;
    f.share = 1.0 - best.cost / n.ii[count];
    const double g = 1.0 + best.h;
    const auto from = static_cast<std::size_t>(std::clamp(std::ceil(m + 0.5 * l), 0.0, last + 1.0));
    const double sound = n.ii[count] - n.ii[from], rest = n.dd[count] - n.dd[from] - 2.0 * best.h * (n.pd[count] - n.pd[from]) + best.h * best.h * (n.pp[count] - n.pp[from]);
    f.inner = sound > 0.0 && static_cast<double>(count - from) >= ms ? 1.0 - rest / sound : 0.0;
    f.proof = f.inner > 0.0 ? (1.0 / g - 1.0) * (1.0 / g - 1.0) / std::max(1e-4, 1.0 - f.inner) : 0.0;
    f.mid = n.in ? n.lo + m : n.lo - m;
    f.len = l;
    f.db = 20.0 * std::log10(g);
    const double free = std::max(1.0, 2.0 * kTopHz * static_cast<double>(count) / fs); // what is left over has no more than this many free numbers
    f.err = best.q > 0.0 ? 8.686 * std::sqrt(best.cost / (free * best.q)) / g : 99.0;
    return f;
}
// From both sides: the notes of the gap filled in between what lies before and after it.
Notes notesBetween(const Bands& b, const Bands& scan, const Edge& e, int gap, bool in, Work& w) {
    const double k = static_cast<double>(scan.step) / static_cast<double>(b.step);
    const int t = static_cast<int>(std::floor(e.t * k)), n = static_cast<int>(std::ceil((e.t + gap - 1) * k)) - t + 1;
    const int left = std::min(t - 1, static_cast<int>((in ? e.outside : e.inside) * k)), right = std::min(b.len() - t - n - 2, static_cast<int>((in ? e.inside : e.outside) * k));
    if (left < 8 || right < 8) return {};
    const int order = std::min(kMaxOrder, 2 * std::max(left, right) / 3);
    const double up = std::pow(10.0, -e.db / 20.0);
    const auto lo = static_cast<std::ptrdiff_t>(t) * static_cast<std::ptrdiff_t>(b.step);
    std::vector<double> was(static_cast<std::size_t>(n - 1) * b.step + 1, 0.0), is = was;
    for (std::size_t q = 0; q < b.z.size(); ++q) {
        const cd* z = b.z[q].data();
        if (power(z + t - left, left) < b.floor[q] || power(z + t + n, right) < b.floor[q]) continue;
        Edge one;
        if (in) one = bandEdge(z, b.other(q), t, n, left, right, order, w, true);
        else {
            backwards(b, q, t - left - 1, t + n + right + 1, w);
            one = bandEdge(w.seg.data(), b.ref ? w.ref.data() : nullptr, right + 1, n, right, left, order, w, true);
        }
        if (!one.usable() || !(one.err < kUsable)) continue;
        for (int i = -b.reach; i < n + b.reach; ++i) {
            if (t + i < 0 || t + i >= b.len()) continue;
            const cd y = z[t + i];
            addBack(b, q, t + i, y, lo, is);
            addBack(b, q, t + i, i >= 0 && i < n ? w.uc[static_cast<std::size_t>(in ? i : n - 1 - i)] : ((i >= n) == in ? y * up : y), lo, was);
        }
    }
    return gather(std::move(was), std::move(is), {}, lo, in);
}
// From outside only: the notes run on for 15 ms from song sample `at` as they did before it. A hit or a new note further inside the drop-out does not matter then, but the gain has to be known.
Notes notesOutside(const Bands& b, double at, bool in, double learnSec, Work& w) {
    const int t = static_cast<int>(std::lround(at / static_cast<double>(b.step))), left = static_cast<int>(learnSec * b.rate), n = static_cast<int>(kAhead * b.rate);
    if (in ? t - left < 0 || t + n + b.reach >= b.len() : t + left >= b.len() || t - n - b.reach < 0) return {};
    const int order = std::min(kMaxOrder, 2 * left / 3), m = order + 1;
    auto sz = [](int v) { return static_cast<std::size_t>(v); };
    const auto lo = static_cast<std::ptrdiff_t>(in ? t : t - n + 1) * static_cast<std::ptrdiff_t>(b.step);
    std::vector<double> was(sz(n - 1) * b.step + 1, 0.0), is = was, loose(sz(n), 0.0);
    double song = 0.0;
    for (std::size_t q = 0; q < b.z.size(); ++q) {
        // outside, in the order in which it runs up to the edge
        w.seg.assign(sz(left + n + b.reach), cd{});
        for (int i = 0; i < left; ++i) w.seg[sz(i)] = b.z[q][sz(in ? t - left + i : t + left - i)];
        if (power(w.seg.data(), left) < b.floor[q]) continue;
        const cd* y2 = b.other(q);
        if (y2) for (int i = 0; i < left; ++i) w.seg[sz(i)] -= y2[in ? t - left + i : t + left - i];
        w.R.assign(sz(m * m), cd{});
        const bool learnt = learn(w.seg.data(), 0, left, order, w);
        if (!learnt && !y2) continue;
        double tr = 0.0;
        for (int i = 1; i < m; ++i) tr += w.R[sz(i * m + i)].real();
        w.A.assign(sz(order * order), cd{});
        w.uc.assign(sz(order), cd{});
        for (int i = 0; i < order; ++i) {
            for (int j = 0; j <= i; ++j) w.A[sz(i * order + j)] = std::conj(w.R[sz((j + 1) * m + i + 1)]);
            w.A[sz(i * order + i)] += kRidge * tr / static_cast<double>(order);
            w.uc[sz(i)] = -std::conj(w.R[sz(i + 1)]);
        }
        if (learnt) {
            if (!cholesky(w.A, order)) continue;
            backSolve(w.A, order, w.uc);
        }
        double own = 0.0;
        for (int k = order; k < left; ++k) { cd v = w.seg[sz(k)]; for (int i = 0; i < order; ++i) v += w.uc[sz(i)] * w.seg[sz(k - 1 - i)]; own += std::norm(v); }
        own /= static_cast<double>(left - order);
        w.uh.assign(1, cd{1.0});
        double grown = 0.0; // how far a miss at every step so far has carried
        for (int i = 0; i < n + b.reach; ++i) {
            cd v{}, h{};
            for (int k = 0; k < order; ++k) v -= w.uc[sz(k)] * w.seg[sz(left + i - 1 - k)];
            for (int k = 0; k <= std::min(order - 1, i); ++k) h -= w.uc[sz(k)] * w.uh[sz(i - k)];
            w.seg[sz(left + i)] = v;
            grown = std::min(grown + std::norm(w.uh[sz(i)]), 1e6);
            w.uh.push_back(h);
            if (i < n) loose[sz(i)] += 2.0 * own * grown;
        }
        for (int i = -b.reach; i < n + b.reach; ++i) {
            const int k = in ? t + i : t - i;
            const cd y = b.z[q][sz(k)];
            addBack(b, q, k, y, lo, is);
            addBack(b, q, k, i >= 0 ? w.seg[sz(left + i)] + (y2 ? y2[k] : cd{}) : y, lo, was);
        }
    }
    for (double v : is) song += v * v;
    std::vector<double> weight(is.size());
    for (std::size_t j = 0; j < weight.size(); ++j) {
        const auto i = std::min(sz(n - 1), (in ? j : weight.size() - 1 - j) / b.step);
        weight[j] = 1.0 / (loose[i] + 1e-3 * song / static_cast<double>(is.size()) + 1e-30);
    }
    return gather(std::move(was), std::move(is), std::move(weight), lo, in);
}
Fit bestFit(const std::vector<Notes>& all, double low, double high, double fs) {
    Fit best;
    for (const auto& n : all) if (const Fit f = fitRamp(n, low, high, fs); f.score() > best.score()) best = f;
    return best;
}
// Would the repair make a spike at this edge? If the edge is placed too far out, a stretch that never fell is turned up with the rest: then the last 10 ms inside are louder than the 15 ms next to them.
// ref: the other channel, if it is known not to have fallen; a hit that both share is no spike.
bool spikes(const std::vector<double>& x, const std::vector<double>* ref, double fs, const Drop& d, bool in) {
    const auto block = static_cast<std::ptrdiff_t>(0.001 * fs) + 1, n = static_cast<std::ptrdiff_t>(x.size());
    const auto loudest = [&](double from, double to) {
        double most = 0.0;
        for (auto i = std::max<std::ptrdiff_t>(0, static_cast<std::ptrdiff_t>(from)); i + block <= std::min(n, static_cast<std::ptrdiff_t>(to)); i += std::max<std::ptrdiff_t>(1, block / 2)) {
            double e = 0.0;
            for (std::ptrdiff_t j = i; j < i + block; ++j) { const double v = x[static_cast<std::size_t>(j)] / gainAt(d, static_cast<double>(j)) - (ref ? (*ref)[static_cast<std::size_t>(j)] : 0.0); e += v * v; }
            most = std::max(most, e);
        }
        return most;
    };
    const double at = in ? d.start - 0.5 * d.inLen : d.end + 0.5 * d.outLen, inside = 0.010 * fs, outside = 0.015 * fs;
    return in ? loudest(at, at + inside) > kSpike * loudest(at - outside, at) : loudest(at - inside, at) > kSpike * loudest(at, at + outside);
}
// Drop-outs are rare and come at any time. Dips that keep time are an effect (gate, chopped synth, side-chain) and are left alone. Returns how many were taken out.
std::size_t dropEffects(std::vector<Drop>& all, double fs) {
    struct Event { double a, b, db; };
    std::vector<Event> ev; // both channels together
    for (const auto& d : all) {
        const auto same = std::find_if(ev.begin(), ev.end(), [&](const Event& e) { return std::fabs(e.a - d.start) < 0.01 * fs && std::fabs(e.b - d.end) < 0.01 * fs; });
        if (same == ev.end()) ev.push_back({d.start, d.end, d.gainDb});
    }
    std::sort(ev.begin(), ev.end(), [](const Event& p, const Event& q) { return p.a < q.a; });
    const std::size_t n = ev.size();
    bool effect = false;
    if (n == 2 || n == 3) { // the same dip again
        effect = true;
        for (std::size_t i = 1; i < n; ++i) effect = effect && std::fabs((ev[i].b - ev[i].a) - (ev[0].b - ev[0].a)) < 0.003 * fs && std::fabs(ev[i].db - ev[0].db) < 1.0;
    } else if (n >= 4) {
        // A beat on which they start, and one moment of it at which they end. Of n dips at random times, four or more (and 40% of all) do that by chance about once in a few hundred songs.
        const std::size_t need = std::max<std::size_t>(4, (2 * n + 4) / 5);
        const double span = ev.back().b - ev.front().a;
        for (double T = 0.06 * fs; T < std::min(2.0 * fs, span) && !effect; T += 0.02 * T * T / span) {
            const double near = std::max(0.0015 * fs, 0.02 * T);
            for (std::size_t i = 0; i < n && !effect; ++i) {
                std::size_t k = 0;
                for (const auto& q : ev) {
                    const double x = (q.a - ev[i].a) / T, y = (q.b - ev[i].b) / T;
                    k += std::fabs(x - std::round(x)) * T <= near && std::fabs(y - std::round(y)) * T <= near ? 1u : 0u;
                }
                effect = k >= need;
            }
        }
    }
    if (!effect) return 0;
    all.clear();
    return n;
}

} // namespace

double gainAt(const Drop& d, double t) {
    auto edge = [](double at, double mid, double len) { return std::clamp((at - mid) / len + 0.5, 0.0, 1.0); };
    const double in = edge(t, d.start, std::max(1.0, d.inLen)), out = edge(t, d.end, std::max(1.0, d.outLen));
    return 1.0 + std::max(0.0, in - out) * (std::pow(10.0, d.gainDb / 20.0) - 1.0);
}

void reach(const Drop& d, std::size_t frames, std::size_t& a, std::size_t& b) {
    const double n = static_cast<double>(frames);
    a = static_cast<std::size_t>(std::clamp(std::floor(d.start - 0.5 * std::max(1.0, d.inLen)), 0.0, n));
    b = static_cast<std::size_t>(std::clamp(std::ceil(d.end + 0.5 * std::max(1.0, d.outLen)) + 1.0, 0.0, n));
}

DropScan findDrops(const AudioBuffer& x) {
    DropScan out;
    const double fs = x.sampleRate();
    if (x.frames() == 0 || fs < 8000.0) return out;
    std::size_t left = 0;
    // Every drop-out one signal proves by itself: a channel, or what the two channels differ by. goBy: the channel to go by (b.ref is its bands).
    // Several of them run at the same time: each works on its own things only and says how many it left out (taken).
    struct Searched { std::vector<Drop> found; bool ducks = false; std::size_t taken = 0; };
    const auto search = [&](const std::vector<double>& wave, const Bands& b, int c, const std::vector<double>* goBy = nullptr) {
        const double floor = b.floor.empty() ? 0.0 : b.floor[0];
        Bands fine = forPlaces(wave, fs, floor), fineOther;
        if (goBy) { fineOther = forPlaces(*goBy, fs, floor); fine.ref = &fineOther; }
        const int gap = std::max(4, static_cast<int>(std::lround(kGapSec * b.rate)));
        const EdgeList edges = findEdges(b, gap);
        std::vector<Drop> found;
        Work w;
        const double step = static_cast<double>(b.step);
        auto middle = [&](const Edge& e) { return (static_cast<double>(e.t) + 0.5 * gap) * step; };
        // All ways to follow the notes over an edge.
        auto follow = [&](const Edge& e, bool in) {
            std::vector<Notes> ways{notesBetween(fine, b, e, gap, in, w)};
            const Fit both = fitRamp(ways[0], e.db - kApart, e.db + kApart, fs);
            const double mid = both.len > 0.0 ? both.mid : middle(e);
            for (double learnSec : kOutside) for (double away : {0.004, 0.006, 0.008}) ways.push_back(notesOutside(fine, in ? mid - away * fs : mid + away * fs, in, learnSec, w));
            return ways;
        };
        struct Known { Edge e; std::vector<Notes> notes; };
        std::map<std::pair<int, int>, Known> ins, outs; // by place and by how much room there is inside
        auto known = [&](int t, int room, bool in) -> const Known& {
            for (double r : {0.1, 0.07, 0.05, 0.035, 0.025, 0.018}) if (room >= static_cast<int>(r * b.rate)) { room = static_cast<int>(r * b.rate); break; }
            auto& list = in ? ins : outs;
            const auto [it, fresh] = list.try_emplace({t, room});
            if (fresh) {
                it->second.e = bestNear(b, t, gap, room, in, w);
                if (it->second.e.likely() && heard(b, it->second.e.t, gap, room, in, it->second.e.db)) it->second.notes = follow(it->second.e, in);
            }
            return it->second;
        };
        auto settle = [&](const std::vector<Notes>& n1, const std::vector<Notes>& n2, double db, double err, int bands, double worst, const std::array<Rule, 3>& rules) {
            const Fit own1 = bestFit(n1, db - kApart, db + kApart, fs), own2 = bestFit(n2, db - kApart, db + kApart, fs);
            if (std::min(own1.score(), own2.score()) < -0.3) return false; // nowhere near
            const double apart = std::fabs(own1.db - own2.db);
            if (apart > rules[1].apart && apart > rules[2].apart) return false;
            // one gain for both edges: the one that leaves the least of the wave unexplained, held near what the bands say
            Fit in, back;
            double gain = db, least = 1e300;
            for (int k = -15; k <= 15; ++k) {
                const double g = db + 0.1 * k;
                const Fit f1 = bestFit(n1, g, g, fs), f2 = bestFit(n2, g, g, fs);
                const double off = 0.5 * kWaveSays * (std::log(1e-6 + std::max(0.0, 1.0 - f1.share)) + std::log(1e-6 + std::max(0.0, 1.0 - f2.share))) + 0.5 * (g - db) * (g - db) / (err * err + kHairDb * kHairDb);
                if (off < least) { least = off; gain = g; in = f1; back = f2; }
            }
            Drop d;
            d.channel = c;
            d.start = in.mid;
            d.inLen = in.len;
            d.end = back.mid;
            d.outLen = back.len;
            d.gainDb = gain;
            d.errorDb = err;
            d.bands = bands;
            const double share = std::min(in.share, back.share), inner = std::min(in.inner, back.inner), proof = std::sqrt(in.proof * back.proof), edge = std::max(d.inLen, d.outLen) / fs;
            const auto sure = [&](const Rule& q) { return share >= q.share && inner >= q.inner && proof >= q.proof && edge <= q.edge && worst <= q.err && apart <= q.apart; };
            if (std::none_of(rules.begin(), rules.end(), sure) || (goBy && proof < kBeside)) return false;
            if (goBy && bands < kWitness && std::min(in.proof, back.proof) < kBeside) return false;
            if (d.end - d.start < std::max(0.9 * kMinSec * fs, 0.5 * (d.inLen + d.outLen)) || d.end - d.start > (kMaxSec + 0.01) * fs) return false;
            if (spikes(wave, goBy, fs, d, true) || spikes(wave, goBy, fs, d, false)) return false;
            // A hit or a new note next to an edge can pass for the edge. The true one explains the wave far better, so where an edge is only just proven its neighbourhood is searched at the gain that is now known.
            for (const bool first : {true, false}) {
                const Fit& now = first ? in : back;
                if (now.proof >= kPlain) continue;
                Fit best = now;
                for (double off = -kAstray; off <= kAstray; off += 0.004)
                    for (double learnSec : kOutside)
                        if (const Fit f = fitRamp(notesOutside(fine, now.mid + off * fs, first, learnSec, w), gain, gain, fs); f.proof > best.proof && f.score() > 0.0 && f.len <= kRules[0].edge * fs) best = f;
                if (best.proof < 3.0 * now.proof) continue;
                Drop q = d;
                (first ? q.start : q.end) = best.mid;
                (first ? q.inLen : q.outLen) = best.len;
                if (q.end - q.start < std::max(0.9 * kMinSec * fs, 0.5 * (q.inLen + q.outLen)) || q.end - q.start > (kMaxSec + 0.01) * fs) continue;
                if (!spikes(wave, goBy, fs, q, first)) d = q;
            }
            found.push_back(d);
            return true;
        };
        // Is it a drop-out from the gap at band sample t1 to the one at t2?
        auto join = [&](int t1, int t2) {
            const int room = t2 - t1 - gap;
            const Known &a = known(t1, room, true), &z = known(t2, room, false);
            if (a.notes.empty() || z.notes.empty() || !agree(a.e, z.e)) return false;
            const double wa = 1.0 / (a.e.err * a.e.err), wz = 1.0 / (z.e.err * z.e.err);
            return settle(a.notes, z.notes, (wa * a.e.db + wz * z.e.db) / (wa + wz), std::sqrt(1.0 / (wa + wz)), a.e.bands + z.e.bands, std::min(a.e.bands, z.e.bands) >= 2 ? std::max(a.e.err, z.e.err) : 99.0, kRules);
        };
        const int shortest = std::max(gap + 6, static_cast<int>(kMinSec * b.rate)), longest = static_cast<int>(kMaxSec * b.rate);
        std::size_t from = 0;
        int busy = -1; // no drop-out starts before the last one is over
        for (const auto& i : edges.in) {
            if (i.t < busy) continue;
            ins.clear();
            while (!outs.empty() && outs.begin()->first.first < i.t) outs.erase(outs.begin());
            while (from < edges.out.size() && edges.out[from].t <= i.t) ++from;
            for (std::size_t j = from; j < edges.out.size() && edges.out[j].t - i.t <= longest; ++j)
                if (edges.out[j].t - i.t >= shortest && join(i.t, edges.out[j].t)) { busy = edges.out[j].t; break; }
        }
        // An edge that is certain but has no partner: the partner may be hidden by a note or a drum hit. The gain is known now, so it can be looked for from outside, step by step.
        auto free = [&](double at) { return std::none_of(found.begin(), found.end(), [&](const Drop& d) { return at > d.start - 0.02 * fs && at < d.end + 0.02 * fs; }); };
        std::size_t tries = 0;
        for (bool in : {true, false})
            for (const auto& e : in ? edges.in : edges.out) {
                if (!e.certain() || !free(middle(e)) || !heard(b, e.t, gap, gap, in, e.db) || tries >= 60) continue;
                const auto mine = follow(e, in);
                const Fit own = bestFit(mine, e.db - 2.0 * e.err, e.db + 2.0 * e.err, fs);
                if (own.score() < 0.0 || own.proof < 20.0 || own.len > kRules[0].edge * fs) continue;
                ++tries;
                std::vector<Fit> spots;
                for (double far = kMinSec; far <= kMaxSec; far += 0.005) {
                    const double at = in ? own.mid + far * fs : own.mid - far * fs; // the partner lies up to 10 ms before (after) this
                    if (!free(at)) break;
                    if (const Fit f = fitRamp(notesOutside(fine, at, !in, kOutside[1], w), own.db, own.db, fs); f.len > 0.0 && f.share > 0.8 && f.inner > 0.6) spots.push_back(f);
                }
                std::sort(spots.begin(), spots.end(), [](const Fit& p, const Fit& q) { return p.proof > q.proof; });
                for (std::size_t n = 0, tried = 0; n < spots.size() && tried < 4; ++n) {
                    if (std::any_of(spots.begin(), spots.begin() + static_cast<std::ptrdiff_t>(n), [&](const Fit& f) { return std::fabs(f.mid - spots[n].mid) < 0.004 * fs; })) continue; // looked at already
                    ++tried;
                    const int there = static_cast<int>(std::lround(spots[n].mid / step - 0.5 * gap));
                    ins.clear();
                    outs.clear();
                    if (in ? join(e.t, there) : join(there, e.t)) break;
                    std::vector<Notes> other;
                    for (double learnSec : kOutside) for (double away : {0.004, 0.006, 0.008}) other.push_back(notesOutside(fine, in ? spots[n].mid + away * fs : spots[n].mid - away * fs, !in, learnSec, w));
                    if (settle(in ? mine : other, in ? other : mine, own.db, e.err, e.bands, 99.0, kSearched)) break;
                }
            }
        std::sort(found.begin(), found.end(), [](const Drop& p, const Drop& q) { return p.start < q.start; });
        // Sharp falls that never come back sharply (or the other way round) are what a side-chain or a compressor does.
        auto alone = [&](bool in) {
            const auto &list = in ? edges.in : edges.out, &other = in ? edges.out : edges.in;
            return static_cast<std::size_t>(std::count_if(list.begin(), list.end(), [&](const Edge& e) {
                return e.sure() && e.bands >= 3 && heard(b, e.t, gap, gap, in, e.db) && free(middle(e))
                    && std::none_of(other.begin(), other.end(), [&](const Edge& o) { const int far = in ? o.t - e.t : e.t - o.t; return far >= shortest && far <= longest && agree(e, o); });
            }));
        };
        const std::size_t falls = alone(true), rises = alone(false), odd = std::max(falls, rises) - std::min(falls, rises); // drop-outs that are not understood leave as many of one as of the other
        const bool ducks = odd >= 4 && odd > 2 * found.size();
        const std::size_t taken = ducks ? found.size() : 0;
        if (ducks) found.clear();
        return Searched{std::move(found), ducks, taken};
    };
    std::vector<Bands> all(static_cast<std::size_t>(x.channels()));
    std::vector<std::vector<Drop>> per;
    bool ducked = false;
    std::vector<Searched> first(all.size());
    {
        const par::Share part(0.45);
        par::forEach(all.size(), [&](std::size_t c) {
            all[c] = forEdges(x.channel(static_cast<int>(c)), fs);
            first[c] = search(x.channel(static_cast<int>(c)), all[c], static_cast<int>(c));
        });
    }
    for (auto& one : first) {
        ducked = ducked || one.ducks;
        left += one.taken;
        per.push_back(std::move(one.found));
    }
    // What the two channels differ by has no kick, no snare and no lead in it when those stand in the middle, so nothing hides an edge there. What falls in both channels falls there by the same gain. It has
    // to fall in the middle too, or it is one wide part that was played softer.
    if (per.size() == 2 && !ducked) {
        std::vector<double> side(x.frames()), mid(x.frames());
        double es = 0.0, em = 0.0;
        for (std::size_t i = 0; i < side.size(); ++i) {
            side[i] = 0.5 * (x.channel(0)[i] - x.channel(1)[i]);
            mid[i] = 0.5 * (x.channel(0)[i] + x.channel(1)[i]);
            es += side[i] * side[i];
            em += mid[i] * mid[i];
        }
        if (es > kSideFloor * em) {
            const par::Share part(0.45);
            Searched beside;
            Bands middle;
            par::together({[&] { beside = search(side, forEdges(side, fs), 0); }, [&] { middle = forEdges(mid, fs); }});
            const auto& wide = beside.found;
            left += beside.taken;
            const int gap = std::max(4, static_cast<int>(std::lround(kGapSec * middle.rate)));
            Work w;
            std::vector<Bands> apart; // the middle, one band at a time
            for (std::size_t q = 0; q < middle.z.size() && !wide.empty(); ++q) {
                Bands one;
                one.rate = middle.rate;
                one.step = middle.step;
                one.z = {middle.z[q]};
                one.floor = {middle.floor[q]};
                apart.push_back(std::move(one));
            }
            for (const Drop& d : wide) {
                const auto met = [&](const Drop& q) { return q.start < d.end && q.end > d.start; };
                const bool in0 = std::any_of(per[0].begin(), per[0].end(), met), in1 = std::any_of(per[1].begin(), per[1].end(), met);
                if (in0 && in1) continue;
                const int t1 = static_cast<int>(std::lround(d.start / static_cast<double>(middle.step) - 0.5 * gap)), t2 = static_cast<int>(std::lround(d.end / static_cast<double>(middle.step) - 0.5 * gap));
                const auto ends = [&](const Bands& b) { return std::pair{bestNear(b, t1, gap, t2 - t1 - gap, true, w), bestNear(b, t2, gap, t2 - t1 - gap, false, w)}; };
                const auto same = [&](const Edge& e) { return e.inRange() && e.err < kMiddle && std::fabs(e.db - d.gainDb) <= std::min(1.5, 3.0 * std::hypot(e.err, d.errorDb)); };
                const auto other = [&](const Edge& e) { return e.usable() && e.err < kSure && std::fabs(e.db - d.gainDb) > 3.0; };
                const auto [ma, mz] = ends(middle);
                if ((!same(ma) && !same(mz)) || other(ma) || other(mz)) continue;
                bool against = false;
                for (const Bands& b : all) { const auto [a, z] = ends(b); against = against || other(a) || other(z); }
                // One wide part that falls alone names the gain in its own bands. The other bands of the middle say that nothing fell.
                int stood = 0;
                for (const Bands& b : apart) {
                    const auto [a, z] = ends(b);
                    for (const Edge& e : {a, z}) stood += e.usable() && std::fabs(e.db) < 0.3 * std::fabs(d.gainDb) ? (e.err < kMiddle ? 2 : e.err < 1.0 ? 1 : 0) : 0;
                }
                if (against || stood >= 2) continue;
                for (int c = 0; c < 2; ++c) {
                    if (c == 0 ? in0 : in1) continue;
                    Drop q = d;
                    q.channel = c;
                    per[static_cast<std::size_t>(c)].push_back(q);
                }
            }
            for (auto& v : per) std::sort(v.begin(), v.end(), [](const Drop& a, const Drop& z) { return a.start < z.start; });
        }
    }
    // A fault in the recorder or the file hits all channels at once. Where one channel proves it, the other needs less.
    if (per.size() == 2) {
        const auto own = per;
        for (std::size_t c = 0; c < 2; ++c) {
            const Bands& b = all[c];
            const int gap = std::max(4, static_cast<int>(std::lround(kGapSec * b.rate)));
            Work w;
            for (const Drop& d : own[1 - c]) {
                if (std::any_of(own[c].begin(), own[c].end(), [&](const Drop& q) { return q.start < d.end && q.end > d.start; })) continue;
                const int t1 = static_cast<int>(std::lround(d.start / static_cast<double>(b.step) - 0.5 * gap)), t2 = static_cast<int>(std::lround(d.end / static_cast<double>(b.step) - 0.5 * gap));
                const Edge a = bestNear(b, t1, gap, t2 - t1 - gap, true, w), z = bestNear(b, t2, gap, t2 - t1 - gap, false, w);
                auto same = [&](const Edge& e) { return e.likely() && std::fabs(e.db - d.gainDb) <= std::min(2.0, 2.0 * std::hypot(e.err, d.errorDb)); };
                auto other = [&](const Edge& e) { return e.usable() && e.err < kSure && std::fabs(e.db - d.gainDb) > 3.0; };
                if ((!same(a) && !same(z)) || other(a) || other(z)) continue;
                Drop q = d;
                q.channel = static_cast<int>(c);
                q.bands = a.bands + z.bands;
                per[c].push_back(q);
            }
            std::sort(per[c].begin(), per[c].end(), [](const Drop& a, const Drop& z) { return a.start < z.start; });
        }
    }
    // One channel alone falls: the other one shows what this one would have been.
    if (per.size() == 2 && !ducked) {
        const auto own = per;
        Searched alone[2];
        par::forEach(2, [&](std::size_t c) {
            Bands b = all[c];
            b.ref = &all[1 - c];
            alone[c] = search(x.channel(static_cast<int>(c)), b, static_cast<int>(c), &x.channel(static_cast<int>(1 - c)));
        });
        for (std::size_t c = 0; c < 2; ++c) {
            left += alone[c].taken;
            for (const Drop& d : alone[c].found)
                if (std::none_of(own.begin(), own.end(), [&](const auto& v) { return std::any_of(v.begin(), v.end(), [&](const Drop& q) { return q.start < d.end && q.end > d.start; }); })) per[c].push_back(d);
        }
    }
    for (auto& v : per) out.drops.insert(out.drops.end(), v.begin(), v.end());
    out.rhythmic = left + dropEffects(out.drops, fs);
    std::sort(out.drops.begin(), out.drops.end(), [](const Drop& a, const Drop& b) { return a.start != b.start ? a.start < b.start : a.channel < b.channel; });
    return out;
}

} // namespace cw::dropout
