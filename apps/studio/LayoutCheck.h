#pragma once
// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// HEM CounterWave Studio - the layout test. It listens to every text and every control Dear ImGui really draws in a frame and says which
// ones a person could not read or use:
//   CUT OFF       letters outside the area they are allowed to show in (a button, a panel, the window)
//   OVERLAP       letters on top of other letters
//   UNDER CONTROL letters that run into a button, slider or switch they do not belong to
//   CONTROL CUT   a button, slider or switch that is partly outside its panel
//   PANEL CUT     a panel that is partly outside the window, or that holds more than it shows and cannot be scrolled
//   TOO SMALL     letters under 9 pixels high
//   FLICKER       a panel or its scroll bar that keeps changing while nothing happens
// What a scroll bar brings back is not cut off. Nothing here runs unless the program is started with --check-layout.
#include <string>
#include <vector>

namespace cw::studio::layout {

inline constexpr float kSmallestFontPx = 9.0f;

struct Fault {
    std::string kind, text, detail;
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f; // where, in pixels
};

struct Count { std::size_t texts = 0, controls = 0, panels = 0; }; // what one frame held, so an empty screen cannot pass

void listen(bool on);   // from now on every text and control is written down (needs a Dear ImGui context)
void newFrame();        // before ImGui::NewFrame(): forget the last frame
std::vector<Fault> judge(Count* seen = nullptr); // after ImGui::Render(): what is wrong with this frame

struct Panel {
    std::string name;
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    bool bar = false; // its scroll bar is there
};
std::vector<Panel> panels(); // after ImGui::Render(): every panel of this frame
std::vector<Fault> moved(const std::vector<Panel>& before, const std::vector<Panel>& now); // the panels that are not as they were one frame ago

} // namespace cw::studio::layout
