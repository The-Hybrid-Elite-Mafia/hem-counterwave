#include "engines/declick/GapArbiter.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cw::declick {

int simplicityRank(Method m) noexcept {
    switch (m) {
    case Method::LinearBaseline: return 1;
    case Method::CubicHermite: return 2;
    case Method::ForwardBackwardAr: return 3;
    case Method::Lsar: return 4;
    case Method::JanssenIterative: return 5;
    case Method::SparseDct: return 6;
    }
    return 99;
}

namespace {

double toDb(double num, double den) {
    if (num <= 0.0) return -400.0;
    if (den <= 0.0) return 400.0;
    return 10.0 * std::log10(num / den);
}

} // namespace

ArbiterResult arbitrateGap(std::span<const double> x, std::span<const unsigned char> mask, const GapRequest& req,
                           const ArbiterConfig& cfg) {
    ArbiterResult res;
    const std::size_t N = x.size();
    const std::size_t L = req.length;
    if (L == 0 || req.start + L > N) { res.reason = "gap outside signal"; return res; }
    if (cfg.contenders.empty()) { res.reason = "no contenders"; return res; }

    // Work on a local window so per-gap masks stay small on full-length songs.
    const std::size_t guard = std::max<std::size_t>(4, L / 2);
    const std::size_t margin = 2 * (guard + L) + std::max(req.contextSamples, 4 * req.arOrder) + 2048;
    const std::size_t w0 = req.start >= margin ? req.start - margin : 0;
    const std::size_t w1 = std::min(N, req.start + L + margin);
    std::span<const double> xs = x.subspan(w0, w1 - w0);
    std::vector<unsigned char> m(w1 - w0, 0);
    if (!mask.empty())
        for (std::size_t i = w0; i < w1; ++i) m[i - w0] = mask[i];
    const std::size_t gs = req.start - w0, ge = gs + L;
    // The real gap is never trusted, also not as holdout context.
    std::vector<unsigned char> mh = m;
    for (std::size_t i = gs; i < ge; ++i) mh[i] = 1;

    // Holdout positions: one each side, moved outwards past any other suspect samples.
    auto clean = [&](std::size_t a) {
        if (a + L + 3 > mh.size() || a < 3) return false;
        for (std::size_t i = a - 3; i < a + L + 3; ++i)
            if (mh[i]) return false;
        return true;
    };
    std::vector<std::size_t> holdouts;
    for (std::size_t step = 0; step < 8 && holdouts.empty(); ++step) {
        const std::size_t off = guard + L + step * (L + guard);
        if (gs >= off && clean(gs - off)) holdouts.push_back(gs - off);
    }
    const std::size_t nLeft = holdouts.size();
    for (std::size_t step = 0; step < 8 && holdouts.size() == nLeft; ++step) {
        const std::size_t a = ge + guard + step * (L + guard);
        if (clean(a)) holdouts.push_back(a);
    }

    double holdSig = 0.0;
    for (std::size_t h : holdouts)
        for (std::size_t i = 0; i < L; ++i) holdSig += xs[h + i] * xs[h + i];
    const std::size_t holdSamples = holdouts.size() * L;

    struct Cand { ArbiterScore s; double errEnergy = 0.0; GapResult real; };
    std::vector<Cand> cands;
    GapRequest local = req;
    local.start = gs;
    for (Method meth : cfg.contenders) {
        Cand c;
        c.s.method = meth;
        c.real = reconstructGap(xs, m, local, meth);
        if (!c.real.ok) { c.s.failureReason = c.real.failureReason; cands.push_back(std::move(c)); continue; }
        bool ok = true;
        for (std::size_t h : holdouts) {
            GapRequest hr = req;
            hr.start = h;
            auto g = reconstructGap(xs, mh, hr, meth);
            if (!g.ok) { ok = false; c.s.failureReason = "holdout: " + g.failureReason; break; }
            for (std::size_t i = 0; i < L; ++i) {
                const double d = xs[h + i] - g.estimate[i];
                c.errEnergy += d * d;
            }
        }
        if (ok && !std::isfinite(c.errEnergy)) { ok = false; c.s.failureReason = "non-finite holdout error"; }
        c.s.ok = ok;
        c.s.holdoutErrorDb = toDb(c.errEnergy, holdSig);
        cands.push_back(std::move(c));
    }
    for (const auto& c : cands) res.scores.push_back(c.s);

    const Cand* win = nullptr;
    if (holdouts.empty()) {
        // No clean holdout nearby (dense defects or file edge): keep the contenders' given order.
        for (const auto& c : cands)
            if (c.real.ok) { win = &c; break; }
        res.reason = "no clean holdout near the gap: used the first working contender";
    } else {
        auto score = [&](const Cand& c) { return std::max(c.s.holdoutErrorDb, cfg.perfectDb); };
        double best = std::numeric_limits<double>::infinity();
        for (const auto& c : cands)
            if (c.s.ok) best = std::min(best, score(c));
        for (const auto& c : cands) {
            if (!c.s.ok || score(c) > best + cfg.tieDb) continue;
            if (!win || simplicityRank(c.s.method) < simplicityRank(win->s.method)) win = &c;
        }
        res.usedHoldouts = win != nullptr;
    }
    if (!win) { res.reason = "every contender failed"; return res; }

    res.ok = true;
    res.method = win->s.method;
    res.chosen = win->real;
    double dep = 0.0;
    for (std::size_t i = 0; i < L; ++i) {
        const double d = xs[gs + i] - win->real.estimate[i];
        dep += d * d;
    }
    if (res.usedHoldouts && holdSamples > 0) {
        const double expected = win->errEnergy / static_cast<double>(holdSamples) * static_cast<double>(L);
        res.departureDb = toDb(dep, expected);
        if (cfg.allowAbstain && res.departureDb < cfg.abstainMarginDb) {
            res.abstained = true;
            res.reason = "suspect samples are within the best method's own prediction error: kept the original";
        }
    }
    if (res.reason.empty()) res.reason = std::string("won the holdout test: ") + toString(res.method);
    return res;
}

} // namespace cw::declick
