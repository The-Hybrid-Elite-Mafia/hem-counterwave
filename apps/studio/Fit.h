#pragma once
// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// HEM CounterWave Studio - making text and buttons fit: how big everything is drawn for this window and this Windows zoom, names that
// are shortened with "..." (the full name shows on hover), and button words that never leave their button.
#include "imgui.h"

#include <string>

namespace cw::studio::fit {

inline constexpr float kReadable = 9.0f; // pixels: no letter is drawn smaller than this

// How big to draw a page laid out for layoutW x layoutH pixels: the Windows zoom, but never more than fits in the window.
float scaleFor(float zoom, float windowW, float windowH, float layoutW, float layoutH);

float width(ImFont* font, float size, const std::string& text);
// The size for scales and side notes: this share of the font, but never smaller than can be read.
inline float note(const ImFont* font, float share) { const float v = font->FontSize * share; return v < kReadable ? kReadable : v; }
// The text itself when it fits, else as much of it as fits with "..." at the end (whole letters only).
std::string shorten(ImFont* font, float size, const std::string& text, float maxW);

// Text in the middle of a box, line by line. Letters get smaller before they would touch the edges.
void label(ImDrawList* dl, ImFont* font, float size, ImVec2 a, ImVec2 b, ImU32 col, const std::string& text, float padX, float padY);

// One line from a left edge: letters get smaller before they would pass maxW. Returns the width used.
float left(ImDrawList* dl, ImFont* font, float size, ImVec2 at, float maxW, ImU32 col, const std::string& text);

// A name at a place with a limited width: shortened when it is too long, and then the full name shows on hover.
void name(ImDrawList* dl, ImFont* font, float size, ImVec2 at, float maxW, ImU32 col, const std::string& text, const char* id);

// The studio's button. The part of the label after ## is not shown.
bool button(const char* label, ImVec2 size, bool active, bool enabled, ImU32 accent, float s, bool sheen);

// How far a job is, with the percentage in the middle.
void progressBar(ImDrawList* dl, ImVec2 a, ImVec2 b, float share, ImFont* font, float size, float s);

} // namespace cw::studio::fit
