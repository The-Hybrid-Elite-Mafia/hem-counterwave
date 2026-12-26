#include "engines/declick/SideCheck.h"

#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Parallel.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace cw::declick {

std::vector<double> sideShares(const AudioBuffer& in, const AudioBuffer& out, const std::vector<DetectedEvent>& events, double strength, std::size_t arOrder) {
    std::vector<double> share(events.size(), std::nan(""));
    if (in.channels() != 2 || !(strength > 0.0) || arOrder == 0) return share;
    const std::size_t N = in.frames(), p = arOrder, context = std::max<std::size_t>(4 * p, static_cast<std::size_t>(0.013 * in.sampleRate()));
    const auto changed = [&](int c, std::size_t a, std::size_t b) {
        return !std::equal(in.channel(c).begin() + static_cast<std::ptrdiff_t>(a), in.channel(c).begin() + static_cast<std::ptrdiff_t>(b), out.channel(c).begin() + static_cast<std::ptrdiff_t>(a));
    };
    par::forEach(events.size(), [&](std::size_t k) { // every place is judged against the song with all repairs in it; none is taken back until all are judged
        const auto& ev = events[k];
        if (ev.kind == "protected-transient" || ev.channel < 0 || ev.channel > 1 || ev.length == 0 || ev.start >= N) return;
        const std::size_t s0 = ev.start, s1 = std::min(N, ev.start + ev.length);
        if (!changed(ev.channel, s0, s1) || changed(1 - ev.channel, s0, s1)) return;
        // The side signal around the place, as it is with the repairs. Always the full repairs, also when only a part of them is wanted: whether a
        // place is the music does not depend on the strength, and 50% stays exactly half of 100%.
        const auto full = [&](int c, std::size_t n) {
            const double x = in.channel(c)[n], y = out.channel(c)[n];
            return strength == 1.0 ? y : x + (y - x) / strength;
        };
        const std::size_t a = s0 > context ? s0 - context : 0, b = std::min(N, s1 + context);
        std::vector<double> side(b - a);
        for (std::size_t n = a; n < b; ++n) side[n - a] = 0.5 * (full(0, n) - full(1, n));
        std::vector<std::span<const double>> clean;
        if (s0 - a > p) clean.emplace_back(side.data(), s0 - a);
        if (b - s1 > p) clean.emplace_back(side.data() + (s1 - a), b - s1);
        if (clean.empty()) return;
        const auto model = ar::burg(clean, p);
        if (!model.ok) return;
        // what the full repair takes out of the side signal
        const double sign = ev.channel == 0 ? 0.5 : -0.5;
        std::vector<double> removed(s1 - s0);
        for (std::size_t n = s0; n < s1; ++n) removed[n - s0] = sign * (in.channel(ev.channel)[n] - out.channel(ev.channel)[n]) / strength;
        // what is there: the side signal with this one repair left out
        for (std::size_t n = s0; n < s1; ++n) side[n - a] += removed[n - s0];
        double dot = 0.0, own = 0.0;
        for (std::size_t n = std::max(s0, a + p); n < std::min(b, s1 + p); ++n) {
            double e = 0.0, h = 0.0;
            for (std::size_t j = 0; j <= p; ++j) {
                e += model.a[j] * side[n - j - a];
                if (n >= s0 + j && n - j < s1) h += model.a[j] * removed[n - j - s0];
            }
            dot += e * h;
            own += h * h;
        }
        if (own > 0.0) share[k] = dot / own;
    });
    return share;
}

std::vector<unsigned char> undoShared(const AudioBuffer& in, AudioBuffer& out, const std::vector<DetectedEvent>& events, double strength, std::size_t arOrder) {
    const std::size_t N = in.frames();
    std::vector<unsigned char> shared(events.size(), 0);
    const auto share = sideShares(in, out, events, strength, arOrder);
    for (std::size_t k = 0; k < events.size(); ++k) {
        if (!(share[k] < kSideShare)) continue; // also when it was not judged
        shared[k] = 1;
        const auto& x = in.channel(events[k].channel);
        auto& y = out.channel(events[k].channel);
        for (std::size_t n = events[k].start; n < std::min(N, events[k].start + events[k].length); ++n) y[n] = x[n];
    }
    return shared;
}

} // namespace cw::declick
