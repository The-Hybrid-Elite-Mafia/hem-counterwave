#include "engines/denoise/Denoise.h"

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
    std::vector<double> nz(len);
    std::uint64_t s = 0x48454D4E4F495345ull; // fixed seed
    for (std::size_t i = 0; i < len; i += 2) {
        const double u1 = (static_cast<double>(splitmix(s) >> 11) + 0.5) * (1.0 / 9007199254740992.0);
        const double u2 = (static_cast<double>(splitmix(s) >> 11) + 0.5) * (1.0 / 9007199254740992.0);
        const double r = std::sqrt(-2.0 * std::log(u1));
        nz[i] = sigma * r * std::cos(2.0 * std::numbers::pi * u2);
        if (i + 1 < len) nz[i + 1] = sigma * r * std::sin(2.0 * std::numbers::pi * u2);
    }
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

bool floorIsStationary(const NoiseProfile& p, const NoiseConfig& cfg) { return p.exposedFraction >= cfg.stationaryFraction; }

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
                const double xi = std::max(xiMin, cfg.ddAlpha * prevA2[k] + (1.0 - cfg.ddAlpha) * std::max(gamma - 1.0, 0.0));
                const double G = std::max(lsaGain(xi, std::max(gamma, 1e-12)), gMin);
                prevA2[k] = G * G * gamma;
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
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        for (double v : x) musicE += v * v;
        total += x.size();
        const auto p = estimateNoise(x, in.sampleRate(), cfg);
        const std::string ch = std::to_string(c);
        r.diagnostics["noise_rms_dbfs_ch" + ch] = p.noiseRmsDbfs;
        r.diagnostics["stationary_fraction_ch" + ch] = p.stationaryFraction;
        r.diagnostics["exposed_fraction_ch" + ch] = p.exposedFraction;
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
    for (int c = 0; c < in.channels(); ++c) {
        bool approvedHere = false;
        for (const auto& e : approved.events) approvedHere |= (e.channel == c && e.kind == "noise-floor");
        if (!approvedHere) continue;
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
