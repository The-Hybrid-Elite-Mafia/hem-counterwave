// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "apps/studio/SpotLine.h"

#include "apps/studio/Fit.h"
#include "apps/studio/HemTheme.h"

#include <algorithm>
#include <sstream>

namespace cw::studio {

namespace {

struct Piece {
    std::string text;
    double sec = -1.0;      // a time to click
    bool sticks = false;    // no space in front (the full stop after a time)
};

void words(std::vector<Piece>& out, const std::string& t) {
    std::istringstream in(t);
    for (std::string w; in >> w;) out.push_back({w, -1.0, false});
}

} // namespace

double spotLine(ImDrawList* dl, const char* id, ImFont* font, float size, ImVec2 at, float maxW, int lines, const std::vector<validation::Spot>& spots,
                const std::string& reason, const std::string& ending, float s) {
    const auto times = validation::spotsBySecond(spots);
    const float space = fit::width(font, size, " "), pad = 6 * s, lineH = size + 6 * s;
    constexpr std::size_t kMostTimes = 8;
    const std::size_t n = std::min(times.size(), kMostTimes);
    std::vector<Piece> all;
    if (n > 0) {
        words(all, "Listen closely at");
        for (std::size_t i = 0; i < n; ++i) {
            if (i > 0 && i + 1 == times.size()) words(all, "and");
            all.push_back({validation::clockText(times[i].sec), times[i].sec, false});
        }
        if (times.size() > n) words(all, "and " + std::to_string(times.size() - n) + " more (orange marks)");
        all.push_back({".", -1.0, true});
    }
    words(all, reason);
    words(all, ending);

    // where every piece goes; the last line that is allowed ends in "..." when there is more
    struct Placed { std::size_t piece; float x; int line; std::string text; };
    std::vector<Placed> put;
    float x = 0.0f;
    int line = 0;
    bool cut = false;
    const float dots = fit::width(font, size, "...");
    for (std::size_t i = 0; i < all.size() && !cut; ++i) {
        const Piece& p = all[i];
        const float w = fit::width(font, size, p.text) + (p.sec >= 0.0 ? 2 * pad : 0.0f);
        float from = x + (x > 0.0f && !p.sticks ? space : 0.0f);
        const bool last = line == lines - 1;
        const float room = last && i + 1 < all.size() ? maxW - dots : maxW; // keep place for the dots
        if (from + w > room && x > 0.0f) {
            if (last) {
                float rest = from; // does everything that is left still fit without the dots?
                for (std::size_t j = i; j < all.size(); ++j) rest += (j > i && !all[j].sticks ? space : 0.0f) + fit::width(font, size, all[j].text) + (all[j].sec >= 0.0 ? 2 * pad : 0.0f);
                if (rest > maxW) { cut = true; break; }
            } else {
                ++line;
                from = 0.0f;
            }
        }
        put.push_back({i, from, line, p.text});
        x = from + w;
    }
    double hit = -1.0;
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    for (const auto& q : put) {
        const Piece& p = all[q.piece];
        const float px = at.x + q.x, py = at.y + static_cast<float>(q.line) * lineH;
        if (p.sec < 0.0) {
            dl->AddText(font, size, ImVec2(px, py), hem::kAmber, q.text.c_str());
            continue;
        }
        const float w = fit::width(font, size, q.text) + 2 * pad;
        const ImVec2 a(px, py - 2 * s), b(px + w, py + size + 2 * s);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(static_cast<int>(q.piece));
        if (ImGui::InvisibleButton("##time", ImVec2(b.x - a.x, b.y - a.y))) hit = p.sec;
        ImGui::PopID();
        const bool hover = ImGui::IsItemHovered();
        if (hover) ImGui::SetTooltip("Jump there and play");
        dl->AddRectFilled(a, b, hover ? hem::kAmber : hem::rgb(0xFF, 0x8C, 0x00, 46), 4 * s);
        dl->AddRect(a, b, hem::kAmber, 4 * s, 0, 1.0f * s);
        dl->AddText(font, size, ImVec2(px + pad, py), hover ? hem::rgb(0x12, 0x0B, 0x02) : hem::rgb(0xFF, 0xD0, 0x90), q.text.c_str());
    }
    if (cut) {
        dl->AddText(font, size, ImVec2(at.x + x, at.y + static_cast<float>(line) * lineH), hem::kAmber, "...");
        const ImVec2 a(at.x + x, at.y + static_cast<float>(line) * lineH);
        if (ImGui::IsMouseHoveringRect(ImVec2(at.x, at.y), ImVec2(at.x + maxW, a.y + size)) && !ImGui::IsAnyItemHovered() && ImGui::IsWindowHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
            ImGui::TextUnformatted((reason + " " + ending).c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(back);
    return hit;
}

} // namespace cw::studio
