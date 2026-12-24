// HEM CounterWave: fixed stem leaks, found and taken out (chain stage 1, first step). See FixedLeak.h.
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
#include "engines/clean/FixedLeak.h"

#include "core/numerics/Stft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace cw::clean {
namespace {
using cd = std::complex<double>;

constexpr std::size_t kGroups = 4;          // 1 s blocks are dealt into this many groups
constexpr double kLoudShare = 0.7;          // frames above this percentile of the other stem's band energy
constexpr double kStrongBin = 0.1;          // bins holding at least this share of an even split of the frame
constexpr std::size_t kMinCells = 16;       // per group
constexpr double kMinLeak = 0.003;          // -50 dB
constexpr double kMaxLeak = 0.5;            // -6 dB
constexpr double kGroupTolerance = 0.25;
constexpr double kMinCoherence = 0.8;
constexpr double kMaxMissingShare = 0.10;   // cells holding less than half of the leak
constexpr double kNeighbourTolerance = 0.5;
constexpr double kAloneResidual = 0.25;     // what is left re the leak, in energy
constexpr double kAloneSeconds = 0.25;
constexpr double kAloneCoherence = 0.9;
constexpr double kCopyResidual = 0.10;

struct Spec {
    std::size_t frames = 0, bins = 0;
    std::vector<std::complex<float>> X;
    cd at(std::size_t f, std::size_t k) const {
        const auto v = X[f * bins + k];
        return {static_cast<double>(v.real()), static_cast<double>(v.imag())};
    }
};

double percentileOf(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    const std::size_t i = std::min(v.size() - 1, static_cast<std::size_t>(p * static_cast<double>(v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(i), v.end());
    return v[i];
}

std::vector<std::size_t> bandEdges(double fs, std::size_t n, std::size_t bins) {
    std::vector<std::size_t> edges{0};
    for (double hz = 40.0; hz < fs / 2.0; hz *= std::pow(2.0, 1.0 / 3.0)) {
        const std::size_t k = std::min(bins, static_cast<std::size_t>(std::lround(hz * static_cast<double>(n) / fs)));
        if (k > edges.back()) edges.push_back(k);
    }
    if (edges.back() < bins) edges.push_back(bins);
    return edges;
}

// Where the other stem is loud in a band: the frames to learn from, with the least energy a bin must hold to count.
struct Loud {
    std::vector<std::size_t> frames;
    std::vector<double> minBin;
};

Loud loudFrames(const Spec& s, std::size_t a, std::size_t b) {
    std::vector<double> e(s.frames, 0.0);
    for (std::size_t f = 0; f < s.frames; ++f)
        for (std::size_t k = a; k < b; ++k) e[f] += std::norm(s.at(f, k));
    Loud l;
    const double loud = percentileOf(e, kLoudShare);
    if (!(loud > 0.0)) return l;
    for (std::size_t f = 0; f < s.frames; ++f)
        if (e[f] >= loud) {
            l.frames.push_back(f);
            l.minBin.push_back(kStrongBin * e[f] / static_cast<double>(b - a));
        }
    return l;
}

// The relationship in one band, or 0 when it is not proven (rules 1 to 4).
cd learnBand(const Spec& own, const Spec& other, const Loud& loud, std::size_t a, std::size_t b, const std::vector<std::size_t>& group) {
    auto cells = [&](auto&& fn) {
        for (std::size_t n = 0; n < loud.frames.size(); ++n) {
            const std::size_t f = loud.frames[n];
            for (std::size_t k = a; k < b; ++k) {
                const cd x = other.at(f, k);
                const double xx = std::norm(x);
                if (xx > 0.0 && xx >= loud.minBin[n]) fn(f, own.at(f, k), x, xx);
            }
        }
    };
    cd xy = 0.0;
    double xx = 0.0;
    cells([&](std::size_t, cd y, cd x, double x2) {
        if (std::norm(y) > x2) return;
        xy += y * std::conj(x);
        xx += x2;
    });
    if (!(xx > 0.0)) return 0.0;
    const cd first = xy / xx;
    if (std::abs(first) < 0.5 * kMinLeak || std::abs(first) > 2.0 * kMaxLeak) return 0.0;

    std::array<cd, kGroups> gxy{};
    std::array<double, kGroups> gxx{}, gyy{};
    std::array<std::size_t, kGroups> count{};
    std::size_t all = 0, missing = 0;
    cells([&](std::size_t f, cd y, cd x, double x2) {
        const cd leak = first * x;
        const double leak2 = std::norm(leak), y2 = std::norm(y);
        ++all;
        if (y2 < 0.25 * leak2) ++missing;
        if (std::norm(y - leak) > leak2) return;
        const std::size_t g = group[f];
        gxy[g] += y * std::conj(x);
        gxx[g] += x2;
        gyy[g] += y2;
        ++count[g];
    });
    cd sxy = 0.0;
    double sxx = 0.0, syy = 0.0;
    for (std::size_t g = 0; g < kGroups; ++g) {
        if (count[g] < kMinCells || !(gxx[g] > 0.0)) return 0.0;
        sxy += gxy[g];
        sxx += gxx[g];
        syy += gyy[g];
    }
    if (!(syy > 0.0)) return 0.0;
    const cd c = sxy / sxx;
    const double size = std::abs(c);
    if (size < kMinLeak || size > kMaxLeak) return 0.0;
    for (std::size_t g = 0; g < kGroups; ++g)
        if (std::abs(gxy[g] / gxx[g] - c) > kGroupTolerance * size) return 0.0;
    if (std::norm(sxy) < kMinCoherence * sxx * syy) return 0.0;
    if (static_cast<double>(missing) > kMaxMissingShare * static_cast<double>(all)) return 0.0;
    return c;
}

// Rule 5: a lone band proves nothing.
void dropLoneBands(std::vector<cd>& c) {
    const auto was = c;
    auto close = [&](std::size_t a, std::size_t b) {
        return was[b] != cd(0.0) && std::abs(was[a] - was[b]) <= kNeighbourTolerance * std::max(std::abs(was[a]), std::abs(was[b]));
    };
    for (std::size_t e = 0; e < c.size(); ++e)
        if (was[e] != cd(0.0) && !(e > 0 && close(e, e - 1)) && !(e + 1 < c.size() && close(e, e + 1))) c[e] = 0.0;
}

// The learned relationship carried over to the unproven bands from the nearest proven one (rules 6 and 7).
std::vector<cd> carriedOver(const std::vector<cd>& c) {
    auto out = c;
    for (std::size_t e = 0; e < c.size(); ++e)
        for (std::size_t d = 1; d < c.size() && out[e] == cd(0.0); ++d) {
            if (e >= d && c[e - d] != cd(0.0)) out[e] = c[e - d];
            else if (e + d < c.size() && c[e + d] != cd(0.0)) out[e] = c[e + d];
        }
    return out;
}
// One unproven band of source s, read from the frames where its leak is heard alone (the other leaks taken out first).
// It must fit there (coherence kAloneCoherence) and agree with the nearest proven band, or it stays unproven.
cd learnAlone(const Spec& own, const std::vector<Spec>& spec, const std::vector<FixedLeak>& found, const std::vector<std::vector<cd>>& whole,
              std::size_t s, const std::vector<std::size_t>& frames, std::size_t a, std::size_t b, std::size_t band) {
    const Spec& other = spec[found[s].from];
    double loudest = 0.0;
    for (std::size_t f : frames)
        for (std::size_t k = a; k < b; ++k) loudest = std::max(loudest, std::norm(other.at(f, k)));
    cd xy = 0.0;
    double xx = 0.0, yy = 0.0;
    std::size_t cells = 0;
    for (std::size_t f : frames)
        for (std::size_t k = a; k < b; ++k) {
            const cd x = other.at(f, k);
            if (!(std::norm(x) > 1e-3 * loudest)) continue; // where the source is really there
            cd y = own.at(f, k);
            for (std::size_t o = 0; o < found.size(); ++o)
                if (o != s) y -= whole[o][band] * spec[found[o].from].at(f, k);
            xy += y * std::conj(x);
            xx += std::norm(x);
            yy += std::norm(y);
            ++cells;
        }
    if (cells < kMinCells || !(xx > 0.0) || !(yy > 0.0)) return 0.0;
    const cd c = xy / xx, near = whole[s][band];
    if (std::norm(xy) < kAloneCoherence * xx * yy || std::abs(c) > kMaxLeak) return 0.0;
    if (std::abs(c - near) > kNeighbourTolerance * std::max(std::abs(c), std::abs(near))) return 0.0;
    return c;
}
} // namespace

FixedLeaks findFixedLeaks(const std::vector<const std::vector<double>*>& stems, const std::vector<bool>& use, double fs, std::size_t n) {
    const std::size_t S = stems.size();
    FixedLeaks r;
    r.into.resize(S);
    std::size_t active = 0;
    for (std::size_t i = 0; i < S; ++i) active += use[i] ? 1 : 0;
    if (active < 2 || !(fs > 0.0)) return r;
    if (static_cast<double>(stems[0]->size()) < static_cast<double>(kGroups) * fs) return r;
    const std::size_t hop = n / 2;
    std::vector<Spec> spec(S);
    for (std::size_t i = 0; i < S; ++i) {
        if (!use[i]) continue;
        const auto sp = stft::analyze(*stems[i], fs, n, hop);
        spec[i].frames = sp.frames;
        spec[i].bins = sp.bins;
        spec[i].X.resize(sp.X.size());
        for (std::size_t k = 0; k < sp.X.size(); ++k) spec[i].X[k] = std::complex<float>(sp.X[k]);
    }
    std::size_t F = 0, B = 0;
    for (const auto& s : spec)
        if (s.frames) {
            F = s.frames;
            B = s.bins;
        }
    r.edges = bandEdges(fs, n, B);
    const std::size_t E = r.edges.size() - 1;
    std::vector<std::size_t> bandOf(B, 0), group(F, 0);
    for (std::size_t e = 0; e < E; ++e)
        for (std::size_t k = r.edges[e]; k < r.edges[e + 1]; ++k) bandOf[k] = e;
    for (std::size_t f = 0; f < F; ++f) group[f] = static_cast<std::size_t>(static_cast<double>(f * hop) / fs) % kGroups;
    std::vector<std::vector<Loud>> loud(S);
    for (std::size_t j = 0; j < S; ++j) {
        if (!use[j]) continue;
        for (std::size_t e = 0; e < E; ++e) loud[j].push_back(loudFrames(spec[j], r.edges[e], r.edges[e + 1]));
    }

    for (std::size_t i = 0; i < S; ++i) {
        if (!use[i]) continue;
        const Spec& own = spec[i];
        std::vector<FixedLeak> found;
        for (std::size_t j = 0; j < S; ++j) {
            if (j == i || !use[j]) continue;
            FixedLeak l;
            l.from = j;
            l.band.assign(E, 0.0);
            for (std::size_t e = 0; e < E; ++e)
                if (!loud[j][e].frames.empty()) l.band[e] = learnBand(own, spec[j], loud[j][e], r.edges[e], r.edges[e + 1], group);
            dropLoneBands(l.band);
            if (std::any_of(l.band.begin(), l.band.end(), [](cd c) { return c != cd(0.0); })) found.push_back(std::move(l));
        }
        // Rule 6, heard alone, judged over the whole spectrum with the proven relationship carried over to every band.
        // Dropping a source leaves its part in the remainder of the others, so ask again until all that are left hold.
        std::vector<std::vector<std::size_t>> alone; // per source, the frames where its leak is heard alone
        std::vector<std::vector<cd>> whole;
        double total = 0.0, left = 0.0;
        while (!found.empty()) {
            whole.clear();
            for (const auto& l : found) whole.push_back(carriedOver(l.band));
            std::vector<std::vector<double>> leakE(found.size(), std::vector<double>(F, 0.0));
            std::vector<double> rest(F, 0.0);
            total = left = 0.0;
            for (std::size_t f = 0; f < F; ++f) {
                for (std::size_t k = 0; k < B; ++k) {
                    cd y = own.at(f, k);
                    total += std::norm(y);
                    for (std::size_t s = 0; s < found.size(); ++s) {
                        const cd x = whole[s][bandOf[k]] * spec[found[s].from].at(f, k);
                        leakE[s][f] += std::norm(x);
                        y -= x;
                    }
                    rest[f] += std::norm(y);
                }
                left += rest[f];
            }
            alone.assign(found.size(), {});
            std::vector<FixedLeak> kept;
            for (std::size_t s = 0; s < found.size(); ++s) {
                const double top = *std::max_element(leakE[s].begin(), leakE[s].end());
                std::array<bool, kGroups> in{};
                for (std::size_t f = 0; f < F; ++f)
                    if (leakE[s][f] > 1e-4 * top && rest[f] < kAloneResidual * leakE[s][f]) {
                        alone[s].push_back(f);
                        in[group[f]] = true;
                    }
                found[s].aloneSeconds = static_cast<double>(alone[s].size() * hop) / fs;
                if (found[s].aloneSeconds >= kAloneSeconds && std::count(in.begin(), in.end(), true) >= 2) kept.push_back(found[s]);
            }
            const bool same = kept.size() == found.size();
            found = std::move(kept);
            if (same) break;
        }
        if (found.empty()) continue;
        if (left < kCopyResidual * total) continue; // rule 7, a copy
        // The bands this stem's own sound hid: read them from the moments the leak is heard alone.
        for (std::size_t s = 0; s < found.size(); ++s)
            for (std::size_t e = 0; e < E; ++e)
                if (found[s].band[e] == cd(0.0)) found[s].band[e] = learnAlone(own, spec, found, whole, s, alone[s], r.edges[e], r.edges[e + 1], e);
        for (auto& l : found) {
            double top = 0.0;
            for (const auto& c : l.band) top = std::max(top, std::abs(c));
            l.worstDb = 20.0 * std::log10(top);
        }
        r.into[i] = std::move(found);
    }
    return r;
}

std::vector<double> leakSignal(const std::vector<double>& source, const FixedLeak& leak, const std::vector<std::size_t>& edges, double fs,
                               std::size_t n) {
    auto sp = stft::analyze(source, fs, n, n / 4);
    for (std::size_t f = 0; f < sp.frames; ++f)
        for (std::size_t e = 0; e + 1 < edges.size(); ++e)
            for (std::size_t k = edges[e]; k < edges[e + 1]; ++k) sp.X[f * sp.bins + k] *= leak.band[e];
    return stft::synthesize(sp);
}

} // namespace cw::clean
