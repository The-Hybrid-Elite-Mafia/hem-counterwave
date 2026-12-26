// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "apps/studio/SimpleView.h"

#include "apps/studio/Fit.h"
#include "apps/studio/HemTheme.h"
#include "apps/studio/SpotLine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cw::studio {
namespace {

using hem::rgb;

constexpr ImU32 kFaint = rgb(0x5A, 0x62, 0x70);

void centred(ImDrawList* dl, ImFont* f, float size, ImVec2 a, ImVec2 b, ImU32 col, const std::string& t) { fit::label(dl, f, size, a, b, col, t, 0.0f, 0.0f); }

void crownMark(ImDrawList* dl, ImVec2 o, float w, float h) {
    const ImVec2 p[] = {ImVec2(o.x, o.y + h), ImVec2(o.x, o.y + h * 0.25f), ImVec2(o.x + w * 0.25f, o.y + h * 0.6f), ImVec2(o.x + w * 0.5f, o.y),
                        ImVec2(o.x + w * 0.75f, o.y + h * 0.6f), ImVec2(o.x + w, o.y + h * 0.25f), ImVec2(o.x + w, o.y + h)};
    dl->AddTriangleFilled(p[0], p[1], p[2], rgb(0xFF, 0xB0, 0x20));
    dl->AddTriangleFilled(p[2], p[3], p[4], rgb(0xFF, 0xC0, 0x40));
    dl->AddTriangleFilled(p[4], p[5], p[6], rgb(0xFF, 0xB0, 0x20));
    dl->AddRectFilled(ImVec2(o.x, o.y + h * 0.6f), ImVec2(o.x + w, o.y + h), rgb(0xFF, 0xB0, 0x20));
    for (int i = 0; i < 3; ++i) dl->AddCircleFilled(ImVec2(o.x + w * (0.25f * static_cast<float>(i + 1)), o.y + h * 0.82f), h * 0.09f, hem::kCyan);
}

enum class Look { Plain, Next, On }; // Next = the button to press now (orange, lit). On = what is switched on (cyan).

bool bigButton(ImDrawList* dl, const char* id, ImVec2 a, ImVec2 b, ImFont* f, float size, const std::string& t, bool enabled, Look look, float s) {
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y));
    ImGui::EndDisabled();
    const bool hover = enabled && ImGui::IsItemHovered();
    const float r = 8 * s;
    ImU32 top = rgb(0x22, 0x28, 0x32), bot = rgb(0x17, 0x1B, 0x22), edge = hem::kTitanium, ink = hem::kText;
    if (look == Look::Next && enabled) { top = rgb(0xFF, 0xA8, 0x34); bot = rgb(0xE0, 0x74, 0x00); edge = rgb(0xFF, 0xC4, 0x70); ink = rgb(0x12, 0x0B, 0x02); }
    if (look == Look::On && enabled) { top = rgb(0x00, 0x4C, 0x55); bot = rgb(0x00, 0x32, 0x39); edge = hem::kCyan; ink = hem::kCyan; }
    if (!enabled) { top = rgb(0x15, 0x19, 0x1F); bot = rgb(0x12, 0x15, 0x1A); edge = rgb(0x22, 0x27, 0x30); ink = kFaint; }
    if (hover && look != Look::Next) edge = hem::kCyan;
    if (hover && look == Look::Next) top = rgb(0xFF, 0xBC, 0x5C);
    if (look == Look::Next && enabled)
        for (int k = 3; k > 0; --k) {
            const float g = 2.0f * static_cast<float>(k) * s;
            dl->AddRect(ImVec2(a.x - g, a.y - g), ImVec2(b.x + g, b.y + g), rgb(0xFF, 0x8C, 0x00, 22), r + g, 0, 3 * s);
        }
    dl->AddRectFilled(a, b, bot, r);
    const float mid = a.y + (b.y - a.y) * 0.5f;
    dl->AddRectFilled(a, ImVec2(b.x, mid), top, r, ImDrawFlags_RoundCornersTop);
    dl->AddRectFilledMultiColor(ImVec2(a.x, mid), ImVec2(b.x, b.y - r), top, top, bot, bot);
    dl->AddRect(a, b, edge, r, 0, (look == Look::Plain ? 1.0f : 1.8f) * s);
    fit::label(dl, f, size, a, b, ink, t, 10 * s, 2 * s);
    return pressed && enabled;
}

} // namespace

SimpleAction drawSimple(const SimpleState& st, const SimpleFonts& f, float s, float W, float H, double* seekTo) {
    SimpleAction act = SimpleAction::None;
    const auto listenAt = [&](double sec) {
        if (seekTo) *seekTo = std::max(0.0, sec - kLeadInSeconds);
        act = SimpleAction::Listen;
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetWindowPos();
    auto at = [&](float x, float y) { return ImVec2(o.x + x, o.y + y); };
    // ---- header
    const float hh = 78 * s;
    dl->AddRectFilledMultiColor(o, at(W, hh), rgb(0x1C, 0x21, 0x29), rgb(0x14, 0x17, 0x1D), rgb(0x0C, 0x0E, 0x12), rgb(0x18, 0x1C, 0x23));
    dl->AddLine(at(0, hh), at(W, hh), hem::kTitanium);
    dl->AddLine(at(W * 0.30f, hh), at(W * 0.70f, hh), hem::kCyanDim, 2 * s);
    crownMark(dl, at(30 * s, 14 * s), 40 * s, 19 * s);
    dl->AddText(f.title, f.title->FontSize, at(26 * s, 38 * s), hem::kText, "HEM");
    dl->AddText(f.small, f.small->FontSize, at(92 * s, 24 * s), hem::kTextDim, "HYBRID ELITE MAFIA");
    dl->AddText(f.small, f.small->FontSize, at(92 * s, 42 * s), hem::kTextDim, ("CounterWave " + st.version).c_str());
    centred(dl, f.title, f.title->FontSize * 1.25f, at(W * 0.3f, 8 * s), at(W * 0.7f, 46 * s), hem::kText, "COUNTERWAVE");
    centred(dl, f.body, f.body->FontSize, at(W * 0.3f, 48 * s), at(W * 0.7f, 68 * s), hem::kAmber, "OMEGA CONTINUUM");
    if (bigButton(dl, "##adv", at(W - 190 * s, 18 * s), at(W - 26 * s, 60 * s), f.body, f.body->FontSize, "ADVANCED", true, Look::Plain, s)) act = SimpleAction::Advanced;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The full screen with every tool. SIMPLE SCREEN at the top right brings you back here.");

    // ---- one column in the middle; everything below shares its edges
    const float foot = 40 * s;
    const float cw = std::min(W - 60 * s, 1120 * s), x0 = (W - cw) * 0.5f, x1 = x0 + cw;
    const float r1 = 70 * s, r2 = 170 * s, r3 = 116 * s, r4 = 136 * s, r5 = 72 * s, gap = 22 * s;
    const float used = r1 + r2 + r3 + r4 + r5 + 4 * gap;
    float y = hh + std::max(14 * s, (H - hh - foot - used) * 0.5f);

    // 1. the song
    const float ow = 250 * s;
    if (bigButton(dl, "##open", at(x0, y), at(x0 + ow, y + r1), f.big, f.big->FontSize * 1.1f, "OPEN SONG", !st.fixing, st.loaded ? Look::Plain : Look::Next, s)) act = SimpleAction::OpenSong;
    const float nx = x0 + ow + 26 * s;
    if (st.loaded) {
        fit::name(dl, f.title, f.title->FontSize, at(nx, y + 6 * s), x1 - nx, hem::kText, st.song, "##songNameHit");
        fit::name(dl, f.body, f.body->FontSize, at(nx, y + 41 * s), x1 - nx, hem::kTextDim, st.info, "##songInfoHit");
    } else {
        dl->AddText(f.title, f.title->FontSize, at(nx, y + 6 * s), hem::kAmber, "Start here");
        fit::left(dl, f.body, f.body->FontSize, at(nx, y + 41 * s), x1 - nx, hem::kTextDim, "WAV, FLAC or MP3. You can also drop a song anywhere on this window.");
    }
    y += r1 + gap;

    // 2. the waveform, with play
    dl->AddRectFilled(at(x0, y), at(x1, y + r2), hem::kGunmetal, 8 * s);
    dl->AddRect(at(x0, y), at(x1, y + r2), hem::kTitanium, 8 * s);
    if (st.loaded && st.seconds > 0.0) {
        const float pr = 34 * s;
        const ImVec2 pc = at(x0 + 62 * s, y + r2 * 0.5f - 10 * s);
        ImGui::SetCursorScreenPos(ImVec2(pc.x - pr, pc.y - pr));
        if (ImGui::InvisibleButton("##play", ImVec2(pr * 2, pr * 2))) act = SimpleAction::PlayPause;
        dl->AddCircleFilled(pc, pr, ImGui::IsItemHovered() ? rgb(0x00, 0x50, 0x5A) : rgb(0x00, 0x3C, 0x44), 48);
        dl->AddCircle(pc, pr, hem::kCyan, 48, 2 * s);
        if (st.playing) {
            dl->AddRectFilled(ImVec2(pc.x - 11 * s, pc.y - 13 * s), ImVec2(pc.x - 4 * s, pc.y + 13 * s), hem::kCyan);
            dl->AddRectFilled(ImVec2(pc.x + 4 * s, pc.y - 13 * s), ImVec2(pc.x + 11 * s, pc.y + 13 * s), hem::kCyan);
        } else {
            dl->AddTriangleFilled(ImVec2(pc.x - 9 * s, pc.y - 15 * s), ImVec2(pc.x - 9 * s, pc.y + 15 * s), ImVec2(pc.x + 16 * s, pc.y), hem::kCyan);
        }
        centred(dl, f.body, f.body->FontSize, ImVec2(pc.x - 56 * s, pc.y + pr + 8 * s), ImVec2(pc.x + 56 * s, pc.y + pr + 30 * s), hem::kText,
                validation::clockText(st.position) + " / " + validation::clockText(st.seconds));
        const float wx0 = x0 + 132 * s, wx1 = x1 - 22 * s, wy = y + r2 * 0.5f + 4 * s, wh = r2 * 0.38f;
        const auto xOf = [&](double t) { return wx0 + static_cast<float>(std::clamp(t / st.seconds, 0.0, 1.0)) * (wx1 - wx0); };
        const int n = static_cast<int>(st.peaks.size());
        const float px = n ? (wx1 - wx0) / static_cast<float>(n) : 0.0f, head = xOf(st.position);
        for (int i = 0; i < n; ++i) {
            const float x = wx0 + px * static_cast<float>(i), v = std::max(1.0f * s, std::min(1.0f, st.peaks[static_cast<std::size_t>(i)]) * wh);
            dl->AddRectFilled(at(x, wy - v), at(x + std::max(1.0f, px * 0.72f), wy + v), x < head ? hem::kCyan : rgb(0x00, 0xF0, 0xFF, 105));
        }
        // a small orange mark on every spot the check asks you to listen to
        const float my = y + 7 * s;
        for (const auto& p : st.spots) {
            const float x = xOf(p.sec);
            dl->AddTriangleFilled(at(x - 6 * s, my), at(x + 6 * s, my), at(x, my + 10 * s), hem::kAmber);
            dl->AddLine(at(x, my + 10 * s), at(x, my + 19 * s), hem::kAmber, 1.5f * s);
        }
        dl->AddRectFilled(at(head - 1 * s, y + 10 * s), at(head + 1 * s, y + r2 - 10 * s), hem::kAmber);
        ImGui::SetCursorScreenPos(at(wx0, y));
        const bool click = ImGui::InvisibleButton("##seek", ImVec2(wx1 - wx0, r2));
        const float mx = ImGui::GetIO().MousePos.x - o.x;
        double closest = -1.0;
        if (ImGui::IsItemHovered() || click) {
            float best = 7 * s;
            for (const auto& p : st.spots)
                if (const float d = std::fabs(xOf(p.sec) - mx); d < best) { best = d; closest = p.sec; }
            if (closest >= 0.0) ImGui::SetTooltip("Listen at %s", validation::clockText(closest).c_str());
        }
        if (click && closest >= 0.0) listenAt(closest);
        else if (click && seekTo) {
            *seekTo = std::clamp(static_cast<double>((mx - wx0) / (wx1 - wx0)), 0.0, 1.0) * st.seconds;
            act = SimpleAction::Seek;
        }
    } else {
        centred(dl, f.big, f.big->FontSize * 1.1f, at(x0, y), at(x1, y + r2), hem::kTextDim, "Your song shows up here");
    }
    y += r2 + gap;

    // 3. FIX MY SONG, or how far it is
    if (st.fixing) {
        const float sw = 150 * s, big = f.big->FontSize * 1.1f, bar = x1 - sw - 20 * s;
        const float tw = fit::width(f.big, big, st.timeLeft);
        fit::left(dl, f.big, big, at(x0, y), bar - tw - 24 * s - x0, hem::kText, st.step);
        dl->AddText(f.big, big, at(bar - tw, y), hem::kAmber, st.timeLeft.c_str());
        fit::progressBar(dl, at(x0, y + 38 * s), at(bar, y + 84 * s), static_cast<float>(st.progress), f.big, big, s);
        if (bigButton(dl, "##stopfix", at(x1 - sw, y + 38 * s), at(x1, y + 84 * s), f.big, f.big->FontSize, st.stopping ? "STOPPING" : "STOP", !st.stopping, Look::Plain, s)) act = SimpleAction::Stop;
        fit::left(dl, f.body, f.body->FontSize, at(x0, y + 96 * s), cw, hem::kTextDim, "You can keep listening while it works. Your original song is never changed.");
    } else {
        const float bw = 620 * s, bx = (W - bw) * 0.5f;
        if (bigButton(dl, "##fix", at(bx, y), at(bx + bw, y + 86 * s), f.huge, f.huge->FontSize, "FIX MY SONG", st.canFix, st.canFix && !st.done ? Look::Next : Look::Plain, s)) act = SimpleAction::Fix;
        centred(dl, f.body, f.body->FontSize, at(x0, y + 94 * s), at(x1, y + r3), hem::kTextDim, "Finds problems, fixes them and saves a new file next to your song. Your original is never changed.");
    }
    y += r3 + gap;

    // 4. what came out
    const bool warn = !st.reason.empty();
    dl->AddRectFilled(at(x0, y), at(x1, y + r4), st.done ? rgb(0x12, 0x1C, 0x22) : rgb(0x10, 0x13, 0x18), 8 * s);
    dl->AddRect(at(x0, y), at(x1, y + r4), warn && st.done ? hem::kAmber : st.done ? rgb(0x00, 0x7C, 0x86) : rgb(0x20, 0x25, 0x2E), 8 * s, 0, st.done ? 1.6f * s : 1.0f);
    if (st.done) {
        const float in = x0 + 24 * s, room = cw - 48 * s, head = f.title->FontSize * 0.92f, line = f.big->FontSize * 0.9f;
        fit::name(dl, f.title, head, at(in, y + 12 * s), room, hem::kText, st.headline, "##headlineHit");
        if (warn) {
            const double t = spotLine(dl, "##spots", f.big, line, at(in, y + 47 * s), room, 2, st.spots, st.reason, "Compare BEFORE and AFTER.", s);
            if (t >= 0.0) listenAt(t);
        } else {
            fit::name(dl, f.big, line, at(in, y + 54 * s), room, hem::kTextDim, st.detail, "##detailHit");
        }
        fit::name(dl, f.big, line, at(in, y + r4 - line - 14 * s), room, hem::kCyan, st.file, "##fileHit");
    } else {
        centred(dl, f.big, f.big->FontSize, at(x0, y), at(x1, y + r4), kFaint, st.fixing ? "The result shows up here when it's done" : "The result shows up here");
    }
    y += r4 + gap;

    // 5. listen and find the file
    const float g = 20 * s, bw = (cw - 2 * g) / 3;
    if (bigButton(dl, "##before", at(x0, y), at(x0 + bw, y + r5), f.title, f.title->FontSize, "BEFORE", st.loaded, st.loaded && !st.hearingAfter ? Look::On : Look::Plain, s)) act = SimpleAction::Before;
    if (st.canAfter && ImGui::IsItemHovered()) ImGui::SetTooltip("Your original. BEFORE and AFTER play at the same loudness, from the same spot.");
    if (bigButton(dl, "##after", at(x0 + bw + g, y), at(x0 + 2 * bw + g, y + r5), f.title, f.title->FontSize, "AFTER", st.canAfter, st.hearingAfter ? Look::On : st.canAfter && st.done && !st.nothingToHear ? Look::Next : Look::Plain, s)) act = SimpleAction::After;
    if (st.canAfter && ImGui::IsItemHovered()) ImGui::SetTooltip("The fixed song. BEFORE and AFTER play at the same loudness, from the same spot.");
    if (bigButton(dl, "##folder", at(x1 - bw, y), at(x1, y + r5), f.title, f.title->FontSize, "OPEN FOLDER", st.canFolder, Look::Plain, s)) act = SimpleAction::OpenFolder;

    // ---- the bottom line: what to press next
    dl->AddRectFilled(at(0, H - foot), at(W, H), hem::kGunmetal);
    dl->AddLine(at(0, H - foot), at(W, H - foot), hem::kTitanium);
    dl->AddCircleFilled(at(26 * s, H - foot * 0.5f), 5 * s, st.trouble || (warn && st.done) ? hem::kAmber : hem::kCyan);
    fit::name(dl, f.body, f.body->FontSize, at(42 * s, H - foot * 0.5f - f.body->FontSize * 0.5f), W - 68 * s, hem::kText, st.bottom, "##bottomHit");
    return act;
}

} // namespace cw::studio
