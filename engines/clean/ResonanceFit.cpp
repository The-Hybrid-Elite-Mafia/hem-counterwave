#include "engines/clean/ResonanceFit.h"

#include "core/numerics/Fft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>

namespace cw::clean {
namespace {

constexpr double kFloorPercentile = 0.20; // the level exceeded in 80% of the frames
constexpr double kOctaveSpan = 1.26;      // +-1/3 octave for the smoothed shape
constexpr double kCandidateDb = 6.0;      // a bump must stand this far out to be fitted at all
constexpr double kRowDb = 3.0;            // a wide bump this high counts as a neighbour in a row of partials
constexpr double kMinPeakDb = 9.0;        // boost a resonance must have (the lightest QA case is 12 dB; lines of the
                                          // QA vocal stem reached 8.9 and 9.3 dB with a fit error of 1.9 dB)
constexpr double kMaxFitErrorDb = 1.75;   // fitted curve to measured bump, rms over +-3 widths (real ones: 1.3-1.6)
constexpr double kMinWidthHz = 24.0;      // a held note is a line a few Hz wide
constexpr double kMinQ = 8.0, kMaxQ = 200.0;
constexpr double kQuarterSlackDb = 6.0;   // each quarter of the song must show the bump within this of the fit
constexpr std::size_t kMaxFrames = 384;   // frames kept for the floor spectrum (evenly spread over the song)
constexpr std::size_t kMaxFound = 3;
constexpr double kQuietPercentile = 0.05; // "the quietest moments"
constexpr double kMaxComeAndGoDb = 10.0;  // average level over floor level of the sound around the bump (steady noise: 6.5;
                                          // measured: 7.7-8.7 on full mixes, 11.5-26 on a bare voice)
constexpr double kMaxSideStepDb = 12.0;   // floor level below the bump against floor level above it
constexpr std::size_t kLineBins = 8;      // half width of the running median that thins lines out (17 bins, about 25 Hz)
constexpr double kSilenceGate = 1e-3;     // frames 30 dB under the median frame are not counted

struct Frames {
    std::size_t count = 0, bins = 0, firstBin = 0;
    double binHz = 0.0;
    std::vector<float> power; // frame-major, bins [firstBin, firstBin + bins)
};

Frames analyse(const AudioBuffer& in, std::size_t n) {
    Frames f;
    const std::size_t N = in.frames();
    const double fs = in.sampleRate();
    f.binHz = fs / static_cast<double>(n);
    f.firstBin = static_cast<std::size_t>(700.0 / f.binHz);
    const std::size_t lastBin = std::min(n / 2 - 1, static_cast<std::size_t>(std::min(15000.0, 0.45 * fs) / f.binHz));
    f.bins = lastBin - f.firstBin + 1;
    std::size_t hop = n / 4;
    std::size_t count = (N - n) / hop + 1;
    if (count > kMaxFrames) {
        hop = (N - n) / (kMaxFrames - 1);
        count = kMaxFrames;
    }
    f.count = count;
    f.power.resize(count * f.bins);
    const auto w = fft::hann(n);
    std::vector<std::complex<double>> X(n);
    const double norm = 1.0 / static_cast<double>(std::max(1, in.channels()));
    for (std::size_t t = 0; t < count; ++t) {
        const std::size_t s = t * hop;
        for (std::size_t i = 0; i < n; ++i) {
            double v = 0.0;
            for (int c = 0; c < in.channels(); ++c) v += in.channel(c)[s + i];
            X[i] = v * norm * w[i];
        }
        fft::forward(X);
        for (std::size_t k = 0; k < f.bins; ++k) f.power[t * f.bins + k] = static_cast<float>(std::norm(X[f.firstBin + k]));
    }
    // Silence says nothing about a resonance: frames more than 30 dB under the song's usual level (a gap, a fade,
    // digital silence before the first note) are left out of the statistic.
    std::vector<double> level(count, 0.0);
    for (std::size_t t = 0; t < count; ++t)
        for (std::size_t k = 0; k < f.bins; ++k) level[t] += static_cast<double>(f.power[t * f.bins + k]);
    std::vector<double> sorted = level;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count / 2), sorted.end());
    const double gate = kSilenceGate * sorted[count / 2];
    std::size_t kept = 0;
    for (std::size_t t = 0; t < count; ++t) {
        if (!(level[t] > gate)) continue;
        if (kept != t) std::copy_n(f.power.begin() + static_cast<std::ptrdiff_t>(t * f.bins), f.bins, f.power.begin() + static_cast<std::ptrdiff_t>(kept * f.bins));
        ++kept;
    }
    f.count = kept;
    f.power.resize(kept * f.bins);
    return f;
}

// Per bin, the level at the given percentile over frames [t0, t1).
std::vector<double> floorSpectrum(const Frames& f, std::size_t t0, std::size_t t1, double percentile = kFloorPercentile) {
    std::vector<double> out(f.bins, 0.0);
    std::vector<float> col(t1 - t0);
    if (col.empty()) return out;
    const auto q = static_cast<std::ptrdiff_t>(percentile * static_cast<double>(col.size() - 1));
    for (std::size_t k = 0; k < f.bins; ++k) {
        for (std::size_t t = t0; t < t1; ++t) col[t - t0] = f.power[t * f.bins + k];
        std::nth_element(col.begin(), col.begin() + q, col.end());
        out[k] = static_cast<double>(col[static_cast<std::size_t>(q)]);
    }
    return out;
}

// dB by which each bin of the floor spectrum stands above its own smoothed shape (median over +-1/3 octave),
// with thin lines removed.
std::vector<double> excessDb(const Frames& f, const std::vector<double>& floor) {
    std::vector<double> d(f.bins, 0.0), win;
    for (std::size_t k = 0; k < f.bins; ++k) {
        const double centre = static_cast<double>(f.firstBin + k);
        const auto lo = static_cast<std::size_t>(std::max(static_cast<double>(f.firstBin), centre / kOctaveSpan)) - f.firstBin;
        const auto hi = std::min(f.bins - 1, static_cast<std::size_t>(centre * kOctaveSpan) - f.firstBin);
        win.clear();
        for (std::size_t j = lo; j <= hi; j += 2) win.push_back(floor[j]);
        const auto mid = win.begin() + static_cast<std::ptrdiff_t>(win.size() / 2);
        std::nth_element(win.begin(), mid, win.end());
        d[k] = 10.0 * std::log10(std::max(floor[k], 1e-300) / std::max(*mid, 1e-300));
    }
    // Thin lines out. A steady note that returns all through the song (a riff on the same strings, a drone) leaves
    // lines a few Hz wide standing on the floor spectrum; a resonance is tens of Hz wide. A running median over
    // kLineBins bins removes the first and keeps the second.
    std::vector<double> out(f.bins, 0.0);
    for (std::size_t k = 0; k < f.bins; ++k) {
        const std::size_t lo = k >= kLineBins ? k - kLineBins : 0, hi = std::min(f.bins - 1, k + kLineBins);
        win.assign(d.begin() + static_cast<std::ptrdiff_t>(lo), d.begin() + static_cast<std::ptrdiff_t>(hi) + 1);
        const auto mid = win.begin() + static_cast<std::ptrdiff_t>(win.size() / 2);
        std::nth_element(win.begin(), mid, win.end());
        out[k] = *mid;
    }
    return out;
}

// The boost of a two-pole resonance of peak power gain G (linear), x = 2 (f - centre) / width.
double resonanceDb(double G, double x) { return 10.0 * std::log10((G + x * x) / (1.0 + x * x)); }

// Fits centre, width and boost to the bump whose top is bin kp of d. Returns false for a line (too narrow to fit).
bool fitBump(const std::vector<double>& d, const Frames& f, std::size_t kp, StaticResonance& out) {
    const double top = d[kp], half = 0.5 * top;
    std::size_t l = kp, r = kp;
    while (l > 0 && d[l] >= half) --l;
    while (r + 1 < d.size() && d[r] >= half) ++r;
    if (r - l < 7) return false; // under 6 bins wide at half height: a line
    const double widthAtHalf = static_cast<double>(r - l - 1) * f.binHz;
    // at half the boost in dB the model gives x^2 = (G - T) / (T - 1), with T = sqrt(G)
    const double G0 = std::pow(10.0, top / 10.0), T = std::sqrt(G0);
    const double w0 = widthAtHalf / std::sqrt(std::max((G0 - T) / std::max(T - 1.0, 1e-9), 1e-9));
    double best = 1e300;
    for (double wm : {0.5, 0.6, 0.7, 0.85, 1.0, 1.2, 1.4, 1.7, 2.0}) {
        const double width = w0 * wm;
        for (int ds = -6; ds <= 6; ++ds) {
            const double centreBin = static_cast<double>(kp) + 0.5 * ds; // relative to firstBin
            const long k0 = std::lround(centreBin - 3.0 * width / f.binHz), k1 = std::lround(centreBin + 3.0 * width / f.binHz);
            if (k0 < 0 || k1 >= static_cast<long>(d.size()) || k1 - k0 < 12) continue;
            const long step = std::max<long>(1, (k1 - k0) / 200);
            for (int ps = -8; ps <= 8; ++ps) {
                const double peak = top + 0.5 * ps;
                if (peak < 3.0) continue;
                const double G = std::pow(10.0, peak / 10.0);
                double e = 0.0;
                std::size_t m = 0;
                for (long k = k0; k <= k1; k += step) {
                    const double x = 2.0 * (static_cast<double>(k) - centreBin) * f.binHz / width;
                    const double v = d[static_cast<std::size_t>(k)] - resonanceDb(G, x);
                    e += std::min(v * v, 100.0); // one stray line inside the span cannot decide the fit
                    ++m;
                }
                e /= static_cast<double>(m);
                if (e < best) {
                    best = e;
                    out.hz = (static_cast<double>(f.firstBin) + centreBin) * f.binHz;
                    out.q = out.hz / width;
                    out.peakDb = peak;
                }
            }
        }
    }
    if (!(best < 1e299)) return false;
    out.fitErrorDb = std::sqrt(best);
    return true;
}

} // namespace

std::vector<StaticResonance> findStaticResonances(const AudioBuffer& in) {
    std::vector<StaticResonance> found;
    const double fs = in.sampleRate();
    if (in.channels() < 1 || !(fs > 0.0)) return found;
    const std::size_t n = fs > 50000.0 ? 65536 : 32768; // bins of about 1.5 Hz
    if (in.frames() < 8 * n) return found;
    const Frames f = analyse(in, n);
    if (f.count < 20 || f.bins < 64) return found;
    const auto floor = floorSpectrum(f, 0, f.count);
    std::vector<double> meanPower(f.bins, 0.0);
    for (std::size_t t = 0; t < f.count; ++t)
        for (std::size_t k = 0; k < f.bins; ++k) meanPower[k] += static_cast<double>(f.power[t * f.bins + k]);
    for (double& v : meanPower) v /= static_cast<double>(f.count);
    const auto d = excessDb(f, floor);
    std::vector<std::vector<double>> quarter;
    for (std::size_t q = 0; q < 4; ++q) quarter.push_back(excessDb(f, floorSpectrum(f, q * f.count / 4, (q + 1) * f.count / 4)));
    // ... and in the quietest moments too (the level exceeded in 95% of the frames): a filter never rests, a voice does
    quarter.push_back(excessDb(f, floorSpectrum(f, 0, f.count, kQuietPercentile)));

    const auto lo = static_cast<std::size_t>(std::max(0.0, 1200.0 / f.binHz - static_cast<double>(f.firstBin)));
    const auto hi = std::min(f.bins - 17, static_cast<std::size_t>(std::min(11000.0, 0.42 * fs) / f.binHz) - f.firstBin);
    // Every wide bump of the floor spectrum with its fit (single-bin ripples and lines drop out in fitBump).
    struct Bump { std::size_t k; StaticResonance r; };
    std::vector<Bump> bumps;
    for (std::size_t k = 16; k + 17 < f.bins; ++k) {
        if (d[k] < kRowDb) continue;
        bool top = true; // the first bin of a flat top counts, the rest of the plateau does not
        for (std::size_t j = k - 16; j <= k + 16 && top; ++j) top = j < k ? d[j] < d[k] : d[j] <= d[k];
        if (!top) continue;
        StaticResonance r;
        if (fitBump(d, f, k, r) && r.widthHz() >= std::max(kMinWidthHz, 16.0 * f.binHz)) bumps.push_back({k, r});
    }
    // A note that is held for the whole song leaves a row of evenly spaced wide bumps (its partials, widened by
    // vibrato). A resonance is one bump. True when two more bumps of the same kind (within 6 dB of this one's
    // height and between half and twice its width) sit at the same spacing from this one: one each side, or two
    // in a row on one side.
    const auto oneOfARow = [&](const Bump& c) {
        const double tol = 0.005 * c.r.hz + 2.0 * f.binHz;
        const auto alike = [&](const Bump& o) {
            return o.k != c.k && o.r.peakDb >= std::max(kRowDb, c.r.peakDb - 6.0) && o.r.widthHz() >= 0.5 * c.r.widthHz() &&
                   o.r.widthHz() <= 2.0 * c.r.widthHz();
        };
        const auto has = [&](double hz) {
            for (const auto& o : bumps)
                if (alike(o) && std::fabs(o.r.hz - hz) <= tol) return true;
            return false;
        };
        for (const auto& o : bumps) {
            if (!alike(o)) continue;
            const double step = o.r.hz - c.r.hz;
            if (std::fabs(step) < 55.0 || std::fabs(step) > 0.5 * c.r.hz) continue;
            if (has(c.r.hz - step) || has(c.r.hz + 2.0 * step)) return true;
        }
        return false;
    };
    for (const auto& c : bumps) {
        const std::size_t k = c.k;
        if (k < std::max<std::size_t>(lo, 16) || k >= hi) continue;
        if (d[k] < kCandidateDb || oneOfARow(c)) continue;
        StaticResonance r = c.r;
        if (r.peakDb < kMinPeakDb || r.fitErrorDb > kMaxFitErrorDb) continue;
        {
            // The sound around the bump must be sound that is always there, on both sides of it. Looked at over the
            // third of an octave below and above, the bump itself (+-3 widths) left out.
            //  - Per bin, how far the average level stands above the floor level: steady noise gives about 6.5 dB,
            //    notes that come and go over near-silence 20 dB and more. In a bare voice or a bare instrument a
            //    resonance cannot be told from the instrument's own colour, so nothing is judged there.
            //  - The floor level below against the floor level above: a bump at the edge of what the song holds
            //    (the last partial of a voice, a codec's cut-off) is not a resonance.
            const double centre = r.hz / f.binHz - static_cast<double>(f.firstBin), w = r.widthHz() / f.binHz;
            const auto b0 = static_cast<std::size_t>(std::max(0.0, (r.hz / kOctaveSpan) / f.binHz - static_cast<double>(f.firstBin)));
            const auto b1 = std::min(f.bins - 1, static_cast<std::size_t>((r.hz * kOctaveSpan) / f.binHz) - f.firstBin);
            std::vector<double> gap, below, above;
            for (std::size_t j = b0; j <= b1; ++j) {
                const double off = static_cast<double>(j) - centre;
                if (std::fabs(off) <= 3.0 * w) continue;
                const double fl = 10.0 * std::log10(std::max(floor[j], 1e-300));
                gap.push_back(10.0 * std::log10(std::max(meanPower[j], 1e-300)) - fl);
                (off < 0.0 ? below : above).push_back(fl);
            }
            if (gap.empty() || below.empty() || above.empty()) continue;
            const auto med = [](std::vector<double>& v) {
                const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
                std::nth_element(v.begin(), mid, v.end());
                return *mid;
            };
            r.comeAndGoDb = med(gap);
            if (r.comeAndGoDb > kMaxComeAndGoDb) continue;
            if (std::fabs(med(below) - med(above)) > kMaxSideStepDb) continue;
        }
        if (r.q < kMinQ || r.q > kMaxQ) continue;
        const auto kc = static_cast<std::size_t>(std::lround(r.hz / f.binHz)) - f.firstBin;
        {
            // One top, in the middle: the highest point within 1.5 widths lies within half a width of the fitted
            // centre. A partial of a long held note, widened by vibrato, has two horns at the ends of its swing.
            const auto span = static_cast<std::size_t>(1.5 * r.widthHz() / f.binHz);
            std::size_t best = kc;
            for (std::size_t j = kc > span ? kc - span : 0; j <= std::min(f.bins - 1, kc + span); ++j)
                if (d[j] > d[best]) best = j;
            const double off = std::fabs(static_cast<double>(best) - static_cast<double>(kc)) * f.binHz;
            if (off > 0.5 * r.widthHz()) continue;
        }
        // the same bump in each quarter of the song on its own and in its quietest moments: a resonance never leaves
        bool always = true;
        for (const auto& dq : quarter) {
            double m = -1e9;
            for (std::size_t j = kc >= 2 ? kc - 2 : 0; j <= std::min(f.bins - 1, kc + 2); ++j) m = std::max(m, dq[j]);
            always = always && m >= r.peakDb - kQuarterSlackDb;
        }
        if (!always) continue;
        found.push_back(r);
    }
    std::sort(found.begin(), found.end(), [](const StaticResonance& a, const StaticResonance& b) { return a.peakDb > b.peakDb; });
    // one bump, one resonance: drop anything within 3 widths of a stronger one
    std::vector<StaticResonance> kept;
    for (const auto& r : found) {
        bool near = false;
        for (const auto& k : kept) near = near || std::fabs(r.hz - k.hz) < 3.0 * std::max(r.widthHz(), k.widthHz());
        if (!near && kept.size() < kMaxFound) kept.push_back(r);
    }
    return kept;
}

void removeStaticResonances(AudioBuffer& io, const std::vector<StaticResonance>& found) {
    const double fs = io.sampleRate();
    for (const auto& r : found) {
        if (!(r.hz > 0.0 && r.q > 0.0 && r.peakDb > 0.0 && r.hz < 0.49 * fs)) continue;
        // The resonance is H = 1 + g B/A, with B/A the textbook band-pass of unit peak gain (centre hz, quality q)
        // and g = 10^(peakDb/20) - 1. Its exact inverse is A / (A + g B): a peaking cut, stable for every g > 0.
        const double w = 2.0 * std::numbers::pi * r.hz / fs, al = std::sin(w) / (2.0 * r.q), a0 = 1.0 + al;
        const double g = std::pow(10.0, r.peakDb / 20.0) - 1.0;
        const double b0 = al / a0, b2 = -al / a0, a1 = -2.0 * std::cos(w) / a0, a2 = (1.0 - al) / a0;
        const double d0 = 1.0 + g * b0, d1 = a1, d2 = a2 + g * b2;
        for (int c = 0; c < io.channels(); ++c) {
            auto& x = io.channel(c);
            double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
            for (auto& v : x) {
                const double y = (v + a1 * x1 + a2 * x2 - d1 * y1 - d2 * y2) / d0;
                x2 = x1;
                x1 = v;
                y2 = y1;
                y1 = y;
                v = y;
            }
        }
    }
}

} // namespace cw::clean
