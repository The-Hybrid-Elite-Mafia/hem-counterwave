#pragma once
// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// HEM CounterWave Studio - what the app's own check found, in plain words, with the times to listen at. Every time is a button.
#include "core/validation/RealSong.h"

#include "imgui.h"

#include <string>
#include <vector>

namespace cw::studio {

// How long before a spot the song starts playing when its time is clicked, so the ear hears it coming.
inline constexpr double kLeadInSeconds = 1.0;

// "Listen closely at [0:41] and [1:07]. <reason>" over at most `lines` lines (what does not fit ends in "...", and then everything shows on
// hover). Returns the time of the spot that was clicked, or a negative number.
double spotLine(ImDrawList* dl, const char* id, ImFont* font, float size, ImVec2 at, float maxW, int lines, const std::vector<validation::Spot>& spots,
                const std::string& reason, const std::string& ending, float s);

} // namespace cw::studio
