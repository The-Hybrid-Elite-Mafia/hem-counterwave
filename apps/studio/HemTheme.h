#pragma once
// Hybrid Elite Mafia signature look for Dear ImGui: smoked obsidian glass, brushed gunmetal panels,
// titanium borders, neon cyan signal, warm amber handles.
#include "imgui.h"

namespace cw::studio::hem {

constexpr ImU32 rgb(unsigned r, unsigned g, unsigned b, unsigned a = 255) { return IM_COL32(r, g, b, a); }

constexpr ImU32 kObsidian = rgb(0x0B, 0x0D, 0x10);  // window background
constexpr ImU32 kGunmetal = rgb(0x16, 0x1A, 0x20);  // panels
constexpr ImU32 kGunmetalHi = rgb(0x1E, 0x23, 0x2B); // raised panel / hover
constexpr ImU32 kTitanium = rgb(0x2A, 0x30, 0x3C);  // borders, grid
constexpr ImU32 kCyan = rgb(0x00, 0xF0, 0xFF);      // waveforms, meters, active
constexpr ImU32 kCyanDim = rgb(0x00, 0xF0, 0xFF, 70);
constexpr ImU32 kCyanGlow = rgb(0x00, 0xF0, 0xFF, 28);
constexpr ImU32 kAmber = rgb(0xFF, 0x8C, 0x00);     // playhead, loop, "removed" lanes, warnings
constexpr ImU32 kAmberDim = rgb(0xFF, 0x8C, 0x00, 60);
constexpr ImU32 kAmberGlow = rgb(0xFF, 0x8C, 0x00, 24);
constexpr ImU32 kText = rgb(0xE6, 0xEA, 0xF0);
constexpr ImU32 kTextDim = rgb(0x8A, 0x93, 0xA3);
constexpr ImU32 kOver = rgb(0xFF, 0x3B, 0x30);      // true overs only (> 0 dBFS)

ImVec4 toVec(ImU32 c);
void applyTheme(float scale);

} // namespace cw::studio::hem
