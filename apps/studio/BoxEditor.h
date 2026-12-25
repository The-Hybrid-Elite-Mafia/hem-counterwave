#pragma once
// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// The mouse work of the SPECTRAL SURGERY tab without any drawing: where a point of the spectrogram is in time and
// frequency, which box or edge the mouse is on, and what a drag makes of a box. Boxes themselves belong to
// RestorationModel; the repair is engines/surgeon.
#include "engines/surgeon/Surgeon.h"

#include <vector>

namespace cw::studio {

struct BoxCanvas {
    float x0 = 0.0f, y0 = 0.0f, x1 = 1.0f, y1 = 1.0f; // the picture on the screen, y0 at the top
    double viewStart = 0.0, viewLen = 1.0;            // seconds at the left edge / across
    double fLo = 30.0, fHi = 24000.0;                 // the picture's lowest and highest frequency, log scale
    double songSeconds = 1.0;

    double timeAt(float x) const;
    double hzAt(float y) const; // the bottom edge reads 0 Hz, the top edge fHi: a box drawn to an edge goes all the way
    float xOf(double seconds) const;
    float yOf(double hz) const; // frequencies under the picture sit on its bottom edge
};

// What a press takes hold of; edges can be combined (a corner).
enum : unsigned { kGrabNone = 0, kGrabLeft = 1, kGrabRight = 2, kGrabTop = 4, kGrabBottom = 8, kGrabMove = 16, kGrabNew = 32 };

struct BoxHit {
    int index = -1; // -1: no box here, a press starts a new one
    unsigned grab = kGrabNew;
};

// The selected box is looked at first (its edges can be taken within `reach` pixels), then the smallest box under the point.
BoxHit hitBox(const BoxCanvas& c, const std::vector<surgeon::Box>& boxes, int selected, float x, float y, float reach);

// The box a drag from (px, py) to (x, y) makes. `from` is the box at the press (its tool is kept); kGrabNew ignores its size.
surgeon::Box dragBox(const BoxCanvas& c, const surgeon::Box& from, unsigned grab, float px, float py, float x, float y);

} // namespace cw::studio
