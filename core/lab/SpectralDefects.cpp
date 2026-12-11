#include "core/lab/SpectralDefects.h"

#include "core/lab/DegradationLab.h"
#include "core/numerics/Stft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace cw::lab {

namespace {
constexpr double kTwoPi = 2.0 * std::numbers::pi;

std::size_t nextPow2(std::size_t n) {
    std::size_t p = 4;
    while (p < n) p <<= 1;
    return p;
}

// Zero-phase brick band-pass via one big FFT (test signal generation only).
std::vector<double> bandPass(const std::vector<double>& x, double fs, double lo, double hi) {
    const std::size_t N = nextPow2(x.size());
    stft::FftPlan plan(N);
    std::vector<std::complex<double>> X(N, {0.0, 0.0});
    for (std::size_t i = 0; i < x.size(); ++i) X[i] = {x[i], 0.0};
    plan.forward(X);
    for (std::size_t k = 0; k < N; ++k) {
        const std::size_t kk = k <= N / 2 ? k : N - k;
        const double f = static_cast<double>(kk) * fs / static_cast<double>(N);
        if (f < lo || f >= hi) X[k] = {0.0, 0.0};
    }
    plan.inverse(X);
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) y[i] = X[i].real();
    return y;
}

void scaleTo(AudioBuffer& a, double targetRms) {
    const double r = rmsOf(a);
    if (r > 0.0)
        for (int c = 0; c < a.channels(); ++c)
            for (double& v : a.channel(c)) v *= targetRms / r;
}
} // namespace

double rmsOf(const AudioBuffer& a) {
    double s = 0.0;
    std::size_t n = 0;
    for (int c = 0; c < a.channels(); ++c)
        for (double v : a.channel(c)) { s += v * v; ++n; }
    return n ? std::sqrt(s / static_cast<double>(n)) : 0.0;
}

void addInto(AudioBuffer& dst, const AudioBuffer& src, double gain) {
    for (int c = 0; c < dst.channels(); ++c)
        for (std::size_t i = 0; i < dst.frames(); ++i) dst.channel(c)[i] += gain * src.channel(c)[i];
}

AudioBuffer makeHaze(const AudioBuffer& like, double levelDb, std::uint64_t seed) {
    AudioBuffer h(like.channels(), like.frames(), like.sampleRate());
    Rng rng(seed);
    const double fs = like.sampleRate();
    for (int c = 0; c < h.channels(); ++c) {
        std::vector<double> w(h.frames());
        for (auto& v : w) v = rng.gaussian();
        auto b = bandPass(w, fs, 3000.0, std::min(16000.0, 0.45 * fs));
        const double f1 = rng.uniform(0.3, 1.0), p1 = rng.uniform(0.0, kTwoPi);
        for (std::size_t i = 0; i < b.size(); ++i) b[i] *= 0.75 + 0.25 * std::sin(kTwoPi * f1 * static_cast<double>(i) / fs + p1);
        h.channel(c) = std::move(b);
    }
    scaleTo(h, rmsOf(like) * std::pow(10.0, levelDb / 20.0));
    return h;
}

AudioBuffer makeShimmer(const AudioBuffer& like, double levelDb, std::uint64_t seed) {
    AudioBuffer s(like.channels(), like.frames(), like.sampleRate());
    Rng rng(seed);
    const double fs = like.sampleRate();
    const std::size_t grains = static_cast<std::size_t>(40.0 * like.durationSeconds());
    for (std::size_t g = 0; g < grains; ++g) {
        const double f = rng.uniform(5000.0, std::min(14000.0, 0.45 * fs));
        const std::size_t len = static_cast<std::size_t>(rng.uniform(0.02, 0.06) * fs);
        if (like.frames() <= len + 1) break;
        const std::size_t st = static_cast<std::size_t>(rng.uniform(0.0, static_cast<double>(like.frames() - len - 1)));
        const double ph = rng.uniform(0.0, kTwoPi), pan = rng.uniform(0.3, 0.7);
        for (std::size_t i = 0; i < len; ++i) {
            const double env = std::sin(std::numbers::pi * static_cast<double>(i) / static_cast<double>(len));
            const double v = env * std::sin(kTwoPi * f * static_cast<double>(i) / fs + ph);
            for (int c = 0; c < s.channels(); ++c) s.channel(c)[st + i] += v * (c == 0 ? pan : 1.0 - pan) * 2.0;
        }
    }
    scaleTo(s, rmsOf(like) * std::pow(10.0, levelDb / 20.0));
    return s;
}

AudioBuffer makeSibilance(const AudioBuffer& like, double levelDb, std::uint64_t seed, std::vector<std::pair<std::size_t, std::size_t>>* regions) {
    AudioBuffer s(like.channels(), like.frames(), like.sampleRate());
    Rng rng(seed);
    const double fs = like.sampleRate();
    std::vector<double> w(like.frames());
    for (auto& v : w) v = rng.gaussian();
    const auto b = bandPass(w, fs, 5000.0, std::min(10000.0, 0.45 * fs));
    const std::size_t len = static_cast<std::size_t>(0.12 * fs), period = static_cast<std::size_t>(0.9 * fs);
    if (regions) regions->clear();
    std::size_t burstSamples = 0;
    for (std::size_t st = static_cast<std::size_t>(0.4 * fs); st + len < like.frames(); st += period) {
        for (std::size_t i = 0; i < len; ++i) {
            const double env = std::pow(std::sin(std::numbers::pi * static_cast<double>(i) / static_cast<double>(len)), 0.5);
            for (int c = 0; c < s.channels(); ++c) s.channel(c)[st + i] = env * b[st + i];
        }
        if (regions) regions->push_back({st, len});
        burstSamples += len;
    }
    // Level is set so the bursts themselves (not the whole file) sit at levelDb re the clean RMS.
    const double r = rmsOf(s) * std::sqrt(static_cast<double>(like.frames()) / std::max<double>(1.0, static_cast<double>(burstSamples)));
    if (r > 0.0) {
        const double g = rmsOf(like) * std::pow(10.0, levelDb / 20.0) / r;
        for (int c = 0; c < s.channels(); ++c)
            for (double& v : s.channel(c)) v *= g;
    }
    return s;
}

AudioBuffer makeWhistle(const AudioBuffer& like, double freqHz, double levelDb, double startSec, double durSec) {
    AudioBuffer s(like.channels(), like.frames(), like.sampleRate());
    const double fs = like.sampleRate();
    const std::size_t a = static_cast<std::size_t>(startSec * fs);
    const std::size_t b = std::min(like.frames(), static_cast<std::size_t>((startSec + durSec) * fs));
    const double amp = rmsOf(like) * std::pow(10.0, levelDb / 20.0) * std::sqrt(2.0);
    double ph = 0.0;
    const std::size_t fade = static_cast<std::size_t>(0.02 * fs);
    for (std::size_t i = a; i < b; ++i) {
        const double t = static_cast<double>(i - a) / fs;
        ph += kTwoPi * freqHz * (1.0 + 0.002 * std::sin(kTwoPi * 0.5 * t)) / fs;
        double env = 1.0;
        if (i - a < fade) env = static_cast<double>(i - a) / static_cast<double>(fade);
        if (b - i < fade) env = std::min(env, static_cast<double>(b - i) / static_cast<double>(fade));
        for (int c = 0; c < s.channels(); ++c) s.channel(c)[i] = amp * env * std::sin(ph);
    }
    return s;
}

double bandEnergy(const AudioBuffer& x, double loHz, double hiHz) {
    double e = 0.0;
    for (int c = 0; c < x.channels(); ++c) {
        const auto b = bandPass(x.channel(c), x.sampleRate(), loHz, hiHz);
        for (double v : b) e += v * v;
    }
    return e;
}

} // namespace cw::lab
