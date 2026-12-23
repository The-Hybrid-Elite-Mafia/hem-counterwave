#pragma once
// HEM QA harness: deterministic 32-bit float test signals, parameterised by sample rate. Engine-agnostic.
//
// Measurement signals: Dirac impulse, Farina exponential (log) sine sweep, steady sine, 19 kHz + 20 kHz twin tone.
// A clean multi-stem music bed (bass, keys, lead voice with normal vibrato, drums; stereo width from panning) that
// every repair engine must leave alone. Targeted artifacts that can be planted into any signal: hard clipping, mains
// hum + harmonics, comb filtering, exponential reverb tails, 7-11 kHz sibilance / fizz bursts, broadband noise,
// single-sample clicks and micro-pops, crackle, 15-35 Hz sub-thumps, polarity / balance faults, independent harmonic
// FM (warble), anticausal attack smear, plus fault inputs: NaN, Inf, +100 dBFS bursts and 1e-30 / subnormal tails.
// Same seed + same sample rate = same signal on every platform (see qa::Rng).
#include "tests/qa_harness/QaSignal.h"
#include "tests/qa_harness/SignalMetrics.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <string>
#include <vector>

namespace qa::gen {

inline std::size_t framesFor(double fs, double seconds) { return static_cast<std::size_t>(std::llround(fs * seconds)); }
inline void roundToFloat(Signal&) {} // samples are float already; kept for symmetry with double-based generators

// ------------------------------------------------------------------ measurement signals

inline Signal dirac(double fs, double seconds, int channels = 2, double atSeconds = 0.1, float amplitude = 0.5f) {
    Signal s(channels, framesFor(fs, seconds), fs);
    const auto at = std::min(s.frames() - 1, framesFor(fs, atSeconds));
    for (auto& c : s.ch) c[at] = amplitude;
    return s;
}

// fadeMs > 0: raised-cosine fade in / out (an abrupt start or stop is not band-limited and rings in a true-peak meter)
inline Signal sine(double fs, double seconds, double hz, double dbfs, int channels = 2, double phase = 0.0, double fadeMs = 0.0) {
    Signal s(channels, framesFor(fs, seconds), fs);
    const double a = std::pow(10.0, dbfs / 20.0);
    const std::size_t N = s.frames(), fade = std::min(N / 2, framesFor(fs, fadeMs / 1000.0));
    for (auto& c : s.ch)
        for (std::size_t i = 0; i < N; ++i) {
            double g = a;
            if (i < fade) g *= 0.5 - 0.5 * std::cos(kPi * static_cast<double>(i) / static_cast<double>(fade));
            if (N - 1 - i < fade) g *= 0.5 - 0.5 * std::cos(kPi * static_cast<double>(N - 1 - i) / static_cast<double>(fade));
            c[i] = static_cast<float>(g * std::sin(2.0 * kPi * hz * static_cast<double>(i) / fs + phase));
        }
    return s;
}

// Farina exponential sweep f1 -> f2 over `seconds`, 10 ms raised-cosine fades at both ends.
inline Signal farinaSweep(double fs, double seconds, double f1, double f2, double dbfs = -6.0, int channels = 2) {
    Signal s(channels, framesFor(fs, seconds), fs);
    const double T = seconds, L = T / std::log(f2 / f1), a = std::pow(10.0, dbfs / 20.0);
    const std::size_t fade = framesFor(fs, 0.01), N = s.frames();
    for (std::size_t i = 0; i < N; ++i) {
        const double t = static_cast<double>(i) / fs;
        double g = a;
        if (i < fade) g *= 0.5 - 0.5 * std::cos(kPi * static_cast<double>(i) / static_cast<double>(fade));
        if (N - 1 - i < fade) g *= 0.5 - 0.5 * std::cos(kPi * static_cast<double>(N - 1 - i) / static_cast<double>(fade));
        const float v = static_cast<float>(g * std::sin(2.0 * kPi * f1 * L * (std::exp(t / L) - 1.0)));
        for (auto& c : s.ch) c[i] = v;
    }
    return s;
}

// Two equal tones (each at dbfs). At 44.1 kHz both still fit under Nyquist.
inline Signal twinTone(double fs, double seconds, double f1 = 19000.0, double f2 = 20000.0, double dbfs = -12.0, int channels = 2) {
    Signal s(channels, framesFor(fs, seconds), fs);
    const double a = std::pow(10.0, dbfs / 20.0);
    for (auto& c : s.ch)
        for (std::size_t i = 0; i < c.size(); ++i) {
            const double t = static_cast<double>(i) / fs;
            c[i] = static_cast<float>(a * (std::sin(2.0 * kPi * f1 * t) + std::sin(2.0 * kPi * f2 * t)));
        }
    return s;
}

// ------------------------------------------------------------------ helpers

inline std::vector<double> convolve(const std::vector<double>& x, const std::vector<double>& h) {
    const std::size_t n = nextPow2(x.size() + h.size());
    std::vector<std::complex<double>> X(n), H(n);
    for (std::size_t i = 0; i < x.size(); ++i) X[i] = x[i];
    for (std::size_t i = 0; i < h.size(); ++i) H[i] = h[i];
    fft(X, false);
    fft(H, false);
    for (std::size_t i = 0; i < n; ++i) X[i] *= H[i];
    fft(X, true);
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < y.size(); ++i) y[i] = X[i].real();
    return y;
}

inline std::vector<double> toDouble(const std::vector<float>& v) { return {v.begin(), v.end()}; }
inline std::vector<float> toFloat(const std::vector<double>& v) {
    std::vector<float> o(v.size());
    for (std::size_t i = 0; i < v.size(); ++i) o[i] = static_cast<float>(v[i]);
    return o;
}

inline double rmsLinear(const Signal& x) {
    const double n = static_cast<double>(x.frames()) * x.channels();
    return n > 0 ? std::sqrt(energy(x) / n) : 0.0;
}

inline double peakLinear(const Signal& x) {
    double p = 0.0;
    for (const auto& c : x.ch)
        for (float v : c) p = std::max(p, std::fabs(static_cast<double>(v)));
    return p;
}

// Second-order Butterworth band-pass / high-pass (RBJ cookbook), one pass.
inline void biquadInPlace(std::vector<double>& v, double b0, double b1, double b2, double a1, double a2) {
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (double& x : v) {
        const double o = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = o; x = o;
    }
}
inline void highpass(std::vector<double>& v, double fs, double f0, double Q = 0.7071) {
    const double w = 2.0 * kPi * f0 / fs, al = std::sin(w) / (2.0 * Q), c = std::cos(w), a0 = 1.0 + al;
    biquadInPlace(v, (1.0 + c) / 2.0 / a0, -(1.0 + c) / a0, (1.0 + c) / 2.0 / a0, -2.0 * c / a0, (1.0 - al) / a0);
}
inline void lowpass(std::vector<double>& v, double fs, double f0, double Q = 0.7071) {
    const double w = 2.0 * kPi * f0 / fs, al = std::sin(w) / (2.0 * Q), c = std::cos(w), a0 = 1.0 + al;
    biquadInPlace(v, (1.0 - c) / 2.0 / a0, (1.0 - c) / a0, (1.0 - c) / 2.0 / a0, -2.0 * c / a0, (1.0 - al) / a0);
}
inline void bandpass(std::vector<double>& v, double fs, double lo, double hi) {
    highpass(v, fs, lo);
    highpass(v, fs, lo);
    lowpass(v, fs, hi);
    lowpass(v, fs, hi);
}

// ------------------------------------------------------------------ clean multi-stem music bed

struct MusicBed {
    Signal mix;
    std::vector<Signal> stems;          // bass, keys, lead, drums (stereo each); mix = their sum
    std::vector<std::string> stemNames;
    std::vector<std::size_t> hits;      // frames of every drum hit (kick and hats)
};

// 120 BPM by default. Bass: plucked harmonic notes on every beat. Keys: three-voice chords (harmonics 1..8), changing every two
// beats, voices panned apart. Lead: a sung-like harmonic voice (formant-shaped, normal 5.5 Hz +-15 cent vibrato,
// phrases with gaps). Drums: kick (120 -> 50 Hz sweep) on the beat, bright hats on eighths, panned right.
// Played, not pasted: by default every note and hit gets its own small timing (sd 4 ms), level (sd 1 dB) and tuning
// (sd 3 cents) variation, and the voice drifts slowly in pitch, the way a performance or an AI render does. With
// `exactLoop` every bar is a sample-exact copy (a DAW loop): such a song has its energy only on a comb of lines every
// 1/(loop length) Hz, which no single-file detector can tell from a steady tone sitting on one of those lines.
inline MusicBed musicBed(double fs, double seconds, std::uint64_t seed = 1, bool exactLoop = false, double bpm = 120.0) {
    MusicBed b;
    const std::size_t N = framesFor(fs, seconds);
    Rng rng(seed);
    Rng feel(seed ^ 0x5eedfee1u);
    const double feelOn = exactLoop ? 0.0 : 1.0;
    auto late = [&](double sdMs) { return feelOn * std::clamp(feel.gauss() * sdMs, -3.0 * sdMs, 3.0 * sdMs) / 1000.0; };
    auto lvl = [&](double sdDb) { return std::pow(10.0, feelOn * feel.gauss() * sdDb / 20.0); };
    auto cents = [&](double sd) { return std::pow(2.0, feelOn * feel.gauss() * sd / 1200.0); };
    const double beat = 60.0 / bpm;
    b.stemNames = {"Bass", "Keys", "Lead Vocal", "Drums"};
    for (int k = 0; k < 4; ++k) b.stems.emplace_back(2, N, fs);
    std::vector<double> L(N), R(N);
    auto put = [&](int stem, double gl, double gr) {
        for (std::size_t i = 0; i < N; ++i) {
            b.stems[static_cast<std::size_t>(stem)][0][i] = static_cast<float>(gl * L[i]);
            b.stems[static_cast<std::size_t>(stem)][1][i] = static_cast<float>(gr * R[i]);
        }
    };
    // bass
    {
        const double notes[] = {55.0, 55.0, 73.42, 82.41, 49.0, 55.0, 61.74, 73.42};
        std::fill(L.begin(), L.end(), 0.0);
        for (std::size_t n = 0; static_cast<double>(n) * beat < seconds; ++n) {
            const double f = notes[n % 8] * cents(3.0);
            const double g = lvl(1.0);
            const std::size_t t0 = framesFor(fs, std::max(0.0, static_cast<double>(n) * beat + late(4.0)));
            for (std::size_t i = 0; t0 + i < N && static_cast<double>(i) < beat * fs; ++i) {
                const double t = static_cast<double>(i) / fs;
                const double env = (1.0 - std::exp(-t / 0.004)) * std::exp(-t / 0.35);
                double v = 0.0;
                for (int h = 1; h <= 6; ++h) v += std::sin(2.0 * kPi * f * h * t) / h;
                L[t0 + i] += 0.16 * g * env * v;
            }
        }
        R = L;
        put(0, 1.0, 1.0);
    }
    // keys
    {
        const double chords[4][3] = {{220.0, 277.18, 329.63}, {246.94, 293.66, 369.99}, {196.0, 246.94, 293.66}, {220.0, 261.63, 329.63}};
        std::fill(L.begin(), L.end(), 0.0);
        std::fill(R.begin(), R.end(), 0.0);
        const double span = 2.0 * beat;
        for (std::size_t n = 0; static_cast<double>(n) * span < seconds; ++n) {
            const std::size_t t0 = framesFor(fs, std::max(0.0, static_cast<double>(n) * span + late(4.0)));
            for (int v = 0; v < 3; ++v) {
                const double f = chords[n % 4][v] * cents(3.0), pan = 0.25 + 0.25 * v; // 0.25, 0.5, 0.75 (left .. right)
                const double g = lvl(1.0);
                const double ph = rng.uniform(0.0, 2.0 * kPi);
                for (std::size_t i = 0; t0 + i < N && static_cast<double>(i) < span * fs; ++i) {
                    const double t = static_cast<double>(i) / fs;
                    const double env = (1.0 - std::exp(-t / 0.03)) * std::exp(-t / 1.6) * std::min(1.0, (span - t) / 0.02);
                    double s = 0.0, a = 1.0;
                    for (int h = 1; h <= 8; ++h, a *= 0.6) s += a * std::sin(2.0 * kPi * f * h * t + ph * h);
                    L[t0 + i] += 0.035 * g * env * s * std::cos(0.5 * kPi * pan);
                    R[t0 + i] += 0.035 * g * env * s * std::sin(0.5 * kPi * pan);
                }
            }
        }
        put(1, 1.0, 1.0);
    }
    // lead voice
    {
        std::fill(L.begin(), L.end(), 0.0);
        const double notes[] = {196.0, 220.0, 246.94, 293.66, 261.63, 220.0};
        const double formants[3][2] = {{700.0, 130.0}, {1220.0, 140.0}, {2600.0, 220.0}};
        double phase = 0.0, drift = 0.0;
        const double driftA = std::exp(-1.0 / (0.5 * fs)), driftG = std::sqrt(1.0 - driftA * driftA);
        for (std::size_t i = 0; i < N; ++i) {
            const double t = static_cast<double>(i) / fs;
            const double phrase = std::fmod(t, 2.0); // 1.6 s sung, 0.4 s breath
            const std::size_t note = static_cast<std::size_t>(t / 1.0) % 6;
            drift = driftA * drift + driftG * feelOn * feel.gauss() * 6.0; // slow pitch drift, sd 6 cents, ~0.5 s
            const double f0 = notes[note] * std::pow(2.0, (drift + 15.0 * std::sin(2.0 * kPi * 5.5 * t)) / 1200.0); // normal vibrato
            phase += 2.0 * kPi * f0 / fs;
            if (phrase > 1.6) continue;
            const double env = std::min({1.0, phrase / 0.06, (1.6 - phrase) / 0.08});
            double v = 0.0;
            for (int h = 1; h * f0 < 5000.0; ++h) {
                const double fh = h * notes[note];
                double g = 0.0;
                for (const auto& fm : formants) g += 1.0 / (1.0 + std::pow((fh - fm[0]) / fm[1], 2.0));
                v += (0.15 + g) / h * std::sin(h * phase);
            }
            L[i] = 0.05 * env * v;
        }
        R = L;
        put(2, 0.95, 0.85);
    }
    // drums
    {
        std::fill(L.begin(), L.end(), 0.0);
        std::fill(R.begin(), R.end(), 0.0);
        const double eighth = beat / 2.0;
        for (std::size_t n = 1; static_cast<double>(n + 1) * eighth < seconds; ++n) {
            const std::size_t t0 = framesFor(fs, std::max(0.0, static_cast<double>(n) * eighth + late(3.0)));
            b.hits.push_back(t0);
            const bool kick = n % 2 == 0;
            const double g = lvl(1.0);
            std::vector<double> hat(framesFor(fs, 0.08));
            for (auto& v : hat) v = rng.gauss();
            highpass(hat, fs, 7000.0);
            for (std::size_t i = 0; i < framesFor(fs, 0.3) && t0 + i < N; ++i) {
                const double t = static_cast<double>(i) / fs;
                double v = 0.0, w = 0.0;
                if (kick) v += 0.45 * std::sin(2.0 * kPi * (50.0 * t + 70.0 * 0.03 * (1.0 - std::exp(-t / 0.03)))) * std::exp(-t / 0.15);
                if (i < hat.size()) w = 0.22 * hat[i] * std::exp(-t / 0.02);
                L[t0 + i] += g * (v + 0.6 * w);
                R[t0 + i] += g * (v + 1.0 * w);
            }
        }
        put(3, 1.0, 1.0);
    }
    b.mix = Signal(2, N, fs);
    for (const auto& s : b.stems)
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < N; ++i) b.mix[c][i] += s[c][i];
    // a mastered bed peaks at -1 dBFS (sample peak), never over full scale; the stems keep summing to the mix
    const double pk = peakLinear(b.mix);
    if (pk > 0.0) {
        const auto g = static_cast<float>(std::pow(10.0, -1.0 / 20.0) / pk);
        for (auto& c : b.mix.ch) for (auto& v : c) v *= g;
        for (auto& st : b.stems) for (auto& c : st.ch) for (auto& v : c) v *= g;
    }
    return b;
}

// A sustained harmonic tone (a held sung note) with normal vibrato (common to every harmonic, so the harmonics stay
// locked together). With `jitterCents` > 0 every harmonic also wanders on its own: independent random FM (and 1 dB of
// random AM) with about 20 Hz of modulation bandwidth per harmonic. That is the AI "warble" defect: vibrato moves all
// harmonics together, warble pulls them apart.
// `topHz` sets the highest harmonic (6 kHz by default; a bright voice or bowed string reaches 16 kHz and more).
inline Signal harmonicTone(double fs, double seconds, double f0, double jitterCents, std::uint64_t seed, double vibratoCents = 12.0,
                           double topHz = 6000.0) {
    Signal s(2, framesFor(fs, seconds), fs);
    Rng rng(seed);
    const int H = std::max(1, static_cast<int>(std::min(topHz, 0.45 * fs) / f0));
    const std::size_t Hs = static_cast<std::size_t>(H) + 1;
    std::vector<double> phase(Hs, 0.0), fm(Hs, 0.0), am(Hs, 0.0);
    const double a = std::exp(-2.0 * kPi * 20.0 / fs), g = std::sqrt(1.0 - a * a);
    for (std::size_t i = 0; i < s.frames(); ++i) {
        const double t = static_cast<double>(i) / fs;
        const double vib = std::pow(2.0, vibratoCents / 1200.0 * std::sin(2.0 * kPi * 5.2 * t));
        const double env = std::min({1.0, t / 0.05, (seconds - t) / 0.05});
        double v = 0.0;
        for (int h = 1; h <= H; ++h) {
            const auto hs = static_cast<std::size_t>(h);
            double jit = 1.0, amp = 1.0;
            if (jitterCents > 0.0) {
                fm[hs] = a * fm[hs] + g * rng.gauss();
                am[hs] = a * am[hs] + g * rng.gauss();
                jit = std::pow(2.0, jitterCents * fm[hs] / 1200.0);
                amp = std::pow(10.0, 1.0 * am[hs] / 20.0);
            }
            phase[hs] += 2.0 * kPi * f0 * h * vib * jit / fs;
            v += amp * std::sin(phase[hs]) / std::pow(static_cast<double>(h), 0.9);
        }
        s[0][i] = static_cast<float>(0.12 * env * v);
        s[1][i] = static_cast<float>(0.11 * env * v);
    }
    return s;
}

// ------------------------------------------------------------------ targeted artifacts (in place)

inline void hardClip(Signal& x, double fractionOfPeak) {
    const float lim = static_cast<float>(fractionOfPeak * peakLinear(x));
    for (auto& c : x.ch)
        for (float& v : c) v = std::clamp(v, -lim, lim);
}

// Mains hum family: f0 and harmonics 2..n with 1/k amplitude, total RMS levelDb relative to the signal's RMS.
// How far the power grid's pitch is off at time t, Hz: a few slow swings, about 0.01 Hz in all. Real mains is never
// locked to an audio clock (six real power-line recordings sat between 49.965 and 50.034 Hz and wandered, 2026-12-23).
// Hum that is exact to the sample clock only a computer makes, and it is the same signal as a held synth bass, so since
// 2026-12-23 Hum Null leaves that alone (engines/hum/MainsHum.h). Test hum wanders, as the real thing does.
inline double gridWanderHz(double tSec) {
    const double period[] = {97.0, 41.0, 17.0, 7.0}, dev[] = {0.012, 0.008, 0.004, 0.002}, first[] = {0.3, 1.1, 2.9, 4.2};
    double d = 0.0;
    for (int i = 0; i < 4; ++i) d += dev[i] * std::sin(2.0 * kPi * tSec / period[i] + first[i]);
    return d;
}

inline void addHum(Signal& x, double f0, double levelDbReSignal, int harmonics = 3) {
    const double target = rmsLinear(x) * std::pow(10.0, levelDbReSignal / 20.0);
    double norm = 0.0;
    for (int k = 1; k <= harmonics; ++k) norm += 0.5 / (k * k);
    const double a = target / std::sqrt(norm);
    std::vector<double> hum(x.frames());
    double ph = 0.0; // the fundamental's phase; every harmonic turns k times as far
    for (std::size_t i = 0; i < hum.size(); ++i) {
        ph += 2.0 * kPi * (f0 + gridWanderHz(static_cast<double>(i) / x.sampleRate)) / x.sampleRate;
        double h = 0.0;
        for (int k = 1; k <= harmonics; ++k) h += a / k * std::sin(k * ph + 0.4 * k);
        hum[i] = h;
    }
    for (auto& c : x.ch)
        for (std::size_t i = 0; i < c.size(); ++i) c[i] = static_cast<float>(c[i] + hum[i]);
}

// y[n] = x[n] + g x[n - D]: comb notches every 1/D Hz.
inline void combFilter(Signal& x, double delayMs, double gain) {
    const auto D = framesFor(x.sampleRate, delayMs / 1000.0);
    for (auto& c : x.ch) {
        const auto d = toDouble(c);
        for (std::size_t i = D; i < c.size(); ++i) c[i] = static_cast<float>(d[i] + gain * d[i - D]);
    }
}

// Exponential reverb: diffuse tail (independent noise per channel, decaying to -60 dB in t60 s, starting `predelayMs`
// after the direct sound) with `wetDb` energy relative to the direct path. Returns nothing; the caller keeps the dry.
inline void addReverbTail(Signal& x, double t60, double wetDb, std::uint64_t seed, double predelayMs = 30.0) {
    Rng rng(seed);
    const double fs = x.sampleRate;
    const std::size_t len = framesFor(fs, 1.5 * t60), start = framesFor(fs, predelayMs / 1000.0);
    for (auto& c : x.ch) {
        std::vector<double> h(len, 0.0);
        double e = 0.0;
        for (std::size_t i = start; i < len; ++i) {
            h[i] = rng.gauss() * std::pow(10.0, -3.0 * (static_cast<double>(i) / fs) / t60);
            e += h[i] * h[i];
        }
        const double g = std::sqrt(std::pow(10.0, wetDb / 10.0) / std::max(e, 1e-300));
        for (auto& v : h) v *= g;
        h[0] = 1.0;
        c = toFloat(convolve(toDouble(c), h));
    }
}

// Sibilant / fizz bursts: band-limited noise (lo..hi Hz), each `lengthMs` long with a fast attack, at `levelDb`
// relative to the signal's RMS, every `everySeconds`.
inline std::vector<std::size_t> addSibilance(Signal& x, double lo, double hi, double levelDb, double everySeconds, double lengthMs, std::uint64_t seed) {
    Rng rng(seed);
    const double fs = x.sampleRate, a = rmsLinear(x) * std::pow(10.0, levelDb / 20.0);
    const std::size_t len = framesFor(fs, lengthMs / 1000.0);
    std::vector<std::size_t> at;
    for (double t = 0.3; t + lengthMs / 1000.0 < x.seconds(); t += everySeconds) {
        const std::size_t t0 = framesFor(fs, t);
        at.push_back(t0);
        std::vector<double> n(len + 512);
        for (auto& v : n) v = rng.gauss();
        bandpass(n, fs, lo, std::min(hi, 0.45 * fs));
        double e = 0.0;
        for (std::size_t i = 512; i < n.size(); ++i) e += n[i] * n[i];
        const double g = a / std::sqrt(std::max(e / static_cast<double>(len), 1e-300));
        for (int c = 0; c < x.channels(); ++c)
            for (std::size_t i = 0; i < len && t0 + i < x.frames(); ++i) {
                const double env = std::min({1.0, static_cast<double>(i) / (0.004 * fs), static_cast<double>(len - i) / (0.02 * fs)});
                x[c][t0 + i] = static_cast<float>(x[c][t0 + i] + g * env * n[512 + i] * (c == 0 ? 1.0 : 0.9));
            }
    }
    return at;
}

// AI fizz: every 1/3-octave band above `loHz` flickers in level at random, each band on its own (a new Gaussian gain
// of `depthDb` standard deviation every 8 ms, 1 ms linear ramps between steps); the rest of the spectrum untouched.
// The bands are split by complementary high-passes (band b = hp(f_b) - hp(f_b+1)), so at unity gain they sum back
// to the input exactly. Independent per band is the defect's signature: a cymbal, hi-hat or consonant lifts all the
// high bands together, and a flicker of the whole top end at once cannot be told apart from those by any detector.
inline void addFizz(Signal& x, double loHz, double depthDb, std::uint64_t seed) {
    Rng rng(seed);
    const double fs = x.sampleRate;
    const std::size_t step = framesFor(fs, 0.008), ramp = std::max<std::size_t>(1, framesFor(fs, 0.001));
    std::vector<double> edges;
    for (double f = loHz; f < 0.95 * fs / 2.0 && f < 20000.0; f *= std::pow(2.0, 1.0 / 3.0)) edges.push_back(f);
    std::vector<std::vector<double>> gains(edges.size(), std::vector<double>(x.frames(), 1.0));
    for (auto& gain : gains) {
        double prev = 1.0;
        for (std::size_t s0 = 0; s0 < x.frames(); s0 += step) {
            const double g = std::pow(10.0, depthDb * rng.gauss() / 20.0);
            for (std::size_t i = 0; i < step && s0 + i < x.frames(); ++i)
                gain[s0 + i] = i < ramp ? prev + (g - prev) * static_cast<double>(i) / static_cast<double>(ramp) : g;
            prev = g;
        }
    }
    for (auto& c : x.ch) {
        const auto dry = toDouble(c);
        std::vector<std::vector<double>> hp(edges.size());
        for (std::size_t b = 0; b < edges.size(); ++b) {
            hp[b] = dry;
            highpass(hp[b], fs, edges[b]);
            highpass(hp[b], fs, edges[b]);
        }
        for (std::size_t i = 0; i < c.size(); ++i) {
            double add = 0.0;
            for (std::size_t b = 0; b < edges.size(); ++b) {
                const double band = hp[b][i] - (b + 1 < edges.size() ? hp[b + 1][i] : 0.0);
                add += (gains[b][i] - 1.0) * band;
            }
            c[i] = static_cast<float>(c[i] + add);
        }
    }
}

// Stationary broadband (white) noise at levelDb relative to the signal's RMS, independent per channel.
inline void addNoise(Signal& x, double levelDb, std::uint64_t seed) {
    Rng rng(seed);
    const double a = rmsLinear(x) * std::pow(10.0, levelDb / 20.0);
    for (auto& c : x.ch)
        for (float& v : c) v = static_cast<float>(v + a * rng.gauss());
}

// Single-sample clicks (and, every third one, a 3-6 sample micro-pop), `perSecond` on average, amplitude
// 0.3-0.8 x the signal's peak, random sign, random channel. Returns the frames hit.
inline std::vector<std::size_t> addClicks(Signal& x, double perSecond, std::uint64_t seed) {
    Rng rng(seed);
    const double pk = peakLinear(x);
    std::vector<std::size_t> at;
    const auto count = static_cast<std::size_t>(perSecond * x.seconds());
    for (std::size_t k = 0; k < count; ++k) {
        const std::size_t t0 = static_cast<std::size_t>(rng.uniform(0.05, 0.95) * static_cast<double>(x.frames()));
        const int c = static_cast<int>(rng.next() % static_cast<std::uint64_t>(x.channels()));
        const double a = rng.uniform(0.3, 0.8) * pk * (rng.uniform() < 0.5 ? -1.0 : 1.0);
        const std::size_t width = k % 3 == 2 ? 3 + rng.next() % 4 : 1;
        for (std::size_t i = 0; i < width && t0 + i < x.frames(); ++i) x[c][t0 + i] = static_cast<float>(x[c][t0 + i] + a * (i % 2 ? -0.6 : 1.0));
        at.push_back(t0);
    }
    std::sort(at.begin(), at.end());
    return at;
}

// Dense small crackle: `perSecond` tiny 1-3 sample impulses at 0.02-0.1 x the peak, independent per channel.
inline void addCrackle(Signal& x, double perSecond, std::uint64_t seed) {
    Rng rng(seed);
    const double pk = peakLinear(x);
    for (auto& c : x.ch) {
        const auto count = static_cast<std::size_t>(perSecond * x.seconds());
        for (std::size_t k = 0; k < count; ++k) {
            const auto t0 = static_cast<std::size_t>(rng.uniform() * static_cast<double>(c.size() - 4));
            const double a = rng.uniform(0.02, 0.1) * pk * (rng.uniform() < 0.5 ? -1.0 : 1.0);
            const std::size_t w = 1 + rng.next() % 3;
            for (std::size_t i = 0; i < w; ++i) c[t0 + i] = static_cast<float>(c[t0 + i] + a);
        }
    }
}

// Sub-sonic thumps: one-cycle-and-a-half bursts at 15-35 Hz with a Hann envelope, `count` of them, peak `fractionOfPeak`
// of the signal's peak, both channels (a knocked mic stand / plosive).
inline std::vector<std::size_t> addSubThumps(Signal& x, int count, double fractionOfPeak, std::uint64_t seed) {
    Rng rng(seed);
    const double pk = peakLinear(x) * fractionOfPeak;
    std::vector<std::size_t> at;
    for (int k = 0; k < count; ++k) {
        const double f = rng.uniform(15.0, 35.0);
        const auto len = framesFor(x.sampleRate, 1.5 / f);
        const auto t0 = static_cast<std::size_t>((static_cast<double>(k) + 0.5) / count * static_cast<double>(x.frames() - len));
        at.push_back(t0);
        for (std::size_t i = 0; i < len; ++i) {
            const double t = static_cast<double>(i) / x.sampleRate;
            const double env = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(len));
            const double v = pk * env * std::sin(2.0 * kPi * f * t);
            for (auto& c : x.ch) c[t0 + i] = static_cast<float>(c[t0 + i] + v);
        }
    }
    return at;
}

// Record-style pulses ("thumps"): smooth half-sine bumps, `minLen`..`maxLen` samples, amplitude 0.05..0.4 of the
// peak with random sign, `perSecond` of them at least 50 ms apart, the same on every channel. Returns the starts.
inline std::vector<std::size_t> addHalfSinePulses(Signal& x, double perSecond, std::size_t minLen, std::size_t maxLen, std::uint64_t seed) {
    Rng rng(seed);
    const double pk = peakLinear(x);
    const auto gap = framesFor(x.sampleRate, 0.05);
    const auto count = static_cast<std::size_t>(perSecond * static_cast<double>(x.frames()) / x.sampleRate);
    std::vector<std::size_t> at;
    std::size_t next = gap;
    for (std::size_t k = 0; k < count; ++k) {
        const auto len = minLen + static_cast<std::size_t>(rng.uniform(0.0, static_cast<double>(maxLen - minLen + 1)));
        const auto span = x.frames() / count;
        const auto t0 = std::max(next, k * span + static_cast<std::size_t>(rng.uniform(0.0, static_cast<double>(span / 2))));
        if (t0 + len + gap >= x.frames()) break;
        const double amp = pk * rng.uniform(0.05, 0.4) * (rng.uniform() < 0.5 ? -1.0 : 1.0);
        for (std::size_t i = 0; i < len; ++i) {
            const double v = amp * std::sin(kPi * (static_cast<double>(i) + 0.5) / static_cast<double>(len));
            for (auto& c : x.ch) c[t0 + i] = static_cast<float>(c[t0 + i] + v);
        }
        at.push_back(t0);
        next = t0 + len + gap;
    }
    return at;
}

// Stereo faults: right channel polarity inverted and/or a level imbalance (right channel scaled by imbalanceDb).
inline void stereoFault(Signal& x, bool invertRight, double imbalanceDb = 0.0) {
    if (x.channels() < 2) return;
    const double g = std::pow(10.0, imbalanceDb / 20.0) * (invertRight ? -1.0 : 1.0);
    for (float& v : x[1]) v = static_cast<float>(v * g);
}

// Attack smear: every hit gets an anticausal pre-echo (noise swelling in over `lengthMs`, tau lengthMs / 2.5,
// `levelDb` relative to the hit), so the energy arrives before the attack.
inline Signal smearAttacks(const Signal& drums, double lengthMs, double levelDb, std::uint64_t seed) {
    Rng rng(seed);
    const std::size_t L = framesFor(drums.sampleRate, lengthMs / 1000.0);
    std::vector<double> h(L + 1, 0.0);
    double e = 0.0;
    for (std::size_t m = 1; m <= L; ++m) {
        h[L - m] = std::exp(-static_cast<double>(m) / (static_cast<double>(L) / 2.5)) * rng.gauss();
        e += h[L - m] * h[L - m];
    }
    for (std::size_t m = 1; m <= L; ++m) h[L - m] *= std::pow(10.0, levelDb / 20.0) / std::sqrt(e);
    h[L] = 1.0;
    Signal y = drums;
    for (int c = 0; c < y.channels(); ++c) {
        auto d = toDouble(drums[c]);
        d.resize(d.size() + L, 0.0);
        const auto conv = convolve(d, h);
        for (std::size_t i = 0; i < y.frames(); ++i) y[c][i] = static_cast<float>(conv[i + L]);
    }
    return y;
}

// ------------------------------------------------------------------ fault inputs

enum class Fault { NaN, Inf, Loud100dB, Subnormal };
inline const char* faultName(Fault f) {
    switch (f) {
    case Fault::NaN: return "NaN samples";
    case Fault::Inf: return "+/-Inf samples";
    case Fault::Loud100dB: return "+100 dBFS burst";
    case Fault::Subnormal: return "1e-30 / subnormal tail";
    }
    return "?";
}

// Plants the fault into a copy of x: NaN / Inf at scattered single samples and a 2 ms run, a 50 ms burst of a
// 1 kHz tone at +100 dBFS (amplitude 1e5), or (Subnormal) replaces the second half with a 1e-30 tail that decays
// through the float subnormal range (down to 1e-45).
inline Signal withFault(const Signal& x, Fault f) {
    Signal y = x;
    const std::size_t N = y.frames();
    if (N == 0) return y;
    switch (f) {
    case Fault::NaN:
    case Fault::Inf: {
        const float v = f == Fault::NaN ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
        for (int c = 0; c < y.channels(); ++c) {
            for (std::size_t k = 1; k < 8; ++k) y[c][k * N / 8] = (k % 2 ? v : -v);
            const std::size_t run = std::min<std::size_t>(N, framesFor(y.sampleRate, 0.002));
            for (std::size_t i = 0; i < run; ++i) y[c][N / 3 + i < N ? N / 3 + i : N - 1] = v;
        }
        break;
    }
    case Fault::Loud100dB: {
        const std::size_t t0 = N / 2, len = std::min(N - t0, framesFor(y.sampleRate, 0.05));
        for (auto& c : y.ch)
            for (std::size_t i = 0; i < len; ++i)
                c[t0 + i] = static_cast<float>(1e5 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / y.sampleRate));
        break;
    }
    case Fault::Subnormal: {
        for (auto& c : y.ch)
            for (std::size_t i = N / 2; i < N; ++i) {
                const double t = static_cast<double>(i - N / 2) / static_cast<double>(N - N / 2); // 0..1
                const double a = 1e-30 * std::pow(1e-15, t);                                     // 1e-30 .. 1e-45
                c[i] = static_cast<float>(a * ((i & 1) ? -1.0 : 1.0));
            }
        break;
    }
    }
    return y;
}

// The same length of quiet but normal audio (a -60 dBFS 440 Hz tone), the timing reference for the subnormal test.
inline Signal withQuietTail(const Signal& x) {
    Signal y = x;
    const std::size_t N = y.frames();
    for (auto& c : y.ch)
        for (std::size_t i = N / 2; i < N; ++i) c[i] = static_cast<float>(1e-3 * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / y.sampleRate));
    return y;
}

} // namespace qa::gen
