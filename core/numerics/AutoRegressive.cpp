#include "core/numerics/AutoRegressive.h"

#include <cmath>

namespace cw::ar {

std::vector<double> autocorrelation(std::span<const double> x, std::size_t maxLag) {
    std::vector<double> r(maxLag + 1, 0.0);
    const std::size_t n = x.size();
    for (std::size_t lag = 0; lag <= maxLag && lag < n; ++lag) {
        double s = 0.0;
        for (std::size_t i = lag; i < n; ++i) s += x[i] * x[i - lag];
        r[lag] = s;
    }
    return r;
}

LevinsonResult levinsonDurbin(std::span<const double> r, std::size_t p) {
    LevinsonResult res;
    if (r.size() < p + 1 || !(r[0] > 0.0)) return res;
    std::vector<double> a(p + 1, 0.0), tmp(p + 1, 0.0);
    a[0] = 1.0;
    double err = r[0];
    res.reflection.assign(p, 0.0);
    for (std::size_t m = 1; m <= p; ++m) {
        double acc = r[m];
        for (std::size_t i = 1; i < m; ++i) acc += a[i] * r[m - i];
        const double k = -acc / err;
        res.reflection[m - 1] = k;
        tmp = a;
        for (std::size_t i = 1; i < m; ++i) a[i] = tmp[i] + k * tmp[m - i];
        a[m] = k;
        err *= (1.0 - k * k);
        if (!(err > 0.0)) { err = 0.0; break; }
    }
    res.a = std::move(a);
    res.predictionErrorPower = err;
    res.ok = true;
    return res;
}

BurgResult burg(const std::vector<std::span<const double>>& segments, std::size_t p) {
    BurgResult res;
    std::vector<std::vector<double>> f, b;
    double energy = 0.0;
    std::size_t total = 0;
    for (const auto& s : segments) {
        if (s.size() < p + 1) continue;
        f.emplace_back(s.begin(), s.end());
        b.emplace_back(s.begin(), s.end());
        for (double v : s) energy += v * v;
        total += s.size();
    }
    if (f.empty() || !(energy > 0.0)) return res;

    std::vector<double> a(p + 1, 0.0), tmp;
    a[0] = 1.0;
    double err = energy / static_cast<double>(total);
    for (std::size_t m = 1; m <= p; ++m) {
        double num = 0.0, den = 0.0;
        for (std::size_t s = 0; s < f.size(); ++s) {
            const auto& fs = f[s];
            const auto& bs = b[s];
            for (std::size_t n = m; n < fs.size(); ++n) {
                num += fs[n] * bs[n - 1];
                den += fs[n] * fs[n] + bs[n - 1] * bs[n - 1];
            }
        }
        if (!(den > 0.0)) break;
        const double k = -2.0 * num / den;
        tmp = a;
        for (std::size_t i = 1; i < m; ++i) a[i] = tmp[i] + k * tmp[m - i];
        a[m] = k;
        for (std::size_t s = 0; s < f.size(); ++s) {
            auto& fs = f[s];
            auto& bs = b[s];
            for (std::size_t n = fs.size() - 1; n >= m; --n) {
                const double fn = fs[n];
                const double bn1 = bs[n - 1];
                fs[n] = fn + k * bn1;
                bs[n] = bn1 + k * fn;
                if (n == m) break;
            }
        }
        err *= (1.0 - k * k);
    }
    res.a = std::move(a);
    res.predictionErrorPower = err;
    res.ok = true;
    return res;
}

BurgResult burg(std::span<const double> x, std::size_t p) {
    std::vector<std::span<const double>> segs{x};
    return burg(segs, p);
}

void forwardError(std::span<const double> x, std::span<const double> a, std::span<double> out) {
    const std::size_t p = a.size() - 1;
    for (std::size_t n = 0; n < x.size(); ++n) {
        if (n < p) { out[n] = 0.0; continue; }
        double s = 0.0;
        for (std::size_t k = 0; k <= p; ++k) s += a[k] * x[n - k];
        out[n] = s;
    }
}

void backwardError(std::span<const double> x, std::span<const double> a, std::span<double> out) {
    const std::size_t p = a.size() - 1;
    const std::size_t N = x.size();
    for (std::size_t n = 0; n < N; ++n) {
        if (n + p >= N) { out[n] = 0.0; continue; }
        double s = 0.0;
        for (std::size_t k = 0; k <= p; ++k) s += a[k] * x[n + k];
        out[n] = s;
    }
}

} // namespace cw::ar
