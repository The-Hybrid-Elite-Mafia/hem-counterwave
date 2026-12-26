#include "engines/denoise/Denoise.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <tuple>

namespace cw::denoise {

NoiseConfig configForRate(double sr) {
    NoiseConfig c;
    c.fftSize = sr <= 64000.0 ? 2048 : (sr <= 128000.0 ? 4096 : 8192);
    c.hop = c.fftSize / 4;
    return c;
}

double expint1(double x) {
    if (!(x > 0.0)) return std::numeric_limits<double>::infinity();
    constexpr double euler = 0.57721566490153286061;
    if (x < 1.0) {
        double sum = 0.0, term = 1.0;
        for (int k = 1; k < 200; ++k) {
            term *= -x / static_cast<double>(k);        // (-x)^k / k!
            const double add = term / static_cast<double>(k);
            sum += add;
            if (std::fabs(add) < 1e-17 * std::fabs(sum)) break;
        }
        return -euler - std::log(x) - sum;
    }
    // modified Lentz continued fraction
    double b = x + 1.0, c = 1.0 / 1e-300, d = 1.0 / b, h = d;
    for (int i = 1; i < 500; ++i) {
        const double an = -static_cast<double>(i) * static_cast<double>(i);
        b += 2.0;
        d = 1.0 / (an * d + b);
        c = b + an / c;
        const double del = c * d;
        h *= del;
        if (std::fabs(del - 1.0) < 1e-16) break;
    }
    return h * std::exp(-x);
}

double lsaGain(double xi, double gamma) {
    if (!(xi > 0.0) || !(gamma > 0.0)) return 0.0;
    const double v = xi * gamma / (1.0 + xi);
    const double g = xi / (1.0 + xi) * std::exp(0.5 * expint1(std::max(v, 1e-300)));
    return std::clamp(g, 0.0, 1.0);
}

namespace {

double windowEnergy(std::size_t n) {
    const auto w = stft::hannPeriodic(n);
    double s = 0.0;
    for (double v : w) s += v * v;
    return s;
}

double quantile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    const std::size_t k = std::min(v.size() - 1, static_cast<std::size_t>(q * static_cast<double>(v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

std::size_t halfWindowBlocks(const NoiseConfig& cfg, double sr) {
    const double frames = cfg.minWindowSec * sr / static_cast<double>(cfg.hop);
    const double blocks = frames / static_cast<double>(cfg.blockFrames);
    return static_cast<std::size_t>(std::max(1.0, std::round((blocks - 1.0) / 2.0)));
}

struct RawTrack {
    std::size_t bins = 0, blocks = 0, frames = 0;
    std::vector<double> raw;          // blocks x bins, centred minimum of the smoothed power (no bias)
    std::vector<unsigned char> silent; // per block
};

RawTrack trackMinimum(const std::vector<double>& x, double sr, const NoiseConfig& cfg) {
    RawTrack t;
    const std::size_t n = cfg.fftSize, bins = n / 2 + 1, V = cfg.blockFrames;
    t.bins = bins;
    t.frames = stft::frameCount(x.size(), n, cfg.hop);
    t.blocks = (t.frames + V - 1) / V;
    std::vector<double> blockMin(t.blocks * bins, std::numeric_limits<double>::infinity());
    std::vector<double> blockEnergy(t.blocks, 0.0);
    std::vector<double> ps(bins, 0.0);
    const double a = cfg.smoothAlpha;
    stft::forEachFrame(x, n, cfg.hop, [&](std::size_t f, const std::vector<std::complex<double>>& X) {
        const std::size_t b = f / V;
        double e = 0.0;
        for (std::size_t k = 0; k < bins; ++k) {
            const double p = std::norm(X[k]);
            e += p;
            ps[k] = f == 0 ? p : a * ps[k] + (1.0 - a) * p;
            double& m = blockMin[b * bins + k];
            m = std::min(m, ps[k]);
        }
        blockEnergy[b] += e;
    });
    t.silent.assign(t.blocks, 0);
    for (std::size_t b = 0; b < t.blocks; ++b) t.silent[b] = blockEnergy[b] < 1e-24 * static_cast<double>(n) ? 1 : 0;
    const std::size_t K = halfWindowBlocks(cfg, sr);
    t.raw.assign(t.blocks * bins, 0.0);
    for (std::size_t b = 0; b < t.blocks; ++b) {
        const std::size_t b0 = b >= K ? b - K : 0, b1 = std::min(t.blocks - 1, b + K);
        for (std::size_t k = 0; k < bins; ++k) {
            double m = std::numeric_limits<double>::infinity();
            for (std::size_t j = b0; j <= b1; ++j) m = std::min(m, blockMin[j * bins + k]);
            t.raw[b * bins + k] = std::isfinite(m) ? m : 0.0;
        }
    }
    return t;
}

std::uint64_t splitmix(std::uint64_t& s) {
    std::uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

// Deterministic white Gaussian noise (Box-Muller on splitmix64).
std::vector<double> gaussianNoise(std::size_t len, double sigma, std::uint64_t seed) {
    std::vector<double> nz(len);
    std::uint64_t s = seed;
    for (std::size_t i = 0; i < len; i += 2) {
        const double u1 = (static_cast<double>(splitmix(s) >> 11) + 0.5) * (1.0 / 9007199254740992.0);
        const double u2 = (static_cast<double>(splitmix(s) >> 11) + 0.5) * (1.0 / 9007199254740992.0);
        const double r = std::sqrt(-2.0 * std::log(u1));
        nz[i] = sigma * r * std::cos(2.0 * std::numbers::pi * u2);
        if (i + 1 < len) nz[i + 1] = sigma * r * std::sin(2.0 * std::numbers::pi * u2);
    }
    return nz;
}

constexpr std::size_t kPool = 4; // neighbouring bins pooled for the level statistics

// |X|^2 averaged over kPool neighbouring bins, per group, for every frame whose block is marked (all frames if null).
std::vector<std::vector<float>> pooledPower(const std::vector<double>& x, const NoiseConfig& cfg, const std::vector<unsigned char>* useBlock) {
    const std::size_t bins = cfg.fftSize / 2 + 1, groups = bins / kPool;
    std::vector<std::vector<float>> P(groups);
    stft::forEachFrame(x, cfg.fftSize, cfg.hop, [&](std::size_t f, const std::vector<std::complex<double>>& X) {
        if (useBlock) {
            const std::size_t b = f / cfg.blockFrames;
            if (b >= useBlock->size() || !(*useBlock)[b]) return;
        }
        for (std::size_t g = 0; g < groups; ++g) {
            double sum = 0.0;
            for (std::size_t k = g * kPool; k < g * kPool + kPool; ++k) sum += std::norm(X[k]);
            P[g].push_back(static_cast<float>(sum / static_cast<double>(kPool)));
        }
    });
    return P;
}

double quantileOf(const std::vector<float>& v, std::size_t from, std::size_t to, double q, std::vector<double>& scratch) {
    scratch.assign(v.begin() + static_cast<std::ptrdiff_t>(from), v.begin() + static_cast<std::ptrdiff_t>(to));
    return quantile(scratch, q);
}

constexpr std::size_t kChunk = 16; // groups per chunk: 64 bins, about 1.5 kHz wide

// Repair list: the level statistics of stationary Gaussian noise as this STFT sees it, measured once on white noise (not
// assumed: neighbouring bins of a windowed frame are correlated, so these are not the textbook chi-square values).
//   groupQ10:   a group's (kPool bins) 10th-percentile power over its mean
//   chunk*:     quantiles of a chunk's (kChunk groups) pooled power over its mean
//   floorMean:  a group's mean power over the frames in which its chunk is at or under chunkQ90, over its mean
struct TailCalib { double groupQ10 = 1.0, chunkQ10 = 1.0, chunkQ25 = 1.0, chunkQ75 = 1.0, chunkQ90 = 1.0, floorMean = 1.0; };
std::vector<float> chunkSeries(const std::vector<std::vector<float>>& P, std::size_t g0) {
    std::vector<float> L(P[g0].size(), 0.0f);
    for (std::size_t g = g0; g < g0 + kChunk; ++g)
        for (std::size_t t = 0; t < L.size(); ++t) L[t] += P[g][t];
    for (auto& v : L) v /= static_cast<float>(kChunk);
    return L;
}
const TailCalib& calibratedTail(const NoiseConfig& cfg) {
    using Key = std::tuple<std::size_t, std::size_t>;
    static std::mutex mu;
    static std::map<Key, TailCalib> cache;
    const Key key{cfg.fftSize, cfg.hop};
    std::lock_guard<std::mutex> lk(mu);
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    const auto nz = gaussianNoise(cfg.hop * 3000 + cfg.fftSize, 0.01, 0x48454D5441494C21ull);
    const auto P = pooledPower(nz, cfg, nullptr);
    TailCalib c;
    std::vector<double> col;
    double g10 = 0.0, c10 = 0.0, c25 = 0.0, c75 = 0.0, c90 = 0.0, fm = 0.0;
    std::size_t nG = 0, nC = 0;
    for (std::size_t g0 = 1; g0 + kChunk < P.size(); g0 += kChunk) {
        const auto L = chunkSeries(P, g0);
        double mean = 0.0;
        for (float v : L) mean += v;
        mean /= static_cast<double>(L.size());
        const double q90 = quantileOf(L, 0, L.size(), 0.90, col);
        c10 += quantileOf(L, 0, L.size(), 0.10, col) / mean;
        c25 += quantileOf(L, 0, L.size(), 0.25, col) / mean;
        c75 += quantileOf(L, 0, L.size(), 0.75, col) / mean;
        c90 += q90 / mean;
        ++nC;
        for (std::size_t g = g0; g < g0 + kChunk; ++g) {
            double all = 0.0, low = 0.0;
            std::size_t nLow = 0;
            for (std::size_t t = 0; t < L.size(); ++t) {
                all += P[g][t];
                if (L[t] <= q90) { low += P[g][t]; ++nLow; }
            }
            all /= static_cast<double>(L.size());
            g10 += quantileOf(P[g], 0, P[g].size(), 0.10, col) / all;
            fm += low / static_cast<double>(std::max<std::size_t>(nLow, 1)) / all;
            ++nG;
        }
    }
    if (nC && nG) {
        c.groupQ10 = g10 / static_cast<double>(nG);
        c.floorMean = fm / static_cast<double>(nG);
        c.chunkQ10 = c10 / static_cast<double>(nC);
        c.chunkQ25 = c25 / static_cast<double>(nC);
        c.chunkQ75 = c75 / static_cast<double>(nC);
        c.chunkQ90 = c90 / static_cast<double>(nC);
    }
    return cache.emplace(key, c).first->second;
}

// Repair list, item 3: a stationary hiss floor under music that covers it most of the time. See Denoise.h.
struct HiddenFloor {
    bool found = false;
    double fromHz = 0.0;
    std::vector<double> floor;            // per bin, E|N_k|^2 of a windowed frame
    std::vector<unsigned char> confirmed; // per bin: its band is hiss-like and on the smooth curve
    const char* why = "";                 // not found: the test that failed
};
HiddenFloor findHiddenFloor(const std::vector<double>& x, double sr, const NoiseConfig& cfg, const std::vector<unsigned char>& liveBlock) {
    HiddenFloor h;
    const std::size_t bins = cfg.fftSize / 2 + 1, groups = bins / kPool;
    const auto P = pooledPower(x, cfg, &liveBlock);
    const std::size_t F = P.empty() ? 0 : P[0].size();
    if (groups < 4 * kChunk || F < 96) { h.why = "too short"; return h; }
    const auto& cal = calibratedTail(cfg);
    const double binHz = sr / static_cast<double>(cfg.fftSize);
    auto hzOf = [&](std::size_t g) { return (static_cast<double>(g * kPool) + 0.5 * static_cast<double>(kPool - 1)) * binHz; };
    // chunks from 200 Hz to 0.9 x Nyquist
    struct Chunk { std::size_t g0 = 0; bool pass = false; double q10 = 0.0; std::vector<float> L; };
    std::vector<Chunk> chunks;
    {
        std::size_t g0 = 0;
        while (hzOf(g0) < 200.0) ++g0;
        for (; g0 + kChunk <= groups && hzOf(g0 + kChunk - 1) <= 0.45 * sr; g0 += kChunk) chunks.push_back({g0, false, 0.0, {}});
    }
    if (chunks.size() < 4) { h.why = "too few bands"; return h; }
    // A chunk holds an exposed floor when its quietest moments are a plateau: pooled over the chunk, the level of
    // stationary noise barely moves from frame to frame, so the 30th/10th percentile ratio of the frames stays under
    // the 75th/25th ratio of pure noise (music may cover the floor up to 60% of the time) plus the tolerance. The
    // troughs between hi-hat hits keep decaying and spread far wider.
    const double plateauDb = 10.0 * std::log10(cal.chunkQ75 / cal.chunkQ25) + cfg.plateauTolDb;
    std::vector<double> col;
    double top = 0.0;
    for (auto& c : chunks) {
        c.L = chunkSeries(P, c.g0);
        c.q10 = quantileOf(c.L, 0, F, 0.10, col);
        top = std::max(top, c.q10);
    }
    for (auto& c : chunks) {
        if (!(c.q10 > 1e-12 * top)) continue; // dead band (e.g. above an MP3 low-pass)
        c.pass = 10.0 * std::log10(quantileOf(c.L, 0, F, 0.30, col) / c.q10) <= plateauDb;
    }
    // the run of plateau chunks that reaches the top: downwards from the highest live chunk, across single chunks
    // without a plateau but not across two in a row (a steady bass or pad band far below the hiss is not part of it);
    // it must span the required octaves with the required share of plateau chunks
    std::size_t cLo = chunks.size(), cTop = 0;
    for (std::size_t i = 0; i < chunks.size(); ++i)
        if (chunks[i].q10 > 1e-12 * top) cTop = i;
    {
        const double span = std::pow(2.0, cfg.hiddenMinOctaves);
        std::size_t nPass = 0, misses = 0;
        for (std::size_t i = cTop + 1; i-- > 0;) {
            if (!chunks[i].pass) {
                if (++misses >= 2) break;
                continue;
            }
            misses = 0;
            ++nPass;
            if (hzOf(chunks[cTop].g0 + kChunk - 1) >= span * hzOf(chunks[i].g0) &&
                static_cast<double>(nPass) >= cfg.hiddenCoverage * static_cast<double>(cTop + 1 - i))
                cLo = i;
        }
    }
    if (cLo >= chunks.size()) { h.why = "no run of plateau bands"; return h; }
    // Each group's floor: its mean power over the frames in which its chunk is on the plateau (the noise print taken
    // in the gaps), corrected for the small bias of picking those frames. Its own quietest level bounds it elsewhere.
    std::vector<double> level(groups, 0.0), ownCap(groups, 0.0);
    for (std::size_t g = 0; g < groups; ++g) ownCap[g] = quantileOf(P[g], 0, F, 0.10, col) / cal.groupQ10;
    std::vector<unsigned char> on(groups, 0);
    std::size_t nCand = 0;
    for (std::size_t i = cLo; i <= cTop; ++i) {
        const auto& c = chunks[i];
        if (!c.pass) continue;
        const double thr = c.q10 * cal.chunkQ90 / cal.chunkQ10;
        for (std::size_t g = c.g0; g < c.g0 + kChunk; ++g) {
            double sum = 0.0;
            std::size_t n = 0;
            for (std::size_t t = 0; t < F; ++t)
                if (c.L[t] <= thr) { sum += P[g][t]; ++n; }
            if (n < 16) continue;
            level[g] = sum / static_cast<double>(n) / cal.floorMean;
            on[g] = level[g] > 0.0 ? 1 : 0;
            nCand += on[g];
        }
    }
    // noise is smooth across frequency: a straight line (dB against octaves) through those groups, outliers dropped
    const std::size_t gLoAll = chunks[cLo].g0, gHiAll = chunks[cTop].g0 + kChunk - 1;
    std::vector<double> lx(groups, 0.0), ly(groups, 0.0);
    for (std::size_t g = 0; g < groups; ++g) {
        lx[g] = std::log2(std::max(hzOf(g), binHz));
        ly[g] = 10.0 * std::log10(std::max(level[g], 1e-300));
    }
    const std::vector<unsigned char> cand = on;
    double slope = 0.0, icpt = 0.0;
    {
        // start from the resistant line through the medians of the lower and the upper half (a steady tone band among
        // the candidates must not tilt the fit), then least squares on the groups within the tolerance, three rounds
        std::vector<std::size_t> idx;
        for (std::size_t g = gLoAll; g <= gHiAll; ++g)
            if (cand[g]) idx.push_back(g);
        if (idx.size() < 8) { h.why = "too few groups on the line"; return h; }
        const std::size_t half = idx.size() / 2;
        std::vector<double> xa, ya, xb, yb;
        for (std::size_t j = 0; j < idx.size(); ++j) {
            (j < half ? xa : xb).push_back(lx[idx[j]]);
            (j < half ? ya : yb).push_back(ly[idx[j]]);
        }
        const double x1 = quantile(xa, 0.5), y1 = quantile(ya, 0.5), x2 = quantile(xb, 0.5), y2 = quantile(yb, 0.5);
        slope = x2 > x1 ? (y2 - y1) / (x2 - x1) : 0.0;
        icpt = y1 - slope * x1;
        for (std::size_t g = gLoAll; g <= gHiAll; ++g) on[g] = cand[g] && std::fabs(ly[g] - (icpt + slope * lx[g])) <= cfg.hiddenSmoothDb ? 1 : 0;
    }
    for (int round = 0; round < 3; ++round) {
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        std::size_t n = 0;
        for (std::size_t g = gLoAll; g <= gHiAll; ++g)
            if (on[g]) { sx += lx[g]; sy += ly[g]; sxx += lx[g] * lx[g]; sxy += lx[g] * ly[g]; ++n; }
        const double den = static_cast<double>(n) * sxx - sx * sx;
        if (n < 8 || !(den > 0.0)) { h.why = "too few groups on the line"; return h; }
        slope = (static_cast<double>(n) * sxy - sx * sy) / den;
        icpt = (sy - slope * sx) / static_cast<double>(n);
        for (std::size_t g = gLoAll; g <= gHiAll; ++g) on[g] = cand[g] && std::fabs(ly[g] - (icpt + slope * lx[g])) <= cfg.hiddenSmoothDb ? 1 : 0;
    }
    std::size_t nOn = 0, gLo = groups, gHi = 0;
    for (std::size_t g = gLoAll; g <= gHiAll; ++g)
        if (on[g]) { ++nOn; gLo = std::min(gLo, g); gHi = g; }
    if (nOn < 8 || static_cast<double>(nOn) < cfg.hiddenSmoothShare * static_cast<double>(nCand)) { h.why = "floor not smooth across frequency"; return h; }
    if (std::fabs(slope) > 1.5 * cfg.colourDbPerOctave) { h.why = "tilts more than a hiss floor"; return h; } // pink: 3 dB per octave
    // the same floor in each third of the song
    {
        double lo = std::numeric_limits<double>::infinity(), hi = -lo;
        std::vector<double> part;
        for (std::size_t j = 0; j < 3; ++j) {
            const std::size_t a = j * F / 3, b = (j + 1) * F / 3;
            part.clear();
            for (std::size_t i = cLo; i <= cTop; ++i)
                if (chunks[i].pass) part.push_back(10.0 * std::log10(std::max(quantileOf(chunks[i].L, a, b, 0.10, col), 1e-300) / chunks[i].q10));
            const double m = quantile(part, 0.5);
            lo = std::min(lo, m);
            hi = std::max(hi, m);
        }
        if (hi - lo > cfg.hiddenDriftDb) { h.why = "level moves over the song"; return h; }
    }
    // the floor: a group's own level where it is on the line; elsewhere the line (extended below the lowest such
    // group at the fitted tilt, at most pink), never above the group's own quietest level
    h.floor.assign(bins, 0.0);
    h.confirmed.assign(bins, 0);
    const double lowSlope = std::clamp(slope, -cfg.colourDbPerOctave, cfg.colourDbPerOctave);
    const double atLo = icpt + slope * lx[gLo];
    for (std::size_t k = 0; k < bins; ++k) {
        const std::size_t g = std::min(k / kPool, groups - 1);
        if (on[g]) {
            h.floor[k] = level[g];
            h.confirmed[k] = 1;
            continue;
        }
        const double lineDb = g < gLo ? atLo + lowSlope * (lx[g] - lx[gLo]) : icpt + slope * std::min(lx[g], lx[gHi]);
        h.floor[k] = std::min(std::pow(10.0, lineDb / 10.0), ownCap[g]);
    }
    h.fromHz = hzOf(gLo);
    h.found = true;
    return h;
}

} // namespace

double calibratedBias(const NoiseConfig& cfg, double sr) {
    using Key = std::tuple<std::size_t, std::size_t, std::size_t, long long, long long, long long>;
    static std::mutex mu;
    static std::map<Key, double> cache;
    const Key key{cfg.fftSize, cfg.hop, cfg.blockFrames, std::llround(cfg.minWindowSec * 1e6), std::llround(cfg.smoothAlpha * 1e9),
                  std::llround(sr)};
    {
        std::lock_guard<std::mutex> lk(mu);
        if (auto it = cache.find(key); it != cache.end()) return it->second;
    }
    // deterministic white Gaussian noise, sigma = 0.01, 12 s
    const double sigma = 0.01;
    const std::size_t len = static_cast<std::size_t>(12.0 * sr);
    const auto nz = gaussianNoise(len, sigma, 0x48454D4E4F495345ull); // fixed seed
    const auto t = trackMinimum(nz, sr, cfg);
    const std::size_t K = halfWindowBlocks(cfg, sr);
    const double expected = sigma * sigma * windowEnergy(cfg.fftSize);
    double sum = 0.0;
    std::size_t cnt = 0;
    for (std::size_t b = K + 1; b + K + 1 < t.blocks; ++b)
        for (std::size_t k = 2; k + 2 < t.bins; ++k) { sum += t.raw[b * t.bins + k] / expected; ++cnt; }
    const double bias = cnt && sum > 0.0 ? static_cast<double>(cnt) / sum : 1.0;
    std::lock_guard<std::mutex> lk(mu);
    cache[key] = bias;
    return bias;
}

double NoiseProfile::lambdaAt(std::size_t frame, std::size_t bin) const {
    if (blocks == 0) return 0.0;
    const double pos = (static_cast<double>(frame) - 0.5 * static_cast<double>(blockFrames - 1)) / static_cast<double>(blockFrames);
    if (pos <= 0.0) return lambda[bin];
    const auto b0 = static_cast<std::size_t>(pos);
    if (b0 + 1 >= blocks) return lambda[(blocks - 1) * bins + bin];
    const double t = pos - static_cast<double>(b0);
    return (1.0 - t) * lambda[b0 * bins + bin] + t * lambda[(b0 + 1) * bins + bin];
}

NoiseProfile estimateNoise(const std::vector<double>& x, double sr, const NoiseConfig& cfg) {
    NoiseProfile p;
    p.sampleRate = sr;
    p.fftSize = cfg.fftSize;
    p.hop = cfg.hop;
    p.blockFrames = cfg.blockFrames;
    p.bias = calibratedBias(cfg, sr);
    const auto t = trackMinimum(x, sr, cfg);
    p.bins = t.bins;
    p.blocks = t.blocks;
    p.frames = t.frames;
    if (t.blocks == 0) return p;
    const std::size_t bins = t.bins, B = t.blocks;

    // bias, then +-2 bin smoothing
    std::vector<double> lam(B * bins, 0.0);
    for (std::size_t b = 0; b < B; ++b)
        for (std::size_t k = 0; k < bins; ++k) {
            double s = 0.0;
            int c = 0;
            for (std::ptrdiff_t d = -2; d <= 2; ++d) {
                const std::ptrdiff_t j = static_cast<std::ptrdiff_t>(k) + d;
                if (j < 0 || j >= static_cast<std::ptrdiff_t>(bins)) continue;
                s += t.raw[b * bins + static_cast<std::size_t>(j)];
                ++c;
            }
            lam[b * bins + k] = p.bias * s / c;
        }

    std::vector<std::size_t> live;
    for (std::size_t b = 0; b < B; ++b)
        if (!t.silent[b]) live.push_back(b);
    // v1.3.1: the stationarity test uses the blocks whose minimum-search window lies wholly inside the file (and past
    // the smoothing's start-up) when at least 8 of them exist. Near the ends the window is cut short, so the tracked
    // minimum sits higher or lower than in the middle; on a clip under ~8 s those edge blocks were a fifth or more of
    // all blocks and made a real hiss floor look non-stationary (it was never confirmed).
    std::vector<std::size_t> inner;
    {
        const double halfW = 0.5 * cfg.minWindowSec * sr / static_cast<double>(cfg.hop);
        const double warm = 3.0 / std::max(1e-6, 1.0 - cfg.smoothAlpha); // frames for the recursive smoothing to settle
        for (auto b : live) {
            const double centre = (static_cast<double>(b) + 0.5) * static_cast<double>(cfg.blockFrames);
            if (centre >= halfW + warm && centre + halfW <= static_cast<double>(t.frames)) inner.push_back(b);
        }
    }
    const std::vector<std::size_t>& statBlocks = inner.size() >= 8 ? inner : live;

    // stationarity, measured before the music guards (the guards clip the upper tail by construction)
    std::vector<double> med(bins, 0.0);
    std::vector<unsigned char> considered(bins, 0), stationary(bins, 0);
    std::size_t nConsidered = 0, nStationary = 0;
    {
        std::vector<double> col;
        for (std::size_t k = 0; k < bins; ++k) {
            col.clear();
            for (auto b : live) col.push_back(lam[b * bins + k]);
            med[k] = quantile(col, 0.5);
        }
        const double maxMed = *std::max_element(med.begin(), med.end());
        const double binHz = sr / static_cast<double>(cfg.fftSize);
        const auto k0 = static_cast<std::size_t>(std::ceil(200.0 / binHz));
        const auto k1 = static_cast<std::size_t>(0.9 * static_cast<double>(bins - 1));
        if (live.size() >= 8)
            for (std::size_t k = k0; k <= k1 && k < bins; ++k) {
                if (!(med[k] > 1e-12 * maxMed)) continue; // dead band (e.g. above an MP3 low-pass)
                considered[k] = 1;
                ++nConsidered;
                col.clear();
                for (auto b : statBlocks) col.push_back(lam[b * bins + k]);
                const double p10 = quantile(col, 0.1), p90 = quantile(col, 0.9);
                if (p10 > 0.0 && 10.0 * std::log10(p90 / p10) < cfg.stationaryRatioDb) { stationary[k] = 1; ++nStationary; }
            }
        p.stationaryFraction = nConsidered ? static_cast<double>(nStationary) / static_cast<double>(nConsidered) : 0.0;
    }

    // music guards
    std::vector<double> cap(bins, 0.0);
    {
        const double r = std::pow(2.0, 1.0 / 6.0);
        std::vector<double> nb;
        for (std::size_t k = 0; k < bins; ++k) {
            const double kd = static_cast<double>(k);
            const auto lo = static_cast<std::size_t>(std::max(0.0, std::min(kd - 3.0, std::floor(kd / r))));
            const auto hi = std::min(bins - 1, static_cast<std::size_t>(std::max(kd + 3.0, std::ceil(kd * r))));
            nb.assign(med.begin() + static_cast<std::ptrdiff_t>(lo), med.begin() + static_cast<std::ptrdiff_t>(hi) + 1);
            cap[k] = std::min(cfg.medianCap * med[k], cfg.neighbourCap * quantile(nb, 0.25));
        }
    }
    p.lambda.resize(B * bins);
    for (std::size_t b = 0; b < B; ++b)
        for (std::size_t k = 0; k < bins; ++k)
            p.lambda[b * bins + k] = static_cast<float>(std::min(lam[b * bins + k], cap[k]));

    p.medianPsd.assign(bins, 0.0);
    {
        std::vector<double> col;
        for (std::size_t k = 0; k < bins; ++k) {
            col.clear();
            for (auto b : live) col.push_back(p.lambda[b * bins + k]);
            p.medianPsd[k] = quantile(col, 0.5);
        }
    }
    // steadiness: a hiss floor has the level statistics of stationary Gaussian noise. Pooled over 4 neighbouring bins,
    // |X|^2 / floor follows chi-square(8)/8, whose 75th/25th percentile ratio is 2.0 (3 dB). A trough level between
    // hi-hat hits or the tail of a held note swings far more than that.
    p.exposure.assign(bins, 0.0);
    std::vector<double> steadyDb(bins, 99.0);
    {
        const std::size_t G = 4, groups = bins / G;
        std::vector<std::vector<float>> q(groups);
        // v1.3.1: on a short clip, where the end blocks are over a fifth of the audio, the same blocks as the
        // stationarity test. Near the ends the tracked floor is off (cut-short window, smoothing start-up), which made
        // a 3-5 s clip's real hiss look unexposed and unsteady. Songs keep every non-silent block (unchanged).
        std::vector<unsigned char> useBlock(B, 0);
        const bool shortClip = inner.size() >= 8 && 5 * (live.size() - inner.size()) > live.size();
        for (auto b : (shortClip ? inner : live)) useBlock[b] = 1;
        stft::forEachFrame(x, cfg.fftSize, cfg.hop, [&](std::size_t f, const std::vector<std::complex<double>>& X) {
            if (!useBlock[std::min(B - 1, f / cfg.blockFrames)]) return;
            for (std::size_t g = 0; g < groups; ++g) {
                double num = 0.0, den = 0.0;
                for (std::size_t k = g * G; k < g * G + G; ++k) { num += std::norm(X[k]); den += p.lambdaAt(f, k); }
                if (den > 0.0) q[g].push_back(static_cast<float>(num / den));
            }
        });
        std::vector<double> col;
        for (std::size_t g = 0; g < groups; ++g) {
            if (q[g].size() < 16) continue;
            col.assign(q[g].begin(), q[g].end());
            const double p25 = quantile(col, 0.25), p75 = quantile(col, 0.75);
            const double r = p25 > 0.0 ? 10.0 * std::log10(p75 / p25) : 99.0;
            std::size_t below = 0;
            for (double v : col) below += v < 2.0 ? 1 : 0;
            for (std::size_t k = g * G; k < g * G + G; ++k) {
                steadyDb[k] = r;
                p.exposure[k] = static_cast<double>(below) / static_cast<double>(col.size());
            }
        }
    }
    // v1.3.1 (QA harness): a held, steady tone is stationary and steady too, so its harmonics were confirmed as
    // "noise" and a held sung note lost 12 dB. A noise floor is smooth across frequency; a bin whose floor stands more
    // than 3 dB over the lower quartile of the floor in the third of an octave around it (at least +-8 bins) is a tone.
    std::vector<unsigned char> peaky(bins, 0);
    {
        const double r = std::pow(2.0, 1.0 / 6.0);
        std::vector<double> nb;
        for (std::size_t k = 0; k < bins; ++k) {
            const double kd = static_cast<double>(k);
            const auto lo = static_cast<std::size_t>(std::max(0.0, std::min(kd - 8.0, std::floor(kd / r))));
            const auto hi = std::min(bins - 1, static_cast<std::size_t>(std::max(kd + 8.0, std::ceil(kd * r))));
            nb.assign(p.medianPsd.begin() + static_cast<std::ptrdiff_t>(lo), p.medianPsd.begin() + static_cast<std::ptrdiff_t>(hi) + 1);
            peaky[k] = p.medianPsd[k] > cfg.toneOverFloor * quantile(nb, 0.25) ? 1 : 0;
        }
    }
    p.confirmed.assign(bins, 0);
    std::size_t nConfirmed = 0;
    for (std::size_t k = 0; k < bins; ++k)
        if (considered[k] && stationary[k] && !peaky[k] && steadyDb[k] < cfg.steadyRatioDb && p.exposure[k] >= cfg.minExposure) {
            p.confirmed[k] = 1;
            ++nConfirmed;
        }
    p.exposedFraction = nConsidered ? static_cast<double>(nConfirmed) / static_cast<double>(nConsidered) : 0.0;

    // Repair list, item 3: not confirmed that way (music covers the floor most of the time): look for the floor in
    // each band's quietest moments. Found: that floor, constant over the song, replaces the tracked minimum, which in a
    // mix follows the troughs between drum hits, not the hiss.
    if (cfg.hiddenFloorSearch && p.exposedFraction < cfg.stationaryFraction && live.size() >= 8) {
        std::vector<unsigned char> liveBlock(B, 0);
        for (auto b : live) liveBlock[b] = 1;
        const auto h = findHiddenFloor(x, sr, cfg, liveBlock);
        if (h.found) {
            p.hiddenFloor = true;
            p.hiddenFromHz = h.fromHz;
            p.confirmed = h.confirmed;
            p.medianPsd = h.floor;
            for (std::size_t b = 0; b < B; ++b)
                for (std::size_t k = 0; k < bins; ++k) p.lambda[b * bins + k] = static_cast<float>(h.floor[k]);
            double fullH = p.medianPsd.front() + p.medianPsd.back();
            for (std::size_t k = 1; k + 1 < bins; ++k) fullH += 2.0 * p.medianPsd[k];
            const double varH = fullH / (static_cast<double>(cfg.fftSize) * windowEnergy(cfg.fftSize));
            p.noiseRmsDbfs = varH > 0.0 ? 10.0 * std::log10(varH) : -300.0;
            return p;
        }
    }

    // Smooth-floor prior: where a bin is not confirmed (music sits on it), its floor may not exceed the floor
    // interpolated (in log power) between the nearest confirmed bins, following their common slow drift. Noise is
    // smooth across frequency; this stops held notes and dense playing from being taken as noise.
    if (nConfirmed >= 8) {
        std::vector<std::size_t> idx;
        for (std::size_t k = 0; k < bins; ++k)
            if (p.confirmed[k]) idx.push_back(k);
        std::vector<double> prior(bins, 0.0);
        // Below the lowest confirmed bin: extend the slope of the lowest confirmed octave (log power vs log frequency),
        // limited to a rise of at most 3 dB per octave towards low frequencies (pink noise), never steeper.
        double lowSlope = 0.0; // dB per octave, >= 0 means rising towards low frequencies
        {
            const std::size_t kA = idx.front();
            double sx = 0, sy = 0, sxx = 0, sxy = 0;
            std::size_t n = 0;
            for (auto k : idx) {
                if (k > 2 * kA) break;
                if (!(p.medianPsd[k] > 0.0)) continue;
                const double lx = std::log2(static_cast<double>(k)), ly = 10.0 * std::log10(p.medianPsd[k]);
                sx += lx; sy += ly; sxx += lx * lx; sxy += lx * ly; ++n;
            }
            if (n >= 4) {
                const double slope = (static_cast<double>(n) * sxy - sx * sy) / (static_cast<double>(n) * sxx - sx * sx);
                lowSlope = std::clamp(-slope, 0.0, 3.0);
            }
        }
        for (std::size_t k = 0; k < bins; ++k) {
            auto it = std::lower_bound(idx.begin(), idx.end(), k);
            if (it == idx.begin()) {
                const double oct = std::log2(static_cast<double>(idx.front()) / static_cast<double>(std::max<std::size_t>(k, 1)));
                prior[k] = p.medianPsd[idx.front()] * std::pow(10.0, lowSlope * oct / 10.0);
                continue;
            }
            if (it == idx.end()) { prior[k] = p.medianPsd[idx.back()]; continue; }
            const std::size_t hi = *it, lo = *(it - 1);
            if (hi == k) { prior[k] = p.medianPsd[k]; continue; }
            const double tt = static_cast<double>(k - lo) / static_cast<double>(hi - lo);
            const double l0 = std::log(std::max(p.medianPsd[lo], 1e-300)), l1 = std::log(std::max(p.medianPsd[hi], 1e-300));
            prior[k] = std::exp((1.0 - tt) * l0 + tt * l1);
        }
        std::vector<double> ratios;
        for (std::size_t b = 0; b < B; ++b) {
            ratios.clear();
            for (auto k : idx)
                if (p.medianPsd[k] > 0.0) ratios.push_back(p.lambda[b * bins + k] / p.medianPsd[k]);
            const double drift = ratios.empty() ? 1.0 : quantile(ratios, 0.5);
            for (std::size_t k = 0; k < bins; ++k)
                if (!p.confirmed[k])
                    p.lambda[b * bins + k] = static_cast<float>(std::min<double>(p.lambda[b * bins + k], prior[k] * drift));
        }
        std::vector<double> col;
        for (std::size_t k = 0; k < bins; ++k) {
            col.clear();
            for (auto bb : live) col.push_back(p.lambda[bb * bins + k]);
            p.medianPsd[k] = quantile(col, 0.5);
        }
    }

    // v1.3.1 (QA harness): colour limit. A hiss floor's level changes by at most 3 dB per octave (pink noise); where
    // music covers a band all the time (a held voice), minimum statistics there measure the music, not the noise, and
    // a held sung note lost up to 4.5 dB. Each octave's floor (10th percentile of its confirmed bins) bounds every
    // other bin's floor at that level plus 3 dB per octave of distance (x2 headroom for the noise's own spread).
    if (nConfirmed >= 8) {
        const double binHz = sr / static_cast<double>(cfg.fftSize);
        std::vector<std::pair<double, double>> anchors; // (centre Hz, floor)
        std::vector<double> col;
        for (double lo = 200.0; lo < sr / 2.0; lo *= 2.0) {
            col.clear();
            for (std::size_t k = 0; k < bins; ++k) {
                const double hz = static_cast<double>(k) * binHz;
                if (hz >= lo && hz < 2.0 * lo && p.confirmed[k] && p.medianPsd[k] > 0.0) col.push_back(p.medianPsd[k]);
            }
            if (col.size() >= 4) anchors.push_back({lo * std::sqrt(2.0), quantile(col, 0.1)});
        }
        if (!anchors.empty()) {
            std::vector<double> lim(bins, 0.0);
            for (std::size_t k = 0; k < bins; ++k) {
                const double hz = std::max(static_cast<double>(k), 1.0) * binHz;
                double best = std::numeric_limits<double>::infinity();
                for (const auto& [fc, v] : anchors) best = std::min(best, cfg.floorSpread * v * std::pow(10.0, cfg.colourDbPerOctave * std::fabs(std::log2(hz / fc)) / 10.0));
                lim[k] = best;
            }
            std::vector<double> ratios;
            for (std::size_t b = 0; b < B; ++b) {
                ratios.clear();
                for (std::size_t k = 0; k < bins; ++k)
                    if (p.confirmed[k] && p.medianPsd[k] > 0.0) ratios.push_back(p.lambda[b * bins + k] / p.medianPsd[k]);
                const double drift = ratios.empty() ? 1.0 : quantile(ratios, 0.5);
                for (std::size_t k = 0; k < bins; ++k) p.lambda[b * bins + k] = static_cast<float>(std::min<double>(p.lambda[b * bins + k], lim[k] * drift));
            }
            for (std::size_t k = 0; k < bins; ++k) {
                col.clear();
                for (auto bb : live) col.push_back(p.lambda[bb * bins + k]);
                p.medianPsd[k] = quantile(col, 0.5);
            }
        }
    }

    double full = p.medianPsd.front() + p.medianPsd.back();
    for (std::size_t k = 1; k + 1 < bins; ++k) full += 2.0 * p.medianPsd[k];
    const double var = full / (static_cast<double>(cfg.fftSize) * windowEnergy(cfg.fftSize));
    p.noiseRmsDbfs = var > 0.0 ? 10.0 * std::log10(var) : -300.0;
    return p;
}

bool floorIsStationary(const NoiseProfile& p, const NoiseConfig& cfg) { return p.hiddenFloor || p.exposedFraction >= cfg.stationaryFraction; }

namespace {
// Repair list: the other channel's quietest level (10th percentile per group over the noise ratio) against a hidden floor
// found in one channel only, median over that floor's confirmed bins, in dB. Far below 0: the other channel really is
// quieter there (hiss in one channel). Near or above 0: it has as much going on in its quietest moments but no plateau
// was confirmed, so whether it carries the same hiss is not known.
double otherChannelVsFloorDb(const std::vector<double>& other, const NoiseConfig& cfg, const NoiseProfile& ref) {
    const auto P = pooledPower(other, cfg, nullptr);
    if (P.empty() || P[0].size() < 16) return 0.0;
    const auto& cal = calibratedTail(cfg);
    std::vector<double> col, rel;
    for (std::size_t g = 0; g < P.size(); ++g) {
        const std::size_t k = g * kPool;
        if (k >= ref.confirmed.size() || !ref.confirmed[k] || !(ref.medianPsd[k] > 0.0)) continue;
        const double own = quantileOf(P[g], 0, P[g].size(), 0.10, col) / cal.groupQ10;
        rel.push_back(10.0 * std::log10(std::max(own, 1e-300) / ref.medianPsd[k]));
    }
    return rel.empty() ? 0.0 : quantile(rel, 0.5);
}
} // namespace

MidSidePlan planMidSide(const std::vector<double>& l, const std::vector<double>& r, const NoiseProfile& pl, const NoiseProfile& pr,
                        double sr, const NoiseConfig& cfg) {
    MidSidePlan ms;
    if (!pl.hiddenFloor || !pr.hiddenFloor || l.size() != r.size()) return ms;
    if (std::fabs(pl.noiseRmsDbfs - pr.noiseRmsDbfs) > cfg.midSideMatchDb) return ms;
    ms.mid.resize(l.size());
    ms.side.resize(l.size());
    for (std::size_t i = 0; i < l.size(); ++i) {
        ms.mid[i] = 0.5 * (l[i] + r[i]);
        ms.side[i] = 0.5 * (l[i] - r[i]);
    }
    ms.midProfile = estimateNoise(ms.mid, sr, cfg);
    ms.sideProfile = estimateNoise(ms.side, sr, cfg);
    ms.use = floorIsStationary(ms.midProfile, cfg) && floorIsStationary(ms.sideProfile, cfg) &&
             std::fabs(ms.midProfile.noiseRmsDbfs - ms.sideProfile.noiseRmsDbfs) <= cfg.midSideMatchDb;
    return ms;
}

std::vector<std::vector<double>> denoiseChannel(const std::vector<double>& x, const NoiseProfile& prof, const NoiseConfig& cfg,
                                                double strength, const std::vector<const std::vector<double>*>& shadows,
                                                DenoiseStats* stats) {
    const std::size_t bins = cfg.fftSize / 2 + 1;
    const double w = std::clamp(strength, 0.0, 1.0);
    const double gMin = std::pow(10.0, -cfg.reductionDb / 20.0);
    const double xiMin = std::pow(10.0, cfg.xiMinDb / 10.0);
    std::vector<double> prevA2(bins, 0.0); // G^2 * gamma of the previous frame (decision-directed term)
    std::vector<float> gains;
    const bool keep = !shadows.empty();
    if (keep) gains.reserve(prof.frames * bins);
    double sumDb = 0.0;
    std::size_t cells = 0, cut = 0;
    auto out0 = stft::transform(x, cfg.fftSize, cfg.hop, [&](std::size_t f, std::vector<std::complex<double>>& X) {
        for (std::size_t k = 0; k < bins; ++k) {
            const double lam = prof.lambdaAt(f, k);
            double g = 1.0;
            if (lam > 0.0) {
                const double gamma = std::norm(X[k]) / lam;
                double G;
                if (prof.hiddenFloor) {
                    // two-step (Plapous et al. 2006): decision-directed first gain, then the Wiener gain of the
                    // a-priori SNR re-estimated from this frame cleaned by it
                    const double xi = std::max(xiMin, cfg.hiddenAlpha * prevA2[k] + (1.0 - cfg.hiddenAlpha) * std::max(gamma - 1.0, 0.0));
                    const double g1 = lsaGain(xi, std::max(gamma, 1e-12));
                    prevA2[k] = g1 * g1 * gamma;
                    const double xi2 = g1 * g1 * gamma;
                    G = std::max(xi2 / (1.0 + xi2), gMin);
                } else {
                    const double xi = std::max(xiMin, cfg.ddAlpha * prevA2[k] + (1.0 - cfg.ddAlpha) * std::max(gamma - 1.0, 0.0));
                    G = std::max(lsaGain(xi, std::max(gamma, 1e-12)), gMin);
                    prevA2[k] = G * G * gamma;
                }
                g = 1.0 - w * (1.0 - G);
            } else {
                prevA2[k] = 0.0;
            }
            X[k] *= g;
            if (keep) gains.push_back(static_cast<float>(g));
            sumDb += 20.0 * std::log10(g);
            ++cells;
            cut += g < 0.891 ? 1 : 0;
        }
    });
    std::vector<std::vector<double>> res;
    res.push_back(std::move(out0));
    for (const auto* s : shadows) {
        res.push_back(stft::transform(*s, cfg.fftSize, cfg.hop, [&](std::size_t f, std::vector<std::complex<double>>& X) {
            for (std::size_t k = 0; k < bins; ++k) X[k] *= static_cast<double>(gains[f * bins + k]);
        }));
    }
    if (stats) {
        stats->meanGainDb = cells ? sumDb / static_cast<double>(cells) : 0.0;
        stats->cellsCutFraction = cells ? static_cast<double>(cut) / static_cast<double>(cells) : 0.0;
    }
    return res;
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "How much of the estimated noise reduction is applied"},
        {"reduction_db", "Maximum reduction", Unit::Decibels, 3.0, 30.0, 12.0, "Deepest cut on any time-frequency cell"},
        {"min_window_ms", "Noise tracking window", Unit::Milliseconds, 500.0, 5000.0, 1500.0,
         "Centred window in which the noise floor is searched (minimum statistics)"},
        {"force", "Process even if the floor is not stationary", Unit::Count, 0.0, 1.0, 0.0,
         "0 = only a confirmed stationary floor is offered for repair (default); 1 = always offer it"},
    };
}
} // namespace

DenoiseEngine::DenoiseEngine() : params_(makeSpecs()) {}

EngineCapabilities DenoiseEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.denoise";
    c.name = "CounterWave Noise Floor";
    c.version = "0.1.0";
    c.algorithm = "Minimum-statistics noise tracking (Martin 2001) with measured bias and music guards, stationarity "
                  "test, MMSE log-spectral amplitude gain (Ephraim & Malah 1985) with decision-directed a-priori SNR";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DenoiseEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> DenoiseEngine::setParameter(const std::string& id, double v) {
    if (id == "force" && v != std::floor(v)) return std::unexpected("parameter 'force' must be 0 or 1");
    return params_.set(id, v);
}
std::expected<double, std::string> DenoiseEngine::parameter(const std::string& id) const { return params_.get(id); }
void DenoiseEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string DenoiseEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> DenoiseEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

NoiseConfig DenoiseEngine::config() const {
    auto c = configForRate(sampleRate_);
    c.reductionDb = params_.at("reduction_db");
    c.minWindowSec = params_.at("min_window_ms") / 1000.0;
    return c;
}

DetectionResult DenoiseEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.denoise";
    const auto cfg = config();
    const bool force = params_.at("force") >= 0.5;
    double musicE = 0.0, noiseVar = 0.0;
    std::size_t total = 0;
    std::vector<NoiseProfile> profiles(static_cast<std::size_t>(in.channels()));
    par::forEach(profiles.size(), [&](std::size_t c) { profiles[c] = estimateNoise(in.channel(static_cast<int>(c)), in.sampleRate(), cfg); });
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        for (double v : x) musicE += v * v;
        total += x.size();
        const auto& p = profiles[static_cast<std::size_t>(c)];
        const std::string ch = std::to_string(c);
        r.diagnostics["noise_rms_dbfs_ch" + ch] = p.noiseRmsDbfs;
        r.diagnostics["stationary_fraction_ch" + ch] = p.stationaryFraction;
        r.diagnostics["exposed_fraction_ch" + ch] = p.exposedFraction;
        if (cfg.hiddenFloorSearch) r.diagnostics["hidden_floor_ch" + ch] = p.hiddenFloor ? 1.0 : 0.0;
        if (p.hiddenFloor) r.diagnostics["hidden_floor_from_hz_ch" + ch] = p.hiddenFromHz;
        r.diagnostics["bias_factor"] = p.bias;
        noiseVar += std::pow(10.0, p.noiseRmsDbfs / 10.0);
        if (x.empty() || p.noiseRmsDbfs < -110.0) continue;
        DetectedEvent ev;
        ev.channel = c;
        ev.start = 0;
        ev.length = x.size();
        ev.kind = (force || floorIsStationary(p, cfg)) ? "noise-floor" : "noise-floor-unconfirmed";
        ev.confidence = p.stationaryFraction;
        ev.peakScore = p.noiseRmsDbfs;
        r.events.push_back(ev);
    }
    const double musicRms = total ? 10.0 * std::log10(std::max(musicE / static_cast<double>(total), 1e-30)) : -300.0;
    const double noiseRms = in.channels() ? 10.0 * std::log10(std::max(noiseVar / in.channels(), 1e-30)) : -300.0;
    r.diagnostics["music_rms_dbfs"] = musicRms;
    r.diagnostics["noise_rms_dbfs"] = noiseRms;
    r.diagnostics["noise_below_music_db"] = musicRms - noiseRms;
    if (cfg.hiddenFloorSearch)
        r.diagnostics["mid_side"] = in.channels() == 2 && planMidSide(in.channel(0), in.channel(1), profiles[0], profiles[1], in.sampleRate(), cfg).use ? 1.0 : 0.0;
    // Repair list: a hidden floor confirmed in one channel of a stereo file only. Cleaned alone when the other channel really
    // is quieter there (hiss in one channel); when the other channel is as busy in its quietest moments, both may
    // carry the hiss and cleaning one side would leave the noise lopsided: not offered.
    if (in.channels() == 2 && !force && profiles[0].hiddenFloor != profiles[1].hiddenFloor) {
        const int a = profiles[0].hiddenFloor ? 0 : 1, b = 1 - a;
        if (!floorIsStationary(profiles[static_cast<std::size_t>(b)], cfg)) {
            const double rel = otherChannelVsFloorDb(in.channel(b), cfg, profiles[static_cast<std::size_t>(a)]);
            r.diagnostics["hidden_floor_other_channel_db"] = rel;
            if (rel > -cfg.oneSidedDb)
                for (auto& ev : r.events)
                    if (ev.channel == a && ev.kind == "noise-floor") ev.kind = "noise-floor-unconfirmed";
        }
    }
    return r;
}

std::expected<ProcessReport, std::string> DenoiseEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                 AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    std::vector<unsigned char> approvedCh(static_cast<std::size_t>(in.channels()), 0);
    for (const auto& e : approved.events)
        if (e.kind == "noise-floor" && e.channel >= 0 && e.channel < in.channels()) approvedCh[static_cast<std::size_t>(e.channel)] = 1;
    // Repair list: independent hiss of equal level in both channels under a mix is cleaned in mid and side (see Denoise.h)
    if (in.channels() == 2 && approvedCh[0] && approvedCh[1]) {
        const auto pl = estimateNoise(in.channel(0), in.sampleRate(), cfg), pr = estimateNoise(in.channel(1), in.sampleRate(), cfg);
        const auto ms = planMidSide(in.channel(0), in.channel(1), pl, pr, in.sampleRate(), cfg);
        if (ms.use) {
            DenoiseStats sm, ss;
            const auto ym = denoiseChannel(ms.mid, ms.midProfile, cfg, w, {}, &sm);
            const auto ys = denoiseChannel(ms.side, ms.sideProfile, cfg, w, {}, &ss);
            auto& ol = out.channel(0);
            auto& orr = out.channel(1);
            const auto& xl = in.channel(0);
            const auto& xr = in.channel(1);
            for (std::size_t i = 0; i < xl.size(); ++i) {
                ol[i] = ym[0][i] + ys[0][i];
                orr[i] = ym[0][i] - ys[0][i];
                rep.samplesModified += (ol[i] != xl[i] ? 1 : 0) + (orr[i] != xr[i] ? 1 : 0);
            }
            rep.eventsRepaired += 2;
            char buf[200];
            std::snprintf(buf, sizeof buf, "mid/side: noise floor %.1f / %.1f dBFS, mean gain %.2f / %.2f dB, %.1f%% / %.1f%% of cells cut by > 1 dB",
                          ms.midProfile.noiseRmsDbfs, ms.sideProfile.noiseRmsDbfs, sm.meanGainDb, ss.meanGainDb, 100.0 * sm.cellsCutFraction,
                          100.0 * ss.cellsCutFraction);
            rep.notes.emplace_back(buf);
            for (const auto& e : approved.events) rep.eventsSkipped += e.kind == "noise-floor" ? 0 : 1;
            return rep;
        }
    }
    for (int c = 0; c < in.channels(); ++c) {
        if (!approvedCh[static_cast<std::size_t>(c)]) continue;
        const auto& x = in.channel(c);
        const auto p = estimateNoise(x, in.sampleRate(), cfg);
        DenoiseStats st;
        auto y = denoiseChannel(x, p, cfg, w, {}, &st);
        auto& o = out.channel(c);
        for (std::size_t i = 0; i < x.size(); ++i) {
            o[i] = y[0][i];
            rep.samplesModified += o[i] != x[i] ? 1 : 0;
        }
        ++rep.eventsRepaired;
        char buf[160];
        std::snprintf(buf, sizeof buf, "channel %d: noise floor %.1f dBFS, mean gain %.2f dB, %.1f%% of cells cut by > 1 dB", c,
                      p.noiseRmsDbfs, st.meanGainDb, 100.0 * st.cellsCutFraction);
        rep.notes.emplace_back(buf);
    }
    for (const auto& e : approved.events) rep.eventsSkipped += e.kind == "noise-floor" ? 0 : 1;
    return rep;
}

} // namespace cw::denoise
