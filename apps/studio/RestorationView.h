#pragma once
// HEM CounterWave Studio - the main full-song restoration workspace (Phase U), drawn with Dear ImGui.
//
// Layout follows Steven's target mockup (ui_target/steven_target_layout_2026-12-13.jpg):
//   header (HEM crown, COUNTERWAVE / OMEGA CONTINUUM), toolbar (IMPORT, ANALYZE, REVIEW PLAN, RESTORE, COMPARE,
//   EXPORT, UNDO, REDO), the 27-module RESTORATION ENGINE RACK on the left, the centre workspace with tabs
//   (ANALYSIS, SPECTRAL SURGERY, WAVEFORM, STEM VIEW, COMPETITION LAB, LISTENING LAB, REPORTS) and the transport,
//   the HEM CONTINUUM knob, RESTORATION PLAN, DIAGNOSTIC ASSISTANT and MUSICAL DNA PROTECTION on the right, and
//   INPUT / MONITOR / OUTPUT / LOUDNESS along the bottom.
//
// Every control drives RestorationModel / PlaybackEngine state; every number shown is measured. Rack modules
// without an engine say NOT BUILT and cannot be switched on.
#include "apps/studio/BoxEditor.h"
#include "apps/studio/CompetitionLabModel.h"
#include "apps/studio/ListeningLabModel.h"
#include "apps/studio/PlaybackEngine.h"
#include "apps/studio/Platform.h"
#include "apps/studio/RestorationModel.h"
#include "apps/studio/StudioSession.h"

#include "imgui.h"

#include <cstdint>
#include <functional>
#include <string>

namespace cw::studio {

struct ViewFonts {
    ImFont* body = nullptr;
    ImFont* small = nullptr;
    ImFont* title = nullptr;
    ImFont* big = nullptr;
};

struct ViewActions {
    std::function<void()> importSong;    // native open dialog
    std::function<void()> importStems;   // native folder dialog
    std::function<void()> quickClean;    // switch to the Gentle / Deep + stems screen
    std::function<void()> simpleScreen;  // back to the simple start screen
    std::function<void(const std::string&, bool)> status; // status bar message (text, isError)
};

enum class WorkspaceTab : int { Analysis = 0, Spectral, Waveform, StemView, Competition, Listening, Reports };
inline constexpr int kWorkspaceTabs = 7;

class RestorationView {
public:
    RestorationView(StudioSession& session, PlaybackEngine& engine, RestorationModel& model, ListeningLabModel& listening,
                    CompetitionLabModel& competition);
    ~RestorationView();
    RestorationView(const RestorationView&) = delete;
    RestorationView& operator=(const RestorationView&) = delete;

    void draw(const ViewFonts& fonts, float scale, const ViewActions& actions, const std::string& statusMsg, bool statusError,
              const std::string& audioInfo);
    void handleKeys();
    void onSongOpened(); // whole-song view, loop off
    void applyLoop();    // re-send this screen's loop to the engine (after switching screens)

    void setTab(WorkspaceTab t) { tab_ = t; tabRequest_ = true; }
    WorkspaceTab tab() const noexcept { return tab_; }
    void setSpectrumKind(SpectrumKind k) { specKind_ = k; }
    void setView(double start, double len) { viewStart_ = start; viewLen_ = len; }
    void setLoop(bool on, double a, double b);
    void setReport(int i) { reportTab_ = i; } // REPORTS: 0 plan, 1 result, 2 validation, 3 assistant, 4 versions
    void setListeningKind(int k) { labKind_ = k; }
    void selectBox(int i) { boxSel_ = i; drawBoxes_ = i >= 0; }
    void autoSeen() { // AUTO RESTORE ended while another screen showed: what it made is not announced again here
        lastAuto_ = model_.autoStep();
        if (lastAuto_ == AutoStep::Done) { setTab(WorkspaceTab::Reports); reportTab_ = 1; }
    }
    // The layout test only: show these instead of the model's own, so every length of text gets checked. Null = off.
    void setLayoutSample(const Summary* s, const Progress* p) { sampleSummary_ = s; sampleProgress_ = p; }
    bool wantsFrames() const; // something is moving (job, playback, spectrogram on its way)

private:
    // layout pieces
    void drawHeader(float W, float h);
    void drawToolbar(float w, float h);
    void drawRack(float w, float h);
    void drawCentre(float w, float h);
    void drawRight(float w, float h);
    void drawBottom(float w, float h);
    void drawStatusBar(float W, float H, float h, const std::string& statusMsg, bool statusError);
    // centre tabs
    void tabAnalysis(float w, float h);
    void tabSpectral(float w, float h);
    void tabWaveform(float w, float h);
    void tabStemView(float w, float h);
    void tabCompetition(float w, float h);
    void tabListening(float w, float h);
    void tabReports(float w, float h);
    void drawTransport(float w, float h);
    void drawWarning(float w, float& bodyH);
    Summary shownSummary() const { return sampleSummary_ ? *sampleSummary_ : model_.summary(); }
    Progress shownProgress() const { return sampleProgress_ ? *sampleProgress_ : model_.progress(); }
    // drawing helpers
    void lane(ImDrawList* dl, ImVec2 a, ImVec2 b, const char* tag, const char* title, const char* sub, int which, bool hot);
    void ruler(ImDrawList* dl, ImVec2 a, ImVec2 b);
    void spectrogram(ImDrawList* dl, ImVec2 a, ImVec2 b, SpectrumKind k, bool scales);
    void maps(ImDrawList* dl, ImVec2 a, ImVec2 b);
    void playhead(ImDrawList* dl, float top, float bottom, float x0, float w);
    void timeInteraction(const char* id, ImVec2 a, ImVec2 b);
    void wheelZoom(float x0, float w); // the mouse wheel over a time axis
    // SPECTRAL SURGERY: the boxes on the picture, and drawing / moving / resizing them
    BoxCanvas boxCanvas(ImVec2 a, ImVec2 b) const;
    void drawBoxes(ImDrawList* dl, ImVec2 a, ImVec2 b);
    void boxInteraction(const char* id, ImVec2 a, ImVec2 b);
    void deleteSelectedBox();
    void meterBar(ImDrawList* dl, ImVec2 a, ImVec2 b, const MeterSnapshot& m, float* peakDisp, float* holdDisp, float* holdAge);
    bool knob(const char* id, float* value, float vmin, float vmax, float radius, const char* fmt, ImU32 accent, bool enabled = true);
    bool button(const char* label, ImVec2 size, bool active, bool enabled = true, ImU32 accent = 0);
    // A button as wide as its own words, on the same row as the last one when it fits (gap in pixels), else on a new row. gap < 0: starts a row.
    bool rowButton(const char* label, float gap, bool active, bool enabled = true, ImU32 accent = 0, float height = 24.0f);
    bool switchToggle(const char* id, bool on, bool enabled = true);
    void title(const char* t, ImU32 col = 0);
    void act(std::expected<void, std::string> r, const std::string& okMsg);
    void selectSource(Source s);
    void nextDefect(int dir);
    unsigned textureFor(SpectrumKind k);
    static void upload(unsigned& tex, const SpectrumImage& img);
    double timeToX(double t, float x0, float w) const;
    double xToTime(float x, float x0, float w) const;
    std::string modeText() const;

    StudioSession& session_;
    PlaybackEngine& engine_;
    RestorationModel& model_;
    ListeningLabModel& lab_;
    CompetitionLabModel& compete_;
    ViewFonts f_;
    float s_ = 1.0f;
    ViewActions actions_;

    WorkspaceTab tab_ = WorkspaceTab::Analysis;
    bool tabRequest_ = true;
    SpectrumKind specKind_ = SpectrumKind::Original;
    double viewStart_ = 0.0, viewLen_ = 0.0;
    bool loopOn_ = false, follow_ = true;
    double loopA_ = 0.0, loopB_ = 0.0, dragAnchor_ = 0.0;
    bool dragging_ = false;
    int reportTab_ = 0;
    char describe_[512] = {0};
    std::string presetPick_;

    // gains shown on the knobs (dB), mirrored from the model each frame
    float inGain_ = 0.0f, outGain_ = 0.0f, master_ = 0.0f;

    // meters
    float inPeak_[2] = {0, 0}, inHold_[2] = {0, 0}, inAge_[2] = {0, 0};
    float outPeak_[2] = {0, 0}, outHold_[2] = {0, 0}, outAge_[2] = {0, 0};

    // spectrogram textures (OpenGL names), rebuilt when the model's spectrum serial changes
    unsigned tex_[3] = {0, 0, 0};
    std::uint64_t texSerial_[3] = {~0ull, ~0ull, ~0ull};
    unsigned detailTex_ = 0; // the finer picture of a zoomed-in view
    std::uint64_t detailTexSerial_ = ~0ull;

    // SPECTRAL SURGERY
    bool drawBoxes_ = false;                           // DRAW BOXES is on: the mouse draws instead of seeking
    surgeon::Tool boxTool_ = surgeon::Tool::TurnDown;  // for the next box, and shown for the selected one
    int boxSel_ = -1;
    unsigned boxGrab_ = kGrabNone;                     // a drag is under way
    float boxPx_ = 0.0f, boxPy_ = 0.0f;                // where it started
    surgeon::Box boxFrom_, boxDraft_;                  // the box at its start / as it is now

    // listening lab setup / answers
    int labKind_ = 0;                // 0 ABX, 1 preference, 2 MUSHRA
    bool labUse_[5] = {true, true, false, false, false}; // original, restored, gentle, deep, anchor
    bool labLoop_ = false;
    int labRepeats_ = 4;
    char labListener_[64] = "listener";
    char labNote_[256] = {0};
    std::vector<float> labScores_;
    int labScoresTrial_ = -1;

    AutoStep lastAuto_ = AutoStep::Off;
    const Summary* sampleSummary_ = nullptr;
    const Progress* sampleProgress_ = nullptr;

    platform::ResourceSampler sampler_;
    platform::ResourceUsage usage_;
    double usageAt_ = -10.0;
};

} // namespace cw::studio
