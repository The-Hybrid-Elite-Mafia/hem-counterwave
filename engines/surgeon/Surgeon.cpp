// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "engines/surgeon/Surgeon.h"

#include "core/numerics/StreamingStft.h"
#include "engines/declick/ArInterpolators.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <optional>
#include <sstream>

namespace cw::surgeon {

namespace {

using C = std::complex<double>;
constexpr double kTiny = 1e-30;
constexpr double kEaseSec = 0.003;    // the change fades in and out over this, outside the box
constexpr double kRefSec = 0.5;       // the surroundings: at most this much on each side
constexpr std::size_t kMinRef = 6;    // ... and at least this many frames, or that side does not count
constexpr std::size_t kModelRef = 48; // frames on each side that the notes are learned from
constexpr std::size_t kMaxOrder = 4;
constexpr double kLeave = 3.0;        // turning down: a cell up to this many times (power) the wanted level is left alone, one over
                                      // its square is brought right down to it. Music varies that much by itself.
constexpr double kPauseDb = 12.0;      // see pauses()
constexpr double kShortBoxSec = 0.02; // up to here a box is rebuilt as a gap in the wave itself

// The same noise on every computer.
class Noise {
public:
    explicit Noise(std::uint64_t seed) : s_(seed) {}
    double operator()() { // Gaussian, level 1
        if (have_) { have_ = false; return next_; }
        const double r = std::sqrt(-2.0 * std::log(1.0 - uniform())), a = 2.0 * std::numbers::pi * uniform();
        next_ = r * std::sin(a);
        have_ = true;
        return r * std::cos(a);
    }
private:
    double uniform() { // splitmix64, [0, 1)
        std::uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
    }
    std::uint64_t s_;
    double next_ = 0.0;
    bool have_ = false;
};

// Frames x bins, only the bins in use.
struct Grid {
    std::size_t frames = 0, bins = 0;
    std::vector<C> v;
    C& at(std::size_t f, std::size_t k) { return v[f * bins + k]; }
    const C& at(std::size_t f, std::size_t k) const { return v[f * bins + k]; }
};

// The transform length that leaves the box sharpest in both directions: n / duration (smear in time) and
// 4 bins / bandwidth (smear in frequency) made equal.
std::size_t fftFor(const Box& b, double fs) {
    const double ideal = std::sqrt((b.endSec - b.startSec) * fs * 4.0 * fs / (b.hiHz - b.loHz));
    std::size_t n = 256;
    while (n < 8192 && static_cast<double>(n) * std::numbers::sqrt2 < ideal) n *= 2;
    return n;
}

// Mean power. For rebuilding, without its loudest tenth: one drum hit next to the box must not be spread over it as noise. For
// turning down the hits count: there the level is a ceiling, and one set too low eats the music in the box.
double usualPower(std::vector<double>& p, bool withoutHits) {
    if (p.empty()) return 0.0;
    const std::size_t keep = std::max<std::size_t>(1, p.size() - (withoutHits ? p.size() / 10 : 0));
    std::nth_element(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(keep - 1), p.end());
    double s = 0.0;
    for (std::size_t i = 0; i < keep; ++i) s += p[i];
    return s / static_cast<double>(keep);
}

// Hermitian positive definite, only the main diagonal and `band` diagonals above it stored: h[i * (band + 1) + (j - i)].
// Solves H u = r in place (r becomes u). False when H is not positive definite.
bool solveBanded(std::vector<C>& h, std::vector<C>& r, std::size_t band) {
    const std::size_t m = r.size(), w = band + 1;
    for (std::size_t i = 0; i < m; ++i) { // H = U^H U
        double d = h[i * w].real();
        for (std::size_t k = i > band ? i - band : 0; k < i; ++k) d -= std::norm(h[k * w + (i - k)]);
        if (!(d > 0.0) || !std::isfinite(d)) return false;
        d = std::sqrt(d);
        h[i * w] = d;
        for (std::size_t j = i + 1; j < std::min(m, i + w); ++j) {
            C s = h[i * w + (j - i)];
            for (std::size_t k = j > band ? j - band : 0; k < i; ++k) s -= std::conj(h[k * w + (i - k)]) * h[k * w + (j - k)];
            h[i * w + (j - i)] = s / d;
        }
    }
    for (std::size_t i = 0; i < m; ++i) {
        for (std::size_t k = i > band ? i - band : 0; k < i; ++k) r[i] -= std::conj(h[k * w + (i - k)]) * r[k];
        r[i] /= h[i * w].real();
    }
    for (std::size_t i = m; i-- > 0;) {
        for (std::size_t j = i + 1; j < std::min(m, i + w); ++j) r[i] -= h[i * w + (j - i)] * r[j];
        r[i] /= h[i * w].real();
    }
    return true;
}

// One frequency bin over time, gap [g0, g1) unknown, `known` true where a frame may be learned from. Fits an AR model to the known
// frames (forwards and backwards) and fills the gap with the values that model predicts best from both sides.
void carryAcross(std::vector<C>& x, const std::vector<unsigned char>& known, std::size_t g0, std::size_t g1) {
    const std::size_t T = x.size();
    for (std::size_t t = g0; t < g1; ++t) x[t] = 0.0;
    for (std::size_t p = kMaxOrder; p >= 1; --p) {
        std::vector<C> h(p * (p + 1), 0.0); // normal equations, stored as a band of width p
        std::vector<C> a(p, 0.0);
        std::size_t eq = 0;
        double power = 0.0;
        for (std::size_t t = p; t < T; ++t) {
            bool ok = true;
            for (std::size_t j = 0; j <= p && ok; ++j) ok = known[t - j];
            if (!ok) continue;
            ++eq;
            for (std::size_t i = 1; i <= p; ++i) {
                for (std::size_t j = i; j <= p; ++j)
                    h[(i - 1) * (p + 1) + (j - i)] += std::conj(x[t - i]) * x[t - j] + x[t - p + i] * std::conj(x[t - p + j]);
                a[i - 1] -= std::conj(x[t - i]) * x[t] + x[t - p + i] * std::conj(x[t - p]);
            }
            power += std::norm(x[t]);
        }
        if (eq < 4 * p || power <= 0.0) continue;
        for (std::size_t i = 0; i < p; ++i) h[i * (p + 1)] += 1e-4 * power + kTiny; // a model that rings for ever is not learned from noise
        if (!solveBanded(h, a, p)) continue;
        // least squares over every prediction error the gap has a part in
        const std::size_t M = g1 - g0;
        std::vector<C> H(M * (p + 1), 0.0), r(M, 0.0);
        const auto coef = [&](std::size_t j) { return j == 0 ? C(1.0) : a[j - 1]; };
        for (std::size_t t = std::max(g0, p); t < std::min(T, g1 + p); ++t) {
            C fixed = 0.0;
            bool ok = true;
            for (std::size_t j = 0; j <= p; ++j) {
                const std::size_t s = t - j;
                if (s >= g0 && s < g1) continue;
                ok = ok && known[s];
                fixed += coef(j) * x[s];
            }
            if (!ok) continue; // another box stands beside this one
            for (std::size_t j = 0; j <= p; ++j) {
                const std::size_t s = t - j;
                if (s < g0 || s >= g1) continue;
                r[s - g0] -= std::conj(coef(j)) * fixed;
                for (std::size_t i = 0; i <= j; ++i) { // t - i is the later of the two
                    const std::size_t q = t - i;
                    if (q >= g0 && q < g1) H[(s - g0) * (p + 1) + (q - s)] += std::conj(coef(j)) * coef(i);
                }
            }
        }
        for (std::size_t i = 0; i < M; ++i) H[i * (p + 1)] += 1e-9;
        if (!solveBanded(H, r, p)) continue;
        for (std::size_t i = 0; i < M; ++i) x[g0 + i] = r[i];
        return;
    }
}

struct Work {
    std::size_t n = 0, hop = 0;
    std::size_t s0 = 0, s1 = 0; // the box, samples of the song
    std::size_t r0 = 0, r1 = 0; // the stretch looked at
    std::size_t k0 = 0, k1 = 0; // bins [k0, k1], with their eased neighbours
    std::vector<double> kw;     // weight per bin
    std::vector<unsigned char> touched, clean; // per frame: the box is in it / it may be learned from
    std::size_t frames = 0;
    std::ptrdiff_t from(std::size_t fr) const { return static_cast<std::ptrdiff_t>(r0 + fr * hop) - static_cast<std::ptrdiff_t>(n - hop); }
};

Work layOut(const Box& b, const std::vector<Box>& others, std::size_t N, double fs) {
    Work w;
    w.n = fftFor(b, fs);
    w.hop = w.n / 4;
    w.s0 = static_cast<std::size_t>(b.startSec * fs);
    w.s1 = std::min(N, static_cast<std::size_t>(std::ceil(b.endSec * fs)));
    const auto ref = std::max((kModelRef + 4) * w.hop, static_cast<std::size_t>(kRefSec * fs)) + w.n;
    w.r0 = w.s0 > ref ? w.s0 - ref : 0;
    w.r1 = std::min(N, w.s1 + ref);
    const double df = fs / static_cast<double>(w.n);
    const auto inLo = static_cast<std::size_t>(std::floor(b.loHz / df + 0.5));
    const auto inHi = std::min(w.n / 2, static_cast<std::size_t>(std::floor(b.hiHz / df + 0.5)));
    w.k0 = inLo > 0 ? inLo - 1 : 0;
    w.k1 = std::min(w.n / 2, inHi + 1);
    for (std::size_t k = w.k0; k <= w.k1; ++k) w.kw.push_back(k >= inLo && k <= inHi ? 1.0 : 0.5);
    w.frames = stft::frameCount(w.r1 - w.r0, w.n, w.hop);
    w.touched.assign(w.frames, 0);
    w.clean.assign(w.frames, 0);
    for (std::size_t fr = 0; fr < w.frames; ++fr) {
        const auto a = w.from(fr), e = a + static_cast<std::ptrdiff_t>(w.n);
        w.touched[fr] = a < static_cast<std::ptrdiff_t>(w.s1) && e > static_cast<std::ptrdiff_t>(w.s0);
        bool ok = !w.touched[fr] && a >= static_cast<std::ptrdiff_t>(w.r0) && e <= static_cast<std::ptrdiff_t>(w.r1);
        for (const auto& o : others) { // what another box is there to remove is not learned from
            if (!ok) break;
            const bool sameBand = o.loHz < b.hiHz + 2.0 * df && o.hiHz > b.loHz - 2.0 * df;
            if (sameBand && static_cast<double>(a) < o.endSec * fs && static_cast<double>(e) > o.startSec * fs) ok = false;
        }
        w.clean[fr] = ok;
    }
    return w;
}

// A box of a few milliseconds (a tick, a dropped sample run) is shorter than any transform that could tell its notes apart. There
// the wave itself is the better witness: the whole gap is filled by least-squares AR interpolation, as Impulse Zero does it, and
// the box's band of the result is used.
bool fillGap(const std::vector<double>& seg, const Work& w, Grid& Y, std::size_t g0, std::size_t g1, double fs) {
    declick::GapRequest q;
    q.start = w.s0 - w.r0;
    q.length = w.s1 - w.s0;
    q.contextSamples = std::max<std::size_t>(4 * q.length, static_cast<std::size_t>(0.03 * fs));
    q.arOrder = std::min<std::size_t>(q.contextSamples / 4, static_cast<std::size_t>(0.003 * fs)); // 3 ms: long enough to follow the bass
    if (q.start < q.contextSamples || q.start + q.length + q.contextSamples > seg.size()) return false;
    const std::vector<unsigned char> mask(seg.size(), 0);
    const auto r = declick::reconstructGap(seg, mask, q, declick::Method::Lsar);
    if (!r.ok || r.estimate.size() != q.length) return false;
    auto filled = seg;
    std::copy(r.estimate.begin(), r.estimate.end(), filled.begin() + static_cast<std::ptrdiff_t>(q.start));
    stft::forEachFrame(filled, w.n, w.hop, [&](std::size_t fr, const std::vector<C>& Z) {
        if (fr >= g0 && fr < g1)
            for (std::size_t k = 0; k < Y.bins; ++k) Y.at(fr - g0, k) = Z[w.k0 + k];
    });
    return true;
}

// Pauses. A noise in the breath between two words has the voice on both sides of it, and the sides alone would let it stand at
// the voice's level. So the bands just below and just above the box are followed through it: where they fall more than
// kPauseDb under their usual power beside the box, the wanted level falls with them (as far as the box's own band goes along
// with them beside the box). They never raise it: a noise a little wider than its box would protect itself that way.
// Result: natural log of the factor on the wanted power for every frame, 0 = unchanged.
std::vector<double> pauses(const Grid& X, std::size_t below, std::size_t bins, std::size_t above, const std::vector<std::size_t>& before,
                           const std::vector<std::size_t>& after) {
    std::vector<double> fall(X.frames, 0.0);
    const std::size_t guard = std::max<std::size_t>(2, bins / 16); // the noise's own skirts
    const bool lower = below >= guard + 8, upper = above >= guard + 8;
    if (!lower && !upper) return fall;
    std::vector<double> v;
    const auto level = [&](std::size_t f, std::size_t a, std::size_t e) { // median log power of the bins [a, e) around frame f
        v.clear();
        for (std::size_t q = a; q < e; ++q) {
            double p = 0.0;
            for (std::size_t t = f > 0 ? f - 1 : 0; t < std::min(X.frames, f + 2); ++t) p += std::norm(X.at(t, q));
            v.push_back(std::log(p / 3.0 + kTiny));
        }
        const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
        std::nth_element(v.begin(), mid, v.end());
        return *mid;
    };
    std::vector<std::size_t> sides = before;
    sides.insert(sides.end(), after.begin(), after.end());
    const auto n = static_cast<double>(sides.size());
    std::vector<double> around(X.frames, 0.0), own(X.frames, 0.0);
    for (std::size_t f = 0; f < X.frames; ++f) {
        if (lower) around[f] += level(f, 0, below - guard);
        if (upper) around[f] += level(f, below + bins + guard, below + bins + above);
        if (lower && upper) around[f] *= 0.5;
        own[f] = level(f, below, below + bins);
    }
    double ma = 0.0, mo = 0.0, aa = 0.0, ao = 0.0;
    for (std::size_t f : sides) { ma += around[f] / n; mo += own[f] / n; }
    double usual = 0.0;
    for (std::size_t f : sides) {
        aa += (around[f] - ma) * (around[f] - ma) / n;
        ao += (around[f] - ma) * (own[f] - mo) / n;
        usual += std::exp(around[f] - ma) / n;
    }
    usual = ma + std::log(usual);
    const double sure = 0.5; // (3 dB)^2: with steady sides there is nothing to learn from, and the box's band is taken to go along
    const double along = std::clamp((ao + sure) / (aa + sure), 0.0, 1.0);
    for (std::size_t f = 0; f < X.frames; ++f) fall[f] = std::min(0.0, along * (around[f] - usual) + kPauseDb * std::log(10.0) / 10.0);
    return fall;
}
} // namespace

const char* toString(Tool t) noexcept { return t == Tool::Rebuild ? "rebuild" : "turn down"; }

std::expected<Box, std::string> fitBox(Box b, double songSeconds, double fs) {
    for (double v : {b.startSec, b.endSec, b.loHz, b.hiHz})
        if (!std::isfinite(v)) return std::unexpected("the box has no size");
    if (b.startSec > b.endSec) std::swap(b.startSec, b.endSec);
    if (b.loHz > b.hiHz) std::swap(b.loHz, b.hiHz);
    b.startSec = std::clamp(b.startSec, 0.0, songSeconds);
    b.endSec = std::clamp(b.endSec, 0.0, songSeconds);
    b.loHz = std::clamp(b.loHz, 0.0, 0.5 * fs);
    b.hiHz = std::clamp(b.hiHz, 0.0, 0.5 * fs);
    if (b.endSec - b.startSec < kMinBoxSec) return std::unexpected("the box is shorter than 2 ms");
    if (b.hiHz - b.loHz < kMinBoxHz) return std::unexpected("the box is narrower than 20 Hz");
    return b;
}

std::expected<Box, std::string> parseBox(const std::string& text) {
    const auto bad = [&] { return std::unexpected("cannot read the box '" + text + "': write it like 3.10-3.42,2300-3700,down (seconds, Hz, down or rebuild)"); };
    Box b;
    const char* p = text.data();
    const char* const end = p + text.size();
    const auto number = [&](double& v, char after) {
        const auto r = std::from_chars(p, end, v);
        if (r.ec != std::errc{}) return false;
        p = r.ptr;
        if (after == 0) return true;
        if (p == end || *p != after) return false;
        ++p;
        return true;
    };
    if (!number(b.startSec, '-') || !number(b.endSec, ',') || !number(b.loHz, '-') || !number(b.hiHz, 0)) return bad();
    const std::string tool(p, end);
    if (tool == ",rebuild") b.tool = Tool::Rebuild;
    else if (!tool.empty() && tool != ",down") return bad();
    return b;
}

std::expected<std::vector<BoxReport>, std::string> repairBoxes(const AudioBuffer& in, const std::vector<Box>& asked, AudioBuffer& out) {
    out = in;
    const double fs = in.sampleRate();
    const std::size_t N = in.frames();
    if (N == 0 || in.channels() < 1) return std::unexpected("empty audio");
    std::vector<BoxReport> reports;
    std::vector<Box> boxes;
    for (const auto& b : asked) {
        const auto fitted = fitBox(b, static_cast<double>(N) / fs, fs);
        BoxReport r;
        r.box = fitted ? *fitted : b;
        if (!fitted) r.why = fitted.error();
        reports.push_back(r);
        boxes.push_back(r.box);
    }
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        auto& rep = reports[i];
        if (!rep.why.empty()) continue;
        const Box& b = boxes[i];
        std::vector<Box> waiting; // the ones before this are repaired already
        for (std::size_t j = i + 1; j < boxes.size(); ++j)
            if (reports[j].why.empty()) waiting.push_back(boxes[j]);
        const Work w = layOut(b, waiting, N, fs);
        rep.fftSize = w.n;
        const std::size_t len = w.r1 - w.r0, bins = w.k1 - w.k0 + 1;
        std::size_t g0 = 0;
        while (g0 < w.frames && !w.touched[g0]) ++g0;
        std::size_t g1 = g0;
        while (g1 < w.frames && w.touched[g1]) ++g1;
        // the nearest clean frames on each side, for the level
        const auto refFrames = std::max(kMinRef, static_cast<std::size_t>(std::clamp(b.endSec - b.startSec, 0.1, kRefSec) * fs) / w.hop);
        std::vector<std::size_t> before, after;
        for (std::size_t f = g0; f-- > 0 && before.size() < refFrames;)
            if (w.clean[f]) before.push_back(f);
        for (std::size_t f = g1; f < w.frames && after.size() < refFrames; ++f)
            if (w.clean[f]) after.push_back(f);
        const bool useB = before.size() >= kMinRef, useA = after.size() >= kMinRef, longBox = b.endSec - b.startSec > kLongBoxSec;
        const bool sideways = !longBox && (useB || useA);
        rep.rebuilt = b.tool == Tool::Rebuild && sideways;
        if (b.tool == Tool::Rebuild && !sideways)
            rep.why = longBox ? "longer than 4 s: turned down instead of rebuilt" : "nothing usable before or after it: turned down instead of rebuilt";
        rep.from = !sideways ? "above and below" : useB && useA ? "both sides" : useB ? "before" : "after";
        // without either side: the neighbours in frequency, half the box's width each way
        const std::size_t span = std::clamp<std::size_t>(bins / 2, 4, 64);
        const std::size_t wide = std::max(span, std::clamp<std::size_t>(bins, 32, 160)); // and further out, for the pauses
        const std::size_t below = std::min(w.k0, wide), above = std::min(wide, w.n / 2 - w.k1);
        const std::size_t nearB = std::min(span, below), nearA = std::min(span, above);
        if (!sideways && below < 3 && above < 3) {
            rep.why = "it covers the whole song and the whole spectrum: there is nothing around it to go by";
            rep.rebuilt = false;
            continue;
        }

        // every channel's transform of this stretch
        const std::size_t g0k = w.k0 - below, gridBins = below + bins + above;
        std::vector<Grid> X(static_cast<std::size_t>(in.channels()));
        std::vector<std::vector<double>> seg(X.size());
        for (std::size_t c = 0; c < X.size(); ++c) {
            const auto& ch = out.channel(static_cast<int>(c));
            seg[c].assign(ch.begin() + static_cast<std::ptrdiff_t>(w.r0), ch.begin() + static_cast<std::ptrdiff_t>(w.r1));
            X[c] = {w.frames, gridBins, std::vector<C>(w.frames * gridBins)};
            stft::forEachFrame(seg[c], w.n, w.hop, [&](std::size_t fr, const std::vector<C>& Z) {
                for (std::size_t k = 0; k < gridBins; ++k) X[c].at(fr, k) = Z[g0k + k];
            });
        }
        double was = 0.0, now = 0.0;
        for (std::size_t c = 0; c < X.size(); ++c) {
            // The level every cell should have. In time: the usual power of each bin before and after, eased in dB
            // across the box; one bin either side is averaged in, so a chance dip in one bin does not dig a hole.
            std::vector<double> lvB(bins, 0.0), lvA(bins, 0.0);
            if (sideways) {
                const auto level = [&](const std::vector<std::size_t>& frames, std::vector<double>& lv) {
                    std::vector<double> raw(bins), p;
                    for (std::size_t k = 0; k < bins; ++k) {
                        p.clear();
                        for (std::size_t f : frames) p.push_back(std::norm(X[c].at(f, below + k)));
                        raw[k] = usualPower(p, rep.rebuilt);
                    }
                    for (std::size_t k = 0; k < bins; ++k) {
                        const double l = raw[k > 0 ? k - 1 : k], r = raw[k + 1 < bins ? k + 1 : k];
                        lv[k] = 0.25 * l + 0.5 * raw[k] + 0.25 * r;
                    }
                };
                if (useB) level(before, lvB);
                if (useA) level(after, lvA);
                if (!useB) lvB = lvA;
                if (!useA) lvA = lvB;
            }
            const std::vector<double> pause = sideways ? pauses(X[c], below, bins, above, before, after) : std::vector<double>{};
            const auto wanted = [&](std::size_t f, std::size_t k) {
                if (sideways) {
                    const double mid = static_cast<double>(w.from(f)) + 0.5 * static_cast<double>(w.n);
                    const double u = std::clamp((mid - static_cast<double>(w.s0)) / static_cast<double>(w.s1 - w.s0), 0.0, 1.0);
                    return std::exp((1.0 - u) * std::log(lvB[k] + kTiny) + u * std::log(lvA[k] + kTiny) + pause[f]);
                }
                double lo = 0.0, hi = 0.0; // around this frame, over time too: one frame's few bins say little
                std::size_t nl = 0, nh = 0;
                for (std::size_t t = f > 2 ? f - 2 : 0; t < std::min(w.frames, f + 3); ++t) {
                    for (std::size_t q = below - nearB; q < below; ++q) { lo += std::norm(X[c].at(t, q)); ++nl; }
                    for (std::size_t q = 0; q < nearA; ++q) { hi += std::norm(X[c].at(t, below + bins + q)); ++nh; }
                }
                lo = nl ? lo / static_cast<double>(nl) : 0.0;
                hi = nh ? hi / static_cast<double>(nh) : 0.0;
                if (below < 3) return hi;
                if (above < 3) return lo;
                const double u = (static_cast<double>(k) + 1.0) / static_cast<double>(bins + 1);
                return std::exp((1.0 - u) * std::log(lo + kTiny) + u * std::log(hi + kTiny));
            };
            // how far a cell's power stands over the wanted level; with its neighbours, as single cells of a noise jump about
            const auto standsOver = [&](std::size_t f, std::size_t k) {
                double p = 0.0;
                int m = 0;
                for (std::size_t t = f > 0 ? f - 1 : 0; t < std::min(w.frames, f + 2); ++t)
                    for (std::size_t q = k > 0 ? k - 1 : 0; q < std::min(bins, k + 2); ++q) { p += std::norm(X[c].at(t, below + q)); ++m; }
                return p / m / (wanted(f, k) + kTiny);
            };
            // 0: ordinary music, 1: certainly the noise
            const auto noisy = [&](double over) { return std::clamp(std::log(std::max(over, kTiny) / kLeave) / std::log(kLeave), 0.0, 1.0); };
            Grid Y{g1 - g0, bins, std::vector<C>((g1 - g0) * bins)};
            const bool asGap = rep.rebuilt && b.endSec - b.startSec <= kShortBoxSec && fillGap(seg[c], w, Y, g0, g1, fs);
            if (asGap) { // Y is the box's band of the filled gap; what does not stand out stays as it is
                for (std::size_t f = g0; f < g1; ++f)
                    for (std::size_t k = 0; k < bins; ++k) {
                        const double how = noisy(standsOver(f, k));
                        Y.at(f - g0, k) = (1.0 - how) * X[c].at(f, below + k) + how * Y.at(f - g0, k);
                    }
            } else if (rep.rebuilt) {
                std::vector<C> line(w.frames);
                const std::size_t lo = g0 > kModelRef ? g0 - kModelRef : 0, hi = std::min(w.frames, g1 + kModelRef);
                const std::vector<unsigned char> known(w.clean.begin() + static_cast<std::ptrdiff_t>(lo), w.clean.begin() + static_cast<std::ptrdiff_t>(hi));
                // noise for what the notes do not fill: as alike in the channels as the surroundings are
                double xy = 0.0, xx = 0.0, yy = 0.0;
                for (const auto* side : {&before, &after})
                    for (std::size_t f : *side)
                        for (std::size_t k = 0; k < bins; ++k) {
                            const C a = X[0].at(f, below + k), d = X[c].at(f, below + k);
                            xy += (std::conj(a) * d).real();
                            xx += std::norm(a);
                            yy += std::norm(d);
                        }
                const double alike = xx > 0.0 && yy > 0.0 ? std::clamp(xy / std::sqrt(xx * yy), -1.0, 1.0) : 0.0;
                Noise first(0x48454D31ull + w.s0), own(0x48454D32ull + w.s0 + 977 * c); // the same box always gives the same result
                std::vector<double> noise(len);
                for (auto& v : noise) v = alike * first() + std::sqrt(1.0 - alike * alike) * own();
                Grid F{g1 - g0, bins, std::vector<C>((g1 - g0) * bins)};
                stft::forEachFrame(noise, w.n, w.hop, [&](std::size_t fr, const std::vector<C>& Z) {
                    if (fr >= g0 && fr < g1)
                        for (std::size_t k = 0; k < bins; ++k) F.at(fr - g0, k) = Z[w.k0 + k];
                });
                const double unit = 0.375 * static_cast<double>(w.n); // power of unit noise in a bin (Hann)
                for (std::size_t k = 0; k < bins; ++k) {
                    std::vector<C> x(hi - lo);
                    for (std::size_t f = lo; f < hi; ++f) x[f - lo] = X[c].at(f, below + k);
                    carryAcross(x, known, g0 - lo, g1 - lo);
                    for (std::size_t f = g0; f < g1; ++f) {
                        const double want = wanted(f, k);
                        C v = x[f - lo];
                        const double p = std::norm(v);
                        if (p > 4.0 * want) v *= std::sqrt(4.0 * want / p); // never more than 6 dB over the surroundings
                        const double missing = std::max(0.0, want - p);
                        const double how = noisy(standsOver(f, k)); // what does not stand out stays as it is
                        Y.at(f - g0, k) = (1.0 - how) * X[c].at(f, below + k) + how * (v + F.at(f - g0, k) * std::sqrt(missing / unit));
                    }
                }
            } else {
                for (std::size_t f = g0; f < g1; ++f)
                    for (std::size_t k = 0; k < bins; ++k) {
                        const double over = standsOver(f, k);
                        Y.at(f - g0, k) = std::pow(over, -0.5 * noisy(over)) * X[c].at(f, below + k);
                    }
            }
            const auto y = stft::transform(seg[c], w.n, w.hop, [&](std::size_t fr, std::vector<C>& Z) {
                if (fr < g0 || fr >= g1) return;
                const double mid = static_cast<double>(w.from(fr)) + 0.5 * static_cast<double>(w.n);
                const bool inside = mid >= static_cast<double>(w.s0) && mid < static_cast<double>(w.s1);
                for (std::size_t k = 0; k < bins; ++k) {
                    if (inside) was += w.kw[k] * std::norm(Z[w.k0 + k]);
                    Z[w.k0 + k] += w.kw[k] * (Y.at(fr - g0, k) - Z[w.k0 + k]);
                    if (inside) now += w.kw[k] * std::norm(Z[w.k0 + k]);
                }
            });
            const auto ease = std::max<std::size_t>(1, static_cast<std::size_t>(kEaseSec * fs));
            auto& o = out.channel(static_cast<int>(c));
            const std::size_t a = w.s0 > ease ? w.s0 - ease : 0, e = std::min(N, w.s1 + ease);
            for (std::size_t s = std::max(a, w.r0); s < std::min(e, w.r1); ++s) {
                const double far = s < w.s0 ? static_cast<double>(w.s0 - s) : s >= w.s1 ? static_cast<double>(s - w.s1 + 1) : 0.0;
                const double part = far <= 0.0 ? 1.0 : 0.5 * (1.0 + std::cos(std::numbers::pi * far / static_cast<double>(ease + 1)));
                const double change = part * (y[s - w.r0] - seg[c][s - w.r0]);
                rep.changed |= change != 0.0;
                o[s] = seg[c][s - w.r0] + change;
            }
        }
        rep.changeDb = 10.0 * std::log10((now + kTiny) / (was + kTiny));
    }
    return reports;
}

AudioBuffer insideBoxes(const AudioBuffer& change, const std::vector<Box>& boxes) {
    const double fs = change.sampleRate();
    const std::size_t N = change.frames();
    AudioBuffer in(change.channels(), N, fs), left = change; // what no box has taken yet: boxes may overlap
    for (const auto& b0 : boxes) {
        const auto b = fitBox(b0, change.durationSeconds(), fs);
        if (!b) continue;
        const std::size_t n = fftFor(*b, fs), hop = n / 4, ease = static_cast<std::size_t>(kEaseSec * fs) + 1;
        const auto s0 = static_cast<std::size_t>(b->startSec * fs), s1 = std::min(N, static_cast<std::size_t>(std::ceil(b->endSec * fs)));
        const std::size_t a = s0 > ease ? s0 - ease : 0, e = std::min(N, s1 + ease);
        const double df = fs / static_cast<double>(n);
        const double lo = b->loHz / df - 3.0, hi = b->hiHz / df + 3.0;
        for (int c = 0; c < change.channels(); ++c) {
            auto& l = left.channel(c);
            const std::vector<double> part(l.begin() + static_cast<std::ptrdiff_t>(a), l.begin() + static_cast<std::ptrdiff_t>(e));
            const auto y = stft::transform(part, n, hop, [&](std::size_t, std::vector<C>& Z) {
                for (std::size_t k = 0; k <= n / 2; ++k)
                    if (static_cast<double>(k) < lo || static_cast<double>(k) > hi) Z[k] = 0.0;
            });
            auto& o = in.channel(c);
            for (std::size_t i = a; i < e; ++i) {
                o[i] += y[i - a];
                l[i] -= y[i - a];
            }
        }
    }
    return in;
}

// ---------------------------------------------------------------- engine

namespace {
constexpr const char* kKindDown = "box-turn-down";
constexpr const char* kKindRebuild = "box-rebuild";
std::vector<ParameterSpec> makeSpecs() {
    return {{"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "How much of the repair inside the boxes is applied"}};
}
} // namespace

SurgeonEngine::SurgeonEngine() : params_(makeSpecs()) {}

EngineCapabilities SurgeonEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.surgeon";
    c.name = "CounterWave Surgeon";
    c.version = "0.1.0";
    c.algorithm = "Repairs the time x frequency boxes the user draws: cells turned down to the level around the box, or rebuilt by "
                  "autoregressive interpolation of every short-time spectrum bin plus noise at the level around the box";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = true;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> SurgeonEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> SurgeonEngine::setParameter(const std::string& id, double v) { return params_.set(id, v); }
std::expected<double, std::string> SurgeonEngine::parameter(const std::string& id) const { return params_.get(id); }

std::string SurgeonEngine::serialize() const {
    std::ostringstream o;
    o.precision(17);
    o << params_.serialize();
    for (const auto& b : boxes_) o << "\nbox " << b.startSec << ' ' << b.endSec << ' ' << b.loHz << ' ' << b.hiHz << ' ' << static_cast<int>(b.tool);
    return o.str();
}

std::expected<void, std::string> SurgeonEngine::deserialize(const std::string& s) {
    std::istringstream in(s);
    std::string params;
    std::vector<Box> boxes;
    for (std::string line; std::getline(in, line);) {
        if (line.rfind("box ", 0) != 0) { params += line + "\n"; continue; }
        std::istringstream l(line.substr(4));
        Box b;
        int tool = -1;
        if (!(l >> b.startSec >> b.endSec >> b.loHz >> b.hiHz >> tool) || tool < 0 || tool > 1) return std::unexpected("unreadable box: " + line);
        b.tool = static_cast<Tool>(tool);
        boxes.push_back(b);
    }
    if (auto r = params_.deserialize(params); !r) return r;
    boxes_ = std::move(boxes);
    return {};
}

DetectionResult SurgeonEngine::detect(const AudioBuffer& in) const {
    DetectionResult r;
    r.engineId = "cw.surgeon";
    std::size_t unusable = 0;
    for (const auto& b : boxes_) {
        const auto f = fitBox(b, in.durationSeconds(), in.sampleRate());
        if (!f) { ++unusable; continue; }
        DetectedEvent e;
        e.start = static_cast<std::size_t>(f->startSec * in.sampleRate());
        e.length = std::min(in.frames(), static_cast<std::size_t>(std::ceil(f->endSec * in.sampleRate()))) - e.start;
        e.confidence = 1.0; // the user pointed at it
        e.kind = f->tool == Tool::Rebuild ? kKindRebuild : kKindDown;
        e.loHz = f->loHz;
        e.hiHz = f->hiHz;
        r.events.push_back(std::move(e));
    }
    r.diagnostics["boxes"] = static_cast<double>(boxes_.size());
    r.diagnostics["boxes_too_small_or_outside_the_song"] = static_cast<double>(unusable);
    return r;
}

std::expected<ProcessReport, std::string> SurgeonEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved, AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    std::vector<Box> boxes;
    for (const auto& e : approved.events) {
        if (e.kind != kKindDown && e.kind != kKindRebuild) { ++rep.eventsSkipped; continue; }
        boxes.push_back({static_cast<double>(e.start) / in.sampleRate(), static_cast<double>(e.start + e.length) / in.sampleRate(), e.loHz, e.hiHz,
                         e.kind == kKindRebuild ? Tool::Rebuild : Tool::TurnDown});
    }
    if (boxes.empty()) return rep;
    AudioBuffer full;
    const auto done = repairBoxes(in, boxes, full);
    if (!done) return std::unexpected(done.error());
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        const auto& f = full.channel(c);
        auto& o = out.channel(c);
        for (std::size_t i = 0; i < x.size(); ++i) {
            if (f[i] == x[i]) continue;
            o[i] = x[i] + w * (f[i] - x[i]);
            ++rep.samplesModified;
        }
    }
    for (const auto& r : *done) {
        ++(r.changed ? rep.eventsRepaired : rep.eventsSkipped);
        if (r.rebuilt) rep.samplesEstimated += static_cast<std::uint64_t>((r.box.endSec - r.box.startSec) * in.sampleRate()) * static_cast<std::uint64_t>(in.channels());
        char b[256];
        std::snprintf(b, sizeof b, "box %.3f-%.3f s, %.0f-%.0f Hz: %s%s%s, by %.1f dB%s%s", r.box.startSec, r.box.endSec, r.box.loHz, r.box.hiHz,
                      !r.changed ? "left alone" : r.rebuilt ? "rebuilt from " : "turned down to the level of ", r.changed ? r.from.c_str() : "", r.changed && !r.rebuilt ? " of it" : "",
                      r.changeDb, r.why.empty() ? "" : "; ", r.why.c_str());
        rep.notes.emplace_back(b);
    }
    return rep;
}

} // namespace cw::surgeon
