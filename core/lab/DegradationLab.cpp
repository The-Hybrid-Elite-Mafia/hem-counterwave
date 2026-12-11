#include "core/lab/DegradationLab.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cw::lab {

std::uint64_t Rng::next() {
    std::uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
double Rng::uniform() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }
double Rng::gaussian() {
    double u1 = uniform();
    if (u1 < 1e-300) u1 = 1e-300;
    const double u2 = uniform();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * std::numbers::pi * u2);
}

const char* toString(Material m) noexcept {
    switch (m) {
    case Material::HarmonicVoice: return "harmonic-voice";
    case Material::PluckedString: return "plucked-string";
    case Material::HiHats: return "hi-hats";
    case Material::Mix: return "mix";
    }
    return "?";
}

namespace {
constexpr double kTwoPi = 2.0 * std::numbers::pi;

void normalisePeak(std::vector<double>& x, double peak) {
    double m = 0.0;
    for (double v : x) m = std::max(m, std::fabs(v));
    if (m > 0.0)
        for (double& v : x) v *= peak / m;
}

std::vector<double> harmonicVoice(double fs, std::size_t n, Rng& rng) {
    std::vector<double> y(n, 0.0);
    const double notes[] = {196.0, 220.0, 246.94, 261.63, 293.66, 329.63};
    const std::size_t noteLen = static_cast<std::size_t>(fs * 0.6);
    double phase[24] = {};
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t idx = (i / noteLen) % 6;
        const double f0 = notes[(idx * 7 + static_cast<std::size_t>(rng.s & 3)) % 6];
        const double t = static_cast<double>(i) / fs;
        const double vib = 1.0 + 0.006 * std::sin(kTwoPi * 5.2 * t);
        const double env = 0.6 + 0.4 * std::sin(kTwoPi * 0.7 * t);
        double s = 0.0;
        for (int h = 1; h <= 24; ++h) {
            const double fh = f0 * h * vib;
            if (fh > 0.45 * fs) break;
            phase[h - 1] += kTwoPi * fh / fs;
            if (phase[h - 1] > kTwoPi) phase[h - 1] -= kTwoPi;
            // Formant-like spectral envelope (peaks near 700 Hz and 1.2 kHz).
            const double fmt = 1.0 / (1.0 + std::pow((fh - 700.0) / 300.0, 2)) + 0.6 / (1.0 + std::pow((fh - 1200.0) / 400.0, 2));
            s += (0.15 / h + fmt) * std::sin(phase[h - 1]);
        }
        y[i] = env * s + 0.002 * rng.gaussian(); // small breath/noise floor
    }
    return y;
}

std::vector<double> plucks(double fs, std::size_t n, Rng& rng) {
    std::vector<double> y(n, 0.0);
    const double freqs[] = {110.0, 146.83, 196.0, 246.94, 329.63, 392.0};
    const std::size_t hop = static_cast<std::size_t>(fs * 0.25);
    for (std::size_t start = 0; start < n; start += hop) {
        const double f = freqs[rng.next() % 6];
        const std::size_t D = static_cast<std::size_t>(fs / f);
        std::vector<double> line(D);
        for (auto& v : line) v = rng.uniform(-1.0, 1.0);
        const double amp = rng.uniform(0.4, 1.0);
        std::size_t k = 0;
        for (std::size_t i = start; i < n && i < start + static_cast<std::size_t>(fs * 1.5); ++i) {
            const double out = line[k];
            const double nxt = line[(k + 1) % D];
            line[k] = 0.996 * 0.5 * (out + nxt);
            k = (k + 1) % D;
            y[i] += amp * out;
        }
    }
    return y;
}

std::vector<double> hihats(double fs, std::size_t n, Rng& rng) {
    std::vector<double> y(n, 0.0);
    const std::size_t step = static_cast<std::size_t>(fs * 60.0 / 140.0 / 4.0); // 16ths at 140 BPM
    double hp1 = 0.0, prev = 0.0;
    for (std::size_t start = 0; start < n; start += step) {
        // Occasional trap-style 1/32 roll.
        const int hits = (rng.next() % 5 == 0) ? 2 : 1;
        for (int h = 0; h < hits; ++h) {
            const std::size_t s0 = start + static_cast<std::size_t>(h) * step / 2;
            const double amp = rng.uniform(0.3, 1.0);
            const double decay = rng.uniform(0.02, 0.08) * fs;
            for (std::size_t i = s0; i < n && i < s0 + static_cast<std::size_t>(6 * decay); ++i) {
                const double nz = rng.gaussian();
                // first-order high-pass (~ 6 kHz region emphasis)
                hp1 = 0.85 * (hp1 + nz - prev);
                prev = nz;
                y[i] += amp * std::exp(-static_cast<double>(i - s0) / decay) * hp1;
            }
        }
    }
    return y;
}
} // namespace

std::vector<double> makeClean(Material m, double fs, double seconds, std::uint64_t seed) {
    const std::size_t n = static_cast<std::size_t>(fs * seconds);
    Rng rng(seed);
    std::vector<double> y;
    switch (m) {
    case Material::HarmonicVoice: y = harmonicVoice(fs, n, rng); break;
    case Material::PluckedString: y = plucks(fs, n, rng); break;
    case Material::HiHats: y = hihats(fs, n, rng); break;
    case Material::Mix: {
        auto a = harmonicVoice(fs, n, rng);
        auto b = plucks(fs, n, rng);
        auto c = hihats(fs, n, rng);
        normalisePeak(a, 1.0); normalisePeak(b, 1.0); normalisePeak(c, 1.0);
        y.resize(n);
        for (std::size_t i = 0; i < n; ++i) y[i] = 0.5 * a[i] + 0.4 * b[i] + 0.25 * c[i];
        break;
    }
    }
    normalisePeak(y, 0.5);
    return y;
}

AudioBuffer makeCleanStereo(Material m, double fs, double seconds, std::uint64_t seed) {
    auto l = makeClean(m, fs, seconds, seed);
    auto r = makeClean(m, fs, seconds, seed ^ 0x5A5A5A5Aull);
    AudioBuffer b(2, l.size(), fs);
    // Partially correlated stereo: 70% shared content.
    for (std::size_t i = 0; i < l.size(); ++i) {
        b.channel(0)[i] = 0.7 * l[i] + 0.3 * r[i];
        b.channel(1)[i] = 0.3 * l[i] + 0.7 * r[i];
    }
    return b;
}

std::vector<InjectedDefect> injectClicks(AudioBuffer& audio, const ClickSpec& spec, std::uint64_t seed) {
    Rng rng(seed);
    std::vector<InjectedDefect> out;
    const double fs = audio.sampleRate();
    const std::size_t N = audio.frames();
    for (int c = 0; c < audio.channels(); ++c) {
        const std::size_t count = static_cast<std::size_t>(spec.clicksPerSecond * static_cast<double>(N) / fs);
        std::vector<std::size_t> starts;
        for (std::size_t k = 0; k < count; ++k) starts.push_back(256 + rng.next() % (N - 512 - spec.maxLength));
        std::sort(starts.begin(), starts.end());
        std::size_t lastEnd = 0;
        for (std::size_t s : starts) {
            if (s < lastEnd + 400) continue; // keep defects separable for unambiguous scoring
            const std::size_t len = spec.minLength + rng.next() % (spec.maxLength - spec.minLength + 1);
            const double amp = rng.uniform(spec.minAmplitude, spec.maxAmplitude) * (rng.uniform() < 0.5 ? -1.0 : 1.0);
            const int shapeId = static_cast<int>(rng.next() % 3);
            auto& x = audio.channel(c);
            for (std::size_t i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / static_cast<double>(std::max<std::size_t>(1, len));
                double v = 0.0;
                if (shapeId == 0) v = amp * (i == 0 ? 1.0 : std::exp(-6.0 * t) * rng.uniform(-1.0, 1.0)); // spike + debris
                else if (shapeId == 1) v = amp * std::exp(-4.0 * t) * std::cos(kTwoPi * 0.23 * static_cast<double>(i)); // ringing pop
                else v = amp * std::sin(std::numbers::pi * (static_cast<double>(i) + 0.5) / static_cast<double>(len)); // half-sine thump
                x[s + i] += v;
            }
            out.push_back({c, s, len, shapeId == 0 ? "spike" : shapeId == 1 ? "ringing" : "half-sine"});
            lastEnd = s + len;
        }
    }
    return out;
}

} // namespace cw::lab

namespace cw::lab {

BenchmarkSummary scoreRestoration(const std::string& material, const AudioBuffer& clean, const AudioBuffer& corrupted,
                                  const AudioBuffer& restored, const std::vector<InjectedDefect>& truth,
                                  const std::vector<std::pair<int, std::pair<std::size_t, std::size_t>>>& det) {
    BenchmarkSummary s;
    s.material = material;
    s.injected = truth.size();
    double eb = 0.0, ea = 0.0;
    std::vector<double> reductions;
    std::vector<std::vector<char>> inDefect(static_cast<std::size_t>(clean.channels()), std::vector<char>(clean.frames(), 0));
    for (const auto& t : truth) {
        DefectOutcome o;
        o.defect = t;
        const auto& c = clean.channel(t.channel);
        const auto& d = corrupted.channel(t.channel);
        const auto& r = restored.channel(t.channel);
        for (std::size_t i = t.start; i < t.start + t.length; ++i) {
            o.peakAmplitude = std::max(o.peakAmplitude, std::fabs(d[i] - c[i]));
            inDefect[static_cast<std::size_t>(t.channel)][i] = 1;
        }
        const std::size_t a0 = t.start >= 32 ? t.start - 32 : 0;
        const std::size_t a1 = std::min(clean.frames(), t.start + t.length + 32);
        for (std::size_t i = a0; i < a1; ++i) {
            o.errorBefore += (d[i] - c[i]) * (d[i] - c[i]);
            o.errorAfter += (r[i] - c[i]) * (r[i] - c[i]);
        }
        std::size_t covered = 0;
        for (const auto& [ch, ev] : det) {
            if (ch != t.channel) continue;
            const std::size_t es = ev.first, ee = ev.first + ev.second;
            if (es < t.start + t.length && t.start < ee) {
                o.detected = true;
                for (std::size_t i = std::max(es, t.start); i < std::min(ee, t.start + t.length); ++i) ++covered;
            }
        }
        o.fullyCovered = covered >= t.length;
        if (o.detected) {
            ++s.detected;
            if (o.errorAfter > 0.0) reductions.push_back(10.0 * std::log10(o.errorBefore / o.errorAfter));
            else reductions.push_back(300.0);
        }
        if (o.fullyCovered) ++s.fullyCovered;
        if (o.errorAfter > o.errorBefore * 1.0001) ++s.worsened;
        if (o.errorAfter > o.errorBefore * 1.9953) ++s.materiallyWorsened; // +3 dB
        eb += o.errorBefore;
        ea += o.errorAfter;
        s.outcomes.push_back(o);
    }
    for (const auto& [ch, ev] : det) {
        bool match = false;
        for (const auto& t : truth)
            if (t.channel == ch && ev.first < t.start + t.length && t.start < ev.first + ev.second) match = true;
        if (!match) ++s.falseAlarmEvents;
    }
    s.totalErrorReductionDb = (ea > 0.0) ? 10.0 * std::log10(eb / ea) : 300.0;
    if (!reductions.empty()) {
        std::sort(reductions.begin(), reductions.end());
        s.medianDetectedReductionDb = reductions[reductions.size() / 2];
    }
    double outsideE = 0.0, cleanE = 0.0;
    for (int ch = 0; ch < clean.channels(); ++ch)
        for (std::size_t i = 0; i < clean.frames(); ++i) {
            cleanE += clean.channel(ch)[i] * clean.channel(ch)[i];
            if (!inDefect[static_cast<std::size_t>(ch)][i] && restored.channel(ch)[i] != corrupted.channel(ch)[i]) {
                ++s.samplesChangedOutsideDefects;
                const double d = restored.channel(ch)[i] - corrupted.channel(ch)[i];
                outsideE += d * d;
            }
        }
    if (outsideE > 0.0 && cleanE > 0.0) s.changeOutsideDefectsDb = 10.0 * std::log10(outsideE / cleanE);
    return s;
}

} // namespace cw::lab
