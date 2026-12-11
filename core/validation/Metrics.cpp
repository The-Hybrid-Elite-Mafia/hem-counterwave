#include "core/validation/Metrics.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace cw::metrics {

double snrDb(const std::vector<double>& ref, const std::vector<double>& test) {
    double s = 0.0, e = 0.0;
    for (std::size_t i = 0; i < ref.size() && i < test.size(); ++i) {
        s += ref[i] * ref[i];
        const double d = ref[i] - test[i];
        e += d * d;
    }
    if (e == 0.0) return std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(s / e);
}

double regionSnrDb(const std::vector<double>& ref, const std::vector<double>& test,
                   const std::vector<std::pair<std::size_t, std::size_t>>& regions) {
    double s = 0.0, e = 0.0;
    for (auto [st, len] : regions)
        for (std::size_t i = st; i < st + len && i < ref.size(); ++i) {
            s += ref[i] * ref[i];
            const double d = ref[i] - test[i];
            e += d * d;
        }
    if (e == 0.0) return std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(s / e);
}

double maxAbsDiff(const AudioBuffer& a, const AudioBuffer& b) {
    if (!a.sameShape(b)) return std::numeric_limits<double>::infinity();
    double m = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) m = std::max(m, std::fabs(a.channel(c)[i] - b.channel(c)[i]));
    return m;
}

bool bitIdentical(const AudioBuffer& a, const AudioBuffer& b) {
    if (!a.sameShape(b)) return false;
    for (int c = 0; c < a.channels(); ++c)
        if (a.frames() && std::memcmp(a.data(c), b.data(c), a.frames() * sizeof(double)) != 0) return false;
    return true;
}

std::size_t differingSamples(const AudioBuffer& a, const AudioBuffer& b) {
    if (!a.sameShape(b)) return static_cast<std::size_t>(-1);
    std::size_t n = 0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i)
            if (std::memcmp(&a.channel(c)[i], &b.channel(c)[i], sizeof(double)) != 0) ++n;
    return n;
}

} // namespace cw::metrics
