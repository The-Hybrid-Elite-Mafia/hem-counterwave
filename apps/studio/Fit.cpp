// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "apps/studio/Fit.h"

#include "apps/studio/HemTheme.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace cw::studio::fit {

float scaleFor(float zoom, float windowW, float windowH, float layoutW, float layoutH) {
    const float most = std::min(windowW / layoutW, windowH / layoutH);
    // in steps of 1/50, rounded down: dragging a window edge does not rebuild the letters for every pixel
    return std::max(0.5f, std::floor(std::min(std::clamp(zoom, 1.0f, 4.0f), most) * 50.0f + 0.01f) / 50.0f);
}

float width(ImFont* font, float size, const std::string& text) { return font->CalcTextSizeA(size, 1e9f, 0.0f, text.c_str()).x; }

std::string shorten(ImFont* font, float size, const std::string& text, float maxW) {
    if (width(font, size, text) <= maxW) return text;
    std::string t = text;
    while (!t.empty() && width(font, size, t + "...") > maxW) {
        while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back(); // the rest of one letter
        if (!t.empty()) t.pop_back();
    }
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t + "...";
}

void label(ImDrawList* dl, ImFont* font, float size, ImVec2 a, ImVec2 b, ImU32 col, const std::string& text, float padX, float padY) {
    std::vector<std::string> lines(1);
    for (char c : text) {
        if (c == '\n') lines.emplace_back();
        else lines.back() += c;
    }
    float w = 0.0f;
    for (const auto& l : lines) w = std::max(w, width(font, size, l));
    const float n = static_cast<float>(lines.size()), roomW = b.x - a.x - 2.0f * padX, roomH = b.y - a.y - 2.0f * padY;
    float k = 1.0f;
    if (w > roomW && w > 0.0f) k = std::min(k, roomW / w);
    if (n * size > roomH) k = std::min(k, roomH / (n * size));
    size *= std::max(k, 0.1f);
    float y = a.y + (b.y - a.y - n * size) * 0.5f;
    for (const auto& l : lines) {
        dl->AddText(font, size, ImVec2(a.x + (b.x - a.x - width(font, size, l)) * 0.5f, y), col, l.c_str());
        y += size;
    }
}

float left(ImDrawList* dl, ImFont* font, float size, ImVec2 at, float maxW, ImU32 col, const std::string& text) {
    const float w = width(font, size, text), k = w > maxW && w > 0.0f ? std::max(0.1f, maxW / w) : 1.0f;
    dl->AddText(font, size * k, ImVec2(at.x, at.y + size * (1.0f - k) * 0.5f), col, text.c_str());
    return w * k;
}

void name(ImDrawList* dl, ImFont* font, float size, ImVec2 at, float maxW, ImU32 col, const std::string& text, const char* id) {
    const std::string t = shorten(font, size, text, maxW);
    dl->AddText(font, size, at, col, t.c_str());
    if (t == text) return;
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(at);
    ImGui::InvisibleButton(id, ImVec2(std::max(1.0f, width(font, size, t)), size));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text.c_str());
    ImGui::SetCursorScreenPos(back);
}

bool button(const char* label_, ImVec2 size, bool active, bool enabled, ImU32 accent, float s, bool sheen) {
    ImGui::PushStyleColor(ImGuiCol_Button, active ? hem::toVec(hem::rgb(0x00, 0x3C, 0x44)) : hem::toVec(hem::rgb(0x1C, 0x21, 0x29)));
    ImGui::PushStyleColor(ImGuiCol_Border, active ? hem::toVec(accent) : hem::toVec(hem::kTitanium));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, active ? 2.0f : 1.0f);
    ImGui::BeginDisabled(!enabled);
    const std::string text = label_;
    const bool pressed = ImGui::Button(("##" + text).c_str(), size); // the words are drawn below, so they can be made to fit
    ImGui::EndDisabled();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (sheen) // brushed-metal sheen on the top half
        dl->AddRectFilledMultiColor(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, (a.y + b.y) * 0.5f), hem::rgb(255, 255, 255, 14), hem::rgb(255, 255, 255, 14),
                                    hem::rgb(255, 255, 255, 0), hem::rgb(255, 255, 255, 0));
    label(dl, ImGui::GetFont(), ImGui::GetFontSize(), a, b, !enabled ? hem::rgb(0x55, 0x5C, 0x68) : active ? accent : hem::kText, text.substr(0, text.find("##")), 4.0f * s, 1.0f * s);
    if (active) dl->AddRect(ImVec2(a.x - 2, a.y - 2), ImVec2(b.x + 2, b.y + 2), accent == hem::kCyan ? hem::kCyanGlow : hem::kAmberGlow, 6.0f, 0, 4.0f);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    return pressed && enabled;
}

void progressBar(ImDrawList* dl, ImVec2 a, ImVec2 b, float share, ImFont* font, float size, float s) {
    const float r = std::min(8 * s, (b.y - a.y) * 0.5f), t = std::clamp(share, 0.0f, 1.0f);
    dl->AddRectFilled(a, b, hem::rgb(0x10, 0x13, 0x18), r);
    dl->PushClipRect(a, ImVec2(a.x + (b.x - a.x) * t, b.y), true); // the filled part keeps the round corners of the whole bar
    dl->AddRectFilled(a, b, hem::rgb(0xE0, 0x74, 0x00), r);
    dl->AddRectFilled(a, ImVec2(b.x, (a.y + b.y) * 0.5f), hem::rgb(0xFF, 0x9C, 0x24), r, ImDrawFlags_RoundCornersTop);
    dl->PopClipRect();
    dl->AddRect(a, b, hem::kTitanium, r);
    const std::string number = std::to_string(static_cast<int>(t * 100.0f + 0.5f)) + "%";
    const float half = 0.5f * width(font, size, number) + 8 * s, mid = (a.x + b.x) * 0.5f, high = std::min(size * 0.5f + 5 * s, (b.y - a.y) * 0.5f - 1.0f), centre = (a.y + b.y) * 0.5f;
    dl->AddRectFilled(ImVec2(mid - half, centre - high), ImVec2(mid + half, centre + high), hem::rgb(0x10, 0x13, 0x18, 0xE6), std::min(r, high)); // light letters need a dark ground
    label(dl, font, size, a, b, hem::kText, number, 4 * s, 0.0f);
}

} // namespace cw::studio::fit
