// HEM CounterWave: haze floor finder and remover (chain stage 2). See HazeFloor.h.
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
#include "engines/clean/HazeFloor.h"

#include "engines/denoise/Denoise.h"

#include <algorithm>
#include <cmath>

namespace cw::clean {

namespace {
constexpr double kTiny = 1e-30;
constexpr std::size_t kOnsetBins = 6; // half-width of the across-frequency read used at onsets (13 bins, about 300 Hz)

double toDb(double p) { return 10.0 * std::log10(p + kTiny); }
double fromDb(double d) { return std::pow(10.0, d / 10.0); }

struct Band {
    std::size_t k0 = 0, k1 = 0;       // bins [k0, k1)
    std::vector<double> level;        // per frame, dB: mean bin power
    std::vector<double> floor;        // per frame, dB: the floor read from the quietest frames around it
    std::vector<unsigned char> open;  // per frame: the floor is flat and always there
    std::vector<unsigned char> onFloor; // per frame: open, and this frame itself sits on the floor
    std::vector<double> track;        // per frame, dB: the floor carried across covered stretches; -400 = none
    double share = 0.0, flatness = 0.0, meanPower = 0.0, trackMeanDb = -400.0;
    bool counts = false;
};
} // namespace

HazeFloor findHazeFloor(const Field& mag, double fs, std::size_t n, const HazeFloorSettings& s) {
    HazeFloor out;
    out.frames = mag.frames;
    out.bins = mag.bins;
    const std::size_t F = mag.frames, B = mag.bins;
    if (F < 16 || B < 16 || fs <= 0.0 || n == 0) return out;
    const double hopSec = static_cast<double>(n / 4) / fs, binHz = fs / static_cast<double>(n);
    const auto width = std::max<std::size_t>(8, static_cast<std::size_t>(std::lround(s.bandHz / binHz)));
    const std::size_t step = std::max<std::size_t>(4, width / 2);
    const auto kLo = static_cast<std::size_t>(std::ceil(s.loHz / binHz));
    const std::size_t kHi = std::min(B, static_cast<std::size_t>(std::min(s.hiHz, 0.45 * fs) / binHz));
    if (kLo + width > kHi) return out;
    const auto W = std::max<std::size_t>(4, static_cast<std::size_t>(std::lround(s.windowSec / hopSec)));
    const auto S = std::max<std::size_t>(W, static_cast<std::size_t>(std::lround(s.stableSec / hopSec)));
    const auto bridge = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(s.bridgeSec / hopSec)));

    double songPower = 0.0; // mean over frames of the power in all bins
    for (double m : mag.v) songPower += m * m;
    songPower /= static_cast<double>(F);
    if (songPower <= 0.0) return out;

    std::vector<Band> bands;
    for (std::size_t k = kLo; k + width <= kHi; k += step) {
        Band b;
        b.k0 = k;
        b.k1 = k + width;
        bands.push_back(std::move(b));
    }
    std::vector<double> win, sorted;
    const double bandDb = toDb(static_cast<double>(width)); // mean bin power -> power of the whole band
    for (auto& b : bands) {
        b.level.resize(F);
        for (std::size_t f = 0; f < F; ++f) {
            double p = 0.0;
            for (std::size_t k = b.k0; k < b.k1; ++k) p += mag.at(f, k) * mag.at(f, k);
            b.level[f] = toDb(p / static_cast<double>(width));
        }
        // the floor from the quietest 40% of the frames of each window, and whether those are level
        b.floor.assign(F, -400.0);
        std::vector<unsigned char> flat(F, 0);
        for (std::size_t f = 0; f < F; ++f) {
            const std::size_t lo = f >= W ? f - W : 0, hi = std::min(F, f + W + 1);
            win.assign(b.level.begin() + static_cast<std::ptrdiff_t>(lo), b.level.begin() + static_cast<std::ptrdiff_t>(hi));
            std::sort(win.begin(), win.end());
            const double p5 = win[static_cast<std::size_t>(0.05 * static_cast<double>(win.size() - 1))];
            const double p40 = win[static_cast<std::size_t>(0.40 * static_cast<double>(win.size() - 1))];
            double sum = 0.0;
            std::size_t cnt = 0;
            for (double v : win)
                if (v <= p40) { sum += fromDb(v); ++cnt; }
            b.floor[f] = toDb(sum / static_cast<double>(std::max<std::size_t>(1, cnt))) + s.biasDb;
            flat[f] = p40 - p5 <= s.flatDb;
        }
        // the lowest level the band reaches nearby: 2nd percentile over +- stableSec, read every 16 frames
        b.open.assign(F, 0);
        b.onFloor.assign(F, 0);
        std::size_t good = 0;
        for (std::size_t c = 0; c < F; c += 16) {
            const std::size_t lo = c >= S ? c - S : 0, hi = std::min(F, c + S + 1);
            sorted.assign(b.level.begin() + static_cast<std::ptrdiff_t>(lo), b.level.begin() + static_cast<std::ptrdiff_t>(hi));
            const auto at = static_cast<std::ptrdiff_t>(0.02 * static_cast<double>(sorted.size() - 1));
            std::nth_element(sorted.begin(), sorted.begin() + at, sorted.end());
            const double lowest = sorted[static_cast<std::size_t>(at)];
            for (std::size_t f = c; f < std::min(F, c + 16); ++f) {
                // ... and plainly there: a band whose floor is the song's own silence is not open
                b.open[f] = flat[f] && b.floor[f] - lowest <= s.stableDb && b.floor[f] + bandDb >= toDb(songPower) + s.minBandLevelDb;
                b.onFloor[f] = b.open[f] && b.level[f] <= b.floor[f] + 1.5;
                good += b.open[f];
            }
        }
        b.share = static_cast<double>(good) / static_cast<double>(F);
        // noise or notes: spectral flatness of the band in the frames that sit on the floor
        double fl = 0.0, pw = 0.0;
        std::size_t cnt = 0;
        for (std::size_t f = 0; f < F; ++f) {
            if (!b.onFloor[f]) continue;
            double lg = 0.0, ar = 0.0;
            for (std::size_t k = b.k0; k < b.k1; ++k) {
                const double p = mag.at(f, k) * mag.at(f, k) + kTiny;
                lg += std::log(p);
                ar += p;
            }
            fl += std::exp(lg / static_cast<double>(width)) / (ar / static_cast<double>(width));
            pw += ar / static_cast<double>(width);
            ++cnt;
        }
        b.flatness = cnt >= 20 ? fl / static_cast<double>(cnt) : 0.0;
        b.meanPower = cnt ? pw / static_cast<double>(cnt) : 0.0;
        b.counts = b.share >= s.minShare && b.flatness >= s.minFlatness && b.meanPower > 0.0;
    }
    for (const auto& b : bands)
        out.seen.push_back({static_cast<double>(b.k0) * binHz, static_cast<double>(b.k1) * binHz, b.share, b.flatness,
                            toDb(b.meanPower * static_cast<double>(width) / songPower), b.counts});
    // the longest run of bands that count, over an octave or more
    std::size_t runA = 0, runLen = 0;
    for (std::size_t i = 0; i < bands.size();) {
        if (!bands[i].counts) { ++i; continue; }
        std::size_t e = i;
        while (e < bands.size() && bands[e].counts) ++e;
        if (e - i > runLen) { runLen = e - i; runA = i; }
        i = e;
    }
    if (runLen == 0) return out;
    const std::size_t runB = runA + runLen; // bands [runA, runB)
    const double lo = static_cast<double>(bands[runA].k0) * binHz, hi = static_cast<double>(bands[runB - 1].k1) * binHz;
    if (hi < lo * std::pow(2.0, s.minOctaves)) return out;

    // the floor's spectrum: per bin, the mean power over the on-floor frames of the band whose middle is nearest.
    // One band's width beyond each end of the run is looked at too, to follow the edge of the haze band down.
    const std::size_t kA = bands[runA].k0 >= width ? bands[runA].k0 - width : 0, kB = std::min(B, bands[runB - 1].k1 + width);
    auto nearest = [&](std::size_t k) {
        std::size_t best = runA;
        double bd = 1e300;
        for (std::size_t i = runA; i < runB; ++i) {
            const double mid = 0.5 * static_cast<double>(bands[i].k0 + bands[i].k1);
            const double d = std::fabs(static_cast<double>(k) + 0.5 - mid);
            if (d < bd) { bd = d; best = i; }
        }
        return best;
    };
    std::vector<double> shape(B, 0.0);
    std::vector<std::size_t> owner(B, runA);
    for (std::size_t k = kA; k < kB; ++k) owner[k] = nearest(k);
    {
        std::vector<double> sum(B, 0.0);
        std::vector<std::size_t> cnt(runB, 0);
        for (std::size_t i = runA; i < runB; ++i)
            for (std::size_t f = 0; f < F; ++f) cnt[i] += bands[i].onFloor[f];
        for (std::size_t f = 0; f < F; ++f)
            for (std::size_t k = kA; k < kB; ++k)
                if (bands[owner[k]].onFloor[f]) sum[k] += mag.at(f, k) * mag.at(f, k);
        for (std::size_t k = kA; k < kB; ++k) sum[k] /= static_cast<double>(std::max<std::size_t>(1, cnt[owner[k]]));
        // Where a held voice or pad sits in the band all song long, that mean is floor plus music. The floor alone
        // shows in the dips: per bin, the power over three frames, and the lowest it gets within half a second either
        // side (minimum statistics, Martin 2001), averaged over the same frames. How far the dips of pure noise lie
        // under its mean is read from the band that looks most like noise, and applied to every bin.
        const auto M = std::max<std::size_t>(2, static_cast<std::size_t>(std::lround(0.5 / hopSec)));
        std::vector<double> dip(B, 0.0), sm(F), mn(F);
        std::vector<std::size_t> dq(F);
        for (std::size_t k = kA; k < kB; ++k) {
            for (std::size_t f = 0; f < F; ++f) {
                const std::size_t a = f ? f - 1 : 0, b = std::min(F - 1, f + 1);
                sm[f] = (mag.at(a, k) * mag.at(a, k) + mag.at(f, k) * mag.at(f, k) + mag.at(b, k) * mag.at(b, k)) / 3.0;
            }
            // sliding minimum over [f - M, f + M] with a monotonic queue
            std::size_t head = 0, tail = 0, next = 0;
            for (std::size_t f = 0; f < F; ++f) {
                for (const std::size_t end = std::min(F, f + M + 1); next < end; ++next) {
                    while (tail > head && sm[dq[tail - 1]] >= sm[next]) --tail;
                    dq[tail++] = next;
                }
                while (dq[head] + M < f) ++head;
                mn[f] = sm[dq[head]];
            }
            const auto& on = bands[owner[k]].onFloor;
            double a = 0.0;
            for (std::size_t f = 0; f < F; ++f)
                if (on[f]) a += mn[f];
            dip[k] = a / static_cast<double>(std::max<std::size_t>(1, cnt[owner[k]]));
        }
        std::size_t best = runA;
        for (std::size_t i = runA; i < runB; ++i)
            if (bands[i].flatness > bands[best].flatness) best = i;
        std::vector<double> ratio;
        for (std::size_t k = bands[best].k0; k < bands[best].k1; ++k)
            if (dip[k] > 0.0) ratio.push_back(sum[k] / dip[k]);
        double cal = 1.0;
        if (!ratio.empty()) {
            const auto mid = ratio.begin() + static_cast<std::ptrdiff_t>(ratio.size() / 2);
            std::nth_element(ratio.begin(), mid, ratio.end());
            cal = *mid;
        }
        for (std::size_t k = kA; k < kB; ++k) sum[k] = std::min(sum[k], cal * dip[k]);
        // Noise has a smooth spectrum; a quiet partial that is held all song long is a thin peak on it. The median
        // across +-8 bins (about 400 Hz) keeps the first and drops the second, so such a partial is not floor.
        std::vector<double> near;
        for (std::size_t k = kA; k < kB; ++k) {
            near.assign(sum.begin() + static_cast<std::ptrdiff_t>(k >= kA + 8 ? k - 8 : kA), sum.begin() + static_cast<std::ptrdiff_t>(std::min(kB, k + 9)));
            const auto mid = near.begin() + static_cast<std::ptrdiff_t>(near.size() / 2);
            std::nth_element(near.begin(), mid, near.end());
            shape[k] = *mid;
        }
    }
    // beyond the run the floor may only fall away: stop where it rises 1 dB over the lowest value met so far
    std::size_t useA = bands[runA].k0, useB = bands[runB - 1].k1;
    {
        double low = shape[bands[runA].k0];
        for (std::size_t k = bands[runA].k0; k-- > kA;) {
            if (shape[k] > 1.26 * low) break;
            low = std::min(low, shape[k]);
            useA = k;
        }
        low = shape[bands[runB - 1].k1 - 1];
        for (std::size_t k = bands[runB - 1].k1; k < kB; ++k) {
            if (shape[k] > 1.26 * low) break;
            low = std::min(low, shape[k]);
            useB = k + 1;
        }
    }
    // level of the floor in the run, re the whole song
    double floorPower = 0.0;
    for (std::size_t k = bands[runA].k0; k < bands[runB - 1].k1; ++k) floorPower += shape[k];
    out.levelDb = toDb(floorPower / songPower);
    out.loHz = lo;
    out.hiHz = hi;
    if (out.levelDb < s.minLevelDb || out.levelDb > s.maxLevelDb) return out;

    // the breathing: each band's floor over time, carried across covered stretches up to bridgeSec, re its own mean
    double openSum = 0.0;
    for (std::size_t i = runA; i < runB; ++i) {
        auto& b = bands[i];
        b.track.assign(F, -400.0);
        std::ptrdiff_t last = -1;
        double sum = 0.0;
        std::size_t cnt = 0;
        for (std::size_t f = 0; f < F; ++f) {
            if (!b.open[f]) continue;
            b.track[f] = b.floor[f];
            sum += fromDb(b.floor[f]);
            ++cnt;
            const auto fi = static_cast<std::ptrdiff_t>(f);
            if (last >= 0 && fi - last > 1 && static_cast<std::size_t>(fi - last) <= bridge)
                for (std::ptrdiff_t g = last + 1; g < fi; ++g)
                    b.track[static_cast<std::size_t>(g)] =
                        b.floor[static_cast<std::size_t>(last)] +
                        (b.floor[f] - b.floor[static_cast<std::size_t>(last)]) * static_cast<double>(g - last) / static_cast<double>(fi - last);
            last = fi;
        }
        b.trackMeanDb = toDb(sum / static_cast<double>(std::max<std::size_t>(1, cnt)));
        openSum += b.share;
    }
    out.openShare = openSum / static_cast<double>(runLen);

    // kept small: the spectrum per bin, each band's breathing per frame, and per bin the two bands it lies between
    out.fftSize = n;
    out.binLo = useA;
    out.binHi = useB;
    out.bandCount = runLen;
    out.shape.assign(B, 0.0f);
    out.band.assign(B, 0);
    out.next.assign(B, 0);
    out.mix.assign(B, 0.0f);
    out.track.assign(runLen * F, 0.0f);
    for (std::size_t i = runA; i < runB; ++i)
        for (std::size_t f = 0; f < F; ++f)
            if (bands[i].track[f] > -300.0) out.track[(i - runA) * F + f] = static_cast<float>(fromDb(bands[i].track[f] - bands[i].trackMeanDb));
    for (std::size_t k = useA; k < useB; ++k) {
        // breathing between the middles of the two bands around this bin; the outer bins take the end band's
        const std::size_t i0 = owner[k];
        const double mid0 = 0.5 * static_cast<double>(bands[i0].k0 + bands[i0].k1), pos = static_cast<double>(k) + 0.5;
        std::size_t i1 = i0;
        if (pos > mid0 && i0 + 1 < runB) i1 = i0 + 1;
        if (pos < mid0 && i0 > runA) i1 = i0 - 1;
        const double mid1 = 0.5 * static_cast<double>(bands[i1].k0 + bands[i1].k1);
        out.shape[k] = static_cast<float>(shape[k]);
        out.band[k] = static_cast<std::uint16_t>(i0 - runA);
        out.next[k] = static_cast<std::uint16_t>(i1 - runA);
        out.mix[k] = static_cast<float>(i1 == i0 ? 0.0 : std::clamp((pos - mid0) / (mid1 - mid0), 0.0, 1.0));
    }
    out.found = true;
    return out;
}

void HazeFloor::frame(std::size_t f, std::vector<float>& out) const {
    out.assign(bins, 0.0f);
    if (!found || f >= frames) return;
    for (std::size_t k = binLo; k < binHi; ++k) {
        const float a0 = track[band[k] * frames + f];
        if (a0 <= 0.0f) continue;
        const float a1 = track[next[k] * frames + f];
        out[k] = shape[k] * (a1 > 0.0f ? a0 + mix[k] * (a1 - a0) : a0);
    }
}

Field hazeFloorGains(const Field& mag, const HazeFloor& floor, double maxCutDb) {
    Field g(mag.frames, mag.bins, 1.0);
    if (!floor.found || floor.frames != mag.frames || floor.bins != mag.bins || maxCutDb <= 0.0) return g;
    const double gMin = std::pow(10.0, -maxCutDb / 20.0), xiMin = std::pow(10.0, -2.5), alpha = 0.90;
    const std::size_t lo = floor.binLo, hi = floor.binHi;
    std::vector<double> prev(mag.bins, 0.0); // (first gain)^2 x a-posteriori SNR of the previous frame
    std::vector<double> gamma(mag.bins, 0.0), run(mag.bins + 1, 0.0);
    std::vector<float> lam;
    for (std::size_t f = 0; f < mag.frames; ++f) {
        floor.frame(f, lam);
        // a-posteriori SNR of each cell, and its running sum over the bins that have a floor
        for (std::size_t k = lo; k < hi; ++k) {
            gamma[k] = lam[k] > 0.0f ? mag.at(f, k) * mag.at(f, k) / static_cast<double>(lam[k]) : 0.0;
            run[k + 1] = run[k] + gamma[k];
        }
        for (std::size_t k = lo; k < hi; ++k) {
            if (lam[k] <= 0.0f) { prev[k] = 0.0; continue; }
            // The decision-directed estimate lags one frame behind a hit. A hit is wide: what the 13 bins around the
            // cell read in this very frame is known at once, and the estimate is never taken lower than that.
            const std::size_t a = k >= lo + kOnsetBins ? k - kOnsetBins : lo, b = std::min(hi, k + kOnsetBins + 1);
            const double wide = (run[b] - run[a]) / static_cast<double>(b - a) - 1.0;
            const double xi = std::max({xiMin, alpha * prev[k] + (1.0 - alpha) * std::max(gamma[k] - 1.0, 0.0), wide});
            const double g1 = denoise::lsaGain(xi, std::max(gamma[k], 1e-12));
            prev[k] = g1 * g1 * gamma[k];
            const double xi2 = g1 * g1 * gamma[k];
            g.at(f, k) = std::max(xi2 / (1.0 + xi2), gMin);
        }
    }
    return g;
}

} // namespace cw::clean
