// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "apps/studio/BoxEditor.h"

#include <algorithm>
#include <cmath>

namespace cw::studio {

double BoxCanvas::timeAt(float x) const {
    return std::clamp(viewStart + static_cast<double>(x - x0) / std::max(1e-6, static_cast<double>(x1 - x0)) * viewLen, 0.0, songSeconds);
}

double BoxCanvas::hzAt(float y) const {
    const double u = static_cast<double>(y1 - y) / std::max(1e-6, static_cast<double>(y1 - y0));
    if (u <= 0.0) return 0.0;
    if (u >= 1.0) return fHi;
    return fLo * std::pow(fHi / fLo, u);
}

float BoxCanvas::xOf(double seconds) const { return x0 + static_cast<float>((seconds - viewStart) / viewLen * static_cast<double>(x1 - x0)); }

float BoxCanvas::yOf(double hz) const {
    if (hz <= fLo) return y1;
    if (hz >= fHi) return y0;
    return y1 - static_cast<float>(std::log(hz / fLo) / std::log(fHi / fLo) * static_cast<double>(y1 - y0));
}

BoxHit hitBox(const BoxCanvas& c, const std::vector<surgeon::Box>& boxes, int selected, float x, float y, float reach) {
    if (selected >= 0 && selected < static_cast<int>(boxes.size())) {
        const auto& b = boxes[static_cast<std::size_t>(selected)];
        const float l = c.xOf(b.startSec), r = c.xOf(b.endSec), t = c.yOf(b.hiHz), m = c.yOf(b.loHz);
        if (x >= l - reach && x <= r + reach && y >= t - reach && y <= m + reach) {
            unsigned g = 0;
            // a box smaller than two reaches keeps a middle to move it by
            const float rx = std::min(reach, 0.25f * (r - l)), ry = std::min(reach, 0.25f * (m - t));
            if (x <= l + rx) g |= kGrabLeft;
            else if (x >= r - rx) g |= kGrabRight;
            if (y <= t + ry) g |= kGrabTop;
            else if (y >= m - ry) g |= kGrabBottom;
            return {selected, g ? g : static_cast<unsigned>(kGrabMove)};
        }
    }
    BoxHit h;
    double smallest = 0.0;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const float l = c.xOf(boxes[i].startSec), r = c.xOf(boxes[i].endSec), t = c.yOf(boxes[i].hiHz), m = c.yOf(boxes[i].loHz);
        // boxes only a few pixels small on the screen can still be hit
        if (x < std::min(l, r - reach) || x > std::max(r, l + reach) || y < std::min(t, m - reach) || y > std::max(m, t + reach)) continue;
        const double area = static_cast<double>(r - l) * static_cast<double>(m - t);
        if (h.index >= 0 && area >= smallest) continue;
        smallest = area;
        h = {static_cast<int>(i), kGrabMove};
    }
    return h;
}

surgeon::Box dragBox(const BoxCanvas& c, const surgeon::Box& from, unsigned grab, float px, float py, float x, float y) {
    surgeon::Box b = from;
    x = std::clamp(x, c.x0, c.x1);
    y = std::clamp(y, c.y0, c.y1);
    if (grab & kGrabNew) {
        px = std::clamp(px, c.x0, c.x1);
        py = std::clamp(py, c.y0, c.y1);
        b.startSec = c.timeAt(std::min(px, x));
        b.endSec = c.timeAt(std::max(px, x));
        b.loHz = c.hzAt(std::max(py, y));
        b.hiHz = c.hzAt(std::min(py, y));
        return b;
    }
    if (grab & kGrabMove) {
        // moved as a whole: it keeps its length in time and its height on the picture, and stays inside the song
        const double len = from.endSec - from.startSec;
        const double by = static_cast<double>(x - px) / static_cast<double>(c.x1 - c.x0) * c.viewLen;
        b.startSec = std::clamp(from.startSec + by, 0.0, std::max(0.0, c.songSeconds - len));
        b.endSec = b.startSec + len;
        if (y != py) {
            const float top = c.yOf(from.hiHz), bottom = c.yOf(from.loHz);
            const float dy = std::clamp(y - py, c.y0 - top, c.y1 - bottom);
            b.hiHz = c.hzAt(top + dy);
            b.loHz = c.hzAt(bottom + dy);
        }
        return b;
    }
    if (grab & kGrabLeft) b.startSec = c.timeAt(x);
    if (grab & kGrabRight) b.endSec = c.timeAt(x);
    if (grab & kGrabTop) b.hiHz = c.hzAt(y);
    if (grab & kGrabBottom) b.loHz = c.hzAt(y);
    if (b.startSec > b.endSec) std::swap(b.startSec, b.endSec); // pulled past the other edge
    if (b.loHz > b.hiHz) std::swap(b.loHz, b.hiHz);
    return b;
}

} // namespace cw::studio
