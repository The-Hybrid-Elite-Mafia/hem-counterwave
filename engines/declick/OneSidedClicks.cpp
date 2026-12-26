// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "engines/declick/OneSidedClicks.h"

#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Parallel.h"
#include "engines/declick/ClickDetector.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>
#include <span>

namespace cw::declick {

namespace {

// The AR model of the music around [a, b) and the prediction error of everything from `first` on.
struct Around {
    std::size_t first = 0;
    std::vector<double> error, a, corr; // corr: autocorrelation of the model's coefficients
    double level = 0.0;                 // local noise level: the louder side
};

struct Sizes {
    std::size_t context, reach, guard, before; // samples: model, noise level, gap to it, error looked at before a click
};
Sizes sizesFor(double fs) {
    const auto n = [&](double sec) { return static_cast<std::size_t>(std::lround(sec * fs)); };
    return {n(0.01333), n(0.00267), n(0.00033), n(0.0005)};
}

std::optional<Around> modelAround(const std::vector<double>& x, std::size_t a, std::size_t b, std::size_t p, const Sizes& z) {
    if (z.context < z.guard + z.reach + 2 * p || a < z.context || b + z.context > x.size()) return std::nullopt;
    Around m;
    m.first = a - z.context;
    const std::size_t A = a - m.first, B = b - m.first;
    const std::span<const double> seg(x.data() + m.first, b + z.context - m.first);
    const auto fit = ar::burg({seg.subspan(0, A), seg.subspan(B)}, p);
    if (!fit.ok) return std::nullopt;
    m.a = fit.a;
    m.error.assign(seg.size(), 0.0);
    ar::forwardError(seg, m.a, m.error);
    const auto mean = [&](std::size_t lo, std::size_t hi) {
        double s = 0.0;
        for (std::size_t i = lo; i < hi; ++i) s += std::fabs(m.error[i]);
        return s / static_cast<double>(hi - lo);
    };
    const std::size_t l1 = A - z.guard, r0 = B + p + z.guard;
    m.level = 1.2533 * std::max(mean(l1 - z.reach, l1), mean(r0, r0 + z.reach)); // mean |e| -> sigma for a Gaussian e
    if (!(m.level > 0.0)) return std::nullopt;
    m.corr.assign(p + 1, 0.0);
    for (std::size_t l = 0; l <= p; ++l)
        for (std::size_t k = 0; k + l <= p; ++k) m.corr[l] += m.a[k] * m.a[k + l];
    return m;
}

// Matched filter at sample n: how much of the model's own click pattern is in the error from n on.
double matched(const Around& m, std::size_t n) {
    double s = 0.0;
    for (std::size_t k = 0; k < m.a.size(); ++k) s += m.a[k] * m.error[n - m.first + k];
    return s;
}

// The click on w samples from i that explains most of the error (least squares, Cholesky). Returns the energy it explains.
double fitClick(const Around& m, const std::vector<double>& mf, std::size_t mfFirst, std::size_t i, std::size_t w, std::vector<double>& shape) {
    std::vector<double> L(w * w, 0.0), y(w);
    double gain = 0.0;
    for (std::size_t r = 0; r < w; ++r) {
        for (std::size_t c = 0; c <= r; ++c) {
            double v = m.corr[r - c];
            for (std::size_t k = 0; k < c; ++k) v -= L[r * w + k] * L[c * w + k];
            L[r * w + c] = r == c ? std::sqrt(std::max(v, 1e-30)) : v / L[c * w + c];
        }
        double v = mf[i - mfFirst + r];
        for (std::size_t k = 0; k < r; ++k) v -= L[r * w + k] * y[k];
        y[r] = v / L[r * w + r];
        gain += y[r] * y[r];
    }
    shape.assign(w, 0.0);
    for (std::size_t r = w; r-- > 0;) {
        double v = y[r];
        for (std::size_t k = r + 1; k < w; ++k) v -= L[k * w + r] * shape[k];
        shape[r] = v / L[r * w + r];
    }
    return gain;
}

// The edge of a pulse or square wave. Music that jumps from one level to another and stays there can be "explained" by a
// click too: one that turns the jump into a slope as long as the click may be. What such a click must look like is known
// exactly: a slope away from zero, the jump back across it, and a slope to zero (one tooth of a saw; only one of the two
// slopes when the jump is at an end). A real click may look like that by chance, but then the music comes back to where it
// was; after an edge it stays as far away as the shape says. Fewer than stepFrom samples are too few to tell.
bool isStep(const std::vector<double>& side, std::size_t start, const std::vector<double>& shape, const OneSidedConfig& cfg) {
    const std::size_t w = shape.size();
    if (w < cfg.stepFrom || start == 0 || start + w >= side.size()) return false;
    const double own = std::inner_product(shape.begin(), shape.end(), shape.begin(), 0.0);
    const double change = side[start + w] - side[start - 1];
    for (std::size_t jump = 0; jump <= w; ++jump) { // the jump lies before this sample
        double dot = 0.0, tooth = 0.0;
        for (std::size_t n = 0; n < w; ++n) {
            const double t = (n >= jump ? 1.0 : 0.0) - static_cast<double>(n + 1) / static_cast<double>(w + 1);
            dot += t * shape[n];
            tooth += t * t;
        }
        const double height = dot / tooth; // of the edge
        if (dot * dot >= cfg.stepLike * tooth * own && std::fabs(change - height) <= 0.5 * std::fabs(height)) return true;
    }
    return false;
}

// Something at least as strong as a click must be, click or not.
struct Place {
    OneSidedClick click;
    double size = 0.0;   // its largest sample, as the side signal shows it
    bool isClick = false;
};
std::optional<Place> lookAt(const AudioBuffer& x, const std::vector<double>& side, std::size_t at, std::size_t maxClick, const Sizes& z, const OneSidedConfig& cfg) {
    const std::size_t p = cfg.arOrder, pad = maxClick + 2;
    if (at < pad + z.context || at + pad + 1 + z.context > side.size()) return std::nullopt;
    const std::size_t a = at - pad, b = at + pad + 1;
    const auto m = modelAround(side, a, b, p, z);
    if (!m) return std::nullopt;
    std::vector<double> mf(b - a);
    for (std::size_t n = a; n < b; ++n) mf[n - a] = matched(*m, n);
    const double noise = m->level * m->level;
    Place place;
    auto& best = place.click;
    std::vector<double> shape;
    double top = 0.0, gain = 0.0;
    for (std::size_t i = a; i < b; ++i)
        for (std::size_t w = 1; w <= maxClick && i + w <= b; ++w) {
            const double g = fitClick(*m, mf, a, i, w, shape);
            const double score = g / noise - 12.0 * static_cast<double>(w);
            if (score <= top) continue;
            top = score;
            gain = g;
            best.start = i;
            best.shape = shape;
        }
    if (best.shape.empty()) return std::nullopt;
    best.score = std::sqrt(gain / noise);
    if (best.score < cfg.minScore) return std::nullopt;
    place.size = *std::max_element(best.shape.begin(), best.shape.end(), [](double u, double v) { return std::fabs(u) < std::fabs(v); });
    const std::size_t w = best.shape.size(), from = best.start - m->first - z.before, to = best.start - m->first + w + p;
    double total = 0.0;
    for (std::size_t n = from; n < to; ++n) total += m->error[n] * m->error[n];
    best.explained = gain / total;
    best.left = std::sqrt(std::max(0.0, total - gain) / static_cast<double>(to - from) / noise);
    if (best.explained < cfg.explained || best.left > cfg.left) return place;
    if (isStep(side, best.start, best.shape, cfg)) return place;
    // in which channel is it, and is it in that one only?
    double energy = 0.0, peak = 0.0;
    for (double& v : best.shape) {
        v *= 2.0;
        energy += v * v;
        peak = std::max(peak, std::fabs(v));
    }
    if (peak < cfg.minPeak) return place;
    double seen[2] = {0.0, 0.0}, slack = cfg.offBy;
    for (int c = 0; c < 2; ++c) {
        const auto q = modelAround(x.channel(c), a, b, p, z);
        if (!q) return place;
        std::vector<double> own(w);
        for (std::size_t n = 0; n < w; ++n) own[n] = matched(*q, best.start + n);
        (void)fitClick(*q, own, best.start, best.start, w, shape);
        for (std::size_t n = 0; n < w; ++n) seen[c] += shape[n] * best.shape[n] * (c == 0 ? 1.0 : -1.0) / energy;
        // its standard error: level^2 b' R^-1 b / |b|^4, with b the click and R the matched filter's own correlation
        const double e = std::sqrt(fitClick(*q, best.shape, best.start, best.start, w, shape)) * q->level / energy;
        slack = std::max(slack, std::min(cfg.offByMost, cfg.offByErrors * e));
    }
    best.channel = seen[0] >= seen[1] ? 0 : 1;
    best.inChannel = seen[best.channel];
    best.inOther = seen[1 - best.channel];
    if (std::fabs(best.inChannel - 1.0) > slack || std::fabs(best.inOther) > slack) return place;
    if (best.channel == 1)
        for (double& v : best.shape) v = -v;
    place.isClick = true;
    return place;
}

// Pulses of a note: three or more places alike, evenly spaced, closer than notePeriod samples. Places that were not taken for
// clicks count (one pulse in ten may pass for a click where the others do not). all: sorted by start.
void dropNotes(std::vector<Place>& all, double notePeriod) {
    const auto alike = [](const Place& a, const Place& b) {
        const double r = a.size / b.size;
        return r > 1.0 / 1.5 && r < 1.5;
    };
    std::vector<unsigned char> note(all.size(), 0);
    for (std::size_t i = 0; i < all.size(); ++i)
        for (std::size_t j = i + 1; j < all.size() && static_cast<double>(all[j].click.start - all[i].click.start) <= notePeriod; ++j) {
            if (!alike(all[i], all[j])) continue;
            const double d = static_cast<double>(all[j].click.start - all[i].click.start), slack = 2.0 + 0.01 * d;
            for (std::size_t k = j + 1; k < all.size(); ++k) {
                const double off = static_cast<double>(all[k].click.start - all[j].click.start) - d;
                if (off > slack) break;
                if (off < -slack || !alike(all[j], all[k])) continue;
                note[i] = note[j] = note[k] = 1;
            }
        }
    for (std::size_t i = 0; i < all.size(); ++i)
        if (note[i]) all[i].isClick = false;
}

} // namespace

std::vector<OneSidedClick> findOneSidedClicks(const AudioBuffer& x, const OneSidedConfig& cfg) {
    std::vector<OneSidedClick> found;
    if (x.channels() != 2 || x.sampleRate() <= 0.0 || x.channel(0) == x.channel(1)) return found;
    const Sizes z = sizesFor(x.sampleRate());
    const std::size_t maxClick = std::clamp<std::size_t>(cfg.maxClickSamples, 1, cfg.arOrder);
    AudioBuffer y = x;
    std::vector<double> side(x.frames());
    for (std::size_t n = 0; n < side.size(); ++n) side[n] = 0.5 * (y.channel(0)[n] - y.channel(1)[n]);
    DetectorConfig dc;
    dc.arOrder = cfg.arOrder;
    dc.blockSamples = cfg.blockSamples;
    dc.thresholdK = cfg.candidateK;
    std::vector<Place> looked;
    std::vector<std::pair<std::size_t, std::size_t>> where{{0, side.size()}}; // stretches still to look at
    for (int pass = 0; pass < cfg.passes && !where.empty(); ++pass) {
        std::vector<std::pair<std::size_t, double>> places; // peaks of the statistic, at least 12 samples apart
        for (const auto& [lo, hi] : where) {
            const std::size_t from = lo > dc.blockSamples ? lo - dc.blockSamples : 0, to = std::min(side.size(), hi + dc.blockSamples);
            std::vector<double> stat;
            (void)detectClicks({side.begin() + static_cast<std::ptrdiff_t>(from), side.begin() + static_cast<std::ptrdiff_t>(to)}, 0, dc, nullptr, &stat);
            for (std::size_t i = std::max<std::size_t>(1, lo - from); i + 1 < stat.size() && from + i < hi; ++i) {
                if (stat[i] <= cfg.candidateK || stat[i] < stat[i - 1] || stat[i] <= stat[i + 1]) continue;
                const std::size_t n = from + i;
                if (!places.empty() && n < places.back().first + 12) {
                    if (stat[i] > places.back().second) places.back() = {n, stat[i]};
                } else {
                    places.emplace_back(n, stat[i]);
                }
            }
        }
        std::vector<std::optional<Place>> seen(places.size()); // nothing is taken out of the song until all places were looked at
        par::forEach(places.size(), [&](std::size_t k) { seen[k] = lookAt(y, side, places[k].first, maxClick, z, cfg); });
        std::vector<Place> now;
        for (auto& c : seen) {
            if (!c) continue;
            // one place, seen twice: the click counts, or else the stronger look
            if (!now.empty() && c->click.start < now.back().click.start + now.back().click.shape.size() + cfg.arOrder) {
                auto& last = now.back();
                if (c->isClick != last.isClick ? c->isClick : c->click.score > last.click.score) last = std::move(*c);
                continue;
            }
            now.push_back(std::move(*c));
        }
        where.clear();
        for (auto& p : now) {
            const auto& c = p.click;
            if (!p.isClick) {
                if (pass == 0) looked.push_back(std::move(p)); // later passes look at the same places again
                continue;
            }
            for (std::size_t n = 0; n < c.shape.size(); ++n) {
                y.channel(c.channel)[c.start + n] -= c.shape[n];
                side[c.start + n] = 0.5 * (y.channel(0)[c.start + n] - y.channel(1)[c.start + n]);
            }
            const std::size_t reach = z.context + dc.blockSamples; // as far as this click could hide others
            const std::size_t lo = c.start > reach ? c.start - reach : 0, hi = std::min(side.size(), c.start + reach);
            if (!where.empty() && lo <= where.back().second) where.back().second = hi;
            else where.emplace_back(lo, hi);
            looked.push_back(std::move(p));
        }
    }
    std::sort(looked.begin(), looked.end(), [](const Place& a, const Place& b) { return a.click.start < b.click.start; });
    dropNotes(looked, cfg.notePeriodSec * x.sampleRate());
    for (auto& p : looked)
        if (p.isClick) found.push_back(std::move(p.click));
    return found;
}

} // namespace cw::declick
