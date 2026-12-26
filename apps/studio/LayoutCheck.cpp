// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "apps/studio/LayoutCheck.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// Set by cmake/ImGuiTextHook.cmake at the top of ImDrawList::AddText, the one function all text goes through. Null = nothing happens.
extern void (*CwTextHook)(ImDrawList*, ImFont*, float, const ImVec2&, ImU32, const char*, const char*, float, const ImVec4*);

namespace cw::studio::layout {
namespace {

struct Text {
    ImRect ink, clip;
    std::string s;
    float size = 0.0f;
    ImGuiWindow* win = nullptr;
    int block = 0; // the lines of one paragraph share a number
};

struct Control {
    ImGuiID id = 0;
    ImRect box, clip;
    std::string label;
    ImGuiWindow* win = nullptr;
};

std::vector<Text> g_texts;
std::vector<Control> g_controls;
int g_block = 0;

std::string f1(float v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1f", static_cast<double>(v));
    return b;
}

// A tooltip, menu or list that opens over the page lies on top of it on purpose.
bool floats(const ImGuiWindow* w) {
    for (; w; w = w->ParentWindow)
        if (w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)) return true;
    return false;
}

// The part of a line that has ink, letter by letter as the font has it.
void line(ImFont* font, float size, ImVec2 at, const char* a, const char* b, ImRect clip, ImGuiWindow* win) {
    const float k = size / font->FontSize;
    float x = IM_TRUNC(at.x);
    const float y = IM_TRUNC(at.y);
    ImRect ink(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (const char* p = a; p < b;) {
        unsigned c = 0;
        p += std::max(1, ImTextCharFromUtf8(&c, p, b));
        if (c < 32) continue;
        const ImFontGlyph* g = font->FindGlyph(static_cast<ImWchar>(c));
        if (!g) continue;
        if (g->Visible) ink.Add(ImRect(x + g->X0 * k, y + g->Y0 * k, x + g->X1 * k, y + g->Y1 * k));
        x += g->AdvanceX * k;
    }
    if (ink.Min.x > ink.Max.x) return; // only spaces
    g_texts.push_back({ink, clip, std::string(a, b), size, win, g_block});
}

void onText(ImDrawList* dl, ImFont* font, float size, const ImVec2& pos, ImU32 col, const char* a, const char* b, float wrap, const ImVec4* fine) {
    if ((col & IM_COL32_A_MASK) == 0 || !a || a == b || a[0] == 0) return;
    if (!font) font = ImGui::GetFont();
    if (size == 0.0f) size = ImGui::GetFontSize();
    if (!b) b = a + std::strlen(a);
    ImRect clip(dl->_CmdHeader.ClipRect);
    if (fine) clip.ClipWithFull(ImRect(*fine));
    ImGuiWindow* win = dl->_OwnerName ? ImGui::FindWindowByName(dl->_OwnerName) : nullptr; // the panel it is painted on
    if (!win) win = GImGui->CurrentWindow;
    ++g_block;
    float y = pos.y;
    for (const char* p = a; p <= b && p; ) {
        const char* e = static_cast<const char*>(std::memchr(p, '\n', static_cast<std::size_t>(b - p)));
        if (!e) e = b;
        const char* q = p;
        do { // a paragraph may be wrapped over several lines
            const char* stop = wrap > 0.0f ? font->CalcWordWrapPositionA(size / font->FontSize, q, e, wrap) : e;
            if (stop == q && q < e) ++stop;
            line(font, size, ImVec2(pos.x, y), q, stop, clip, win);
            y += size;
            q = stop;
            while (wrap > 0.0f && q < e && *q == ' ') ++q;
        } while (q < e);
        if (e >= b) break;
        p = e + 1;
    }
}

// Can a scroll bar the user sees bring back what is hidden in this direction?
bool scrolls(const ImGuiWindow* w, int axis) {
    for (; w && (w->Flags & ImGuiWindowFlags_ChildWindow); w = w->ParentWindow)
        if (axis == 1 ? w->ScrollbarY : w->ScrollbarX) return true;
    return w && (axis == 1 ? w->ScrollbarY : w->ScrollbarX);
}

bool seen(const ImRect& r, const ImRect& clip) {
    ImRect v = r;
    v.ClipWith(clip);
    return v.Min.x < v.Max.x && v.Min.y < v.Max.y;
}

// Areas the mouse works on that are not drawn as a control (a time line, a picture): what lies on them is meant to.
bool canvas(const std::string& label) {
    for (const char* e : {"Hit", "##seek", "##scroll"}) {
        const std::string s = e;
        if (label.size() >= s.size() && label.compare(label.size() - s.size(), s.size(), s) == 0) return true;
    }
    return false;
}

std::string shown(const std::string& label) { // "##IMPORT" and "IMPORT##x" both read IMPORT
    const std::size_t from = label.rfind("##", 0) == 0 ? 2 : 0;
    return label.substr(from, label.find("##", from) - from);
}

} // namespace

void listen(bool on) {
    CwTextHook = on ? onText : nullptr;
    GImGui->TestEngineHookItems = on;
    newFrame();
}

void newFrame() {
    g_texts.clear();
    g_controls.clear();
}

void onItem(ImGuiID id, const ImRect& bb) {
    ImGuiWindow* w = GImGui->CurrentWindow;
    g_controls.push_back({id, bb, w->ClipRect, std::string(), w});
}

void onItemLabel(ImGuiID id, const char* label) {
    for (auto it = g_controls.rbegin(); it != g_controls.rend(); ++it)
        if (it->id == id) {
            if (!label || !std::strstr(label, "/##")) it->label = label ? label : "?"; // a panel goes by its whole path; panels are judged below
            return;
        }
}

std::vector<Fault> judge(Count* count) {
    std::vector<Fault> out;
    // Dear ImGui's spare window ("Debug") is laid out every frame, for what is drawn outside of every window. The app draws nothing there, and
    // its own page lies over all of it: nobody ever sees it.
    const auto spare = [](const ImGuiWindow* w) { return w && w->IsFallbackWindow; };
    std::erase_if(g_texts, [&](const Text& t) { return spare(t.win); });
    std::erase_if(g_controls, [&](const Control& c) { return spare(c.win); });
    const auto add = [&](const char* kind, const std::string& text, const std::string& detail, const ImRect& r) {
        out.push_back({kind, text, detail, r.Min.x, r.Min.y, r.Max.x, r.Max.y});
    };
    constexpr float kSlack = 0.75f; // half a pixel of anti-aliasing is not a cut letter
    // ---- letters outside their area, and letters too small to read
    for (const auto& t : g_texts) {
        const float left = t.clip.Min.x - t.ink.Min.x, right = t.ink.Max.x - t.clip.Max.x, top = t.clip.Min.y - t.ink.Min.y, bottom = t.ink.Max.y - t.clip.Max.y;
        const float h = std::max(left, right), v = std::max(top, bottom);
        if ((h > kSlack && !scrolls(t.win, 0)) || (v > kSlack && !scrolls(t.win, 1)))
            add("CUT OFF", t.s, h > kSlack ? f1(h) + " px too wide" : f1(v) + " px too high", t.ink);
        if (seen(t.ink, t.clip) && t.size < kSmallestFontPx) add("TOO SMALL", t.s, f1(t.size) + " px letters", t.ink);
    }
    // ---- letters on letters
    for (std::size_t i = 0; i < g_texts.size(); ++i) {
        const auto& a = g_texts[i];
        ImRect ra = a.ink;
        ra.ClipWith(a.clip);
        if (ra.Min.x >= ra.Max.x || ra.Min.y >= ra.Max.y) continue;
        for (std::size_t j = i + 1; j < g_texts.size(); ++j) {
            const auto& b = g_texts[j];
            ImRect rb = b.ink;
            rb.ClipWith(b.clip);
            const float w = std::min(ra.Max.x, rb.Max.x) - std::max(ra.Min.x, rb.Min.x), h = std::min(ra.Max.y, rb.Max.y) - std::max(ra.Min.y, rb.Min.y);
            if (w <= kSlack || h <= kSlack) continue;
            if (a.s == b.s && std::fabs(a.ink.Min.x - b.ink.Min.x) <= 4.0f && std::fabs(a.ink.Min.y - b.ink.Min.y) <= 4.0f) continue; // its own shadow
            if (floats(a.win) != floats(b.win)) continue;
            if (a.block == b.block) continue; // the font's own line distance: the dots of an U with dots reach the line above
            add("OVERLAP", a.s, "with \"" + b.s + "\"", ra);
        }
    }
    // ---- letters that run into a control, and controls that are not whole
    for (const auto& c : g_controls) {
        if (c.label.empty()) continue; // child panels and the like
        const float h = std::max(c.clip.Min.x - c.box.Min.x, c.box.Max.x - c.clip.Max.x), v = std::max(c.clip.Min.y - c.box.Min.y, c.box.Max.y - c.clip.Max.y);
        if (!canvas(c.label) && ((h > 1.5f && !scrolls(c.win, 0)) || (v > 1.5f && !scrolls(c.win, 1))))
            add("CONTROL CUT", shown(c.label), h > 1.5f ? f1(h) + " px too wide" : f1(v) + " px too high", c.box);
        if (canvas(c.label)) continue;
        ImRect rc = c.box;
        rc.ClipWith(c.clip);
        if (rc.Min.x >= rc.Max.x || rc.Min.y >= rc.Max.y) continue;
        for (const auto& t : g_texts) {
            ImRect rt = t.ink;
            rt.ClipWith(t.clip);
            const float w = std::min(rc.Max.x, rt.Max.x) - std::max(rc.Min.x, rt.Min.x), hh = std::min(rc.Max.y, rt.Max.y) - std::max(rc.Min.y, rt.Min.y);
            if (w <= kSlack || hh <= kSlack || floats(c.win) != floats(t.win)) continue;
            ImRect grown = rc;
            grown.Expand(1.0f);
            if (!grown.Contains(rt)) add("UNDER CONTROL", t.s, "runs into \"" + shown(c.label) + "\"", rt);
        }
        for (const auto& d : g_controls) { // control on control
            if (&d <= &c || d.label.empty() || canvas(d.label) || floats(c.win) != floats(d.win)) continue;
            ImRect rd = d.box;
            rd.ClipWith(d.clip);
            const float w = std::min(rc.Max.x, rd.Max.x) - std::max(rc.Min.x, rd.Min.x), hh = std::min(rc.Max.y, rd.Max.y) - std::max(rc.Min.y, rd.Min.y);
            if (w > 1.5f && hh > 1.5f && !rc.Contains(rd) && !rd.Contains(rc)) add("OVERLAP", shown(c.label), "control on control \"" + shown(d.label) + "\"", rc);
        }
    }
    // ---- panels that are not whole
    std::size_t panels = 0;
    for (const ImGuiWindow* w : GImGui->Windows) {
        if (!w->Active || w->Hidden || !(w->Flags & ImGuiWindowFlags_ChildWindow) || !w->ParentWindow) continue;
        ++panels;
        const std::string name = w->Name;
        const ImRect r = w->Rect(), p = w->ParentWindow->InnerRect;
        const float h = std::max(p.Min.x - r.Min.x, r.Max.x - p.Max.x), v = std::max(p.Min.y - r.Min.y, r.Max.y - p.Max.y);
        if ((h > 1.5f && !scrolls(w->ParentWindow, 0)) || (v > 1.5f && !scrolls(w->ParentWindow, 1)))
            add("PANEL CUT", name, h > 1.5f ? f1(h) + " px outside its parent" : f1(v) + " px below its parent", r);
        const float over = std::max(w->ScrollMax.y, w->ScrollMax.x);
        if ((w->ScrollMax.y > 1.5f && !w->ScrollbarY) || (w->ScrollMax.x > 1.5f && !w->ScrollbarX)) add("PANEL CUT", name, "holds " + f1(over) + " px more than it shows, with no scroll bar", r);
    }
    if (count) *count = {g_texts.size(), g_controls.size(), panels};
    return out;
}

std::vector<Panel> panels() {
    std::vector<Panel> out;
    for (const ImGuiWindow* w : GImGui->Windows) {
        if (!w->Active || w->Hidden || !(w->Flags & ImGuiWindowFlags_ChildWindow) || !w->ParentWindow || floats(w)) continue;
        const ImRect r = w->Rect();
        out.push_back({w->Name, r.Min.x, r.Min.y, r.Max.x, r.Max.y, w->ScrollbarX || w->ScrollbarY});
    }
    return out;
}

std::vector<Fault> moved(const std::vector<Panel>& before, const std::vector<Panel>& now) {
    std::vector<Fault> out;
    for (const auto& n : now) {
        const auto b = std::find_if(before.begin(), before.end(), [&](const Panel& p) { return p.name == n.name; });
        if (b == before.end()) { out.push_back({"FLICKER", n.name, "was not there one frame ago", n.x0, n.y0, n.x1, n.y1}); continue; }
        if (b->bar != n.bar) out.push_back({"FLICKER", n.name, "its scroll bar comes and goes", n.x0, n.y0, n.x1, n.y1});
        else if (std::fabs(b->x0 - n.x0) + std::fabs(b->y0 - n.y0) + std::fabs(b->x1 - n.x1) + std::fabs(b->y1 - n.y1) > 0.5f)
            out.push_back({"FLICKER", n.name, "moves or changes its size", n.x0, n.y0, n.x1, n.y1});
    }
    return out;
}

} // namespace cw::studio::layout

// ---- the four functions Dear ImGui calls when it is built with IMGUI_ENABLE_TEST_ENGINE (only while TestEngineHookItems is set)
void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID id, const ImRect& bb, const ImGuiLastItemData*) {
    if (id) cw::studio::layout::onItem(id, bb);
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags) { cw::studio::layout::onItemLabel(id, label); }
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }
