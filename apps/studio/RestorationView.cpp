#include "apps/studio/RestorationView.h"

#include "apps/studio/Fit.h"
#include "apps/studio/SpotLine.h"
#include "apps/studio/HemTheme.h"
#include "apps/studio/Media.h"

#include "core/diagnostics/Diagnostics.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace cw::studio {

namespace {

constexpr ImU32 kGreen = hem::rgb(0x3C, 0xE0, 0x8C);
constexpr ImU32 kLane = hem::rgb(0x0D, 0x10, 0x14);
constexpr ImU32 kGrid = hem::rgb(0x2A, 0x30, 0x3C, 90);

std::string clock3(double s) {
    if (!(s >= 0.0)) s = 0.0;
    const int m = static_cast<int>(s / 60.0);
    const double r = s - 60.0 * m;
    char b[32];
    std::snprintf(b, sizeof b, "%02d:%06.3f", m, r);
    return b;
}

std::string fmtv(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

double linDb(double v) { return v > 0.0 ? 20.0 * std::log10(v) : -400.0; }

// Validation badge: green for every validated status (including "validated (held-out)"), amber for restricted.
ImU32 statusColour(const std::string& status) {
    switch (diagnostics::tierOf(status)) {
    case diagnostics::ValidationTier::Validated: return kGreen;
    case diagnostics::ValidationTier::Restricted: return hem::kAmber;
    case diagnostics::ValidationTier::NotValidated: return hem::kTextDim;
    }
    return hem::kTextDim;
}

ImU32 heat(float db) {
    struct Stop { float t; unsigned r, g, b; };
    static constexpr Stop st[] = {{0.00f, 0x0B, 0x0D, 0x10}, {0.30f, 0x02, 0x22, 0x30}, {0.55f, 0x00, 0x80, 0x98},
                                  {0.75f, 0x00, 0xF0, 0xFF}, {0.90f, 0xFF, 0x8C, 0x00}, {1.00f, 0xFF, 0xE6, 0xC0}};
    const float t = std::clamp((db + 110.0f) / 110.0f, 0.0f, 1.0f);
    for (std::size_t i = 1; i < std::size(st); ++i) {
        if (t <= st[i].t) {
            const float u = (t - st[i - 1].t) / (st[i].t - st[i - 1].t);
            auto mix = [&](unsigned x, unsigned y) { return static_cast<unsigned>(static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * u + 0.5f); };
            return IM_COL32(mix(st[i - 1].r, st[i].r), mix(st[i - 1].g, st[i].g), mix(st[i - 1].b, st[i].b), 255);
        }
    }
    return IM_COL32(0xFF, 0xE6, 0xC0, 255);
}

float percentile99(const Overview* ov) {
    if (!ov || ov->mn.empty()) return 0.f;
    std::vector<float> a;
    a.reserve(ov->mn.size());
    for (std::size_t i = 0; i < ov->mn.size(); ++i) a.push_back(std::max(std::fabs(ov->mn[i]), std::fabs(ov->mx[i])));
    const std::size_t k = std::min(a.size() - 1, static_cast<std::size_t>(0.99 * static_cast<double>(a.size())));
    const float mx = *std::max_element(a.begin(), a.end());
    std::nth_element(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(k), a.end());
    // sparse repairs (a few clicks): the 99th percentile is near zero, so scale to the loudest spot instead
    return a[k] < 0.05f * mx ? mx : a[k];
}

void powerIcon(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    dl->PathArcTo(c, r, -1.05f, 4.19f, 16);
    dl->PathStroke(col, 0, 1.6f);
    dl->AddLine(ImVec2(c.x, c.y - r - 1.5f), ImVec2(c.x, c.y), col, 1.6f);
}

void crown(ImDrawList* dl, ImVec2 o, float w, float h) {
    const ImVec2 p[] = {ImVec2(o.x, o.y + h), ImVec2(o.x, o.y + h * 0.25f), ImVec2(o.x + w * 0.25f, o.y + h * 0.6f), ImVec2(o.x + w * 0.5f, o.y),
                        ImVec2(o.x + w * 0.75f, o.y + h * 0.6f), ImVec2(o.x + w, o.y + h * 0.25f), ImVec2(o.x + w, o.y + h)};
    dl->AddConvexPolyFilled(p, 3, hem::rgb(0xFF, 0xB0, 0x20));
    dl->AddTriangleFilled(p[0], p[1], p[2], hem::rgb(0xFF, 0xB0, 0x20));
    dl->AddTriangleFilled(p[2], p[3], p[4], hem::rgb(0xFF, 0xC0, 0x40));
    dl->AddTriangleFilled(p[4], p[5], p[6], hem::rgb(0xFF, 0xB0, 0x20));
    dl->AddRectFilled(ImVec2(o.x, o.y + h * 0.6f), ImVec2(o.x + w, o.y + h), hem::rgb(0xFF, 0xB0, 0x20));
    dl->AddPolyline(p, 7, hem::rgb(0x8A, 0x50, 0x00), ImDrawFlags_Closed, 1.0f);
    for (int i = 0; i < 3; ++i) dl->AddCircleFilled(ImVec2(o.x + w * (0.25f * static_cast<float>(i + 1)), o.y + h * 0.82f), h * 0.09f, hem::kCyan);
}

} // namespace

RestorationView::RestorationView(StudioSession& session, PlaybackEngine& engine, RestorationModel& model, ListeningLabModel& listening,
                                 CompetitionLabModel& competition)
    : session_(session), engine_(engine), model_(model), lab_(listening), compete_(competition) {}

RestorationView::~RestorationView() {
    for (unsigned* t : {&tex_[0], &tex_[1], &tex_[2], &detailTex_})
        if (*t) {
            const GLuint id = *t;
            glDeleteTextures(1, &id);
            *t = 0;
        }
}

void RestorationView::onSongOpened() {
    viewStart_ = 0.0;
    viewLen_ = session_.song().durationSeconds;
    setLoop(false, 0.0, 0.0);
    specKind_ = SpectrumKind::Original;
    drawBoxes_ = false;
    boxSel_ = -1;
    boxGrab_ = kGrabNone;
}

void RestorationView::setLoop(bool on, double a, double b) {
    loopOn_ = on;
    loopA_ = std::min(a, b);
    loopB_ = std::max(a, b);
    engine_.setLoop(on, loopA_, loopB_);
}

void RestorationView::applyLoop() { engine_.setLoop(loopOn_, loopA_, loopB_); }

bool RestorationView::wantsFrames() const { return model_.busy() || model_.spectrumPending() || model_.spectrumDetailPending() || boxGrab_ != kGrabNone || engine_.isPlaying() || compete_.running(); }

void RestorationView::act(std::expected<void, std::string> r, const std::string& okMsg) {
    if (!actions_.status) return;
    if (!r) actions_.status(r.error(), true);
    else if (!okMsg.empty()) actions_.status(okMsg, false);
}

void RestorationView::selectSource(Source s) {
    if (!engine_.sourceAvailable(s)) {
        if (actions_.status) actions_.status("RESTORE first: there is no restored version to listen to yet.", true);
        return;
    }
    engine_.selectSource(s);
}

std::string RestorationView::modeText() const {
    if (!session_.song().loaded) return "IDLE (ZERO-STATE)";
    if (model_.busy()) return model_.state() == WorkState::Analyzing ? "ANALYSIS ONLY (SCANNING)" : "RESTORING";
    bool anyOn = false;
    for (const auto& r : rack())
        if (r.kind == ModuleKind::Engine && model_.module(r.number).power && model_.module(r.number).strengthPct > 0.0) anyOn = true;
    std::string m;
    if (model_.state() == WorkState::Restored) m = "RESTORED (REVIEW)";
    else if (model_.state() == WorkState::NothingRepaired) m = "NOTHING REPAIRED";
    else if (anyOn && model_.masterPct() > 0.0) m = "MANUAL RESTORATION (ARMED)";
    else if (model_.plan()) m = "ANALYSIS ONLY";
    else m = "IDLE (ZERO-STATE)";
    if (model_.allowGenerative()) m += " + GENERATIVE ALLOWED";
    return m;
}

double RestorationView::timeToX(double t, float x0, float w) const { return x0 + (t - viewStart_) / viewLen_ * w; }
double RestorationView::xToTime(float x, float x0, float w) const {
    return std::clamp(viewStart_ + static_cast<double>((x - x0) / w) * viewLen_, 0.0, session_.song().durationSeconds);
}

// ------------------------------------------------------------------ widgets

bool RestorationView::button(const char* label, ImVec2 size, bool active, bool enabled, ImU32 accent) {
    return fit::button(label, size, active, enabled, accent == 0 ? hem::kCyan : accent, s_, true);
}

bool RestorationView::rowButton(const char* label, float gap, bool active, bool enabled, ImU32 accent, float height) {
    const std::string words = label;
    const float bw = fit::width(ImGui::GetFont(), ImGui::GetFontSize(), words.substr(0, words.find("##"))) + 22 * s_;
    if (gap >= 0.0f && ImGui::GetItemRectMax().x + gap + bw <= ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - ImGui::GetStyle().WindowPadding.x + 0.5f) ImGui::SameLine(0, gap);
    return button(label, ImVec2(bw, height * s_), active, enabled, accent);
}

bool RestorationView::switchToggle(const char* id, bool on, bool enabled) {
    const float h = 16.0f * s_, w = 30.0f * s_;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), on ? hem::rgb(0x00, 0x4A, 0x52) : hem::rgb(0x10, 0x13, 0x18), h * 0.5f);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), on ? hem::kCyan : hem::kTitanium, h * 0.5f);
    const float cx = on ? p.x + w - h * 0.5f : p.x + h * 0.5f;
    dl->AddCircleFilled(ImVec2(cx, p.y + h * 0.5f), h * 0.36f, on ? hem::kCyan : hem::rgb(0x8A, 0x93, 0xA3));
    return pressed && enabled;
}

bool RestorationView::knob(const char* id, float* value, float vmin, float vmax, float radius, const char* fmt, ImU32 accent, bool enabled) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 c(p.x + radius, p.y + radius);
    ImGui::BeginDisabled(!enabled);
    ImGui::InvisibleButton(id, ImVec2(radius * 2, radius * 2));
    ImGui::EndDisabled();
    bool changed = false;
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActive() && io.MouseDelta.y != 0.0f) {
        const float step = (vmax - vmin) / (io.KeyShift ? 800.0f : 200.0f);
        *value = std::clamp(*value - io.MouseDelta.y * step, vmin, vmax);
        changed = true;
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
        *value = std::clamp(*value + io.MouseWheel * (vmax - vmin) / 100.0f, vmin, vmax);
        changed = true;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        *value = std::clamp(0.0f, vmin, vmax);
        changed = true;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float a0 = 2.356f, a1 = 7.069f; // 135 deg .. 405 deg
    const float t = (*value - vmin) / (vmax - vmin);
    // outer glow ring (track + value arc)
    dl->PathArcTo(c, radius - 2.0f, a0, a1, 48);
    dl->PathStroke(hem::kTitanium, 0, 3.0f * s_);
    if (t > 0.0f) {
        dl->PathArcTo(c, radius - 2.0f, a0, a0 + (a1 - a0) * t, 48);
        dl->PathStroke(enabled ? accent : hem::kTitanium, 0, 3.0f * s_);
    }
    // brushed metal cap: concentric rings
    const float rc = radius * 0.74f;
    for (int i = 0; i < 8; ++i) {
        const float rr = rc * (1.0f - static_cast<float>(i) * 0.1f);
        const unsigned g = static_cast<unsigned>(0x3A + i * 10);
        dl->AddCircleFilled(c, rr, hem::rgb(g, g + 4, g + 10), 40);
    }
    dl->AddCircle(c, rc, hem::rgb(0x0B, 0x0D, 0x10), 40, 2.0f);
    const float ang = a0 + (a1 - a0) * t;
    dl->AddLine(ImVec2(c.x + std::cos(ang) * rc * 0.35f, c.y + std::sin(ang) * rc * 0.35f), ImVec2(c.x + std::cos(ang) * rc * 0.92f, c.y + std::sin(ang) * rc * 0.92f),
                enabled ? accent : hem::kTextDim, 3.0f * s_);
    if (fmt) {
        const std::string lab = fmtv(fmt, static_cast<double>(*value));
        const ImVec2 ts = f_.small->CalcTextSizeA(f_.small->FontSize, 1e9f, 0, lab.c_str());
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(c.x - ts.x * 0.5f, p.y + radius * 2 + 1), hem::kText, lab.c_str());
    }
    return changed && enabled;
}

void RestorationView::title(const char* t, ImU32 col) {
    ImGui::PushFont(f_.body);
    ImGui::TextColored(hem::toVec(col ? col : hem::kText), "%s", t);
    ImGui::PopFont();
}

// ------------------------------------------------------------------ frame

void RestorationView::draw(const ViewFonts& fonts, float scale, const ViewActions& actions, const std::string& statusMsg, bool statusError,
                           const std::string& audioInfo) {
    f_ = fonts;
    s_ = scale;
    actions_ = actions;
    (void)audioInfo;
    inGain_ = static_cast<float>(model_.inputGainDb());
    outGain_ = static_cast<float>(model_.outputGainDb());
    master_ = static_cast<float>(model_.masterPct());
    if (model_.autoStep() != lastAuto_) { // AUTO RESTORE progress goes to the status bar, one line per step
        lastAuto_ = model_.autoStep();
        if (lastAuto_ != AutoStep::Off) actions_.status(model_.autoText(), lastAuto_ == AutoStep::Failed);
        if (lastAuto_ == AutoStep::Done) {
            selectSource(Source::Restored);
            setTab(WorkspaceTab::Reports);
            reportTab_ = 1;
        }
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float W = vp->Size.x, H = vp->Size.y;
    const float pad = 8.0f * s_;
    const float headerH = 74.0f * s_, toolH = 44.0f * s_, bottomH = 118.0f * s_, statusH = 28.0f * s_;
    drawHeader(W, headerH);
    ImGui::SetCursorPos(ImVec2(pad, headerH + pad * 0.5f));
    drawToolbar(W - 2 * pad, toolH);
    const float top = headerH + toolH + pad;
    const float mainH = std::max(300.0f * s_, H - top - bottomH - statusH - 2 * pad);
    const float rackW = std::clamp(W * 0.22f, 340.0f * s_, 420.0f * s_), rightW = std::clamp(W * 0.235f, 370.0f * s_, 460.0f * s_);
    const float centreW = W - rackW - rightW - 4 * pad;
    ImGui::SetCursorPos(ImVec2(pad, top));
    drawRack(rackW, mainH + pad + bottomH);
    ImGui::SetCursorPos(ImVec2(2 * pad + rackW, top));
    drawCentre(centreW, mainH);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(11 * s_, 8 * s_)); // the side and bottom panels hold a lot: less air around it
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s_, 5 * s_));
    ImGui::SetCursorPos(ImVec2(3 * pad + rackW + centreW, top));
    drawRight(rightW, mainH);
    ImGui::SetCursorPos(ImVec2(2 * pad + rackW, top + mainH + pad));
    drawBottom(centreW + pad + rightW, bottomH);
    ImGui::PopStyleVar(2);
    drawStatusBar(W, H, statusH, statusMsg, statusError);
}

void RestorationView::drawStatusBar(float W, float H, float h, const std::string& statusMsg, bool statusError) {
    const ImVec2 o = ImGui::GetWindowPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(o.x, o.y + H - h), b(o.x + W, o.y + H);
    dl->AddRectFilled(a, b, hem::kGunmetal);
    dl->AddLine(a, ImVec2(b.x, a.y), hem::kTitanium);
    const float ts = f_.small->FontSize, ty = a.y + (h - ts) * 0.5f;
    const double now = ImGui::GetTime();
    if (now - usageAt_ > 1.0) { usage_ = sampler_.sample(); usageAt_ = now; }
    const std::string res = "CPU: " + (usage_.valid ? fmtv("%.0f%%", usage_.cpuPercent) : std::string("n/a")) + "   RAM: " +
                            (usage_.valid ? fmtv("%.1f GB", usage_.ramGb) + " / " + fmtv("%.0f GB", usage_.totalRamGb) : std::string("n/a")) + "   MODE: " + modeText();
    const float rw = fit::width(f_.small, ts, res), rx = b.x - rw - 12 * s_;
    dl->AddText(f_.small, ts, ImVec2(rx, ty), hem::kTextDim, res.c_str());

    // a job is running: how far it is (counted steps) and how long it still takes (measured speed)
    const float mx = a.x + 24 * s_;
    float end = rx - 24 * s_;
    if (const auto p = shownProgress(); p.running) {
        const std::string left = timeLeftText(p.secondsLeft);
        const float lw = std::max(fit::width(f_.small, ts, "working out the time"), fit::width(f_.small, ts, "about 59 minutes left")), bw = 220 * s_;
        const float bx = end - lw - 10 * s_ - bw;
        dl->AddText(f_.small, ts, ImVec2(end - lw, ty), hem::kAmber, left.c_str());
        fit::progressBar(dl, ImVec2(bx, a.y + 6 * s_), ImVec2(bx + bw, b.y - 6 * s_), static_cast<float>(p.share), f_.small, ts, s_);
        end = bx - 18 * s_;
    }
    const std::string msg = !statusMsg.empty() ? statusMsg : model_.statusText();
    const bool err = !statusMsg.empty() ? statusError : !model_.error().empty();
    dl->AddCircleFilled(ImVec2(a.x + 12 * s_, a.y + h * 0.5f), 4 * s_, err ? hem::kAmber : hem::kCyan);
    fit::name(dl, f_.small, ts, ImVec2(mx, ty), end - mx, err ? hem::kAmber : hem::kText, msg, "##statusHit");
}

void RestorationView::drawHeader(float W, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetWindowPos();
    dl->AddRectFilledMultiColor(o, ImVec2(o.x + W, o.y + h), hem::rgb(0x1C, 0x21, 0x29), hem::rgb(0x14, 0x17, 0x1D), hem::rgb(0x0C, 0x0E, 0x12), hem::rgb(0x18, 0x1C, 0x23));
    for (int i = 0; i < 9; ++i) {
        const float y = o.y + h * (0.08f + 0.1f * static_cast<float>(i));
        dl->AddLine(ImVec2(o.x, y), ImVec2(o.x + W, y), hem::rgb(255, 255, 255, 5), 1.0f);
    }
    // angled titanium wings with cyan vents
    for (int side = 0; side < 2; ++side) {
        const float x0 = side == 0 ? o.x + W * 0.25f : o.x + W * 0.75f;
        const float dir = side == 0 ? 1.0f : -1.0f;
        dl->AddLine(ImVec2(x0, o.y + 4 * s_), ImVec2(x0 + dir * 30 * s_, o.y + h - 6 * s_), hem::kTitanium, 2.0f * s_);
        for (int k = 0; k < 5; ++k) {
            const float vx = (side == 0 ? o.x + 12 * s_ : o.x + W - 60 * s_) + static_cast<float>(k) * 9 * s_;
            dl->AddRectFilled(ImVec2(vx, o.y + h * 0.62f), ImVec2(vx + 5 * s_, o.y + h - 10 * s_), hem::rgb(0x00, 0xF0, 0xFF, 60), 1.0f);
        }
    }
    dl->AddLine(ImVec2(o.x, o.y + h - 1), ImVec2(o.x + W, o.y + h - 1), hem::kTitanium, 1.0f);
    dl->AddLine(ImVec2(o.x + W * 0.30f, o.y + h), ImVec2(o.x + W * 0.70f, o.y + h), hem::kCyanDim, 2.0f * s_);

    // HEM crown + wordmark (left)
    const float lx = o.x + 80 * s_;
    crown(dl, ImVec2(lx + 22 * s_, o.y + 4 * s_), 30 * s_, 14 * s_);
    dl->AddText(f_.title, f_.title->FontSize, ImVec2(lx + 8 * s_, o.y + 18 * s_), hem::kText, "HEM");
    dl->AddText(f_.small, fit::note(f_.small, 0.85f), ImVec2(lx - 4 * s_, o.y + h - 18 * s_), hem::kTextDim, "HYBRID ELITE MAFIA AUDIO SCIENCES");

    // title (centre)
    const char* t1 = "COUNTERWAVE";
    const char* t2 = "OMEGA CONTINUUM";
    const char* t3 = "AI MUSIC RESTORATION \xC2\xB7 AUDIO FORENSICS \xC2\xB7 SIGNAL RECONSTRUCTION \xC2\xB7 MUSICAL PRESERVATION \xC2\xB7 100% OFFLINE";
    const float s1 = f_.title->FontSize * 1.1f, s2 = f_.body->FontSize, s3 = fit::note(f_.small, 0.85f);
    const float w1 = fit::width(f_.title, s1, t1), w2 = fit::width(f_.body, s2, t2), w3 = fit::width(f_.small, s3, t3);
    dl->AddText(f_.title, s1, ImVec2(o.x + (W - w1) * 0.5f + 2, o.y + 2 * s_ + 2), hem::rgb(0, 0, 0, 170), t1);
    dl->AddText(f_.title, s1, ImVec2(o.x + (W - w1) * 0.5f, o.y + 2 * s_), hem::rgb(0xE6, 0xEA, 0xF0), t1);
    dl->AddText(f_.body, s2, ImVec2(o.x + (W - w2) * 0.5f, o.y + 33 * s_), hem::kAmber, t2);
    dl->AddText(f_.small, s3, ImVec2(o.x + (W - w3) * 0.5f, o.y + h - s3 - 4 * s_), hem::kTextDim, t3);

    // right plate
    const float ps = f_.small->FontSize, rx = o.x + W - 250 * s_;
    dl->AddRect(ImVec2(rx - 10 * s_, o.y + 6 * s_), ImVec2(o.x + W - 70 * s_, o.y + h - 6 * s_), hem::kTitanium, 4.0f);
    dl->AddText(f_.small, ps, ImVec2(rx, o.y + 10 * s_), hem::kText, "PROFESSIONAL AUDIO");
    dl->AddText(f_.small, ps, ImVec2(rx, o.y + 26 * s_), hem::kText, "RESTORATION LABORATORY");
    dl->AddText(f_.small, ps, ImVec2(rx, o.y + 42 * s_), hem::kCyan, "v" CW_VERSION);
}

void RestorationView::drawToolbar(float w, float h) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##toolbar", ImVec2(w, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    const float bh = h - 12 * s_, gap = 6 * s_, y = 6 * s_, pad = 13 * s_;
    const bool loaded = session_.song().loaded;
    const bool busy = model_.busy();
    ImGui::PushFont(f_.body);
    // every button is as wide as its own words; the project name gets what is left between them
    const auto wide = [&](const char* t) { return fit::width(f_.body, f_.body->FontSize, t) + 2 * pad; };
    float x = 8 * s_;
    const auto left = [&](const char* t, bool on, bool enabled, ImU32 accent = 0) {
        ImGui::SetCursorPos(ImVec2(x, y));
        const float bw = wide(t);
        x += bw + gap;
        return button(t, ImVec2(bw, bh), on, enabled, accent);
    };
    if (left("IMPORT", false, !busy)) actions_.importSong();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open a song (WAV, FLAC, MP3). Nothing is processed until you ask.");
    if (left("ANALYZE", model_.state() == WorkState::Analyzing, loaded && !busy)) act(model_.startAnalyze(), "Analyzing the whole song...");
    if (left("REVIEW PLAN", tab_ == WorkspaceTab::Reports && reportTab_ == 0, model_.plan() != nullptr)) {
        setTab(WorkspaceTab::Reports);
        reportTab_ = 0;
    }
    if (left("RESTORE", model_.state() == WorkState::Restoring, model_.plan() && !busy, hem::kAmber)) act(model_.startRestore(), "Restoring...");
    const Source cur = engine_.requestedSource();
    if (left("COMPARE", cur == Source::Restored, engine_.sourceAvailable(Source::Restored))) selectSource(cur == Source::Restored ? Source::Before : Source::Restored);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Switch between A ORIGINAL and B RESTORED at the same spot.");
    if (left("EXPORT", false, model_.result() != nullptr && !busy)) {
        auto r = model_.exportAll();
        if (!r) actions_.status("Export failed: " + r.error(), true);
        else {
            actions_.status("Exported " + std::to_string(r->size()) + " files next to the song: " + pathToUtf8(pathFromUtf8(r->front()).filename()) +
                                " (+ DIFFERENCE and reports). The original is untouched.",
                            false);
            platform::revealInFolder(r->front());
        }
    }
    x += 8 * s_;
    if (left("UNDO", false, model_.canUndo())) act(model_.undo(), "Undone: " + std::string(model_.currentVersion() < 0 ? "back to the original" : model_.version(model_.currentVersion())->label));
    if (left("REDO", false, model_.canRedo())) act(model_.redo(), "Redone.");

    // from the right edge
    float r = w - 8 * s_;
    const auto right = [&](const char* t, float bw, bool on, bool enabled, ImU32 accent = 0) {
        r -= bw;
        ImGui::SetCursorPos(ImVec2(r, y));
        r -= gap;
        return button(t, ImVec2(bw, bh), on, enabled, accent);
    };
    if (right("SIMPLE SCREEN", wide("SIMPLE SCREEN"), false, true)) actions_.simpleScreen();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the start screen: OPEN SONG, FIX MY SONG, BEFORE / AFTER, OPEN FOLDER.");
    if (right("QUICK CLEAN", wide("QUICK CLEAN"), false, !busy)) actions_.quickClean();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The one-click Gentle / Deep Clean screen and stem folders.");
    const float autoW = std::max(wide("AUTO RESTORE"), wide("AUTO 3/4  STOP")) + 10 * s_;
    if (model_.autoRunning()) {
        if (right(model_.autoStep() == AutoStep::Analyzing ? "AUTO 1/4  STOP" : model_.autoStep() == AutoStep::Restoring ? "AUTO 2/4  STOP" : "AUTO 3/4  STOP", autoW, true, true, hem::kAmber)) {
            model_.stopAuto();
            actions_.status("AUTO will stop after the step that is running.", false);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Stop the automatic run after the current step (nothing is exported).");
    } else {
        if (right("AUTO RESTORE", autoW, false, loaded && !busy && !session_.stemMode(), hem::kAmber))
            act(model_.startAuto(), "AUTO RESTORE started: scan, repair, check, save. You can walk away.");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("One press does everything: ANALYZE, approve every proposed repair, RESTORE (every stage checked against\n"
                              "the Musical DNA), VALIDATE, and save the restored song, DIFFERENCE and reports next to the song.");
    }
    ImGui::PopFont();

    // the song's name: what fits between the two rows of buttons, the whole name on hover
    x += 8 * s_;
    r -= 8 * s_;
    const ImVec2 o = ImGui::GetWindowPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float ty = o.y + (h - f_.small->FontSize) * 0.5f, lw = fit::width(f_.small, f_.small->FontSize, "PROJECT:  ");
    dl->AddText(f_.small, f_.small->FontSize, ImVec2(o.x + x, ty), hem::kTextDim, "PROJECT:");
    fit::name(dl, f_.small, f_.small->FontSize, ImVec2(o.x + x + lw, ty), r - x - lw, hem::kText, loaded ? session_.song().name : "Untitled (no song)", "##projectHit");
    ImGui::EndChild();
}

// ------------------------------------------------------------------ rack

void RestorationView::drawRack(float w, float h) {
    ImGui::BeginChild("##rack", ImVec2(w, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    title("RESTORATION ENGINE RACK (27)");
    const float footer = 48.0f * s_;
    const float rowsH = ImGui::GetContentRegionAvail().y - footer;
    const float rowH = std::max(18.0f * s_, rowsH / static_cast<float>(kRackSize));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool busy = model_.busy();
    float longest = 0.0f;
    for (const auto& r : rack()) longest = std::max(longest, fit::width(f_.small, f_.small->FontSize, r.name));
    ImGui::PushFont(f_.small);
    for (const auto& r : rack()) {
        ImGui::PushID(r.number);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float rw = ImGui::GetContentRegionAvail().x;
        const ModuleState& ms = model_.module(r.number);
        const bool built = r.kind != ModuleKind::NotBuilt && r.kind != ModuleKind::Off;
        const bool lit = r.kind == ModuleKind::Service || (ms.power && (r.kind != ModuleKind::Engine || ms.strengthPct > 0.0));
        if (r.number % 2 == 0) dl->AddRectFilled(p, ImVec2(p.x + rw, p.y + rowH), hem::rgb(255, 255, 255, 6));
        if (model_.solo() == r.number) dl->AddRectFilled(p, ImVec2(p.x + rw, p.y + rowH), hem::rgb(0xFF, 0x8C, 0x00, 30));
        const float cy = p.y + rowH * 0.5f;
        // power
        const float pr = std::min(rowH * 0.32f, 7.0f * s_);
        ImGui::SetCursorScreenPos(ImVec2(p.x + 2 * s_, p.y));
        ImGui::BeginDisabled(!built || r.kind == ModuleKind::Service || busy);
        if (ImGui::InvisibleButton("pwr", ImVec2(rowH, rowH))) act(model_.setPower(r.number, !ms.power), "");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", r.role);
        const ImU32 pc = !built ? hem::rgb(0x3A, 0x42, 0x52) : (r.kind == ModuleKind::Service || ms.power) ? hem::kCyan : hem::kTextDim;
        if (r.kind == ModuleKind::Service || ms.power) dl->AddCircleFilled(ImVec2(p.x + 2 * s_ + rowH * 0.5f, cy), pr + 3 * s_, hem::kCyanGlow);
        powerIcon(dl, ImVec2(p.x + 2 * s_ + rowH * 0.5f, cy + 0.5f), pr, pc);
        // number + name
        char num[8];
        std::snprintf(num, sizeof num, "%02d", r.number);
        const float ty = cy - f_.small->FontSize * 0.5f;
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(p.x + rowH + 6 * s_, ty), lit ? hem::kCyan : hem::kTextDim, num);
        const float nameX = p.x + rowH + 28 * s_;
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(nameX, ty), !built ? hem::rgb(0x55, 0x5C, 0x68) : lit ? hem::kText : hem::rgb(0xB8, 0xC0, 0xCC), r.name);
        const float ctrlX = nameX + longest + 10 * s_; // the sliders start behind the longest name
        const float sW = 28 * s_;
        if (!built) {
            fit::left(dl, f_.small, fit::note(f_.small, 0.9f), ImVec2(ctrlX, ty + 1), p.x + rw - ctrlX, hem::rgb(0x55, 0x5C, 0x68),
                      r.kind == ModuleKind::Off ? "OFF IN THIS VERSION" : r.number == 16 ? "PART OF 01" : "NOT BUILT"); // 16: runs inside IMPULSE ZERO
            ImGui::SetCursorScreenPos(ImVec2(nameX, p.y));
            ImGui::InvisibleButton("##roleHit", ImVec2(p.x + rw - nameX, rowH));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", r.role);
        } else if (r.kind == ModuleKind::Service) {
            fit::left(dl, f_.small, fit::note(f_.small, 0.9f), ImVec2(ctrlX, ty + 1), p.x + rw - ctrlX, hem::kCyan, "ALWAYS ON (LEDGER)");
        } else {
            // strength slider + %
            const float sliderW = p.x + rw - ctrlX - sW - 46 * s_;
            ImGui::SetCursorScreenPos(ImVec2(ctrlX, p.y + (rowH - 14 * s_) * 0.5f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2 * s_, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 10 * s_);
            ImGui::SetNextItemWidth(sliderW);
            float v = static_cast<float>(ms.strengthPct);
            ImGui::BeginDisabled(busy);
            if (ImGui::SliderFloat("##s", &v, 0.0f, 100.0f, "", ImGuiSliderFlags_AlwaysClamp)) act(model_.setStrength(r.number, std::round(v)), "");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered()) {
                std::string tip = r.role;
                const auto linked = model_.linkedModules(r.number);
                if (!linked.empty()) {
                    tip += "\nLinked (same engine): ";
                    for (std::size_t i = 0; i < linked.size(); ++i) tip += (i ? ", " : "") + fmtv("%02.0f", linked[i]);
                }
                if (r.kind == ModuleKind::Master) tip += "\nThe master strength multiplies every module. 0% = nothing is processed.";
                ImGui::SetTooltip("%s", tip.c_str());
            }
            ImGui::PopStyleVar(2);
            const std::string pct = fmtv("%.0f%%", ms.strengthPct);
            const float pw = f_.small->CalcTextSizeA(f_.small->FontSize, 1e9f, 0, pct.c_str()).x;
            dl->AddText(f_.small, f_.small->FontSize, ImVec2(p.x + rw - sW - 8 * s_ - pw, ty), lit ? hem::kCyan : hem::kTextDim, pct.c_str());
            // solo
            if (r.kind == ModuleKind::Engine) {
                ImGui::SetCursorScreenPos(ImVec2(p.x + rw - sW, p.y + 1));
                const bool can = model_.hasStage(r.number);
                if (button("S", ImVec2(sW - 2 * s_, rowH - 2), model_.solo() == r.number, can && !busy, hem::kAmber))
                    act(model_.setSolo(model_.solo() == r.number ? 0 : r.number), model_.solo() == r.number ? "" : "SOLO: you hear only what this module changed.");
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(can ? "Hear only what this module changed in the restored song." : "Available after a restore in which this module changed something.");
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + rowH));
        ImGui::PopID();
    }
    ImGui::PopFont();
    // footer
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6 * s_);
    const float fw = (ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().ItemSpacing.x) / 3.0f;
    ImGui::PushFont(f_.small);
    if (button("BYPASS ALL", ImVec2(fw, 34 * s_), false, !busy)) {
        model_.bypassAll();
        actions_.status("Every module bypassed (strengths kept).", false);
    }
    ImGui::SameLine();
    if (button("RESET\n(ZERO-STATE)", ImVec2(fw, 34 * s_), false, !busy)) {
        model_.resetZeroState();
        actions_.status("Zero state: every module off at 0%, master 0%, gains 0 dB, every DNA guard on.", false);
    }
    ImGui::SameLine();
    if (button("MODULE\nPRESETS", ImVec2(fw, 34 * s_), false, !busy)) ImGui::OpenPopup("##presets");
    if (ImGui::BeginPopup("##presets")) {
        for (const auto& n : RestorationModel::presetNames())
            if (ImGui::Selectable(n.c_str())) act(model_.applyPreset(n), "Preset: " + n + ". Nothing is processed until you press RESTORE.");
        ImGui::EndPopup();
    }
    ImGui::PopFont();
    ImGui::EndChild();
}

// ------------------------------------------------------------------ centre

void RestorationView::drawCentre(float w, float h) {
    ImGui::BeginChild("##centre", ImVec2(w, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const SongView& sv = session_.song();
    title("FULL-SONG ANALYSIS & RESTORATION");
    if (sv.loaded) {
        const ImVec2 q0 = ImGui::GetItemRectMin(), q1 = ImGui::GetItemRectMax();
        const std::string facts = "  |  " + fmtv("%.1f kHz", sv.sampleRate / 1000.0) + "  |  " + sv.formatLabel + "  |  " +
                                  (sv.channels == 1 ? "Mono" : sv.channels == 2 ? "Stereo" : "Multichannel") + "  |  " + clock3(sv.durationSeconds);
        const float ts = f_.small->FontSize, xEnd = ImGui::GetWindowPos().x + w - 16 * s_, fw = fit::width(f_.small, ts, facts);
        const float room = xEnd - fw - q1.x - 24 * s_, nw = std::min(room, fit::width(f_.small, ts, sv.name)), ty = q0.y + (q1.y - q0.y - ts) * 0.5f;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        fit::name(dl, f_.small, ts, ImVec2(xEnd - fw - nw, ty), nw + 0.5f, hem::kTextDim, sv.name, "##songHit");
        dl->AddText(f_.small, ts, ImVec2(xEnd - fw, ty), hem::kTextDim, facts.c_str());
    }
    const float transportH = 46.0f * s_, tabsH = 30.0f * s_;
    float bodyH = ImGui::GetContentRegionAvail().y - transportH - tabsH - 2 * ImGui::GetStyle().ItemSpacing.y;
    const float bodyW = ImGui::GetContentRegionAvail().x;
    if (sv.loaded && viewLen_ <= 0.0) viewLen_ = sv.durationSeconds;
    if (sv.loaded) {
        viewLen_ = std::clamp(viewLen_, std::min(sv.durationSeconds, 0.02), sv.durationSeconds);
        viewStart_ = std::clamp(viewStart_, 0.0, sv.durationSeconds - viewLen_);
    }
    drawWarning(bodyW, bodyH);
    // the pages with words get a scroll bar when they are longer than the space; on the pictures the wheel zooms
    const bool words = tab_ == WorkspaceTab::Competition || tab_ == WorkspaceTab::Listening || tab_ == WorkspaceTab::StemView;
    ImGui::BeginChild("##body", ImVec2(bodyW, bodyH), ImGuiChildFlags_None, words ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    switch (tab_) {
    case WorkspaceTab::Analysis: tabAnalysis(bodyW, bodyH); break;
    case WorkspaceTab::Spectral: tabSpectral(bodyW, bodyH); break;
    case WorkspaceTab::Waveform: tabWaveform(bodyW, bodyH); break;
    case WorkspaceTab::StemView: tabStemView(bodyW, bodyH); break;
    case WorkspaceTab::Competition: tabCompetition(bodyW, bodyH); break;
    case WorkspaceTab::Listening: tabListening(bodyW, bodyH); break;
    case WorkspaceTab::Reports: tabReports(bodyW, bodyH); break;
    }
    ImGui::EndChild();
    // workspace tabs (bottom, as on the mockup)
    static const char* names[kWorkspaceTabs] = {"ANALYSIS", "SPECTRAL SURGERY", "WAVEFORM", "STEM VIEW", "COMPETITION LAB", "LISTENING LAB", "REPORTS"};
    ImGui::PushFont(f_.small);
    const float tgap = 6 * s_;
    float letters = 0.0f; // every tab gets the width of its own words, and the rest is shared out evenly
    for (const char* n : names) letters += fit::width(f_.small, f_.small->FontSize, n);
    const float extra = (bodyW - 6 * tgap - letters) / static_cast<float>(kWorkspaceTabs);
    for (int i = 0; i < kWorkspaceTabs; ++i) {
        if (i) ImGui::SameLine(0, tgap);
        if (button(names[i], ImVec2(fit::width(f_.small, f_.small->FontSize, names[i]) + extra, tabsH), static_cast<int>(tab_) == i)) setTab(static_cast<WorkspaceTab>(i));
    }
    ImGui::PopFont();
    drawTransport(bodyW, transportH);
    ImGui::EndChild();
    tabRequest_ = false;
}

// What the app's own check found after a restore: in words, with the times to listen at, on every tab.
void RestorationView::drawWarning(float w, float& bodyH) {
    const Summary sum = shownSummary();
    if (sum.reason.empty()) return;
    const float size = f_.small->FontSize, h = 2 * (size + 6 * s_) + 14 * s_;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, hem::rgb(0xFF, 0x8C, 0x00, 18), 4 * s_);
    dl->AddRect(a, b, hem::kAmber, 4 * s_, 0, 1.0f * s_);
    const double t = spotLine(dl, "##listenAt", f_.small, size, ImVec2(a.x + 10 * s_, a.y + 9 * s_), w - 20 * s_, 2, sum.spots, sum.reason, "Compare A and B.", s_);
    if (t >= 0.0) {
        engine_.seekSeconds(std::max(0.0, t - kLeadInSeconds));
        engine_.play();
        if (t < viewStart_ || t > viewStart_ + viewLen_) viewStart_ = std::clamp(t - viewLen_ * 0.1, 0.0, std::max(0.0, session_.song().durationSeconds - viewLen_));
    }
    const float gap = 6 * s_;
    ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + gap));
    bodyH -= h + gap;
}

void RestorationView::ruler(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const float aw = b.x - a.x;
    const double targetTicks = aw / (80.0 * s_);
    const double steps[] = {0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120};
    double step = steps[13];
    for (double st : steps)
        if (viewLen_ / st <= targetTicks) { step = st; break; }
    for (double t = std::ceil(viewStart_ / step) * step; t <= viewStart_ + viewLen_ + 1e-9; t += step) {
        const float x = static_cast<float>(timeToX(t, a.x, aw));
        dl->AddLine(ImVec2(x, a.y + (b.y - a.y) * 0.55f), ImVec2(x, b.y), hem::kTitanium, 1.0f);
        char lab[32];
        if (step < 1.0) std::snprintf(lab, sizeof lab, "%d:%05.2f", static_cast<int>(t) / 60, std::fmod(t, 60.0));
        else std::snprintf(lab, sizeof lab, "%d:%02d", static_cast<int>(t) / 60, static_cast<int>(t) % 60);
        if (x + 3 + fit::width(f_.small, f_.small->FontSize, lab) <= b.x) dl->AddText(f_.small, f_.small->FontSize, ImVec2(x + 3, a.y), hem::kTextDim, lab);
    }
}

void RestorationView::lane(ImDrawList* dl, ImVec2 a, ImVec2 b, const char* tag, const char* name, const char* sub, int which, bool hot) {
    dl->AddRectFilled(a, b, kLane, 4.0f);
    dl->AddRect(a, b, hot ? (which == 2 ? hem::kAmber : hem::kCyanDim) : hem::kTitanium, 4.0f, 0, hot ? 1.5f : 1.0f);
    const float midY = (a.y + b.y) * 0.5f, half = (b.y - a.y) * 0.5f - 3.0f;
    dl->AddLine(ImVec2(a.x, midY), ImVec2(b.x, midY), hem::kTitanium, 1.0f);
    const SongView& sv = session_.song();
    const Track* orig = session_.track(Slot::Original);
    const Overview* ov = nullptr;
    const Track* raw = nullptr;
    const Track* minus = nullptr;
    float gain = 1.0f;
    ImU32 col = hem::kCyan, glow = hem::kCyanGlow;
    std::string note;
    if (which == 0) { ov = session_.overview(Slot::Original); raw = orig; }
    else if (which == 1) { ov = model_.restoredOverview(); raw = model_.restoredTrack(); }
    else {
        ov = model_.differenceOverview();
        raw = orig;
        minus = model_.restoredTrack();
        col = hem::kAmber;
        glow = hem::kAmberGlow;
        static const Overview* cachedOv = nullptr;
        static float cachedLevel = 0.f;
        if (ov != cachedOv) { cachedOv = ov; cachedLevel = percentile99(ov); }
        gain = cachedLevel > 0.f ? std::min(1000.0f, 0.9f / cachedLevel) : 1.0f;
        if (ov) note = fmtv("shown %.0f dB louder", 20.0 * std::log10(static_cast<double>(gain))) + fmtv("  \xC2\xB7  removed %.1f dB re song", model_.removedDbReSong());
    }
    if (ov && raw && orig && sv.sampleRate > 0.0 && (which != 2 || minus)) {
        dl->PushClipRect(a, b, true);
        const int cols = static_cast<int>(b.x - a.x);
        const double sr = sv.sampleRate;
        const std::size_t total = orig->frames;
        const double fpp = viewLen_ * sr / std::max(1, cols);
        for (int x = 0; x < cols; ++x) {
            const double f0d = viewStart_ * sr + x * fpp;
            const auto f0 = static_cast<std::size_t>(std::max(0.0, f0d));
            if (f0 >= total) break;
            const auto f1 = std::min(total, static_cast<std::size_t>(std::max(f0d + fpp, f0d + 1.0)));
            const ColumnPeak pk = overviewRange(*ov, f0, std::max(f1, f0 + 1), raw, minus);
            const float y0 = midY - std::clamp(pk.mx * gain, -1.0f, 1.0f) * half;
            const float y1 = midY - std::clamp(pk.mn * gain, -1.0f, 1.0f) * half;
            const float px = a.x + static_cast<float>(x) + 0.5f;
            dl->AddLine(ImVec2(px, y0 - 1.5f), ImVec2(px, y1 + 1.5f), glow, 1.0f);
            dl->AddLine(ImVec2(px, y0), ImVec2(px, std::max(y1, y0 + 1.0f)), col, 1.0f);
        }
        dl->PopClipRect();
    } else if (sv.loaded) {
        const char* why = which == 0 ? "" : model_.busy() && model_.state() == WorkState::Restoring ? "restoring..." : "appears after RESTORE";
        const float tx = a.x + 16 + std::min(18.0f * s_, b.y - a.y - 6) + fit::width(f_.body, f_.small->FontSize, name) + fit::width(f_.small, f_.small->FontSize, sub) + 14 * s_; // behind the title below
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(tx, a.y + 5), hem::rgb(0x55, 0x5C, 0x68), why);
    }
    if (which == 1 && sv.loaded) // a small orange mark on every spot the check asks you to listen to
        for (const auto& p : shownSummary().spots) {
            if (p.sec < viewStart_ || p.sec > viewStart_ + viewLen_) continue;
            const float x = static_cast<float>(timeToX(p.sec, a.x, b.x - a.x));
            dl->AddTriangleFilled(ImVec2(x - 5 * s_, b.y - 1), ImVec2(x + 5 * s_, b.y - 1), ImVec2(x, b.y - 9 * s_), hem::kAmber);
        }
    // tag box + title
    const float bs = std::min(18.0f * s_, b.y - a.y - 6);
    const ImU32 plate = hem::rgb(0x0C, 0x0E, 0x12, 0xD8); // dark behind the words, so the waveform does not run through them
    if (ov) {
        const float tw = 16 + bs + fit::width(f_.body, f_.small->FontSize, name) + fit::width(f_.small, f_.small->FontSize, sub);
        dl->AddRectFilled(ImVec2(a.x + 2, a.y + 2), ImVec2(a.x + tw + 6 * s_, a.y + 6 + std::max(bs, f_.small->FontSize)), plate, 3.0f);
    }
    dl->AddRect(ImVec2(a.x + 6, a.y + 4), ImVec2(a.x + 6 + bs, a.y + 4 + bs), hot ? hem::kCyan : hem::kTitanium, 3.0f);
    dl->AddText(f_.small, f_.small->FontSize, ImVec2(a.x + 6 + bs * 0.5f - 4 * s_, a.y + 4 + (bs - f_.small->FontSize) * 0.5f), hot ? hem::kCyan : hem::kText, tag);
    dl->AddText(f_.body, f_.small->FontSize, ImVec2(a.x + 12 + bs, a.y + 5), hem::kText, name);
    const float nw = f_.body->CalcTextSizeA(f_.small->FontSize, 1e9f, 0, name).x;
    dl->AddText(f_.small, f_.small->FontSize, ImVec2(a.x + 16 + bs + nw, a.y + 5), hem::kTextDim, sub);
    if (!note.empty()) {
        const float w = f_.small->CalcTextSizeA(f_.small->FontSize, 1e9f, 0, note.c_str()).x;
        dl->AddRectFilled(ImVec2(b.x - w - 8 - 6 * s_, a.y + 2), ImVec2(b.x - 2, a.y + 7 + f_.small->FontSize), plate, 3.0f);
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(b.x - w - 8, a.y + 5), hem::kAmber, note.c_str());
    }
}

unsigned RestorationView::textureFor(SpectrumKind k) {
    const int i = static_cast<int>(k);
    const SpectrumImage* img = model_.spectrum(k);
    if (texSerial_[i] == model_.spectrumSerial() && (tex_[i] != 0 || !img)) return img ? tex_[i] : 0u;
    texSerial_[i] = model_.spectrumSerial();
    if (!img || !img->valid()) return 0u;
    upload(tex_[i], *img);
    return tex_[i];
}

void RestorationView::upload(unsigned& tex, const SpectrumImage& img) {
    std::vector<unsigned> px(static_cast<std::size_t>(img.cols) * static_cast<std::size_t>(img.rows));
    for (int r = 0; r < img.rows; ++r)
        for (int c = 0; c < img.cols; ++c)
            px[static_cast<std::size_t>(r) * static_cast<std::size_t>(img.cols) + static_cast<std::size_t>(c)] = heat(img.at(c, r));
    if (!tex) {
        GLuint id = 0;
        glGenTextures(1, &id);
        tex = id;
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.cols, img.rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
}

void RestorationView::spectrogram(ImDrawList* dl, ImVec2 a, ImVec2 b, SpectrumKind k, bool scales) {
    const float hzW = scales ? 40.0f * s_ : 0.0f, dbW = scales ? 46.0f * s_ : 0.0f;
    const ImVec2 ia(a.x + hzW, a.y), ib(b.x - dbW, b.y);
    dl->AddRectFilled(ia, ib, kLane, 3.0f);
    const SpectrumImage* img = model_.spectrum(k);
    const unsigned tex = textureFor(k);
    if (img && tex && img->seconds > 0.0) {
        const float u0 = static_cast<float>(viewStart_ / img->seconds), u1 = static_cast<float>((viewStart_ + viewLen_) / img->seconds);
        dl->AddImage(static_cast<ImTextureID>(tex), ia, ib, ImVec2(u0, 1.0f), ImVec2(u1, 0.0f));
        // zoomed in: a finer picture of this stretch lies on top as soon as it is measured
        if (viewLen_ < 0.5 * img->seconds)
            if (const SpectrumImage* d = model_.spectrumDetail(k, viewStart_, viewLen_)) {
                if (detailTexSerial_ != model_.spectrumDetailSerial()) {
                    upload(detailTex_, *d);
                    detailTexSerial_ = model_.spectrumDetailSerial();
                }
                const auto u = [&](double t) { return static_cast<float>((t - d->startSec) / d->seconds); };
                dl->AddImage(static_cast<ImTextureID>(detailTex_), ia, ib, ImVec2(u(viewStart_), 1.0f), ImVec2(u(viewStart_ + viewLen_), 0.0f));
            }
        drawBoxes(dl, ia, ib);
        if (scales) {
            float lastY = 1e9f;
            for (double hz : {50.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 12000.0, 16000.0, 20000.0}) {
                const int row = img->rowOfHz(hz);
                if (row < 0) continue;
                const float y = ib.y - (static_cast<float>(row) + 0.5f) / static_cast<float>(img->rows) * (ib.y - ia.y);
                if (lastY - y < f_.small->FontSize * 0.9f) continue;
                lastY = y;
                dl->AddLine(ImVec2(ia.x - 4 * s_, y), ImVec2(ib.x, y), kGrid, 1.0f);
                const std::string l = hz >= 1000.0 ? fmtv("%.0fk", hz / 1000.0) : fmtv("%.0f", hz);
                dl->AddText(f_.small, fit::note(f_.small, 0.85f), ImVec2(a.x + 6 * s_, y - f_.small->FontSize * 0.45f), hem::kTextDim, l.c_str());
            }
        }
    } else {
        const char* msg = !session_.song().loaded ? "Spectrogram appears when a song is open"
                        : k == SpectrumKind::Original ? (model_.spectrumPending() ? "Measuring the spectrogram..." : "No spectrogram")
                                                      : "Appears after RESTORE";
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(ia.x + 6 * s_, ia.y + 11 * s_ + f_.small->FontSize), hem::kTextDim, msg); // under the title
    }
    if (scales) {
        // dB colour bar (the colours the image really uses)
        const float bx = ib.x + 8 * s_, bw = 8 * s_;
        const int steps = 40;
        for (int i = 0; i < steps; ++i) {
            const float t0 = static_cast<float>(i) / steps, t1 = static_cast<float>(i + 1) / steps;
            const float db = -110.0f + 110.0f * (t0 + t1) * 0.5f;
            dl->AddRectFilled(ImVec2(bx, ib.y - t1 * (ib.y - ia.y)), ImVec2(bx + bw, ib.y - t0 * (ib.y - ia.y)), heat(db));
        }
        dl->AddRect(ImVec2(bx, ia.y), ImVec2(bx + bw, ib.y), hem::kTitanium);
        for (int db = 0; db >= -100; db -= 20) {
            const float y = ib.y - (static_cast<float>(db) + 110.0f) / 110.0f * (ib.y - ia.y);
            const std::string l = fmtv("%.0f", db);
            dl->AddText(f_.small, fit::note(f_.small, 0.85f), ImVec2(bx + bw + 3 * s_, y - f_.small->FontSize * 0.45f), hem::kTextDim, l.c_str());
        }
    }
    const char* kn = k == SpectrumKind::Original ? "SPECTROGRAM \xC2\xB7 A ORIGINAL" : k == SpectrumKind::Restored ? "SPECTROGRAM \xC2\xB7 B RESTORED" : "SPECTROGRAM \xC2\xB7 C DIFFERENCE";
    dl->AddText(f_.small, f_.small->FontSize, ImVec2(ia.x + 6 * s_, ia.y + 3 * s_), hem::rgb(0xE6, 0xEA, 0xF0, 200), kn);
}

void RestorationView::maps(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const float lh = (b.y - a.y) / 3.0f;
    const continuum::Plan* plan = model_.plan();
    const char* names[3] = {"ARTIFACT MAP", "MUSICAL PROTECTION", "CONFIDENCE"};
    const char* subs[3] = {"(Detected Defects)", "(Preserve)", "(Repair Suitability)"};
    const ImU32 tint[3] = {hem::kAmber, kGreen, hem::kCyan};
    const float aw = b.x - a.x;
    for (int k = 0; k < 3; ++k) {
        const ImVec2 la(a.x, a.y + lh * static_cast<float>(k) + 1), lb(b.x, a.y + lh * static_cast<float>(k + 1) - 1);
        dl->AddRectFilled(la, lb, kLane, 3.0f);
        if (plan) {
            const dna::Mask& m = k == 0 ? plan->corruption : k == 1 ? plan->protection : plan->confidence;
            if (m.frames > 0 && m.bands > 0 && m.hop > 0 && m.sampleRate > 0.0) {
                const int cols = static_cast<int>(aw);
                const double fps = m.sampleRate / static_cast<double>(m.hop);
                for (int x = 0; x < cols; ++x) {
                    const double t0 = viewStart_ + viewLen_ * x / cols, t1 = viewStart_ + viewLen_ * (x + 1) / cols;
                    auto f0 = static_cast<std::size_t>(std::max(0.0, t0 * fps));
                    auto f1 = std::max(f0 + 1, static_cast<std::size_t>(std::max(0.0, t1 * fps)));
                    if (f0 >= m.frames) break;
                    f1 = std::min(f1, m.frames);
                    // per frame: share of the spectrum (mean over bands); per pixel column: the strongest frame
                    float v = 0.f;
                    for (std::size_t f = f0; f < f1; ++f) {
                        float sum = 0.f;
                        for (std::size_t bnd = 0; bnd < m.bands; ++bnd) sum += m.at(f, bnd);
                        v = std::max(v, sum / static_cast<float>(m.bands));
                    }
                    if (v <= 0.02f) continue;
                    const ImU32 c = (tint[k] & 0x00FFFFFFu) | (static_cast<ImU32>(std::clamp(v, 0.f, 1.f) * 220.0f + 20.0f) << 24);
                    const float px = la.x + static_cast<float>(x) + 0.5f;
                    dl->AddLine(ImVec2(px, lb.y - (lb.y - la.y) * std::clamp(v, 0.15f, 1.0f)), ImVec2(px, lb.y), c, 1.0f);
                }
            }
            if (k == 0) // exact event times of every repairable defect
                for (const auto& act : plan->actions) {
                    if (!act.proposed) continue;
                    for (const auto& rg : act.regionsSec) {
                        if (rg.second < viewStart_ || rg.first > viewStart_ + viewLen_) continue;
                        const float x0 = static_cast<float>(timeToX(rg.first, la.x, aw)), x1 = static_cast<float>(timeToX(rg.second, la.x, aw));
                        dl->AddRectFilled(ImVec2(x0, la.y), ImVec2(std::max(x1, x0 + 1.5f), la.y + 3 * s_), hem::kAmber);
                    }
                }
        }
        const float nw = f_.body->CalcTextSizeA(f_.small->FontSize, 1e9f, 0, names[k]).x;
        const float sw = f_.small->CalcTextSizeA(f_.small->FontSize, 1e9f, 0, plan ? subs[k] : "(appears after ANALYZE)").x;
        dl->AddRectFilled(ImVec2(la.x + 2, la.y + 2), ImVec2(la.x + 16 + nw + sw, lb.y - 2), hem::rgb(0x0B, 0x0D, 0x10, 200), 3.0f);
        dl->AddText(f_.body, f_.small->FontSize, ImVec2(la.x + 6, la.y + (lh - f_.small->FontSize) * 0.5f - 1), hem::kText, names[k]);
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(la.x + 10 + nw, la.y + (lh - f_.small->FontSize) * 0.5f - 1), hem::kTextDim,
                    plan ? subs[k] : "(appears after ANALYZE)");
    }
}

void RestorationView::playhead(ImDrawList* dl, float top, float bottom, float x0, float w) {
    const double pos = engine_.positionSeconds();
    if (pos >= viewStart_ && pos <= viewStart_ + viewLen_) {
        const float x = static_cast<float>(timeToX(pos, x0, w));
        dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), hem::kAmberGlow, 6.0f * s_);
        dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), hem::kAmber, 1.5f * s_);
        dl->AddTriangleFilled(ImVec2(x - 6 * s_, top), ImVec2(x + 6 * s_, top), ImVec2(x, top + 9 * s_), hem::kAmber);
    }
    if (loopB_ > loopA_) {
        const float xa = static_cast<float>(timeToX(loopA_, x0, w)), xb = static_cast<float>(timeToX(loopB_, x0, w));
        dl->AddRectFilled(ImVec2(xa, top), ImVec2(xb, bottom), loopOn_ ? hem::rgb(0xFF, 0x8C, 0x00, 24) : hem::rgb(0xFF, 0x8C, 0x00, 10));
        dl->AddLine(ImVec2(xa, top), ImVec2(xa, bottom), loopOn_ ? hem::kAmber : hem::kAmberDim, 1.5f);
        dl->AddLine(ImVec2(xb, top), ImVec2(xb, bottom), loopOn_ ? hem::kAmber : hem::kAmberDim, 1.5f);
    }
    const double dur = session_.song().durationSeconds;
    if (follow_ && engine_.isPlaying() && viewLen_ < dur && !dragging_ && (pos > viewStart_ + viewLen_ || pos < viewStart_))
        viewStart_ = std::clamp(pos - viewLen_ * 0.05, 0.0, dur - viewLen_);
}

void RestorationView::wheelZoom(float x0, float w) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseWheel == 0.0f) return;
    const double dur = session_.song().durationSeconds;
    const double anchor = xToTime(io.MousePos.x, x0, w);
    const double factor = io.MouseWheel > 0 ? 0.8 : 1.25;
    const double nl = std::clamp(viewLen_ * factor, std::min(dur, 0.02), dur);
    viewStart_ = std::clamp(anchor - (anchor - viewStart_) * (nl / viewLen_), 0.0, dur - nl);
    viewLen_ = nl;
}

void RestorationView::timeInteraction(const char* id, ImVec2 a, ImVec2 b) {
    const double dur = session_.song().durationSeconds;
    if (dur <= 0.0) return;
    const float aw = b.x - a.x;
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton(id, ImVec2(aw, b.y - a.y));
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (ImGui::IsItemHovered()) {
        const float mx = io.MousePos.x;
        dl->AddLine(ImVec2(mx, a.y), ImVec2(mx, b.y), hem::rgb(255, 255, 255, 40), 1.0f);
        const std::string t = clock3(xToTime(mx, a.x, aw));
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(mx + 4, b.y - f_.small->FontSize - 3), hem::kText, t.c_str());
        wheelZoom(a.x, aw);
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { viewStart_ = 0.0; viewLen_ = dur; }
    }
    if (ImGui::IsItemActivated()) {
        dragAnchor_ = xToTime(io.MousePos.x, a.x, aw);
        dragging_ = io.KeyShift;
        if (!dragging_) engine_.seekSeconds(dragAnchor_);
    }
    if (ImGui::IsItemActive() && dragging_) {
        const double t = xToTime(io.MousePos.x, a.x, aw);
        loopA_ = std::min(dragAnchor_, t);
        loopB_ = std::max(dragAnchor_, t);
    }
    if (ImGui::IsItemDeactivated() && dragging_) {
        dragging_ = false;
        if (loopB_ - loopA_ > 0.05) { setLoop(true, loopA_, loopB_); engine_.seekSeconds(loopA_); }
    }
}

void RestorationView::tabAnalysis(float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float gap = 4.0f * s_;
    const float laneH = std::max(36.0f * s_, h * 0.135f);
    const float rulerH = 18.0f * s_, mapsH = std::max(66.0f * s_, h * 0.17f);
    const float specH = h - 3 * laneH - rulerH - mapsH - 5 * gap;
    const Source cur = engine_.requestedSource();
    float y = o.y;
    lane(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + laneH), "A", "ORIGINAL", " (Input)", 0, cur == Source::Before);
    y += laneH + gap;
    lane(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + laneH), "B", "RESTORED", " (Output)", 1, cur == Source::Restored);
    y += laneH + gap;
    lane(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + laneH), "C", "DIFFERENCE", " (Removed/Added)", 2, cur == Source::RestoredDifference || cur == Source::Solo);
    y += laneH + gap;
    if (session_.song().loaded) ruler(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + rulerH));
    y += rulerH + gap;
    spectrogram(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + specH), specKind_, true);
    const float specTop = y;
    y += specH + gap;
    maps(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + mapsH));
    if (session_.song().loaded) {
        playhead(dl, o.y, y + mapsH, o.x, w);
        timeInteraction("##anaHit", o, ImVec2(o.x + w, y + mapsH));
        // spectrogram source picker (top right of the spectrogram)
        ImGui::SetCursorScreenPos(ImVec2(o.x + w - 250 * s_, specTop + 3 * s_));
        ImGui::PushFont(f_.small);
        const char* ks[3] = {"A##sk", "B##sk", "C##sk"};
        for (int i = 0; i < 3; ++i) {
            if (i) ImGui::SameLine(0, 3 * s_);
            const bool avail = model_.spectrum(static_cast<SpectrumKind>(i)) != nullptr;
            if (button(ks[i], ImVec2(26 * s_, 18 * s_), static_cast<int>(specKind_) == i, avail)) specKind_ = static_cast<SpectrumKind>(i);
        }
        ImGui::PopFont();
    }
}

void RestorationView::tabSpectral(float w, float h) {
    ImGui::PushFont(f_.small);
    const char* labels[3] = {"A  ORIGINAL", "B  RESTORED", "C  DIFFERENCE (what changed)"};
    for (int i = 0; i < 3; ++i)
        if (rowButton(labels[i], i ? 6 * s_ : -1.0f, static_cast<int>(specKind_) == i, model_.spectrum(static_cast<SpectrumKind>(i)) != nullptr))
            specKind_ = static_cast<SpectrumKind>(i);
    // ---- SPECTRAL SURGEON: the boxes
    const auto& boxes = model_.boxes();
    if (boxSel_ >= static_cast<int>(boxes.size())) boxSel_ = -1;
    const bool loaded = session_.song().loaded, can = loaded && !model_.busy();
    if (boxSel_ >= 0) boxTool_ = boxes[static_cast<std::size_t>(boxSel_)].tool;
    if (rowButton("DRAW BOXES", -1.0f, drawBoxes_, can, hem::kAmber)) {
        drawBoxes_ = !drawBoxes_;
        boxGrab_ = kGrabNone;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("On: drag on the picture to draw a box around a noise. Drag a box to move it, its edges to resize it.\nOff: click to listen from there, Shift+drag to loop. The mouse wheel zooms in both.");
    const struct { const char* label; surgeon::Tool tool; const char* tip; } tools[2] = {
        {"TURN DOWN", surgeon::Tool::TurnDown, "The box is turned down to the level of the sound around it. Nothing is made louder.\nFor a noise that lies on top of music you want to keep.\nUnder a singing voice it only helps when the noise is about as loud as the voice; in the pauses it works well."},
        {"REBUILD", surgeon::Tool::Rebuild, "What stands out in the box is thrown away and made again from the sound on both sides of it (boxes up to 4 s).\nFor a noise that has to go completely. What was under it is estimated, not recovered."}};
    for (const auto& t : tools) {
        if (rowButton(t.label, 6 * s_, boxTool_ == t.tool, can)) {
            boxTool_ = t.tool;
            if (boxSel_ >= 0) {
                auto b = boxes[static_cast<std::size_t>(boxSel_)];
                b.tool = t.tool;
                act(model_.setBox(boxSel_, b), std::string("This box: ") + surgeon::toString(t.tool) + ". Press RESTORE to hear it.");
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", t.tip);
    }
    if (rowButton("LOOP BOX", 16 * s_, false, loaded && boxSel_ >= 0)) {
        const auto& b = boxes[static_cast<std::size_t>(boxSel_)];
        setLoop(true, std::max(0.0, b.startSec - 0.5), std::min(session_.song().durationSeconds, b.endSec + 0.5));
        engine_.seekSeconds(loopA_);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Loops the selected box with half a second on each side.");
    if (rowButton("DELETE", 6 * s_, false, can && boxSel_ >= 0)) deleteSelectedBox();
    if (rowButton("DELETE ALL", 6 * s_, false, can && !boxes.empty())) {
        boxSel_ = -1;
        act(model_.clearBoxes(), "All boxes deleted. The restored song keeps its repairs until you RESTORE again.");
    }
    // one line: the box in hand, or what is missing for the boxes to do anything
    const surgeon::Box* shown = boxGrab_ != kGrabNone ? &boxDraft_ : boxSel_ >= 0 ? &boxes[static_cast<std::size_t>(boxSel_)] : nullptr;
    ImU32 col = hem::kTextDim;
    std::string say = "SPECTRAL SURGEON (13): zoom in on a noise, switch DRAW BOXES on and drag a box around it. Nothing outside a box is changed.";
    if (shown) {
        col = hem::kText;
        say = clock3(shown->startSec) + " - " + clock3(shown->endSec) + "   " + fmtv("%.0f", shown->loHz) + " - " + fmtv("%.0f Hz", shown->hiHz) + "   " + surgeon::toString(shown->tool);
    } else if (!boxes.empty() && (!model_.planLineApproved("surgeon") || model_.masterPct() <= 0.0)) {
        col = hem::kAmber;
        say = "The boxes do nothing yet: SPECTRAL SURGEON (13) or the MASTER (27) is off in the rack.";
    } else if (!boxes.empty()) {
        say = std::to_string(boxes.size()) + (boxes.size() == 1 ? " box. " : " boxes. ") + (model_.plan() ? "RESTORE repairs them." : "ANALYZE the song, then RESTORE repairs them.");
    }
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float size = f_.small->FontSize;
        fit::name(ImGui::GetWindowDrawList(), f_.small, size, at, w - 4 * s_, col, say, "##boxLine");
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + size + ImGui::GetStyle().ItemSpacing.y));
    }
    ImGui::PopFont();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float rulerH = 18.0f * s_;
    const float avail = h - (o.y - ImGui::GetWindowPos().y);
    if (session_.song().loaded) ruler(dl, ImVec2(o.x + 40 * s_, o.y), ImVec2(o.x + w - 46 * s_, o.y + rulerH));
    const ImVec2 a(o.x, o.y + rulerH), b(o.x + w, o.y + avail - 4 * s_);
    spectrogram(dl, a, b, specKind_, true);
    if (session_.song().loaded) {
        playhead(dl, a.y, b.y, a.x + 40 * s_, w - 86 * s_);
        const ImVec2 pa(a.x + 40 * s_, a.y), pb(b.x - 46 * s_, b.y);
        if (drawBoxes_ && model_.spectrum(specKind_)) boxInteraction("##boxHit", pa, pb);
        else timeInteraction("##specHit", pa, pb);
    }
}

BoxCanvas RestorationView::boxCanvas(ImVec2 a, ImVec2 b) const {
    BoxCanvas c;
    c.x0 = a.x;
    c.y0 = a.y;
    c.x1 = b.x;
    c.y1 = b.y;
    c.viewStart = viewStart_;
    c.viewLen = viewLen_;
    c.songSeconds = session_.song().durationSeconds;
    if (const SpectrumImage* img = model_.spectrum(specKind_)) {
        c.fLo = img->fLo;
        c.fHi = img->fHi;
    }
    return c;
}

void RestorationView::drawBoxes(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const auto& boxes = model_.boxes();
    if (boxes.empty() && boxGrab_ == kGrabNone) return;
    const BoxCanvas c = boxCanvas(a, b);
    const bool on = model_.planLineApproved("surgeon") && model_.masterPct() > 0.0;
    dl->PushClipRect(a, b, true);
    const auto one = [&](const surgeon::Box& x, int number, bool selected) {
        const ImVec2 p(c.xOf(x.startSec), c.yOf(x.hiHz)), q(std::max(c.xOf(x.endSec), p.x + 2.0f), std::max(c.yOf(x.loHz), p.y + 2.0f));
        if (q.x < a.x || p.x > b.x) return;
        const ImU32 col = !on && boxGrab_ != kGrabNew ? hem::kTextDim : x.tool == surgeon::Tool::Rebuild ? hem::kAmber : hem::kCyan;
        dl->AddRectFilled(p, q, (col & 0x00FFFFFFu) | (selected ? 0x30000000u : 0x18000000u));
        dl->AddRect(p, q, col, 0.0f, 0, (selected ? 2.0f : 1.0f) * s_);
        if (selected)
            for (const ImVec2 k : {p, q, ImVec2(p.x, q.y), ImVec2(q.x, p.y)}) dl->AddRectFilled(ImVec2(k.x - 3 * s_, k.y - 3 * s_), ImVec2(k.x + 3 * s_, k.y + 3 * s_), col);
        const std::string n = std::to_string(number);
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(std::max(p.x, a.x) + 4 * s_, p.y + 2 * s_), col, n.c_str());
    };
    for (int i = 0; i < static_cast<int>(boxes.size()); ++i)
        if (boxGrab_ == kGrabNone || boxGrab_ == kGrabNew || i != boxSel_) one(boxes[static_cast<std::size_t>(i)], i + 1, i == boxSel_ && boxGrab_ == kGrabNone);
    if (boxGrab_ != kGrabNone) one(boxDraft_, boxGrab_ == kGrabNew ? static_cast<int>(boxes.size()) + 1 : boxSel_ + 1, true);
    dl->PopClipRect();
}

void RestorationView::deleteSelectedBox() {
    if (boxSel_ < 0) return;
    act(model_.removeBox(boxSel_), "Box deleted. Press RESTORE to hear the song without that repair.");
    boxSel_ = -1;
}

void RestorationView::boxInteraction(const char* id, ImVec2 a, ImVec2 b) {
    const float aw = b.x - a.x;
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginDisabled(model_.busy()); // a job works with the boxes it was started with
    ImGui::InvisibleButton(id, ImVec2(aw, b.y - a.y));
    ImGui::EndDisabled();
    if (model_.busy()) { boxGrab_ = kGrabNone; return; }
    const ImVec2 m = ImGui::GetIO().MousePos;
    const BoxCanvas c = boxCanvas(a, b);
    const auto& boxes = model_.boxes();
    const float reach = 6.0f * s_;
    if (ImGui::IsItemHovered() || boxGrab_ != kGrabNone) {
        const unsigned g = boxGrab_ != kGrabNone ? boxGrab_ : hitBox(c, boxes, boxSel_, m.x, m.y, reach).grab;
        const bool lr = g & (kGrabLeft | kGrabRight), tb = g & (kGrabTop | kGrabBottom);
        ImGui::SetMouseCursor(lr && tb ? (((g & kGrabLeft) != 0) == ((g & kGrabTop) != 0) ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW)
                              : lr ? ImGuiMouseCursor_ResizeEW : tb ? ImGuiMouseCursor_ResizeNS : g & kGrabMove ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_Arrow);
    }
    if (ImGui::IsItemHovered()) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddLine(ImVec2(m.x, a.y), ImVec2(m.x, b.y), hem::rgb(255, 255, 255, 40), 1.0f);
        dl->AddLine(ImVec2(a.x, m.y), ImVec2(b.x, m.y), hem::rgb(255, 255, 255, 40), 1.0f);
        const std::string t = clock3(c.timeAt(m.x)) + "  " + fmtv("%.0f Hz", c.hzAt(m.y));
        dl->AddText(f_.small, f_.small->FontSize, ImVec2(m.x + 6 * s_, m.y + 6 * s_), hem::kText, t.c_str());
        if (boxGrab_ == kGrabNone) wheelZoom(a.x, aw);
    }
    if (ImGui::IsItemActivated()) {
        const auto h = hitBox(c, boxes, boxSel_, m.x, m.y, reach);
        boxGrab_ = h.grab;
        boxPx_ = m.x;
        boxPy_ = m.y;
        if (h.index >= 0) {
            boxSel_ = h.index;
            boxFrom_ = boxes[static_cast<std::size_t>(h.index)];
        } else {
            boxSel_ = -1;
            boxFrom_ = surgeon::Box{0.0, 0.0, 0.0, 0.0, boxTool_};
        }
        boxDraft_ = boxGrab_ == kGrabNew ? dragBox(c, boxFrom_, kGrabNew, m.x, m.y, m.x, m.y) : boxFrom_;
    }
    const bool moved = std::fabs(m.x - boxPx_) >= 3.0f || std::fabs(m.y - boxPy_) >= 3.0f;
    if (ImGui::IsItemActive() && boxGrab_ != kGrabNone && moved) boxDraft_ = dragBox(c, boxFrom_, boxGrab_, boxPx_, boxPy_, m.x, m.y);
    if (ImGui::IsItemDeactivated() && boxGrab_ != kGrabNone) {
        const unsigned g = boxGrab_;
        boxGrab_ = kGrabNone;
        if (g == kGrabNew && !moved) {
            engine_.seekSeconds(c.timeAt(m.x)); // a plain click still listens from there
        } else if (g == kGrabNew) {
            const bool first = boxes.empty(), wasOff = !model_.planLineApproved("surgeon");
            if (auto r = model_.addBox(boxDraft_); r) {
                boxSel_ = *r;
                if (actions_.status)
                    actions_.status(std::string(first || wasOff ? "SPECTRAL SURGEON (13) switched on. " : "") + (model_.plan() ? "Press RESTORE to hear the box repaired." : "ANALYZE the song, then RESTORE repairs the box."), false);
            } else if (actions_.status) {
                actions_.status(r.error(), true);
            }
        } else if (moved && !(boxDraft_ == boxFrom_)) {
            act(model_.setBox(boxSel_, boxDraft_), "Box changed. Press RESTORE to hear it.");
        }
    }
}

void RestorationView::tabWaveform(float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float gap = 6.0f * s_, rulerH = 18.0f * s_, scrollH = 10.0f * s_;
    const float laneH = (h - rulerH - scrollH - 4 * gap) / 3.0f;
    const Source cur = engine_.requestedSource();
    if (session_.song().loaded) ruler(dl, o, ImVec2(o.x + w, o.y + rulerH));
    float y = o.y + rulerH + gap;
    lane(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + laneH), "A", "ORIGINAL", " (Input)", 0, cur == Source::Before);
    y += laneH + gap;
    lane(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + laneH), "B", "RESTORED", " (Output)", 1, cur == Source::Restored);
    y += laneH + gap;
    lane(dl, ImVec2(o.x, y), ImVec2(o.x + w, y + laneH), "C", "DIFFERENCE", " (Removed/Added)", 2, cur == Source::RestoredDifference || cur == Source::Solo);
    y += laneH + gap;
    const double dur = session_.song().durationSeconds;
    if (!session_.song().loaded || dur <= 0.0) return;
    playhead(dl, o.y, y - gap, o.x, w);
    timeInteraction("##waveHit", o, ImVec2(o.x + w, y - gap));
    // overview scrollbar
    const ImVec2 sa(o.x, y), sb(o.x + w, y + scrollH);
    dl->AddRectFilled(sa, sb, kLane, 4.0f);
    const float k0 = sa.x + static_cast<float>(viewStart_ / dur) * w, k1 = sa.x + static_cast<float>((viewStart_ + viewLen_) / dur) * w;
    dl->AddRectFilled(ImVec2(k0, sa.y), ImVec2(std::max(k1, k0 + 6.0f), sb.y), viewLen_ < dur ? hem::kCyanDim : hem::kTitanium, 4.0f);
    ImGui::SetCursorScreenPos(sa);
    ImGui::InvisibleButton("##scroll", ImVec2(w, scrollH));
    if (ImGui::IsItemActive()) viewStart_ = std::clamp(static_cast<double>((ImGui::GetIO().MousePos.x - sa.x) / w) * dur - viewLen_ * 0.5, 0.0, dur - viewLen_);
}

void RestorationView::tabStemView(float w, float h) {
    (void)h;
    w = ImGui::GetContentRegionAvail().x; // less when there is a scroll bar
    ImGui::PushTextWrapPos(w - 10 * s_);
    title("STEM VIEW", hem::kCyan);
    ImGui::PushFont(f_.small);
    if (session_.stemMode()) {
        ImGui::TextColored(hem::toVec(hem::kText), "Stem folder open: %zu stems. Stem cleaning, solo per stem and the AI Rebuild run on the QUICK CLEAN screen.",
                           session_.stems().size());
    } else {
        ImGui::TextUnformatted("Open a folder holding one song's stems (for example Suno's 12-13 stem WAVs). Every stem is cleaned with the same safety checks; "
                               "you can hear each stem alone before and after, and the optional AI Rebuild re-renders stems it has a model for.");
    }
    ImGui::Spacing();
    if (button("OPEN STEM FOLDER", ImVec2(220 * s_, 32 * s_), false, !model_.busy())) actions_.importStems();
    ImGui::SameLine();
    if (button("GO TO QUICK CLEAN / STEMS", ImVec2(260 * s_, 32 * s_), false, !model_.busy())) actions_.quickClean();
    ImGui::Spacing();
    ImGui::TextColored(hem::toVec(hem::kTextDim), "%s",
                       "The restoration workspace (rack, plan, Continuum) works on one stereo mix. Stem folders open on the QUICK CLEAN screen.");
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
}

void RestorationView::tabCompetition(float w, float h) {
    (void)h;
    w = ImGui::GetContentRegionAvail().x; // less when there is a scroll bar
    ImGui::PushTextWrapPos(w - 10 * s_);
    title("ALGORITHM COMPETITION LAB", hem::kCyan);
    ImGui::PushFont(f_.small);
    ImGui::TextUnformatted("Competing repair and detection methods are run on test material where the clean original is known, and scored on "
                           "accuracy, damage to clean audio, failures, worst case and speed. Every number below comes from the run you start "
                           "here. The simplest method that meets every objective wins; if none does, the lab abstains and the defaults stay.");
    ImGui::Spacing();
    const bool run = compete_.running();
    if (button("RUN QUICK TEST", ImVec2(180 * s_, 30 * s_), false, !run, hem::kAmber)) {
        std::string folder;
        if (session_.song().loaded) folder = pathToUtf8(pathFromUtf8(session_.song().path).parent_path());
        else {
            std::error_code ec;
            folder = pathToUtf8(std::filesystem::current_path(ec));
        }
        act(compete_.start(true, folder), "COMPETITION LAB: quick run started (about a minute).");
    }
    ImGui::SameLine();
    if (button("RUN FULL TEST", ImVec2(180 * s_, 30 * s_), false, !run)) {
        std::string folder;
        if (session_.song().loaded) folder = pathToUtf8(pathFromUtf8(session_.song().path).parent_path());
        else {
            std::error_code ec;
            folder = pathToUtf8(std::filesystem::current_path(ec));
        }
        act(compete_.start(false, folder), "COMPETITION LAB: full run started (about 10 minutes).");
    }
    ImGui::SameLine();
    if (button("STOP", ImVec2(110 * s_, 30 * s_), false, run)) compete_.stop();
    const CompetitionRun* r = compete_.result();
    if (r && !r->folder.empty()) {
        ImGui::SameLine();
        if (button("OPEN RESULTS FOLDER", ImVec2(210 * s_, 30 * s_), false, !run)) platform::revealInFolder(r->files.empty() ? r->folder : r->files.front());
    }
    ImGui::TextColored(hem::toVec(compete_.state() == CompetitionState::Failed ? hem::kAmber : hem::kText), "%s", compete_.progressText().c_str());
    if (run) {
        const int total = std::max(1, compete_.stepsTotal());
        ImGui::ProgressBar(std::clamp(static_cast<float>(compete_.stepsDone()) / static_cast<float>(total), 0.0f, 1.0f), ImVec2(w * 0.6f, 14 * s_), "");
    }
    if (r && !run) {
        ImGui::Spacing();
        ImGui::TextColored(hem::toVec(hem::kCyan), "%s RUN  \xC2\xB7  %s  \xC2\xB7  %.1f s", r->quick ? "QUICK" : "FULL", r->info.startedUtc.c_str(), r->seconds);
        if (!r->folder.empty()) ImGui::TextColored(hem::toVec(hem::kTextDim), "Saved: %s", r->folder.c_str());
        if (!r->writeError.empty()) ImGui::TextColored(hem::toVec(hem::kAmber), "Results not saved: %s", r->writeError.c_str());
        ImGui::Spacing();
        ImGui::TextColored(hem::toVec(hem::kAmber), "GAP REPAIR (filling a removed click):");
        ImGui::TextWrapped("%s", r->gap.verdict.text.c_str());
        if (ImGui::BeginTable("##gap", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("METHOD", ImGuiTableColumnFlags_WidthStretch, 2.2f);
            ImGui::TableSetupColumn("QUALIFIED", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableSetupColumn("ACCURACY dB", ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::TableSetupColumn("WORST dB", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableSetupColumn("CLEAN DAMAGE dB", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("FAILURES", ImGuiTableColumnFlags_WidthStretch, 0.7f);
            ImGui::TableSetupColumn("TIME / GAP", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableHeadersRow();
            for (const auto& c : r->gap.contenders) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushTextWrapPos(0.0f); // a long name goes on in a second line, inside its column
                ImGui::TextUnformatted(c.name.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::IsItemHovered() && !c.failedObjectives.empty()) {
                    std::string t = "Missed:";
                    for (const auto& f : c.failedObjectives) t += "\n- " + f;
                    ImGui::SetTooltip("%s", t.c_str());
                }
                ImGui::TableSetColumnIndex(1);
                const bool winner = c.id == r->gap.verdict.winnerId;
                ImGui::TextColored(hem::toVec(c.qualified ? kGreen : !c.eligible ? hem::kTextDim : hem::kAmber), "%s",
                                   winner ? "WINNER" : c.qualified ? "yes" : !c.eligible ? "baseline" : "no");
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%+.1f", c.pooledImprovementDb);
                ImGui::TableSetColumnIndex(3);
                ImGui::Text("%+.1f", c.worstImprovementDb);
                ImGui::TableSetColumnIndex(4);
                if (c.p95FalseAlarmDamageDb <= -399.0) ImGui::TextUnformatted("untouched");
                else ImGui::Text("%.1f", c.p95FalseAlarmDamageDb);
                ImGui::TableSetColumnIndex(5);
                ImGui::Text("%zu / %zu", c.failures + c.nonFinite, c.trials);
                ImGui::TableSetColumnIndex(6);
                ImGui::Text("%.0f us", c.meanMicros);
            }
            ImGui::EndTable();
        }
        ImGui::TextColored(hem::toVec(hem::kTextDim), "%s",
                           "ACCURACY: how much closer to the clean original than leaving the click (pooled). WORST: the worst single repair. "
                           "CLEAN DAMAGE: change made when the 'click' was a false alarm on clean audio (95th percentile, lower is better). "
                           "Hover a method to see which objectives it missed.");
        ImGui::Spacing();
        ImGui::TextColored(hem::toVec(hem::kAmber), "CLICK DETECTION:");
        ImGui::TextWrapped("%s", r->detect.verdict.text.c_str());
        if (ImGui::BeginTable("##det", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("METHOD", ImGuiTableColumnFlags_WidthStretch, 2.2f);
            ImGui::TableSetupColumn("QUALIFIED", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableSetupColumn("FOUND", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableSetupColumn("FULLY COVERED", ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::TableSetupColumn("FALSE ALARMS / MIN (CLEAN)", ImGuiTableColumnFlags_WidthStretch, 1.3f);
            ImGui::TableSetupColumn("TIME / AUDIO s", ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::TableHeadersRow();
            for (const auto& c : r->detect.contenders) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushTextWrapPos(0.0f); // a long name goes on in a second line, inside its column
                ImGui::TextUnformatted(c.name.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::IsItemHovered() && !c.failedObjectives.empty()) {
                    std::string t = "Missed:";
                    for (const auto& f : c.failedObjectives) t += "\n- " + f;
                    ImGui::SetTooltip("%s", t.c_str());
                }
                ImGui::TableSetColumnIndex(1);
                const bool winner = c.id == r->detect.verdict.winnerId;
                ImGui::TextColored(hem::toVec(c.qualified ? kGreen : hem::kAmber), "%s", winner ? "WINNER" : c.qualified ? "yes" : "no");
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%.0f%%", 100.0 * c.recall);
                ImGui::TableSetColumnIndex(3);
                ImGui::Text("%.0f%%", 100.0 * c.coverage);
                ImGui::TableSetColumnIndex(4);
                ImGui::Text("%.2f", c.falseAlarmsPerMinuteClean);
                ImGui::TableSetColumnIndex(5);
                ImGui::Text("%.1f ms", c.millisPerAudioSecond);
            }
            ImGui::EndTable();
        }
    }
    ImGui::Spacing();
    ImGui::Separator();
    title("VALIDATION STATUS OF EVERY ENGINE", hem::kCyan);
    ImGui::TextUnformatted("From the independent held-out validation (Phase S, criteria v1, frozen by SHA-256) and each module's own lab "
                           "measurements. These are the statuses the diagnostic assistant and the plan quote.");
    ImGui::Spacing();
    if (ImGui::BeginTable("##val", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("ENGINE", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("STATUS", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("WHAT THE TEST SHOWED", ImGuiTableColumnFlags_WidthStretch, 4.0f);
        ImGui::TableHeadersRow();
        for (const auto& v : diagnostics::validationTable()) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(v.slot.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::TextColored(hem::toVec(statusColour(v.status)), "%s", v.status.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextWrapped("%s", v.note.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
}

void RestorationView::tabListening(float w, float h) {
    (void)h;
    using listening::Kind;
    w = ImGui::GetContentRegionAvail().x; // less when there is a scroll bar
    ImGui::PushTextWrapPos(w - 10 * s_);
    title("LISTENING LAB  \xC2\xB7  BLIND, LEVEL-MATCHED", hem::kCyan);
    ImGui::PushFont(f_.small);
    if (!session_.song().loaded) {
        ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", "Open a song first.");
        ImGui::PopFont();
        ImGui::PopTextWrapPos();
        return;
    }
    const listening::Session* ses = lab_.session();
    if (!ses) {
        // ---------------- setup
        ImGui::TextUnformatted("The program hides which version is which, plays them at the same loudness and the same spot, and keeps every answer. "
                               "Nobody can change the results afterwards.");
        ImGui::Spacing();
        const char* kinds[3] = {"ABX: can I hear a difference?", "PREFERENCE: which sounds better?", "MUSHRA: rate each version 0-100"};
        for (int k = 0; k < 3; ++k) {
            if (k) ImGui::SameLine();
            if (button(kinds[k], ImVec2(260 * s_, 26 * s_), labKind_ == k)) labKind_ = k;
        }
        ImGui::Spacing();
        ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", labKind_ == 2 ? "Versions to rate (the original is the reference; a 3.5 kHz anchor is added):"
                                                                           : "Pick exactly two versions:");
        const auto avail = lab_.availability();
        const char* names[5] = {"Original", "Restored", "Gentle Clean", "Deep Clean", "Anchor (original cut at 3.5 kHz: listener check)"};
        for (int i = 0; i < 5; ++i) {
            const std::string why = i < 4 ? avail[static_cast<std::size_t>(i)].second : std::string();
            const bool ok = why.empty() && !(labKind_ == 2 && i == 4);
            if (!ok && labUse_[i]) labUse_[i] = false;
            ImGui::BeginDisabled(!ok);
            ImGui::Checkbox((std::string(names[i]) + "##lu" + std::to_string(i)).c_str(), &labUse_[i]);
            ImGui::EndDisabled();
            if (!why.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(hem::toVec(hem::kTextDim), "(%s)", why.c_str());
            }
        }
        ImGui::Spacing();
        ImGui::Checkbox("Use my loop (shift-drag a passage) instead of 3 automatic 10-second excerpts", &labLoop_);
        ImGui::SetNextItemWidth(220 * s_);
        ImGui::SliderInt("trials per excerpt", &labRepeats_, 1, 10);
        ImGui::SetNextItemWidth(220 * s_);
        ImGui::InputText("listener name", labListener_, sizeof labListener_);
        ImGui::Spacing();
        if (button("START BLIND TEST", ImVec2(220 * s_, 32 * s_), false, !model_.busy(), hem::kAmber)) {
            ListeningSetup st;
            st.kind = labKind_ == 0 ? Kind::Abx : labKind_ == 1 ? Kind::Preference : Kind::Mushra;
            static const char* ids[5] = {"original", "restored", "gentle", "deep", "anchor_3k5"};
            st.stimuli.clear();
            for (int i = 0; i < 5; ++i)
                if (labUse_[i]) st.stimuli.push_back(ids[i]);
            st.useLoop = labLoop_;
            st.loopStart = loopA_;
            st.loopEnd = loopB_;
            st.repeats = labRepeats_;
            st.listener = labListener_;
            if (st.kind != Kind::Mushra && st.stimuli.size() != 2) actions_.status("Pick exactly two versions for this test.", true);
            else act(lab_.start(st), "Blind test started. Press the buttons to listen; labels stay hidden until the end.");
            labScoresTrial_ = -1;
        }
        ImGui::Spacing();
        ImGui::TextColored(hem::toVec(hem::kTextDim), "%s",
                           "Spec Section 16 / ITU-R BS.1116 (ABX) and BS.1534 (MUSHRA: hidden reference, anchor, post-screening). "
                           "No independent listening panel has taken these tests yet.");
    } else if (!ses->finished()) {
        // ---------------- running
        const auto& t = ses->trials()[static_cast<std::size_t>(ses->current())];
        const auto& ex = ses->config().excerpts[static_cast<std::size_t>(t.excerpt)];
        ImGui::Text("Trial %d of %zu   \xC2\xB7   excerpt %s - %s   \xC2\xB7   labels hidden", ses->current() + 1, ses->trials().size(), clock3(ex.start).c_str(),
                    clock3(ex.end).c_str());
        ImGui::Spacing();
        const std::string& last = lab_.lastButton();
        auto playBtn = [&](const std::string& b, const char* label) {
            if (button((std::string(label) + "##p" + b).c_str(), ImVec2(120 * s_, 40 * s_), last == b && engine_.isPlaying())) act(lab_.play(b), "");
        };
        const Kind k = ses->config().kind;
        if (k == Kind::Abx) {
            playBtn("A", "PLAY A");
            ImGui::SameLine();
            playBtn("B", "PLAY B");
            ImGui::SameLine();
            playBtn("X", "PLAY X");
            ImGui::Spacing();
            if (button("X IS A", ImVec2(180 * s_, 34 * s_), false, true, hem::kAmber)) act(lab_.answerAbx(0, labNote_), "");
            ImGui::SameLine();
            if (button("X IS B", ImVec2(180 * s_, 34 * s_), false, true, hem::kAmber)) act(lab_.answerAbx(1, labNote_), "");
        } else if (k == Kind::Preference) {
            playBtn("1", "PLAY 1");
            ImGui::SameLine();
            playBtn("2", "PLAY 2");
            ImGui::Spacing();
            if (button("1 IS BETTER", ImVec2(160 * s_, 34 * s_), false, true, hem::kAmber)) { act(lab_.answerPreference(0, labNote_), ""); labNote_[0] = 0; }
            ImGui::SameLine();
            if (button("2 IS BETTER", ImVec2(160 * s_, 34 * s_), false, true, hem::kAmber)) { act(lab_.answerPreference(1, labNote_), ""); labNote_[0] = 0; }
            ImGui::SameLine();
            if (button("NO DIFFERENCE", ImVec2(160 * s_, 34 * s_), false, true, hem::kAmber)) { act(lab_.answerPreference(2, labNote_), ""); labNote_[0] = 0; }
        } else {
            const std::size_t n = ses->config().stimuli.size();
            if (labScoresTrial_ != ses->current()) { labScores_.assign(n, 50.0f); labScoresTrial_ = ses->current(); }
            playBtn("REF", "REFERENCE");
            ImGui::Spacing();
            for (std::size_t i = 0; i < n; ++i) {
                const std::string b = std::to_string(i);
                playBtn(b, (std::string("PLAY ") + static_cast<char>('A' + static_cast<int>(i))).c_str());
                ImGui::SameLine();
                ImGui::SetNextItemWidth(260 * s_);
                ImGui::SliderFloat(("##ms" + b).c_str(), &labScores_[i], 0.0f, 100.0f, "%.0f");
            }
            if (button("SUBMIT RATINGS", ImVec2(200 * s_, 34 * s_), false, true, hem::kAmber)) {
                std::vector<double> sc(labScores_.begin(), labScores_.end());
                act(lab_.answerMushra(sc, labNote_), "");
                labNote_[0] = 0;
            }
            ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", "One of the sliders is the hidden reference: rate it 100 if you hear no difference from REFERENCE.");
        }
        ImGui::SetNextItemWidth(500 * s_);
        ImGui::InputTextWithHint("##note", "Optional: what artifact did you hear? (kept with this answer)", labNote_, sizeof labNote_);
        if (button("ABORT TEST", ImVec2(140 * s_, 26 * s_), false)) {
            lab_.abort();
            actions_.status("Test aborted: nothing was saved.", false);
        }
    } else {
        // ---------------- finished
        const auto r = ses->results();
        ImGui::TextUnformatted(listening::toPlainText(r, ses->config()).c_str());
        if (button("SAVE RESULTS", ImVec2(180 * s_, 30 * s_), false, true, hem::kAmber)) {
            auto f = lab_.exportResults();
            if (!f) actions_.status(f.error(), true);
            else {
                actions_.status("Saved " + std::to_string(f->size()) + " result files next to the song (hidden labels revealed in them).", false);
                platform::revealInFolder(f->front());
            }
        }
        ImGui::SameLine();
        if (button("NEW TEST", ImVec2(140 * s_, 30 * s_), false)) lab_.abort();
    }
    ImGui::Spacing();
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
}

void RestorationView::tabReports(float w, float h) {
    (void)w;
    static const char* names[] = {"PLAN", "RESULT", "VALIDATION", "ASSISTANT", "VERSIONS"};
    ImGui::PushFont(f_.small);
    for (int i = 0; i < 5; ++i) {
        if (i) ImGui::SameLine();
        if (button(names[i], ImVec2(110 * s_, 24 * s_), reportTab_ == i)) reportTab_ = i;
    }
    ImGui::BeginChild("##rep", ImVec2(0, h - 34 * s_), ImGuiChildFlags_Borders);
    std::string text;
    switch (reportTab_) {
    case 0: text = model_.plan() ? model_.planText() : "No plan yet: press ANALYZE. The scan never changes the song."; break;
    case 1: text = model_.result() ? model_.resultText() : "No restoration yet."; break;
    case 2:
        if (model_.validationReport()) text = validation::toPlainText(*model_.validationReport());
        else text = model_.result() ? "Press VALIDATE (right panel) to measure the restored song against the original." : "RESTORE first.";
        break;
    case 3: text = model_.diagnosis() ? diagnostics::toPlainText(*model_.diagnosis()) : "Describe what you hear in the DIAGNOSTIC ASSISTANT box (right panel)."; break;
    case 4: {
        text = std::string("Undo steps back through these restores; the original is never changed.\n\n") + (model_.currentVersion() < 0 ? "> " : "  ") +
               "Original (nothing restored)\n";
        for (int i = 0; i < model_.versionCount(); ++i) {
            const auto* v = model_.version(i);
            text += std::string(i == model_.currentVersion() ? "> " : "  ") + v->label + fmtv("  (%.0f s)", v->seconds) + "\n";
        }
        text += fmtv("\nUp to %.0f restores are kept (each holds a full song and its residuals in memory).", kMaxRestoreVersions);
        break;
    }
    default: break;
    }
    ImGui::PushTextWrapPos(0.0f); // a line longer than the page goes on in the next one
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    ImGui::PopFont();
}

void RestorationView::nextDefect(int dir) {
    const double pos = engine_.positionSeconds();
    double best = dir > 0 ? 1e18 : -1.0;
    bool found = false;
    if (const auto* p = model_.plan())
        for (const auto& a : p->actions) {
            if (!a.proposed) continue;
            for (const auto& r : a.regionsSec) {
                const double t = std::max(0.0, r.first - 0.25);
                if (dir > 0 && t > pos + 0.3 && t < best) { best = t; found = true; }
                if (dir < 0 && t < pos - 0.6 && t > best) { best = t; found = true; }
            }
        }
    if (found) {
        engine_.seekSeconds(best);
        const double dur = session_.song().durationSeconds;
        if (best < viewStart_ || best > viewStart_ + viewLen_) viewStart_ = std::clamp(best - viewLen_ * 0.1, 0.0, std::max(0.0, dur - viewLen_));
        actions_.status("Jumped to the " + std::string(dir > 0 ? "next" : "previous") + " detected defect at " + clock3(best) + ".", false);
    } else {
        engine_.seekSeconds(dir > 0 ? pos + 5.0 : std::max(0.0, pos - 5.0));
        if (!model_.plan()) actions_.status("No analysis yet: jumped 5 seconds. ANALYZE to jump between detected defects.", false);
    }
}

void RestorationView::drawTransport(float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool loaded = session_.song().loaded;
    const float bh = h - 10 * s_, small = 4 * s_, wide = 12 * s_;
    // six icons, the clock and A/B share the width; the clock is as wide as its longest reading
    const std::string longest = clock3(0.0) + "  /  " + clock3(session_.song().durationSeconds);
    const float tw = fit::width(f_.big, f_.big->FontSize, longest) + 24 * s_, abW = fit::width(f_.big, f_.big->FontSize, "A/B") + 26 * s_;
    const float bw = std::min(46 * s_, (w - tw - abW - 4 * small - 3 * wide) / 6.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4 * s_);
    auto icon = [&](const char* id, int kind, bool active, bool enabled) {
        const bool pressed = button(id, ImVec2(bw, bh), active, enabled);
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        const float r = 7 * s_;
        const ImU32 col = enabled ? (active ? hem::kCyan : hem::kText) : hem::rgb(0x55, 0x5C, 0x68);
        switch (kind) {
        case 0: // previous
            dl->AddRectFilled(ImVec2(c.x - r - 2 * s_, c.y - r), ImVec2(c.x - r, c.y + r), col);
            dl->AddTriangleFilled(ImVec2(c.x + r, c.y - r), ImVec2(c.x + r, c.y + r), ImVec2(c.x - r, c.y), col);
            break;
        case 1: dl->AddRectFilled(ImVec2(c.x - r * 0.8f, c.y - r * 0.8f), ImVec2(c.x + r * 0.8f, c.y + r * 0.8f), col); break; // stop
        case 2: // play / pause
            if (active) {
                dl->AddRectFilled(ImVec2(c.x - r * 0.8f, c.y - r), ImVec2(c.x - r * 0.25f, c.y + r), col);
                dl->AddRectFilled(ImVec2(c.x + r * 0.25f, c.y - r), ImVec2(c.x + r * 0.8f, c.y + r), col);
            } else {
                dl->AddTriangleFilled(ImVec2(c.x - r * 0.7f, c.y - r), ImVec2(c.x - r * 0.7f, c.y + r), ImVec2(c.x + r, c.y), col);
            }
            break;
        case 3: // next
            dl->AddTriangleFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y), col);
            dl->AddRectFilled(ImVec2(c.x + r, c.y - r), ImVec2(c.x + r + 2 * s_, c.y + r), col);
            break;
        case 4: // loop
            dl->PathArcTo(c, r, 0.4f, 5.6f, 20);
            dl->PathStroke(col, 0, 2.0f * s_);
            dl->AddTriangleFilled(ImVec2(c.x + r - 4 * s_, c.y - 4 * s_), ImVec2(c.x + r + 4 * s_, c.y - 4 * s_), ImVec2(c.x + r, c.y + 2 * s_), col);
            break;
        case 5: // follow (chain link)
            dl->AddRect(ImVec2(c.x - r, c.y - r * 0.45f), ImVec2(c.x + r * 0.2f, c.y + r * 0.45f), col, r * 0.45f, 0, 2.0f * s_);
            dl->AddRect(ImVec2(c.x - r * 0.2f, c.y - r * 0.45f), ImVec2(c.x + r, c.y + r * 0.45f), col, r * 0.45f, 0, 2.0f * s_);
            break;
        default: break;
        }
        return pressed;
    };
    ImGui::PushID("transport");
    if (icon("##prev", 0, false, loaded)) nextDefect(-1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Previous detected defect (or 5 s back)");
    ImGui::SameLine(0, small);
    if (icon("##stop", 1, false, loaded)) engine_.stop();
    ImGui::SameLine(0, small);
    if (icon("##play", 2, engine_.isPlaying(), loaded)) { if (engine_.isPlaying()) engine_.pause(); else engine_.play(); }
    ImGui::SameLine(0, small);
    if (icon("##next", 3, false, loaded)) nextDefect(1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Next detected defect (or 5 s ahead)");
    ImGui::SameLine(0, wide);
    if (icon("##loop", 4, loopOn_, loaded && loopB_ > loopA_)) setLoop(!loopOn_, loopA_, loopB_);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Loop the shift-dragged passage (key L)");
    ImGui::SameLine(0, wide);
    // time display
    const ImVec2 tp = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(tp, ImVec2(tp.x + tw, tp.y + bh), hem::rgb(0x08, 0x0A, 0x0D), 4.0f);
    dl->AddRect(tp, ImVec2(tp.x + tw, tp.y + bh), hem::kTitanium, 4.0f);
    const std::string t = clock3(engine_.positionSeconds()) + "  /  " + clock3(session_.song().durationSeconds);
    const ImVec2 ts = f_.big->CalcTextSizeA(f_.big->FontSize, 1e9f, 0, t.c_str());
    dl->AddText(f_.big, f_.big->FontSize, ImVec2(tp.x + (tw - ts.x) * 0.5f, tp.y + (bh - ts.y) * 0.5f), hem::kCyan, t.c_str());
    ImGui::Dummy(ImVec2(tw, bh));
    ImGui::SameLine(0, wide);
    if (icon("##follow", 5, follow_, loaded)) follow_ = !follow_;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Follow the playhead when zoomed in");
    ImGui::SameLine(0, small);
    const Source cur = engine_.requestedSource();
    ImGui::PushFont(f_.big);
    if (button("A/B", ImVec2(abW, bh), cur == Source::Restored, engine_.sourceAvailable(Source::Restored)))
        selectSource(cur == Source::Restored ? Source::Before : Source::Restored);
    ImGui::PopFont();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Toggle A ORIGINAL / B RESTORED (same spot, no click)");
    ImGui::PopID();
}

// ------------------------------------------------------------------ right

void RestorationView::drawRight(float w, float h) {
    ImGui::BeginChild("##right", ImVec2(w, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    const bool loaded = session_.song().loaded;
    const bool busy = model_.busy();
    const ImGuiStyle& st = ImGui::GetStyle();
    const float line = f_.small->FontSize, titleH = f_.body->FontSize;

    // ---- HEM CONTINUUM
    const float btnH = 38 * s_, btnGap = 6 * s_, r = 40 * s_; // two rows of buttons beside the master knob
    const float contH = 2 * st.WindowPadding.y + titleH + 2 * s_ + line + 8 * s_ + 2 * r + 4 * s_ + line + 6 * s_ + 20 * s_;
    ImGui::BeginChild("##cont", ImVec2(w, contH), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float avail = ImGui::GetContentRegionAvail().x;
        // infinity emblem
        const float ex = p.x + 12 * s_, ey = p.y + 15 * s_;
        dl->AddCircle(ImVec2(ex, ey), 8 * s_, hem::kCyan, 20, 2.5f * s_);
        dl->AddCircle(ImVec2(ex + 16 * s_, ey), 8 * s_, hem::kCyan, 20, 2.5f * s_);
        dl->AddText(f_.body, titleH, ImVec2(p.x + 48 * s_, p.y), hem::kText, "HEM CONTINUUM");
        dl->AddText(f_.small, line, ImVec2(p.x + 48 * s_, p.y + titleH + 2 * s_), hem::kTextDim, "FULL-SONG RESTORATION ENGINE");
        const float colW = (avail - 2 * r - 20 * s_) * 0.5f, xr = p.x + avail - colW;
        const ImVec2 row(p.x, p.y + titleH + 2 * s_ + line + 8 * s_);
        ImGui::PushFont(f_.small);
        ImGui::SetCursorScreenPos(row);
        if (button("ANALYZE\n(Full Song)", ImVec2(colW, btnH), model_.state() == WorkState::Analyzing, loaded && !busy)) act(model_.startAnalyze(), "Analyzing the whole song...");
        ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + btnH + btnGap));
        if (button("PLAN\n(Review)", ImVec2(colW, btnH), tab_ == WorkspaceTab::Reports && reportTab_ == 0, model_.plan() != nullptr)) {
            setTab(WorkspaceTab::Reports);
            reportTab_ = 0;
        }
        ImGui::SetCursorScreenPos(ImVec2(xr, row.y));
        if (button("RESTORE\n(Execute)", ImVec2(colW, btnH), model_.state() == WorkState::Restoring, model_.plan() && !busy, hem::kAmber)) act(model_.startRestore(), "Restoring...");
        ImGui::SetCursorScreenPos(ImVec2(xr, row.y + btnH + btnGap));
        if (button("VALIDATE\n(Results)", ImVec2(colW, btnH), model_.validationReport() != nullptr, model_.result() && !busy)) act(model_.startValidate(), "Validating...");
        const ImVec2 kc(row.x + colW + 10 * s_, row.y);
        dl->AddCircle(ImVec2(kc.x + r, kc.y + r), r + 4 * s_, master_ > 0.0f ? hem::kCyanDim : hem::kTitanium, 48, 3.0f * s_);
        ImGui::SetCursorScreenPos(kc);
        float m = master_;
        if (knob("##master", &m, 0.0f, 100.0f, r, "MASTER %.0f%%", hem::kCyan, !busy)) {
            (void)model_.setStrength(kRackSize, std::round(m));
            (void)model_.setPower(kRackSize, m > 0.5f);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Continuum master strength (module 27). Drag up/down, wheel, double-click = 0%%.\nIt multiplies every module; 0%% = nothing is processed.");
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3 * s_, 3 * s_));
        const float cy = row.y + 2 * r + 4 * s_ + line + 6 * s_;
        ImGui::SetCursorScreenPos(ImVec2(row.x, cy));
        bool deep = model_.deepSpectral();
        if (ImGui::Checkbox("Deep spectral settings", &deep)) model_.setDeepSpectral(deep);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Modules 05 / 08 / 23 use the Deep Clean settings instead of Gentle.");
        ImGui::SetCursorScreenPos(ImVec2(p.x + avail - ImGui::GetFrameHeight() - st.ItemInnerSpacing.x - fit::width(f_.small, line, "Allow generative"), cy));
        bool gen = model_.allowGenerative();
        if (ImGui::Checkbox("Allow generative", &gen)) {
            model_.setAllowGenerative(gen);
            if (!gen) (void)model_.setPower(6, false);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lets ATMOS AIR REBUILD (06) synthesise a missing top band. New content, labelled as such. Off by default.");
        ImGui::PopStyleVar();
        ImGui::PopFont();
    }
    ImGui::EndChild();

    // ---- the DNA switches keep their height; the plan and the assistant share what is left
    const float dnaRow = 21 * s_, dnaGap = 3 * s_;
    const float dnaH = 2 * st.WindowPadding.y + titleH + st.ItemSpacing.y + 3 * dnaRow + 2 * dnaGap;
    const float rest = h - contH - dnaH - 3 * st.ItemSpacing.y;
    const float planH = std::floor(rest * 0.56f), diagH = rest - planH;

    // ---- RESTORATION PLAN
    ImGui::BeginChild("##plan", ImVec2(w, planH), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    title("RESTORATION PLAN (AI-ASSISTED)");
    ImGui::PushFont(f_.small);
    const auto lines = model_.planLines();
    std::size_t events = 0;
    if (const auto* p = model_.plan())
        for (const auto& a : p->actions) events += a.actionable;
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float rowH = 20 * s_, ty = at.y + (rowH - line) * 0.5f, lw = fit::width(f_.small, line, "Detected artifacts:  ");
        dl->AddText(f_.small, line, ImVec2(at.x, ty), hem::kTextDim, "Detected artifacts:");
        const std::string n = model_.plan() ? std::to_string(events) + " events" : busy && model_.state() == WorkState::Analyzing ? std::string("scanning...") : std::string("0 events (idle)");
        dl->AddText(f_.small, line, ImVec2(at.x + lw, ty), model_.plan() ? hem::kCyan : hem::kTextDim, n.c_str());
        if (model_.plan()) {
            const float bw = fit::width(f_.small, line, "APPROVE ALL") + 18 * s_;
            ImGui::SetCursorScreenPos(ImVec2(at.x + ImGui::GetContentRegionAvail().x - bw, at.y));
            if (button("APPROVE ALL", ImVec2(bw, rowH), false, !busy)) {
                for (const auto& l : lines)
                    if (l.proposed && (!l.generative || model_.allowGenerative())) (void)model_.setPlanLineApproved(l.slot, true);
                actions_.status("Every proposed repair approved at 100%. Press RESTORE to run it.", false);
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + rowH + st.ItemSpacing.y));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##planlist", ImVec2(0, 0));
    ImGui::PopStyleVar();
    if (model_.plan()) {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3 * s_, 3 * s_));
        const auto uses = [](const PlanLine& l) {
            std::string u = "(Use: ";
            for (std::size_t i = 0; i < l.modules.size(); ++i) u += (i ? ", " : "") + fmtv("%02.0f", l.modules[i]);
            return u + ")";
        };
        const auto found = [](const PlanLine& l) { return l.proposed ? l.amount : std::string("nothing to do"); };
        // three columns, each as wide as its longest entry. Too narrow a panel: smaller letters, down to what can be read, and then shorter names
        float c0 = 0.0f, c1 = 0.0f, c2 = 0.0f;
        for (const auto& l : lines) {
            c0 = std::max(c0, fit::width(f_.small, line, l.label));
            c1 = std::max(c1, fit::width(f_.small, line, found(l)));
            c2 = std::max(c2, fit::width(f_.small, line, uses(l)));
        }
        const float gap = 10 * s_, box = ImGui::GetFrameHeight() + st.ItemInnerSpacing.x, room = ImGui::GetContentRegionAvail().x - st.ScrollbarSize - box - 2 * gap;
        const float k = std::min(1.0f, std::max(room / (c0 + c1 + c2), fit::kReadable / line));
        c0 = std::min(c0, room / k - c1 - c2);
        const float spare = std::max(0.0f, room - (c0 + c1 + c2)) * 0.5f;
        ImGui::SetWindowFontScale(k);
        for (const auto& l : lines) {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            bool on = model_.planLineApproved(l.slot);
            const bool can = l.proposed && !busy && (!l.generative || model_.allowGenerative());
            ImGui::BeginDisabled(!can && !on);
            const std::string shownName = fit::shorten(f_.small, line, l.label, c0 + 0.5f);
            if (ImGui::Checkbox((shownName + "###" + l.slot).c_str(), &on)) act(model_.setPlanLineApproved(l.slot, on), "");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s%s", shownName == l.label ? "" : (l.label + "\n").c_str(),
                                  l.proposed ? (l.generative ? "Generative: synthesises new content." : "Proposed by the scan. Tick to approve (powers its modules).")
                                             : ("Nothing to repair: " + l.abstain).c_str());
            const ImVec2 next = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float ts = line * k, ty = at.y + (ImGui::GetFrameHeight() - ts) * 0.5f, x1 = at.x + box + c0 * k + gap + spare, x2 = x1 + c1 * k + gap + spare;
            dl->AddText(f_.small, ts, ImVec2(x1, ty), l.proposed ? hem::kText : hem::kTextDim, found(l).c_str());
            dl->AddText(f_.small, ts, ImVec2(x2, ty), hem::kTextDim, uses(l).c_str());
            ImGui::SetCursorScreenPos(next);
        }
        ImGui::SetWindowFontScale(1.0f);
        ImGui::PopStyleVar();
    } else {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", loaded ? "Press ANALYZE: the whole song is scanned by every engine; nothing is changed." : "IMPORT a song first.");
        ImGui::PopTextWrapPos();
    }
    ImGui::EndChild();
    ImGui::PopFont();
    ImGui::EndChild();

    // ---- DIAGNOSTIC ASSISTANT
    ImGui::BeginChild("##diag", ImVec2(w, diagH), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    title("DIAGNOSTIC ASSISTANT");
    ImGui::SameLine();
    ImGui::PushFont(f_.small);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (titleH - line) * 0.5f);
    ImGui::TextColored(hem::toVec(hem::kTextDim), "(Plain English)");
    ImGui::SetCursorPosY(st.WindowPadding.y + titleH + st.ItemSpacing.y);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7 * s_, 4 * s_));
    ImGui::SetNextItemWidth(-1);
    {   // the longest hint that fits in the box
        const float room = ImGui::GetContentRegionAvail().x - 16 * s_;
        const char* hint = "What do you hear?";
        for (const char* t : {"Describe what you're hearing (e.g. \"the singer sounds underwater\")", "What do you hear? (e.g. \"the singer sounds underwater\")"})
            if (fit::width(f_.small, line, t) <= room) { hint = t; break; }
        ImGui::InputTextWithHint("##say", hint, describe_, sizeof describe_);
    }
    ImGui::PopStyleVar();
    const float hb = (ImGui::GetContentRegionAvail().x - st.ItemSpacing.x) * 0.5f;
    if (button("ASK", ImVec2(hb, 24 * s_), false, model_.plan() != nullptr && describe_[0] != 0)) {
        auto a = model_.diagnose(describe_);
        if (!a) actions_.status(a.error(), true);
        else actions_.status("The assistant answered from the measurements (full answer: REPORTS > ASSISTANT).", false);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !model_.plan()) ImGui::SetTooltip("ANALYZE first: the assistant measures before it answers.");
    ImGui::SameLine();
    const auto* d = model_.diagnosis();
    if (button("APPLY SUGGESTION", ImVec2(hb, 24 * s_), false, d && !d->proposedSlots.empty() && !busy, hem::kAmber))
        act(model_.applyDiagnosis(), "The suggested modules are switched on at 100%. Press RESTORE to run them.");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##dtext", ImVec2(0, 0));
    ImGui::PopStyleVar();
    ImGui::PushTextWrapPos(0);
    if (d) {
        if (d->doNothing) ImGui::TextColored(hem::toVec(kGreen), "%s", "Nothing measured supports a repair: leaving the song alone is the right call.");
        for (const auto& t : d->detected) ImGui::TextColored(hem::toVec(hem::kText), "- %s", t.c_str());
        for (const auto& t : d->proposed) ImGui::TextColored(hem::toVec(hem::kCyan), "> %s", t.c_str());
        if (!d->confidence.empty()) ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", d->confidence.c_str());
    } else {
        ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", model_.plan() ? "Type what you hear, then press ASK. The answer comes from what the scan measured." : "ANALYZE the song first: the assistant measures before it answers.");
    }
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    ImGui::PopFont();
    ImGui::EndChild();

    // ---- MUSICAL DNA PROTECTION
    ImGui::BeginChild("##dna", ImVec2(w, dnaH), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    title("MUSICAL DNA PROTECTION");
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float colW = (ImGui::GetContentRegionAvail().x - 8 * s_) * 0.5f;
        const ImVec2 g0 = ImGui::GetCursorScreenPos();
        const DnaGroup order[kDnaGroups] = {DnaGroup::Vocals, DnaGroup::Drums, DnaGroup::Instruments, DnaGroup::Dynamics, DnaGroup::Stereo, DnaGroup::Effects};
        for (int i = 0; i < kDnaGroups; ++i) {
            const int col = i / 3, rowi = i % 3;
            const ImVec2 cp(g0.x + static_cast<float>(col) * (colW + 8 * s_), g0.y + static_cast<float>(rowi) * (dnaRow + dnaGap));
            dl->AddRect(ImVec2(cp.x, cp.y), ImVec2(cp.x + colW, cp.y + dnaRow), hem::kTitanium, 3.0f);
            fit::left(dl, f_.small, line, ImVec2(cp.x + 6 * s_, cp.y + (dnaRow - line) * 0.5f), colW - 48 * s_, hem::kText, dnaGroupName(order[i]));
            ImGui::SetCursorScreenPos(ImVec2(cp.x + colW - 35 * s_, cp.y + 2.5f * s_));
            ImGui::PushID(i);
            const bool on = model_.dnaGroup(order[i]);
            if (switchToggle("##dnaSw", on, !busy)) {
                model_.setDnaGroup(order[i], !on);
                actions_.status(std::string(dnaGroupName(order[i])) + (on ? ": guard OFF. Its checks no longer stop a stage." : ": guard ON."), false);
            }
            if (ImGui::IsItemHovered()) {
                std::string tip = "Guards: ";
                const auto crit = dnaGroupCriteria(order[i]);
                for (std::size_t q = 0; q < crit.size(); ++q) tip += (q ? ", " : "") + crit[q];
                ImGui::SetTooltip("%s", tip.c_str());
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

// ------------------------------------------------------------------ bottom

void RestorationView::meterBar(ImDrawList* dl, ImVec2 a, ImVec2 b, const MeterSnapshot& m, float* peakDisp, float* holdDisp, float* holdAge) {
    const float dt = ImGui::GetIO().DeltaTime;
    const bool live = engine_.isPlaying();
    const float scale = fit::note(f_.small, 0.85f); // the numbers under the bars
    const float rowH = (b.y - a.y - scale - 6 * s_) * 0.5f;
    constexpr float kFloor = -60.0f;
    auto xOf = [&](float db) { return a.x + 14 * s_ + (std::clamp(db, kFloor, 0.0f) - kFloor) / -kFloor * (b.x - a.x - 22 * s_); };
    for (int c = 0; c < 2; ++c) {
        const float pk = live ? m.peak[c] : 0.0f;
        peakDisp[c] = std::max(pk, peakDisp[c] * std::pow(10.0f, -20.0f * dt / 20.0f));
        if (pk >= holdDisp[c]) { holdDisp[c] = pk; holdAge[c] = 0.0f; }
        holdAge[c] += dt;
        if (holdAge[c] > 2.0f) holdDisp[c] = std::max(peakDisp[c], holdDisp[c] * std::pow(10.0f, -10.0f * dt / 20.0f));
        const float y0 = a.y + static_cast<float>(c) * (rowH + 2 * s_);
        dl->AddText(f_.small, scale, ImVec2(a.x, y0 + (rowH - scale) * 0.5f), hem::kTextDim, c == 0 ? "L" : "R");
        // segmented LED bar
        const int segs = 30;
        const float x0 = xOf(kFloor), x1 = xOf(0.0f);
        const float segW = (x1 - x0) / segs;
        const float pdb = static_cast<float>(linDb(peakDisp[c]));
        for (int sgi = 0; sgi < segs; ++sgi) {
            const float sdb = kFloor + (static_cast<float>(sgi) + 0.5f) * (-kFloor) / segs;
            const bool litSeg = pdb >= sdb;
            const ImU32 on = sdb > -6.0f ? hem::kAmber : sdb > -18.0f ? hem::rgb(0x9A, 0xE6, 0x50) : kGreen;
            const ImU32 off = hem::rgb(0x1A, 0x22, 0x1E);
            dl->AddRectFilled(ImVec2(x0 + static_cast<float>(sgi) * segW + 1, y0 + 1), ImVec2(x0 + static_cast<float>(sgi + 1) * segW - 1, y0 + rowH - 1), litSeg ? on : off, 1.0f);
        }
        const float hdb = static_cast<float>(linDb(holdDisp[c]));
        if (hdb > kFloor) dl->AddLine(ImVec2(xOf(hdb), y0), ImVec2(xOf(hdb), y0 + rowH), hdb > 0.0f ? hem::kOver : hem::kText, 2.0f);
    }
    const float sy = a.y + 2 * rowH + 4 * s_;
    for (int db = -60; db <= 0; db += 12) {
        const std::string l = fmtv("%.0f", db);
        dl->AddText(f_.small, scale, ImVec2(xOf(static_cast<float>(db)) - fit::width(f_.small, scale, l) * 0.5f, sy), hem::kTextDim, l.c_str());
    }
}

void RestorationView::drawBottom(float w, float h) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const float sp = st.ItemSpacing.x, line = f_.small->FontSize, titleH = f_.body->FontSize;
    // MONITOR and LOUDNESS are as wide as their words need, the two meters share the rest
    const float monBtn = fit::width(f_.small, line, "DIFFERENCE") + 14 * s_;
    const float monW = 3 * monBtn + 2 * 6 * s_ + 2 * st.WindowPadding.x + 2 * s_;
    const float c0 = fit::width(f_.small, line, "A ORIG") + 14 * s_, c1 = fit::width(f_.small, line, "INT. LUFS") + 14 * s_, c2 = fit::width(f_.small, line, "-10.0") + 14 * s_,
                c3 = std::max(fit::width(f_.small, line, "TRUE PEAK"), fit::width(f_.small, line, "-10.0 dBTP")) + 2 * s_;
    const char* foot = "Whole file, BS.1770 \xC2\xB7 4x true peak";
    const float loudW = std::max(c0 + c1 + c2 + c3, fit::width(f_.small, line, foot)) + 2 * st.WindowPadding.x + 2 * s_;
    const float meterW = (w - loudW - monW - 3 * sp) * 0.5f;
    auto ioBlock = [&](const char* id, const char* name, bool input) {
        ImGui::BeginChild(id, ImVec2(meterW, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const float inside = ImGui::GetContentRegionAvail().x;
        title(name);
        const ImVec2 p(top.x, top.y + titleH + 6 * s_);
        const char* gl = input ? "IN GAIN" : "OUT GAIN";
        const float kr = 26 * s_, gw = fit::width(f_.small, line, "OUT GAIN"), knobW = std::max(2 * kr, gw), mw = inside - knobW - 14 * s_;
        const float bottom = top.y + h - 2 * st.WindowPadding.y;
        if (input) meterBar(dl, p, ImVec2(p.x + mw, bottom), engine_.inputMeters(), inPeak_, inHold_, inAge_);
        else meterBar(dl, p, ImVec2(p.x + mw, bottom), engine_.meters(), outPeak_, outHold_, outAge_);
        const float cx = top.x + inside - knobW * 0.5f;
        dl->AddText(f_.small, line, ImVec2(cx - fit::width(f_.small, line, gl) * 0.5f, top.y + (titleH - line) * 0.5f), hem::kTextDim, gl);
        ImGui::SetCursorScreenPos(ImVec2(cx - kr, top.y + titleH + 6 * s_));
        float g = input ? inGain_ : outGain_;
        if (knob(input ? "##ing" : "##outg", &g, -24.0f, 24.0f, kr, "%+.1f dB", hem::kCyan)) {
            const double v = std::round(static_cast<double>(g) * 10.0) / 10.0;
            if (input) model_.setInputGainDb(v); else model_.setOutputGainDb(v);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(input ? "Listening level of A ORIGINAL. Never changes processing or export. Double-click = 0 dB."
                                    : "Listening level of everything except A ORIGINAL. Never changes processing or export. Double-click = 0 dB.");
        ImGui::EndChild();
    };
    ioBlock("##inblk", "INPUT", true);
    ImGui::SameLine();
    // monitor
    ImGui::BeginChild("##mon", ImVec2(monW, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    title("MONITOR");
    const Source cur = engine_.requestedSource();
    const float bh = ImGui::GetContentRegionAvail().y - 2 * s_;
    ImGui::PushFont(f_.small);
    if (button("A\nORIGINAL", ImVec2(monBtn, bh), cur == Source::Before, session_.song().loaded)) selectSource(Source::Before);
    ImGui::SameLine(0, 6 * s_);
    if (button("B\nRESTORED", ImVec2(monBtn, bh), cur == Source::Restored, engine_.sourceAvailable(Source::Restored))) selectSource(Source::Restored);
    ImGui::SameLine(0, 6 * s_);
    const bool diffActive = cur == Source::RestoredDifference || cur == Source::Solo;
    if (button(cur == Source::Solo ? "\xCE\x94\nSOLO" : "\xCE\x94\nDIFFERENCE", ImVec2(monBtn, bh), diffActive, engine_.sourceAvailable(Source::RestoredDifference), hem::kAmber))
        selectSource(Source::RestoredDifference);
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::SameLine();
    ioBlock("##outblk", "OUTPUT", false);
    ImGui::SameLine();
    // loudness
    ImGui::BeginChild("##loud", ImVec2(loudW, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    title("LOUDNESS / TRUE PEAK");
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float rowH = line + 4 * s_, x[4] = {p.x, p.x + c0, p.x + c0 + c1, p.x + c0 + c1 + c2};
        const auto put = [&](int c, int r, bool bright, const std::string& t, ImU32 col = 0) {
            dl->AddText(f_.small, line, ImVec2(x[c], p.y + static_cast<float>(r) * rowH), col ? col : bright ? hem::kText : hem::kTextDim, t.c_str());
        };
        put(1, 0, false, "INT. LUFS");
        put(2, 0, false, "LRA");
        put(3, 0, false, "TRUE PEAK");
        for (int r = 0; r < 2; ++r) {
            const LoudnessView lv = model_.loudness(r == 1);
            put(0, r + 1, true, r == 0 ? "A ORIG" : "B REST", r == 0 ? hem::kText : hem::kCyan);
            const auto val = [&](int c, bool ok, const std::string& v) { put(c, r + 1, ok, ok ? v : "--.-"); };
            val(1, lv.valid && lv.lufs > -69.0, fmtv("%.1f", lv.lufs));
            val(2, lv.valid, fmtv("%.1f", lv.lra));
            val(3, lv.valid && lv.truePeakDbtp > -200.0, fmtv("%.1f dBTP", lv.truePeakDbtp));
        }
        dl->AddText(f_.small, line, ImVec2(p.x, p.y + 3 * rowH + 4 * s_), hem::kTextDim, foot);
    }
    ImGui::EndChild();
}

void RestorationView::handleKeys() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    if (!session_.song().loaded) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) { if (engine_.isPlaying()) engine_.pause(); else engine_.play(); }
    if (lab_.running()) return; // during a blind test only the test's own buttons choose what plays
    if (ImGui::IsKeyPressed(ImGuiKey_1, false)) selectSource(Source::Before);
    if (ImGui::IsKeyPressed(ImGuiKey_2, false)) selectSource(Source::Restored);
    if (ImGui::IsKeyPressed(ImGuiKey_3, false)) selectSource(Source::RestoredDifference);
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) engine_.seekSeconds(loopOn_ ? loopA_ : 0.0);
    if (ImGui::IsKeyPressed(ImGuiKey_L, false) && loopB_ > loopA_) setLoop(!loopOn_, loopA_, loopB_);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) engine_.seekSeconds(std::max(0.0, engine_.positionSeconds() - 5.0));
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) engine_.seekSeconds(engine_.positionSeconds() + 5.0);
    if (tab_ == WorkspaceTab::Spectral && drawBoxes_ && !model_.busy() && boxGrab_ == kGrabNone && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) deleteSelectedBox();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false) && model_.canUndo()) act(model_.undo(), "Undone.");
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false) && model_.canRedo()) act(model_.redo(), "Redone.");
}

} // namespace cw::studio
