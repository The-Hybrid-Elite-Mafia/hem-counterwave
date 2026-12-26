#include "core/budget/CorrectionBudget.h"

#include "core/numerics/Fft.h"
#include "core/numerics/Parallel.h"
#include "core/numerics/Stft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <numeric>
#include <numbers>
#include <sstream>

namespace cw::budget {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

double toDb(double ratio) { return ratio > 0.0 ? 10.0 * std::log10(ratio) : -400.0; }

double ratioDb(double num, double den) {
    if (!(den > 0.0)) return num > 0.0 ? 400.0 : 0.0;
    if (!(num > 0.0)) return -400.0;
    return 10.0 * std::log10(num / den);
}

std::string fmtSec(double s) {
    if (!(s >= 0.0)) s = 0.0;
    const int m = static_cast<int>(s / 60.0);
    char b[32];
    std::snprintf(b, sizeof b, "%d:%05.2f", m, s - 60.0 * m);
    return b;
}

std::string jsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                o += b;
            } else {
                o += c;
            }
        }
    }
    return o;
}

std::string num(double v) {
    if (!std::isfinite(v)) return "null";
    char b[40];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}

// ------------------------------------------------------------------ loudness (BS.1770-4 / EBU Tech 3342)

struct Biquad {
    double b0, b1, b2, a1, a2;
    void run(std::vector<double>& x) const {
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
        for (double& v : x) {
            const double y = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1;
            x1 = v;
            y2 = y1;
            y1 = y;
            v = y;
        }
    }
};

// Mean square of the K-weighted signal (summed over channels, all channel weights 1) in 100 ms bins.
std::vector<double> kWeightedBins(const AudioBuffer& x, double& binSec) {
    const auto co = kWeightingCoefficients(x.sampleRate());
    const Biquad shelf{co[0][0], co[0][1], co[0][2], co[0][3], co[0][4]};
    const Biquad hp{co[1][0], co[1][1], co[1][2], co[1][3], co[1][4]};
    const std::size_t binLen = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.1 * x.sampleRate())));
    binSec = static_cast<double>(binLen) / x.sampleRate();
    const std::size_t nb = x.frames() / binLen;
    std::vector<double> bins(nb, 0.0);
    for (int c = 0; c < x.channels(); ++c) {
        std::vector<double> v = x.channel(c);
        shelf.run(v);
        hp.run(v);
        for (std::size_t b = 0; b < nb; ++b) {
            double s = 0.0;
            for (std::size_t i = b * binLen; i < (b + 1) * binLen; ++i) s += v[i] * v[i];
            bins[b] += s / static_cast<double>(binLen);
        }
    }
    return bins;
}

double blockLoudness(double ms) { return ms > 0.0 ? -0.691 + 10.0 * std::log10(ms) : -400.0; }

// Gated mean of 400 ms blocks (4 bins, hop 1 bin = 75% overlap) between bins [a, b).
double gatedLoudness(const std::vector<double>& bins, std::size_t a, std::size_t b) {
    std::vector<double> blocks;
    for (std::size_t i = a; i + 4 <= b; ++i) blocks.push_back(0.25 * (bins[i] + bins[i + 1] + bins[i + 2] + bins[i + 3]));
    double s = 0.0;
    std::size_t n = 0;
    for (double z : blocks)
        if (blockLoudness(z) > -70.0) { s += z; ++n; }
    if (n == 0) return -70.0;
    const double rel = blockLoudness(s / static_cast<double>(n)) - 10.0;
    s = 0.0;
    n = 0;
    for (double z : blocks) {
        const double l = blockLoudness(z);
        if (l > -70.0 && l > rel) { s += z; ++n; }
    }
    return n ? blockLoudness(s / static_cast<double>(n)) : -70.0;
}

double rangeFromBins(const std::vector<double>& bins) {
    std::vector<double> st; // short-term (3 s = 30 bins), hop 1 bin
    for (std::size_t i = 0; i + 30 <= bins.size(); ++i) {
        double s = 0.0;
        for (std::size_t k = i; k < i + 30; ++k) s += bins[k];
        st.push_back(s / 30.0);
    }
    double s = 0.0;
    std::size_t n = 0;
    for (double z : st)
        if (blockLoudness(z) > -70.0) { s += z; ++n; }
    if (n == 0) return 0.0;
    const double rel = blockLoudness(s / static_cast<double>(n)) - 20.0;
    std::vector<double> l;
    for (double z : st) {
        const double v = blockLoudness(z);
        if (v > -70.0 && v > rel) l.push_back(v);
    }
    if (l.size() < 2) return 0.0;
    std::sort(l.begin(), l.end());
    auto pct = [&](double p) {
        const double pos = p * static_cast<double>(l.size() - 1);
        const std::size_t i = static_cast<std::size_t>(pos);
        const double f = pos - static_cast<double>(i);
        return i + 1 < l.size() ? l[i] * (1.0 - f) + l[i + 1] * f : l[i];
    };
    return pct(0.95) - pct(0.10);
}

// ------------------------------------------------------------------ helpers

std::size_t fftSizeFor(double fs) {
    std::size_t n = 512;
    const double target = 2048.0 * fs / 48000.0;
    while (static_cast<double>(n) * 1.5 < target) n *= 2;
    return n;
}

std::vector<double> hann(std::size_t n) {
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    return w;
}

// Tonal peaks: local maximum, at least 6 dB above the mean of +-8 bins, within 80 dB of the frame's peak.
// Marks the peak and its +-2 bins (Hann main lobe).
void tonalMask(const std::vector<double>& P, std::vector<char>& mask, std::vector<double>& prefix, std::vector<std::size_t>* peaks) {
    const std::size_t K = P.size();
    mask.assign(K, 0);
    if (peaks) peaks->clear();
    prefix.assign(K + 1, 0.0);
    double pk = 0.0;
    for (std::size_t k = 0; k < K; ++k) {
        prefix[k + 1] = prefix[k] + P[k];
        pk = std::max(pk, P[k]);
    }
    if (!(pk > 0.0)) return;
    for (std::size_t k = 3; k + 3 < K; ++k) {
        if (!(P[k] > P[k - 1] && P[k] >= P[k + 1] && P[k] > 1e-8 * pk)) continue;
        const std::size_t a = k >= 8 ? k - 8 : 0, b = std::min(K, k + 9);
        const double mean = (prefix[b] - prefix[a]) / static_cast<double>(b - a);
        if (!(P[k] > 4.0 * mean)) continue;
        for (std::size_t j = k - 2; j <= k + 2; ++j) mask[j] = 1;
        if (peaks) peaks->push_back(k);
    }
}

struct ItemSpec {
    const char* id;
    const char* name;
    const char* rule;
    Scale scale;
    const char* unit;
};

constexpr ItemSpec kSpecs[] = {
    {"sample_change", "Samples largely replaced (change above -10 dB re their surroundings)", "", Scale::Sample, "%"},
    {"longest_event", "Longest single repair", "", Scale::Event, "ms"},
    {"band", "Level change of any frequency band (whole song)", "", Scale::Band, "dB"},
    {"band_phrase", "Level change of any frequency band in any phrase", "", Scale::Phrase, "dB"},
    {"treble_cut", "Top end (above 4 kHz) turned down", "Progressive dullness", Scale::Band, "dB"},
    {"balance", "Low, mid and high balance", "Instrumental balance", Scale::Recording, "dB"},
    {"harmonic", "Harmonic (tonal) energy", "", Scale::Recording, "dB"},
    {"non_harmonic", "Non-harmonic energy (noise, breath, haze, room)", "", Scale::Recording, "dB"},
    {"synthesis", "New tonal content that was not in the original", "Repeated harmonic synthesis", Scale::Recording, "dB re song"},
    {"transients", "Transient strength lost (whole song)", "Excessive transient suppression", Scale::Recording, "dB"},
    {"transients_phrase", "Transient strength lost in any phrase", "Excessive transient suppression", Scale::Phrase, "dB"},
    {"stereo_width", "Stereo width change", "Excessive stereo alteration", Scale::Recording, "dB"},
    {"stereo_corr", "Stereo coherence change", "Excessive stereo alteration", Scale::Recording, ""},
    {"phase", "Phase change (whole song)", "Cumulative phase distortion", Scale::Recording, "deg"},
    {"phase_phrase", "Phase change in any phrase", "Cumulative phase distortion", Scale::Phrase, "deg"},
    {"loudness", "Integrated loudness change", "", Scale::Recording, "LU"},
    {"loudness_phrase", "Loudness change of any phrase relative to the song", "Artificial dynamics", Scale::Phrase, "LU"},
    {"dynamics_range", "Loudness range (LRA) change", "Artificial dynamics", Scale::Recording, "LU"},
    {"vocal_envelope", "Vocal-band envelope kept (intelligibility)", "Vocal intelligibility", Scale::Band, "loss"},
    {"vocal_smoothing", "Vocal-band movement smoothed away", "Excessive vocal smoothing", Scale::Band, "dB"},
    {"treble_cut_stages", "Stages that each turned the top end down", "Repeated high-frequency attenuation", Scale::Recording, "stages"},
    {"synthesis_stages", "Stages that each added new tonal content", "Repeated harmonic synthesis", Scale::Recording, "stages"},
};

} // namespace

const char* toString(Level l) noexcept {
    switch (l) {
    case Level::Off: return "off";
    case Level::Normal: return "normal";
    case Level::Strict: return "strict";
    }
    return "?";
}

std::expected<Level, std::string> parseLevel(const std::string& s) {
    std::string t;
    for (char c : s) t += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (t == "off" || t == "none") return Level::Off;
    if (t == "normal" || t == "on" || t.empty()) return Level::Normal;
    if (t == "strict") return Level::Strict;
    return std::unexpected("unknown budget level '" + s + "' (use off, normal or strict)");
}

const char* toString(Scale s) noexcept {
    switch (s) {
    case Scale::Sample: return "samples";
    case Scale::Event: return "events";
    case Scale::Band: return "frequency bands";
    case Scale::Phrase: return "phrases";
    case Scale::Stem: return "stem";
    case Scale::Recording: return "whole song";
    }
    return "?";
}

Limits Limits::forLevel(Level l) {
    Limits L;
    if (l == Level::Strict) {
        L.sampleChangeShare = 0.4;
        L.longestEventMs = 60.0;
        L.bandDb = 0.6;
        L.bandPhraseDb = 2.0;
        L.trebleCutDb = 0.6;
        L.balanceDb = 0.5;
        L.harmonicDb = 0.3;
        L.nonHarmonicDb = 2.0;
        L.synthesisDbReSong = -50.0;
        L.transientDb = 1.0;
        L.transientPhraseDb = 2.0;
        L.stereoWidthDb = 0.5;
        L.stereoCorr = 0.03;
        L.phaseDeg = 6.0;
        L.phasePhraseDeg = 12.0;
        L.loudnessLu = 0.3;
        L.loudnessPhraseLu = 0.7;
        L.rangeLu = 0.5;
        L.vocalEnvelopeLoss = 0.01;
        L.vocalSmoothingDb = 0.5;
        L.maxTrebleCutStages = 1;
        L.maxSynthesisStages = 1;
    }
    return L;
}

std::array<std::array<double, 5>, 2> kWeightingCoefficients(double fs) {
    // ITU-R BS.1770-4 K-weighting for any sample rate: the analog prototypes (shelf gain, Q and corner, high-pass Q and
    // corner) through the bilinear transform with pre-warping. At 48 kHz this reproduces the coefficients published in
    // the recommendation (shelf to 1e-9; high-pass poles to 1e-9, numerator [1, -2, 1]).
    std::array<std::array<double, 5>, 2> c{};
    {
        const double G = 3.999843853973347, Q = 0.7071752369554196, fc = 1681.974450955533;
        const double K = std::tan(std::numbers::pi * fc / fs);
        const double Vh = std::pow(10.0, G / 20.0);
        const double Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        c[0] = {(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0, 2.0 * (K * K - 1.0) / a0,
                (1.0 - K / Q + K * K) / a0};
    }
    {
        const double Q = 0.5003270373238773, fc = 38.13547087602444;
        const double K = std::tan(std::numbers::pi * fc / fs);
        const double a0 = 1.0 + K / Q + K * K;
        c[1] = {1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
    return c;
}

double integratedLoudness(const AudioBuffer& x) {
    if (x.frames() == 0 || x.channels() == 0) return -70.0;
    double binSec = 0.1;
    const auto bins = kWeightedBins(x, binSec);
    return gatedLoudness(bins, 0, bins.size());
}

double loudnessRange(const AudioBuffer& x) {
    if (x.frames() == 0 || x.channels() == 0) return 0.0;
    double binSec = 0.1;
    return rangeFromBins(kWeightedBins(x, binSec));
}

// ------------------------------------------------------------------ pair measurement

namespace {

// One stretch of the song, before and after, in plain words. A sound that was turned down and a stretch that was written anew look the same
// to the "longest single repair" item, which only counts samples; the listener needs to know which one it was.
std::string whatWasDone(const std::vector<double>& x, const std::vector<double>& y, std::size_t at, std::size_t len, double fs) {
    std::size_t n = 256;
    while (n < len) n *= 2;
    std::vector<std::complex<double>> a(n), b(n), d(n);
    for (std::size_t i = 0; i < len; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * (static_cast<double>(i) + 0.5) / static_cast<double>(len));
        a[i] = w * x[at + i];
        b[i] = w * y[at + i];
        d[i] = w * (y[at + i] - x[at + i]);
    }
    fft::forward(a);
    fft::forward(b);
    fft::forward(d);
    double low = 0.0, high = 0.0, all = 0.0, before = 0.0, after = 0.0, beforeAll = 0.0, afterAll = 0.0;
    for (std::size_t k = 1; k < n / 2; ++k) {
        const double hz = static_cast<double>(k) * fs / static_cast<double>(n), e = std::norm(d[k]);
        all += e;
        if (hz < 1000.0) low += e;
        if (hz >= 4000.0) { high += e; before += std::norm(a[k]); after += std::norm(b[k]); }
        beforeAll += std::norm(a[k]);
        afterAll += std::norm(b[k]);
    }
    const auto db = [](double q, double p) { return 10.0 * std::log10(std::max(q, 1e-300) / std::max(p, 1e-300)); };
    char t[96];
    const double top = db(after, before), whole = db(afterAll, beforeAll);
    if (all > 0.0 && high > 0.9 * all && top < -0.5) std::snprintf(t, sizeof t, "top end turned down %.1f dB", -top);
    else if (all > 0.0 && low > 0.9 * all) std::snprintf(t, sizeof t, "low end changed, level %+.1f dB", whole);
    else std::snprintf(t, sizeof t, "rewritten, level %+.1f dB", whole);
    return t;
}

} // namespace

std::expected<PairStats, std::string> comparePair(const AudioBuffer& ref, const AudioBuffer& cand, double phraseSec, const HzRanges& excludedHz) {
    if (!ref.sameShape(cand)) return std::unexpected("budget: the candidate has a different shape from the original");
    if (ref.frames() == 0 || ref.channels() == 0) return std::unexpected("budget: empty audio");
    if (!(phraseSec > 0.1)) phraseSec = 4.0;
    PairStats S;
    const double fs = ref.sampleRate();
    const std::size_t N = ref.frames();
    const int C = ref.channels();
    const std::size_t n = fftSizeFor(fs), hop = n / 2, K = n / 2 + 1;
    const std::size_t T = N / hop + 1;
    const auto win = hann(n);
    const stft::FftPlan plan(n);

    // 1/3-octave bands from 25 Hz
    std::vector<double> lo, hi;
    for (int k = 0;; ++k) {
        const double c = 25.0 * std::pow(2.0, k / 3.0);
        if (c * std::pow(2.0, 1.0 / 6.0) > std::min(20000.0, 0.5 * fs)) break;
        S.bandHz.push_back(c);
        lo.push_back(c * std::pow(2.0, -1.0 / 6.0));
        hi.push_back(c * std::pow(2.0, 1.0 / 6.0));
    }
    const std::size_t B = S.bandHz.size();
    std::vector<int> binBand(K, -1);
    std::vector<int> binGroup(K, 0);
    std::vector<char> excluded(K, 0);
    for (std::size_t k = 0; k < K; ++k) {
        const double hz = static_cast<double>(k) * fs / static_cast<double>(n);
        for (const auto& [a, b] : excludedHz)
            if (hz >= a && hz <= b) excluded[k] = 1;
        for (std::size_t b = 0; b < B; ++b)
            if (hz >= lo[b] && hz < hi[b]) { binBand[k] = static_cast<int>(b); break; }
        binGroup[k] = hz < 250.0 ? 0 : hz < 2000.0 ? 1 : hz < 8000.0 ? 2 : 3;
    }

    std::vector<float> Ex(T * B, 0.0f), Ey(T * B, 0.0f);
    std::vector<double> hx(T, 0.0), hy(T, 0.0), nx(T, 0.0), ny(T, 0.0), syn(T, 0.0), phN(T, 0.0), phD(T, 0.0);
    std::array<std::array<double, 6>, 4> st{};
    std::vector<double> avgX(K, 0.0), avgY(K, 0.0);
    // With excluded lines, the sample and event items judge the change WITHOUT those lines: (Y - X) with the excluded
    // bins removed, overlap-added (periodic Hann at 50% overlap; divided by the window sum, so the file edges are exact).
    const bool anyExcluded = std::any_of(excluded.begin(), excluded.end(), [](char e) { return e != 0; });
    std::vector<std::vector<double>> dKept;
    std::vector<double> winSum;
    if (anyExcluded) {
        dKept.assign(static_cast<std::size_t>(C), std::vector<double>(N, 0.0));
        winSum.assign(N, 0.0);
    }

    // One frame: measured side by side with others; what belongs to the whole song is added up in the order of the frames.
    struct Frame {
        std::vector<std::vector<std::complex<double>>> X, Y, change; // per channel
        std::vector<std::vector<double>> Px, Py;
        std::vector<double> pre;
        std::vector<char> tx, ty;
        std::vector<std::size_t> peaksY;
    };
    const auto measure = [&](std::size_t t, Frame& f) {
        f.X.resize(static_cast<std::size_t>(C));
        f.Y.resize(static_cast<std::size_t>(C));
        f.Px.resize(static_cast<std::size_t>(C));
        f.Py.resize(static_cast<std::size_t>(C));
        const long long start = static_cast<long long>(t * hop) - static_cast<long long>(n / 2);
        for (int c = 0; c < C; ++c) {
            auto& xb = f.X[static_cast<std::size_t>(c)];
            auto& yb = f.Y[static_cast<std::size_t>(c)];
            xb.assign(n, {0.0, 0.0});
            yb.assign(n, {0.0, 0.0});
            const auto& xc = ref.channel(c);
            const auto& yc = cand.channel(c);
            for (std::size_t i = 0; i < n; ++i) {
                const long long s = start + static_cast<long long>(i);
                if (s < 0 || s >= static_cast<long long>(N)) continue;
                xb[i] = {xc[static_cast<std::size_t>(s)] * win[i], 0.0};
                yb[i] = {yc[static_cast<std::size_t>(s)] * win[i], 0.0};
            }
            plan.forward(xb);
            plan.forward(yb);
        }
        for (int c = 0; c < C; ++c) {
            const auto& xb = f.X[static_cast<std::size_t>(c)];
            const auto& yb = f.Y[static_cast<std::size_t>(c)];
            auto& Px = f.Px[static_cast<std::size_t>(c)];
            auto& Py = f.Py[static_cast<std::size_t>(c)];
            Px.resize(K);
            Py.resize(K);
            double pk = 0.0;
            for (std::size_t k = 0; k < K; ++k) {
                Px[k] = std::norm(xb[k]);
                Py[k] = std::norm(yb[k]);
                pk = std::max(pk, Px[k]);
            }
            tonalMask(Px, f.tx, f.pre, nullptr);
            tonalMask(Py, f.ty, f.pre, &f.peaksY);
            const double thr = 1e-6 * pk;
            for (std::size_t k = 0; k < K; ++k) {
                if (binBand[k] >= 0 && !excluded[k]) {
                    Ex[t * B + static_cast<std::size_t>(binBand[k])] += static_cast<float>(Px[k]);
                    Ey[t * B + static_cast<std::size_t>(binBand[k])] += static_cast<float>(Py[k]);
                }
                if (!excluded[k]) {
                    if (f.tx[k]) { hx[t] += Px[k]; hy[t] += Py[k]; }
                    else { nx[t] += Px[k]; ny[t] += Py[k]; }
                }
                if (Px[k] > thr && Py[k] > 0.0) {
                    const double w = std::min(Px[k], Py[k]);
                    const double d = std::arg(yb[k] * std::conj(xb[k]));
                    phN[t] += w * d * d;
                    phD[t] += w;
                }
            }
            // new tonal peaks in the candidate that the original did not have
            for (std::size_t k : f.peaksY) {
                if (f.tx[k] || !(Py[k] > 4.0 * Px[k])) continue;
                for (std::size_t j = k - 2; j <= k + 2; ++j) syn[t] += std::max(0.0, Py[j] - Px[j]);
            }
        }
        if (anyExcluded) {
            f.change.resize(static_cast<std::size_t>(C));
            for (int c = 0; c < C; ++c) {
                const auto& xb = f.X[static_cast<std::size_t>(c)];
                const auto& yb = f.Y[static_cast<std::size_t>(c)];
                auto& dbuf = f.change[static_cast<std::size_t>(c)];
                dbuf.assign(n, {0.0, 0.0});
                for (std::size_t k = 0; k < n; ++k) {
                    const std::size_t kk = k < K ? k : n - k; // mirrored bin
                    if (!excluded[kk]) dbuf[k] = yb[k] - xb[k];
                }
                plan.inverse(dbuf);
            }
        }
    };
    const auto addUp = [&](std::size_t t, const Frame& f) {
        for (int c = 0; c < C; ++c) {
            const auto& Px = f.Px[static_cast<std::size_t>(c)];
            const auto& Py = f.Py[static_cast<std::size_t>(c)];
            for (std::size_t k = 0; k < K; ++k) {
                avgX[k] += Px[k];
                avgY[k] += Py[k];
            }
        }
        if (anyExcluded) {
            const long long start = static_cast<long long>(t * hop) - static_cast<long long>(n / 2);
            for (std::size_t i = 0; i < n; ++i) {
                const long long sidx = start + static_cast<long long>(i);
                if (sidx < 0 || sidx >= static_cast<long long>(N)) continue;
                winSum[static_cast<std::size_t>(sidx)] += win[i];
                for (std::size_t c = 0; c < static_cast<std::size_t>(C); ++c) dKept[c][static_cast<std::size_t>(sidx)] += f.change[c][i].real();
            }
        }
        if (C == 2) {
            const auto& X = f.X;
            const auto& Y = f.Y;
            for (std::size_t k = 0; k < K; ++k) {
                auto& g = st[static_cast<std::size_t>(binGroup[k])];
                g[0] += std::norm(X[0][k]);
                g[1] += std::norm(X[1][k]);
                g[2] += std::real(X[0][k] * std::conj(X[1][k]));
                g[3] += std::norm(Y[0][k]);
                g[4] += std::norm(Y[1][k]);
                g[5] += std::real(Y[0][k] * std::conj(Y[1][k]));
            }
        }
    };
    {
        const par::Share part(0.9);
        par::inOrder<Frame>(T, measure, addUp);
    }

    // phrases
    const double dur = static_cast<double>(N) / fs;
    const std::size_t P = std::max<std::size_t>(1, static_cast<std::size_t>(std::floor(dur / phraseSec + 0.5)));
    auto phraseOfFrame = [&](std::size_t t) {
        return std::min(P - 1, static_cast<std::size_t>(static_cast<double>(t * hop) / fs / phraseSec));
    };

    // whole-song bands
    std::vector<double> sx(B, 0.0), sy(B, 0.0);
    std::vector<std::size_t> keptBins(B, 0);
    for (std::size_t k = 0; k < K; ++k)
        if (binBand[k] >= 0 && !excluded[k]) ++keptBins[static_cast<std::size_t>(binBand[k])];
    for (std::size_t t = 0; t < T; ++t)
        for (std::size_t b = 0; b < B; ++b) { sx[b] += Ex[t * B + b]; sy[b] += Ey[t * B + b]; }
    double maxB = 0.0, totX = 0.0, totY = 0.0;
    for (std::size_t b = 0; b < B; ++b) maxB = std::max(maxB, sx[b]);
    S.bandDb.assign(B, kNaN);
    double worstBand = 0.0;
    double trX = 0.0, trY = 0.0;
    std::array<double, 3> gx{}, gy{};
    for (std::size_t b = 0; b < B; ++b) {
        const double c = S.bandHz[b];
        if (c < 40.0 || c > 16500.0 || keptBins[b] == 0) continue;
        totX += sx[b];
        totY += sy[b];
        const int grp = c < 250.0 ? 0 : c < 4000.0 ? 1 : 2;
        gx[static_cast<std::size_t>(grp)] += sx[b];
        gy[static_cast<std::size_t>(grp)] += sy[b];
        if (c >= 4000.0) { trX += sx[b]; trY += sy[b]; }
        if (sx[b] < 1e-5 * maxB) continue;
        S.bandDb[b] = ratioDb(sy[b], sx[b]);
        worstBand = std::max(worstBand, std::fabs(S.bandDb[b]));
    }
    (void)worstBand;
    S.trebleDb = trX > 1e-9 * totX ? ratioDb(trY, trX) : 0.0;
    const double allDb = ratioDb(totY, totX);
    for (std::size_t g = 0; g < 3; ++g) S.balanceDb[g] = gx[g] > 1e-6 * totX ? ratioDb(gy[g], gx[g]) - allDb : 0.0;

    // bands per phrase
    {
        std::vector<double> px(P * B, 0.0), py(P * B, 0.0), ptot(P, 0.0);
        for (std::size_t t = 0; t < T; ++t) {
            const std::size_t p = phraseOfFrame(t);
            for (std::size_t b = 0; b < B; ++b) {
                px[p * B + b] += Ex[t * B + b];
                py[p * B + b] += Ey[t * B + b];
                ptot[p] += Ex[t * B + b];
            }
        }
        const double meanP = std::accumulate(ptot.begin(), ptot.end(), 0.0) / static_cast<double>(P);
        for (std::size_t p = 0; p < P; ++p) {
            if (ptot[p] < 1e-3 * meanP) continue;
            double mb = 0.0;
            for (std::size_t b = 0; b < B; ++b) mb = std::max(mb, px[p * B + b]);
            for (std::size_t b = 0; b < B; ++b) {
                const double c = S.bandHz[b];
                if (c < 40.0 || c > 16500.0 || keptBins[b] == 0 || px[p * B + b] < 1e-4 * mb) continue;
                const double d = std::fabs(ratioDb(py[p * B + b], px[p * B + b]));
                if (d > S.bandPhraseDb) {
                    S.bandPhraseDb = d;
                    S.bandPhraseHz = c;
                    S.bandPhraseSec = static_cast<double>(p) * phraseSec;
                }
            }
        }
    }

    // harmonic / non-harmonic / synthesis
    const double HX = std::accumulate(hx.begin(), hx.end(), 0.0), HY = std::accumulate(hy.begin(), hy.end(), 0.0);
    const double NX = std::accumulate(nx.begin(), nx.end(), 0.0), NY = std::accumulate(ny.begin(), ny.end(), 0.0);
    double SY = std::accumulate(syn.begin(), syn.end(), 0.0);
    {
        // Steady new lines: peaks of the long-term average spectrum that the original's average spectrum does not have
        // (averaging lifts a steady tone out of the music around it).
        std::vector<char> lmask;
        std::vector<std::size_t> lpk;
        std::vector<double> lpre;
        tonalMask(avgY, lmask, lpre, &lpk);
        double lt = 0.0;
        std::vector<char> used(K, 0);
        for (std::size_t k : lpk) {
            if (excluded[k] || !(avgY[k] > 2.0 * avgX[k])) continue;
            for (std::size_t j = k - 2; j <= k + 2; ++j)
                if (!used[j]) { lt += std::max(0.0, avgY[j] - avgX[j]); used[j] = 1; }
        }
        SY = std::max(SY, lt);
    }
    const double ALL = HX + NX;
    S.harmonicDb = HX > 1e-4 * ALL ? ratioDb(HY, HX) : kNaN;
    S.nonHarmonicDb = NX > 1e-4 * ALL ? ratioDb(NY, NX) : kNaN;
    S.synthesisDbReSong = ALL > 0.0 ? toDb(SY / ALL) : -400.0;

    // transients: 2 ms RMS envelope in 1 ms steps (summed over channels); onset strength = rise over the previous 3 ms.
    // Onsets of the original: local maxima of the rise in its top 2% and above 3x its median. The candidate's rise is
    // taken as its largest within +-2 ms of each onset.
    {
        const std::size_t step = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.001 * fs)));
        const std::size_t M = N / step;
        std::vector<double> ex(M, 0.0), ey(M, 0.0);
        for (int c = 0; c < C; ++c) {
            const auto& xc = ref.channel(c);
            const auto& yc = cand.channel(c);
            for (std::size_t m = 0; m < M; ++m) {
                const std::size_t a0 = m * step, b0 = std::min(N, a0 + 2 * step);
                double sx2 = 0.0, sy2 = 0.0;
                for (std::size_t i = a0; i < b0; ++i) { sx2 += xc[i] * xc[i]; sy2 += yc[i] * yc[i]; }
                ex[m] += sx2 / static_cast<double>(b0 - a0);
                ey[m] += sy2 / static_cast<double>(b0 - a0);
            }
        }
        std::vector<double> rx(M, 0.0), ry(M, 0.0);
        for (std::size_t m = 3; m < M; ++m) {
            rx[m] = std::max(0.0, std::sqrt(ex[m]) - std::sqrt(ex[m - 3]));
            ry[m] = std::max(0.0, std::sqrt(ey[m]) - std::sqrt(ey[m - 3]));
        }
        std::vector<double> sorted(rx.begin(), rx.end());
        std::sort(sorted.begin(), sorted.end());
        const double med = sorted.empty() ? 0.0 : sorted[sorted.size() / 2];
        const double top = sorted.empty() ? 0.0 : sorted[static_cast<std::size_t>(0.98 * static_cast<double>(sorted.size() - 1))];
        const double gate = std::max(3.0 * med, top);
        double ox = 0.0, oy = 0.0;
        std::vector<double> pxs(P, 0.0), pys(P, 0.0);
        std::vector<std::size_t> pc(P, 0);
        for (std::size_t m = 4; m + 3 < M; ++m) {
            if (!(rx[m] >= gate && rx[m] > 0.0 && rx[m] >= rx[m - 1] && rx[m] > rx[m + 1])) continue;
            double yr = 0.0;
            for (std::size_t j = m - 2; j <= m + 2; ++j) yr = std::max(yr, ry[j]);
            ++S.onsetFrames;
            ox += rx[m];
            oy += yr;
            const std::size_t p = std::min(P - 1, static_cast<std::size_t>(static_cast<double>(m * step) / fs / phraseSec));
            pxs[p] += rx[m];
            pys[p] += yr;
            ++pc[p];
        }
        // amplitude rises -> dB (20 log10)
        S.transientDb = ox > 0.0 ? 2.0 * ratioDb(oy, ox) : 0.0;
        for (std::size_t p = 0; p < P; ++p) {
            if (pc[p] < 3) continue;
            const double d = 2.0 * ratioDb(pys[p], pxs[p]);
            if (d < S.transientPhraseDb) {
                S.transientPhraseDb = d;
                S.transientPhraseSec = static_cast<double>(p) * phraseSec;
            }
        }
    }

    // stereo
    if (C == 2) {
        S.stereo = true;
        double tot = 0.0;
        for (const auto& g : st) tot += g[0] + g[1];
        for (const auto& g : st) {
            if (g[0] + g[1] < 1e-6 * tot) continue;
            const double Mx = g[0] + g[1] + 2.0 * g[2], Sx = g[0] + g[1] - 2.0 * g[2];
            const double My = g[3] + g[4] + 2.0 * g[5], Sy = g[3] + g[4] - 2.0 * g[5];
            const double eps = 1e-6 * (g[0] + g[1]);
            const double w = ratioDb((std::max(Sy, 0.0) + eps) / (std::max(My, 0.0) + eps), (std::max(Sx, 0.0) + eps) / (std::max(Mx, 0.0) + eps));
            S.stereoWidthDb = std::max(S.stereoWidthDb, std::fabs(w));
            const double cx = g[2] / std::sqrt(std::max(g[0] * g[1], 1e-300));
            const double cy = g[5] / std::sqrt(std::max(g[3] * g[4], 1e-300));
            S.stereoCorr = std::max(S.stereoCorr, std::fabs(cy - cx));
        }
    }

    // phase
    {
        const double num = std::accumulate(phN.begin(), phN.end(), 0.0), den = std::accumulate(phD.begin(), phD.end(), 0.0);
        S.phaseDeg = den > 0.0 ? std::sqrt(num / den) * 180.0 / std::numbers::pi : 0.0;
        std::vector<double> pn(P, 0.0), pd(P, 0.0);
        for (std::size_t t = 0; t < T; ++t) {
            pn[phraseOfFrame(t)] += phN[t];
            pd[phraseOfFrame(t)] += phD[t];
        }
        for (std::size_t p = 0; p < P; ++p) {
            if (!(pd[p] > 0.01 * den / static_cast<double>(P))) continue;
            const double d = std::sqrt(pn[p] / pd[p]) * 180.0 / std::numbers::pi;
            if (d > S.phasePhraseDeg) {
                S.phasePhraseDeg = d;
                S.phasePhraseSec = static_cast<double>(p) * phraseSec;
            }
        }
    }

    // loudness, phrase loudness, loudness range
    {
        double binSec = 0.1;
        const auto bx = kWeightedBins(ref, binSec), by = kWeightedBins(cand, binSec);
        S.loudnessRef = gatedLoudness(bx, 0, bx.size());
        S.loudnessCand = gatedLoudness(by, 0, by.size());
        S.rangeRef = rangeFromBins(bx);
        S.rangeCand = rangeFromBins(by);
        const double songD = S.loudnessCand - S.loudnessRef;
        const std::size_t perPhrase = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(phraseSec / binSec)));
        for (std::size_t p = 0; p < P; ++p) {
            const std::size_t a = p * perPhrase, b = p + 1 == P ? bx.size() : std::min(bx.size(), (p + 1) * perPhrase);
            if (a >= b) continue;
            double mx = 0.0, my = 0.0;
            for (std::size_t i = a; i < b; ++i) { mx += bx[i]; my += by[i]; }
            const double lx = blockLoudness(mx / static_cast<double>(b - a)), ly = blockLoudness(my / static_cast<double>(b - a));
            if (lx < -70.0 || lx < S.loudnessRef - 20.0) continue;
            const double d = std::fabs((ly - lx) - songD);
            if (d > S.loudnessPhraseLu) {
                S.loudnessPhraseLu = d;
                S.loudnessPhraseSec = static_cast<double>(p) * phraseSec;
            }
        }
    }

    // vocal band (315 Hz - 4 kHz bands): envelope correlation and modulation depth
    {
        double wsum = 0.0, csum = 0.0, ssum = 0.0;
        for (std::size_t b = 0; b < B; ++b) {
            const double c = S.bandHz[b];
            if (c < 300.0 || c > 4100.0) continue;
            double mxE = 0.0;
            for (std::size_t t = 0; t < T; ++t) mxE = std::max(mxE, static_cast<double>(Ex[t * B + b]));
            if (!(mxE > 0.0) || keptBins[b] == 0 || sx[b] < 1e-5 * maxB) continue;
            const double floor = 1e-5 * mxE;
            std::vector<double> lx, ly;
            for (std::size_t t = 0; t < T; ++t) {
                if (Ex[t * B + b] < floor) continue;
                lx.push_back(10.0 * std::log10(Ex[t * B + b] + floor));
                ly.push_back(10.0 * std::log10(std::max(0.0f, Ey[t * B + b]) + floor));
            }
            if (lx.size() < 8) continue;
            const double n2 = static_cast<double>(lx.size());
            const double mxv = std::accumulate(lx.begin(), lx.end(), 0.0) / n2, myv = std::accumulate(ly.begin(), ly.end(), 0.0) / n2;
            double vx = 0.0, vy = 0.0, cxy = 0.0;
            for (std::size_t i = 0; i < lx.size(); ++i) {
                vx += (lx[i] - mxv) * (lx[i] - mxv);
                vy += (ly[i] - myv) * (ly[i] - myv);
                cxy += (lx[i] - mxv) * (ly[i] - myv);
            }
            if (!(vx > 1e-12)) continue;
            const double corr = vy > 1e-12 ? cxy / std::sqrt(vx * vy) : 0.0;
            const double w = sx[b];
            wsum += w;
            csum += w * corr;
            ssum += w * (std::sqrt(vx / n2) - std::sqrt(vy / n2));
        }
        if (wsum > 0.0) {
            S.vocalEnvelopeLoss = std::max(0.0, 1.0 - csum / wsum);
            S.vocalSmoothingDb = ssum / wsum;
        }
    }

    // samples and events: change against the original's local level (50 ms RMS, centred)
    {
        const std::size_t L = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.05 * fs)));
        const std::size_t gapMax = static_cast<std::size_t>(std::lround(0.005 * fs));
        double songMs = 0.0;
        for (int c = 0; c < C; ++c)
            for (double v : ref.channel(c)) songMs += v * v;
        songMs /= static_cast<double>(N) * static_cast<double>(C);
        std::size_t changed = 0, longest = 0, events = 0, longestAt = 0;
        int longestCh = 0;
        const auto close = [&](int c, std::size_t from, std::size_t to) { // a run ended: [from, to)
            if (to - from > longest) { longest = to - from; longestAt = from; longestCh = c; }
        };
        double dE = 0.0;
        for (int c = 0; c < C; ++c) {
            const auto& xc = ref.channel(c);
            const auto& yc = cand.channel(c);
            std::vector<double> pre2(N + 1, 0.0);
            for (std::size_t i = 0; i < N; ++i) pre2[i + 1] = pre2[i] + xc[i] * xc[i];
            bool inRun = false;
            std::size_t runStart = 0, lastHit = 0;
            for (std::size_t i = 0; i < N; ++i) {
                const double d = anyExcluded ? (winSum[i] > 1e-6 ? dKept[static_cast<std::size_t>(c)][i] / winSum[i] : 0.0) : yc[i] - xc[i];
                const double dFull = yc[i] - xc[i];
                dE += dFull * dFull;
                const std::size_t a = i >= L / 2 ? i - L / 2 : 0, b = std::min(N, i + L / 2 + 1);
                const double ms = std::max((pre2[b] - pre2[a]) / static_cast<double>(b - a), 1e-6 * songMs + 1e-24);
                const bool hit = d * d > 0.1 * ms; // more than -10 dB re the local level: the sample was largely replaced
                if (hit) {
                    ++changed;
                    if (!inRun) { inRun = true; runStart = i; ++events; }
                    lastHit = i;
                } else if (inRun && i - lastHit > gapMax) {
                    close(c, runStart, lastHit + 1);
                    inRun = false;
                }
            }
            if (inRun) close(c, runStart, lastHit + 1);
        }
        S.sampleChangePct = 100.0 * static_cast<double>(changed) / (static_cast<double>(N) * static_cast<double>(C));
        S.longestEventMs = 1000.0 * static_cast<double>(longest) / fs;
        S.longestEventSec = static_cast<double>(longestAt) / fs;
        if (longest > 0) S.longestEventWhat = whatWasDone(ref.channel(longestCh), cand.channel(longestCh), longestAt, longest, fs);
        S.events = events;
        S.changeDbReSong = toDb(dE / std::max(songMs * static_cast<double>(N) * static_cast<double>(C), 1e-300));
    }
    return S;
}

// ------------------------------------------------------------------ budget

CorrectionBudget::CorrectionBudget(const AudioBuffer& original, Limits limits) : x_(original), limits_(limits) {}

Report CorrectionBudget::build(const PairStats& s, const std::vector<StageCharge>& hist) const {
    const Limits& L = limits_;
    Report R;
    auto add = [&](std::size_t specIdx, double measured, double limit, bool applicable, std::string where, bool dbSpend = false) {
        const ItemSpec& sp = kSpecs[specIdx];
        Item it;
        it.id = sp.id;
        it.name = sp.name;
        it.rule = sp.rule;
        it.scale = sp.scale;
        it.unit = sp.unit;
        it.measured = measured;
        it.limit = limit;
        it.applicable = applicable && std::isfinite(measured);
        if (it.applicable) {
            it.spent = dbSpend ? std::pow(10.0, (measured - limit) / 10.0) : (limit > 0.0 ? measured / limit : (measured > 0.0 ? 1e9 : 0.0));
            it.pass = dbSpend ? measured <= limit : measured <= limit + 1e-12;
        }
        it.where = std::move(where);
        char b[400];
        if (!it.applicable) {
            std::snprintf(b, sizeof b, "%s: not judged (nothing to measure)", sp.name);
        } else if (dbSpend) {
            std::snprintf(b, sizeof b, "%s: %.1f %s (limit %.0f) - %.0f%% of budget%s%s%s", sp.name, measured < -399.0 ? -400.0 : measured,
                          sp.unit, limit, 100.0 * it.spent, it.where.empty() ? "" : ", ", it.where.c_str(), it.pass ? "" : " - OVER BUDGET");
        } else {
            std::snprintf(b, sizeof b, "%s: %.3g %s (limit %.3g) - %.0f%% of budget%s%s%s", sp.name, measured, sp.unit, limit, 100.0 * it.spent,
                          it.where.empty() ? "" : ", ", it.where.c_str(), it.pass ? "" : " - OVER BUDGET");
        }
        it.text = b;
        R.items.push_back(std::move(it));
    };
    char w[240];
    add(0, s.sampleChangePct, L.sampleChangeShare, true, "");
    if (s.longestEventMs > 0.0) {
        const int m = static_cast<int>(s.longestEventSec / 60.0);
        std::snprintf(w, sizeof w, "at %d:%05.2f (%s), %zu change runs", m, s.longestEventSec - 60.0 * m, s.longestEventWhat.c_str(), s.events);
    } else {
        std::snprintf(w, sizeof w, "%zu change runs", s.events);
    }
    add(1, s.longestEventMs, L.longestEventMs, true, w);
    double worst = 0.0, worstHz = 0.0;
    bool anyBand = false;
    for (std::size_t b = 0; b < s.bandDb.size(); ++b)
        if (std::isfinite(s.bandDb[b])) {
            anyBand = true;
            if (std::fabs(s.bandDb[b]) > worst) { worst = std::fabs(s.bandDb[b]); worstHz = s.bandHz[b]; }
        }
    std::snprintf(w, sizeof w, "worst near %.0f Hz", worstHz);
    add(2, worst, L.bandDb, anyBand, worst > 0.0 ? w : "");
    std::snprintf(w, sizeof w, "worst near %.0f Hz at %s", s.bandPhraseHz, fmtSec(s.bandPhraseSec).c_str());
    add(3, s.bandPhraseDb, L.bandPhraseDb, anyBand, s.bandPhraseDb > 0.0 ? w : "");
    add(4, std::max(0.0, -s.trebleDb), L.trebleCutDb, true, "");
    double bal = 0.0;
    const char* balName[3] = {"low", "mid", "high"};
    std::size_t bi = 0;
    for (std::size_t g = 0; g < 3; ++g)
        if (std::fabs(s.balanceDb[g]) > bal) { bal = std::fabs(s.balanceDb[g]); bi = g; }
    add(5, bal, L.balanceDb, true, bal > 0.0 ? std::string(balName[bi]) + " range" : "");
    add(6, std::fabs(s.harmonicDb), L.harmonicDb, std::isfinite(s.harmonicDb), "");
    add(7, std::fabs(s.nonHarmonicDb), L.nonHarmonicDb, std::isfinite(s.nonHarmonicDb), "");
    add(8, s.synthesisDbReSong, L.synthesisDbReSong, true, "", true);
    std::snprintf(w, sizeof w, "%zu onsets", s.onsetFrames);
    add(9, std::max(0.0, -s.transientDb), L.transientDb, s.onsetFrames > 0, w);
    std::snprintf(w, sizeof w, "worst at %s", fmtSec(s.transientPhraseSec).c_str());
    add(10, std::max(0.0, -s.transientPhraseDb), L.transientPhraseDb, s.onsetFrames > 0, s.transientPhraseDb < 0.0 ? w : "");
    add(11, s.stereoWidthDb, L.stereoWidthDb, s.stereo, "");
    add(12, s.stereoCorr, L.stereoCorr, s.stereo, "");
    add(13, s.phaseDeg, L.phaseDeg, true, "");
    std::snprintf(w, sizeof w, "worst at %s", fmtSec(s.phasePhraseSec).c_str());
    add(14, s.phasePhraseDeg, L.phasePhraseDeg, true, s.phasePhraseDeg > 0.0 ? w : "");
    std::snprintf(w, sizeof w, "%.1f -> %.1f LUFS", s.loudnessRef, s.loudnessCand);
    add(15, std::fabs(s.loudnessCand - s.loudnessRef), L.loudnessLu, s.loudnessRef > -70.0, w);
    std::snprintf(w, sizeof w, "worst at %s", fmtSec(s.loudnessPhraseSec).c_str());
    add(16, s.loudnessPhraseLu, L.loudnessPhraseLu, s.loudnessRef > -70.0, s.loudnessPhraseLu > 0.0 ? w : "");
    std::snprintf(w, sizeof w, "LRA %.1f -> %.1f LU", s.rangeRef, s.rangeCand);
    add(17, std::fabs(s.rangeCand - s.rangeRef), L.rangeLu, s.loudnessRef > -70.0, w);
    add(18, s.vocalEnvelopeLoss, L.vocalEnvelopeLoss, true, "");
    add(19, std::max(0.0, s.vocalSmoothingDb), L.vocalSmoothingDb, true, "");
    std::string tw, sw;
    int nt = 0, ns = 0;
    for (const auto& h : hist) {
        if (h.trebleCut) { ++nt; tw += (tw.empty() ? "" : ", ") + h.id; }
        if (h.synthesis) { ++ns; sw += (sw.empty() ? "" : ", ") + h.id; }
    }
    add(20, nt, L.maxTrebleCutStages, true, tw);
    add(21, ns, L.maxSynthesisStages, true, sw);
    for (const auto& it : R.items) {
        if (!it.applicable) continue;
        if (!it.pass) R.pass = false;
        if (it.spent > R.worstSpent) { R.worstSpent = it.spent; R.worstId = it.id; }
    }
    std::ostringstream o;
    char b[200];
    if (R.pass) std::snprintf(b, sizeof b, "Correction budget kept: every item within its limit (most used: %s at %.0f%%).", R.worstId.c_str(), 100.0 * R.worstSpent);
    else {
        std::string over;
        for (const auto& it : R.items)
            if (it.applicable && !it.pass) over += (over.empty() ? "" : ", ") + it.id;
        std::snprintf(b, sizeof b, "Correction budget EXCEEDED: %s.", over.c_str());
    }
    R.text = b;
    R.longestSec = s.longestEventSec;
    R.longestMs = s.longestEventMs;
    R.longestWhat = s.longestEventWhat;
    return R;
}

Report CorrectionBudget::measure(const AudioBuffer& candidate) const {
    auto s = comparePair(x_, candidate, limits_.phraseSec, allowed_);
    if (s && s->longestEventMs > 0.0) { // call an S sound by its name
        const auto from = static_cast<std::size_t>(std::llround(s->longestEventSec * x_.sampleRate())), to = from + static_cast<std::size_t>(std::llround(s->longestEventMs * 1e-3 * x_.sampleRate()));
        const std::string generic = "top end ";
        for (const auto& [a, b] : sSounds_)
            if (a < to && from < b && s->longestEventWhat.rfind(generic, 0) == 0) { s->longestEventWhat = "an S sound " + s->longestEventWhat.substr(generic.size()); break; }
    }
    if (!s) {
        Report r;
        r.pass = false;
        r.text = "Correction budget: " + s.error();
        return r;
    }
    return build(*s, history_);
}

Spending spend(const AudioBuffer& original, const AudioBuffer& restored, const Basis& basis) {
    Spending S;
    S.credited = basis.onPurpose.channels() > 0 && basis.onPurpose.sameShape(restored);
    const auto measure = [&](const AudioBuffer& song) {
        CorrectionBudget b(original, basis.limits);
        for (const auto& h : basis.history) b.commit(h);
        b.nameSSounds(basis.sSounds);
        return b.measure(song);
    };
    if (!S.credited) {
        S.counted = measure(restored);
        S.whole = S.counted;
        return S;
    }
    par::together({[&] {
                       AudioBuffer rest = restored;
                       for (int c = 0; c < rest.channels(); ++c)
                           for (std::size_t n = 0; n < rest.frames(); ++n) rest.channel(c)[n] -= basis.onPurpose.channel(c)[n];
                       S.counted = measure(rest);
                   },
                   [&] { S.whole = measure(restored); }});
    std::string over;
    for (const auto& it : S.whole.items) {
        if (!it.applicable || it.pass) continue;
        char t[160];
        std::snprintf(t, sizeof t, "%s%s %.0f%%", over.empty() ? "" : ", ", it.name.c_str(), 100.0 * it.spent);
        over += t;
    }
    if (S.whole.longestMs <= 0.0 && over.empty()) return S; // too small a change to have a longest piece: nothing to tell
    char b[400];
    std::snprintf(b, sizeof b, "The limits are for side effects; what a repair does on purpose is not held against it. With that counted in too, the longest single change is %.0f ms at %s (%s)",
                  S.whole.longestMs, fmtSec(S.whole.longestSec).c_str(), S.whole.longestWhat.c_str());
    S.note = b + (over.empty() ? std::string(", and every item is still within its limit.") : "; over the limit then: " + over + ".");
    return S;
}

StageReport CorrectionBudget::evaluateStage(const std::string& id, const AudioBuffer& before, const AudioBuffer& after, const HzRanges& allowedHz) const {
    StageReport sr;
    sr.charge.id = id;
    sr.charge.allowedHz = allowedHz;
    HzRanges excl = allowed_;
    excl.insert(excl.end(), allowedHz.begin(), allowedHz.end());
    auto st = comparePair(before, after, limits_.phraseSec, excl);
    if (!st) {
        sr.report.pass = false;
        sr.report.text = "Correction budget: " + st.error();
        return sr;
    }
    sr.charge.stageTrebleDb = st->trebleDb;
    sr.charge.stageSynthesisDbReSong = st->synthesisDbReSong;
    sr.charge.trebleCut = st->trebleDb < -limits_.stageTrebleCutDb;
    sr.charge.synthesis = st->synthesisDbReSong > limits_.stageSynthesisDbReSong;
    auto cum = comparePair(x_, after, limits_.phraseSec, excl);
    if (!cum) {
        sr.report.pass = false;
        sr.report.text = "Correction budget: " + cum.error();
        return sr;
    }
    auto hist = history_;
    hist.push_back(sr.charge);
    sr.report = build(*cum, hist);
    return sr;
}

std::vector<OverlapFinding> findOverlaps(const residual::CorrectionLedger& ledger) {
    std::vector<OverlapFinding> out;
    const auto& stages = ledger.stages();
    auto rec = [&](int idx) -> const residual::StageRecord* {
        for (const auto& s : stages)
            if (s.index == idx) return &s;
        return nullptr;
    };
    for (const auto& c : ledger.conflicts()) {
        const auto* a = rec(c.stageA);
        const auto* b = rec(c.stageB);
        if (!a || !b) continue;
        OverlapFinding f;
        f.stageA = c.stageA;
        f.stageB = c.stageB;
        f.idA = a->id;
        f.idB = b->id;
        f.kind = c.kind;
        f.sharedTileFraction = c.sharedTileFraction;
        f.repeatedShare = std::clamp(std::pow(10.0, (c.energyDbReInput - b->residualDbReInput) / 10.0), 0.0, 1.0);
        f.beneficial = f.repeatedShare <= 0.5;
        char t[400];
        std::snprintf(t, sizeof t, "%s %s %s in %.1f%% of the places it acted; %.0f%% of %s's change is there: %s", b->id.c_str(),
                      c.kind == residual::ConflictKind::Undo ? "partly undid" : "cut again what", a->id.c_str(), 100.0 * c.sharedTileFraction,
                      100.0 * f.repeatedShare, b->id.c_str(),
                      f.beneficial ? "the combination still adds mostly new work" : "combined processing not beneficial (mostly repeated or undone work)");
        f.text = t;
        out.push_back(std::move(f));
    }
    return out;
}

std::expected<Audit, std::string> auditLedger(const residual::CorrectionLedger& ledger, const Limits& limits) {
    Audit A;
    CorrectionBudget bud(ledger.original(), limits);
    AudioBuffer y = ledger.original();
    for (const auto& s : ledger.stages()) {
        const AudioBuffer r = ledger.stageResidual(s.index);
        AudioBuffer after = y;
        for (int c = 0; c < after.channels(); ++c)
            for (std::size_t i = 0; i < after.frames(); ++i) after.channel(c)[i] += r.channel(c)[i];
        auto sr = bud.evaluateStage(s.id, y, after);
        bud.commit(sr.charge);
        A.stages.push_back(std::move(sr));
        y = std::move(after);
    }
    A.final = bud.measure(y);
    A.overlaps = findOverlaps(ledger);
    std::ostringstream o;
    o << "HEM CORRECTION BUDGET AUDIT (" << ledger.stages().size() << " stages, judged against the untouched original)\n";
    for (const auto& sr : A.stages) {
        char b[300];
        std::snprintf(b, sizeof b, "  after %-12s %s  [stage: top end %+.2f dB%s%s]\n", sr.charge.id.c_str(), sr.report.text.c_str(), sr.charge.stageTrebleDb,
                      sr.charge.trebleCut ? ", counts as a treble cut" : "", sr.charge.synthesis ? ", adds new tonal content" : "");
        o << b;
    }
    o << toPlainText(A.final);
    if (!A.overlaps.empty()) {
        o << "Overlapping work:\n";
        for (const auto& f : A.overlaps) o << "  " << f.text << "\n";
    }
    A.text = o.str();
    return A;
}

GuardResult guard(const AudioBuffer& original, const AudioBuffer& candidate, const Limits& limits) {
    GuardResult G;
    CorrectionBudget bud(original, limits);
    std::ostringstream o;
    for (double k : {1.0, 0.7, 0.5, 0.35, 0.25}) {
        AudioBuffer t = original;
        if (k == 1.0) t = candidate;
        else
            for (int c = 0; c < t.channels(); ++c)
                for (std::size_t i = 0; i < t.frames(); ++i) t.channel(c)[i] += k * (candidate.channel(c)[i] - original.channel(c)[i]);
        Report r = bud.measure(t);
        char b[300];
        std::snprintf(b, sizeof b, "  %3.0f%% of the change: %s\n", 100.0 * k, r.text.c_str());
        o << b;
        if (r.pass) {
            G.audio = std::move(t);
            G.scale = k;
            G.report = std::move(r);
            G.text = (k == 1.0 ? "Correction budget: kept as is.\n" : "Correction budget: backed off.\n") + o.str();
            return G;
        }
    }
    G.audio = original;
    G.scale = 0.0;
    G.report = bud.measure(original);
    G.text = "Correction budget: every strength went over budget, the original was kept.\n" + o.str();
    return G;
}

std::string toPlainText(const Report& r) {
    std::ostringstream o;
    o << r.text << "\n";
    for (const auto& it : r.items) {
        o << "  [" << (!it.applicable ? "--" : it.pass ? "ok" : "OVER") << "] " << it.text;
        if (!it.rule.empty()) o << "  (" << it.rule << ")";
        o << "  [" << toString(it.scale) << "]\n";
    }
    return o.str();
}

std::string toJson(const Report& r) {
    std::ostringstream o;
    o << "{\"pass\":" << (r.pass ? "true" : "false") << ",\"worst\":\"" << jsonEscape(r.worstId) << "\",\"worstSpent\":" << num(r.worstSpent)
      << ",\"text\":\"" << jsonEscape(r.text) << "\",\"items\":[";
    for (std::size_t i = 0; i < r.items.size(); ++i) {
        const auto& it = r.items[i];
        o << (i ? "," : "") << "{\"id\":\"" << it.id << "\",\"name\":\"" << jsonEscape(it.name) << "\",\"rule\":\"" << jsonEscape(it.rule)
          << "\",\"scale\":\"" << toString(it.scale) << "\",\"unit\":\"" << jsonEscape(it.unit) << "\",\"measured\":" << num(it.measured)
          << ",\"limit\":" << num(it.limit) << ",\"spent\":" << num(it.spent) << ",\"applicable\":" << (it.applicable ? "true" : "false")
          << ",\"pass\":" << (it.pass ? "true" : "false") << ",\"where\":\"" << jsonEscape(it.where) << "\"}";
    }
    o << "]}";
    return o.str();
}

std::string toPlainText(const Audit& a) { return a.text; }

std::string toJson(const Audit& a) {
    std::ostringstream o;
    o << "{\"stages\":[";
    for (std::size_t i = 0; i < a.stages.size(); ++i) {
        const auto& s = a.stages[i];
        o << (i ? "," : "") << "{\"id\":\"" << jsonEscape(s.charge.id) << "\",\"stageTrebleDb\":" << num(s.charge.stageTrebleDb)
          << ",\"trebleCut\":" << (s.charge.trebleCut ? "true" : "false") << ",\"stageSynthesisDbReSong\":" << num(s.charge.stageSynthesisDbReSong)
          << ",\"synthesis\":" << (s.charge.synthesis ? "true" : "false") << ",\"cumulative\":" << toJson(s.report) << "}";
    }
    o << "],\"final\":" << toJson(a.final) << ",\"overlaps\":[";
    for (std::size_t i = 0; i < a.overlaps.size(); ++i) {
        const auto& f = a.overlaps[i];
        o << (i ? "," : "") << "{\"stageA\":\"" << jsonEscape(f.idA) << "\",\"stageB\":\"" << jsonEscape(f.idB) << "\",\"kind\":\""
          << (f.kind == residual::ConflictKind::Undo ? "undo" : "repeat") << "\",\"sharedTileFraction\":" << num(f.sharedTileFraction)
          << ",\"repeatedShare\":" << num(f.repeatedShare) << ",\"beneficial\":" << (f.beneficial ? "true" : "false") << ",\"text\":\""
          << jsonEscape(f.text) << "\"}";
    }
    o << "]}";
    return o.str();
}

} // namespace cw::budget
