#pragma once
// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// HEM CounterWave Studio - what the layout test (--check-layout) works with: the windows and Windows zooms it looks at, the test song it
// makes for itself, pictures of pages of any size (also bigger than the monitor of the test machine), and the list of faults.
#include "apps/studio/LayoutCheck.h"

#include <map>
#include <string>
#include <vector>

namespace cw::studio::layout {

struct Window {
    std::string name; // "1920x1080 at 150%"
    float w = 0.0f, h = 0.0f, zoom = 1.0f;
    bool picture = false; // a person should look at this one
};
// 1920x1080 and 2560x1600 at 100, 125, 150, 175 and 200%, each maximized (without task bar and title bar) and as the window it opens or goes
// back to; the smallest window; and a window snapped to half of the big screen.
std::vector<Window> windows(int smallestW, int smallestH);

// A few seconds of music with clicks in it, as a WAV file. Different seeds give different stems.
bool writeSong(const std::string& pathUtf8, double seconds, unsigned seed);

// Draws the frame Dear ImGui has just made into a picture of its own and writes it as a PNG file.
bool writePicture(const std::string& pathUtf8, int w, int h);

class Report {
public:
    void add(const std::string& page, const Window& win, const std::vector<Fault>& faults, const Count& seen);
    int faults() const noexcept { return total_; }
    int looks() const noexcept { return looks_; }
    std::string page(const std::string& page) const; // what was found on one page
    std::string total() const; // the last line: PASS or FAIL
    std::string text() const; // every fault once, with how many windows it was seen in

private:
    struct Entry { Fault fault; std::string page, first; int windows = 0; };
    std::map<std::string, Entry> all_;
    std::map<std::string, int> pages_; // page -> faults
    std::vector<std::string> order_;
    int total_ = 0, looks_ = 0;
};

} // namespace cw::studio::layout
