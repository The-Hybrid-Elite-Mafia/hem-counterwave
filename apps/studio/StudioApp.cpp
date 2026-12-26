// HEM CounterWave Studio - the studio window (Phase U).
//
// Three screens:
//   * START SCREEN (default, SimpleView): OPEN SONG, FIX MY SONG (= AUTO RESTORE), BEFORE / AFTER, OPEN FOLDER.
//     ADVANCED opens the workspace; SIMPLE SCREEN there comes back.
//   * RESTORATION WORKSPACE (RestorationView): Steven's target layout. Import, ANALYZE the whole song, review
//     the plan, switch modules on in the 27-module rack, RESTORE, compare A ORIGINAL / B RESTORED / DIFFERENCE, EXPORT.
//   * QUICK CLEAN: the one-click Gentle / Deep Clean screen and stem folders. You switch instantly between
//     BEFORE / GENTLE / DEEP / WHAT EACH ONE REMOVED while the song keeps playing; SAVE FILES writes the same files as
//     the GENTLE_CLEAN.bat / DEEP_CLEAN.bat tools, next to the song.
// Importing never processes anything (spec Section 30): renders start only when you press RENDER / RESTORE.
//
// Everything runs locally. Optional automation flags (used by the build checks, harmless for users):
//   --open <song or stem folder>  --stem <n> (stem mode: listen to stem n alone)  --select <1-5>  --seek <seconds>  --zoom <start> <end>  --loop <start> <end>
//   --boost <dB>  --wait-renders (quick clean: render Gentle + Deep and wait)  --null-audio  --screenshot <file.ppm>  --frames <n>  --size <w> <h>  --play
//   --ai-rebuild (stem mode: turn the AI Rebuild on when the folder opens)  --ai-pack <folder>
//   --ui-zoom <percent> (draw as if Windows zoom were this)  --check-layout <folder> (test: no text cut off or overlapping on any screen; pictures go to the folder)
//   --workspace simple|restore|quick  --analyze  --preset <rack preset>  --restore  --diagnose "<text>"  --tab <1-7>  --box <3.10-3.42,2300-3700,down|rebuild>  --source <a|b|c>  --spectrum <a|b|c>  --listen <abx|preference|mushra>  --auto
#include "apps/studio/CompetitionLabModel.h"
#include "apps/studio/Fit.h"
#include "apps/studio/HemTheme.h"
#include "apps/studio/LayoutCheck.h"
#include "apps/studio/LayoutPages.h"
#include "apps/studio/Media.h"
#include "apps/studio/PlaybackEngine.h"
#include "apps/studio/Platform.h"
#include "apps/studio/RestorationModel.h"
#include "apps/studio/RestorationView.h"
#include "apps/studio/SimpleView.h"
#include "apps/studio/SpotLine.h"
#include "apps/studio/StudioSession.h"

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include <GLFW/glfw3.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

extern const unsigned char cw_studio_font[];
extern const std::size_t cw_studio_font_size;

namespace cw::studio {
namespace {

using clean::Preset;

std::string fmtTime(double s) {
    if (!(s >= 0.0)) s = 0.0;
    const int m = static_cast<int>(s / 60.0);
    const double r = s - 60.0 * m;
    char b[32];
    std::snprintf(b, sizeof(b), "%d:%04.1f", m, r);
    return b;
}

std::string fmtDb(double db) {
    char b[32];
    if (db <= -200.0) return "-inf dB";
    std::snprintf(b, sizeof(b), "%.1f dB", db);
    return b;
}

double linToDb(double v) { return v > 0.0 ? 20.0 * std::log10(v) : -400.0; }

struct Options {
    std::string open;
    int select = 0;
    int stem = 0;
    double seek = -1.0;
    double zoomA = -1.0, zoomB = -1.0;
    double loopA = -1.0, loopB = -1.0;
    bool waitRenders = false;
    bool nullAudio = false;
    bool aiRebuild = false;
    std::string aiPack;
    bool play = false;
    double boost = 0.0;
    std::string screenshot;
    int frames = 3;
    int width = 0, height = 0;
    std::string workspace;     // "simple" (default), "restore" or "quick"
    double uiZoom = 0.0;       // percent; 0 = what Windows says
    std::string checkLayout;   // folder for the pictures; empty = no layout test
    bool analyze = false, restore = false, autoRun = false;
    std::string preset, diagnose, source, spectrum;
    int tab = 0;
    std::vector<std::string> boxes; // --box 3.10-3.42,2300-3700,down (repeat for more): boxes for SPECTRAL SURGEON, as if drawn
    std::string listen; // --listen abx|preference|mushra : start a blind test (original vs restored/anchor)
    std::string compete; // --compete quick|full : run the COMPETITION LAB, wait for it, show its tab
    std::string competeOut; // --compete-out folder : where its result files go (default: the current folder)
};

Options parseArgs(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](double& v) { if (i + 1 < argc) v = std::atof(argv[++i]); };
        if (a == "--open" && i + 1 < argc) o.open = argv[++i];
        else if (a == "--select" && i + 1 < argc) o.select = std::atoi(argv[++i]);
        else if (a == "--stem" && i + 1 < argc) o.stem = std::atoi(argv[++i]);
        else if (a == "--seek") next(o.seek);
        else if (a == "--zoom") { next(o.zoomA); next(o.zoomB); }
        else if (a == "--loop") { next(o.loopA); next(o.loopB); }
        else if (a == "--wait-renders") o.waitRenders = true;
        else if (a == "--null-audio") o.nullAudio = true;
        else if (a == "--ai-rebuild") o.aiRebuild = true;
        else if (a == "--ai-pack" && i + 1 < argc) o.aiPack = argv[++i];
        else if (a == "--play") o.play = true;
        else if (a == "--boost") next(o.boost);
        else if (a == "--screenshot" && i + 1 < argc) o.screenshot = argv[++i];
        else if (a == "--frames" && i + 1 < argc) o.frames = std::max(1, std::atoi(argv[++i]));
        else if (a == "--size" && i + 2 < argc) { o.width = std::atoi(argv[++i]); o.height = std::atoi(argv[++i]); }
        else if (a == "--workspace" && i + 1 < argc) o.workspace = argv[++i];
        else if (a == "--ui-zoom") next(o.uiZoom);
        else if (a == "--check-layout" && i + 1 < argc) o.checkLayout = argv[++i];
        else if (a == "--analyze") o.analyze = true;
        else if (a == "--auto") o.autoRun = true; // one-press AUTO RESTORE, waited for (screenshots / smoke tests)
        else if (a == "--restore") o.restore = true;
        else if (a == "--preset" && i + 1 < argc) o.preset = argv[++i];
        else if (a == "--diagnose" && i + 1 < argc) o.diagnose = argv[++i];
        else if (a == "--tab" && i + 1 < argc) o.tab = std::atoi(argv[++i]);
        else if (a == "--box" && i + 1 < argc) o.boxes.emplace_back(argv[++i]);
        else if (a == "--listen" && i + 1 < argc) o.listen = argv[++i];
        else if (a == "--compete" && i + 1 < argc) o.compete = argv[++i];
        else if (a == "--compete-out" && i + 1 < argc) o.competeOut = argv[++i];
        else if (a == "--source" && i + 1 < argc) o.source = argv[++i];
        else if (a == "--spectrum" && i + 1 < argc) o.spectrum = argv[++i];
        else if (a.size() > 0 && a[0] != '-' && o.open.empty()) o.open = a; // "open with" / drag onto the .exe
    }
    return o;
}

bool writePpm(const std::string& path, int w, int h) {
    std::vector<unsigned char> px(static_cast<std::size_t>(w) * h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
    std::ofstream f(pathFromUtf8(path), std::ios::binary);
    if (!f) return false;
    f << "P6\n" << w << " " << h << "\n255\n";
    for (int y = h - 1; y >= 0; --y) f.write(reinterpret_cast<const char*>(px.data()) + static_cast<std::size_t>(y) * w * 3, w * 3);
    return static_cast<bool>(f);
}

enum class Screen { Simple, Workspace, Quick };

// The full screens are laid out for this many pixels at 100% zoom; the start screen for kSimpleLayoutW x kSimpleLayoutH.
constexpr float kFullLayoutW = 1600.0f, kFullLayoutH = 940.0f;
constexpr int kSmallestWindowW = 1120, kSmallestWindowH = 660; // the window cannot be dragged smaller than this

class StudioApp {
public:
    StudioApp(GLFWwindow* w, Options opt) : win_(w), opt_(std::move(opt)) {
        if (!opt_.aiPack.empty()) session_.setAiPackDir(opt_.aiPack);
        const bool drives = opt_.analyze || opt_.restore || opt_.autoRun || opt_.tab > 0 || !opt_.preset.empty() || !opt_.diagnose.empty() || !opt_.boxes.empty() ||
                            !opt_.listen.empty() || !opt_.compete.empty() || !opt_.source.empty() || !opt_.spectrum.empty(); // flags that drive the workspace show it
        if (opt_.workspace == "quick" || (opt_.workspace.empty() && opt_.waitRenders)) screen_ = Screen::Quick;
        else if (opt_.workspace == "restore" || (opt_.workspace.empty() && drives)) screen_ = Screen::Workspace;
        model_.setMatchedListening(screen_ == Screen::Simple);
    }

    // Before every frame: how big everything is drawn follows from the Windows zoom and from what fits in the window, for the screen that shows.
    void fitTo(float w, float h) {
        float zoom = 1.0f;
        if (forcedZoom_ > 0.0f) zoom = forcedZoom_;
        else if (opt_.uiZoom > 0.0) zoom = static_cast<float>(opt_.uiZoom / 100.0);
        else {
            float sx = 1.0f, sy = 1.0f;
            glfwGetWindowContentScale(win_, &sx, &sy);
            zoom = std::max(sx, sy);
        }
        const bool simple = screen_ == Screen::Simple;
        const float want = fit::scaleFor(zoom, w, h, simple ? kSimpleLayoutW : kFullLayoutW, simple ? kSimpleLayoutH : kFullLayoutH);
        if (body_ && want == s_) return;
        s_ = want;
        ImGui::GetIO().Fonts->Clear();
        loadFonts();
        ImGui_ImplOpenGL3_DestroyFontsTexture();
        ImGui_ImplOpenGL3_CreateFontsTexture();
        hem::applyTheme(s_);
    }

    void loadFonts() {
        ImGuiIO& io = ImGui::GetIO();
        ImFontGlyphRangesBuilder rb;
        rb.AddRanges(io.Fonts->GetGlyphRangesDefault());
        // besides our own signs: every letter the font has, so song names in most languages show as they are
        static const ImWchar extra[] = {0x0100, 0x024F, 0x0370, 0x03FF, 0x0400, 0x04FF, 0x2010, 0x2027, 0x2190, 0x2193, 0x25B6, 0x25B6, 0x25A0, 0x25A0, 0};
        rb.AddRanges(extra);
        ranges_.clear();
        rb.BuildRanges(&ranges_);
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        cfg.OversampleH = 2;
        void* data = const_cast<unsigned char*>(cw_studio_font);
        const int size = static_cast<int>(cw_studio_font_size);
        body_ = io.Fonts->AddFontFromMemoryTTF(data, size, 16.0f * s_, &cfg, ranges_.Data);
        small_ = io.Fonts->AddFontFromMemoryTTF(data, size, 13.0f * s_, &cfg, ranges_.Data);
        title_ = io.Fonts->AddFontFromMemoryTTF(data, size, 26.0f * s_, &cfg, ranges_.Data);
        big_ = io.Fonts->AddFontFromMemoryTTF(data, size, 20.0f * s_, &cfg, ranges_.Data);
        static const ImWchar capitals[] = {0x0020, 0x005A, 0};
        huge_ = io.Fonts->AddFontFromMemoryTTF(data, size, 42.0f * s_, &cfg, capitals); // FIX MY SONG
        io.FontDefault = body_;
    }

    void onDrop(const char* path) { pendingOpen_ = path; }

    // One automation step per frame; returns true when the app should quit (screenshot taken).
    bool automation(int frameNo, int w, int h) {
        if (frameNo == 0 && !opt_.open.empty()) pendingOpen_ = opt_.open;
        if (autoFrame_ < 0) {
            const bool ready = opt_.open.empty() || session_.song().loaded || (!status_.empty() && statusError_);
            if (!ready) return false;
            if (session_.song().loaded) {
                if (opt_.waitRenders) {
                    session_.startRender(Preset::GentleClean);
                    session_.startRender(Preset::DeepClean);
                    session_.waitForRenders(1800.0);
                }
                automateRestoration();
                applyAutomationView();
            }
            automateCompetition();
            autoFrame_ = frameNo;
        }
        if (!opt_.screenshot.empty() && frameNo >= autoFrame_ + opt_.frames) {
            const bool ok = writePpm(opt_.screenshot, w, h);
            std::fprintf(stderr, "screenshot %s: %s (%dx%d)\n", opt_.screenshot.c_str(), ok ? "written" : "FAILED", w, h);
            return true;
        }
        return false;
    }

    // --analyze / --preset / --restore / --diagnose: drive the restoration workspace like a user would, waiting for each job.
    void automateRestoration() {
        model_.update();
        auto report = [](const char* what, const std::expected<void, std::string>& r) {
            if (!r) std::fprintf(stderr, "%s: %s\n", what, r.error().c_str());
        };
        if (opt_.autoRun) {
            report("auto restore", model_.startAuto());
            model_.waitIdle(7200.0);
            std::fprintf(stderr, "auto: %s\n", model_.autoText().c_str());
        }
        if (opt_.analyze || opt_.restore || !opt_.diagnose.empty()) {
            report("analyze", model_.startAnalyze());
            model_.waitIdle(3600.0);
            std::fprintf(stderr, "analyze: %s (%.1f s)\n", model_.plan() ? "plan ready" : model_.error().c_str(), model_.jobSeconds());
        }
        if (!opt_.diagnose.empty()) {
            report("diagnose", model_.diagnose(opt_.diagnose));
            if (opt_.preset.empty() && opt_.restore) report("apply diagnosis", model_.applyDiagnosis());
        }
        if (!opt_.preset.empty()) report("preset", model_.applyPreset(opt_.preset));
        for (const auto& t : opt_.boxes) {
            const auto b = surgeon::parseBox(t);
            const auto r = b ? model_.addBox(*b) : std::expected<int, std::string>(std::unexpected(b.error()));
            if (!r) std::fprintf(stderr, "box: %s\n", r.error().c_str());
        }
        if (opt_.restore) {
            report("restore", model_.startRestore());
            model_.waitIdle(3600.0);
            std::fprintf(stderr, "restore: %s (%.1f s)\n", model_.result() ? "done" : model_.error().c_str(), model_.jobSeconds());
        }
        const auto t0 = std::chrono::steady_clock::now();
        while (model_.spectrumPending() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(600)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            model_.update();
        }
        if (opt_.tab >= 1 && opt_.tab <= kWorkspaceTabs) view_.setTab(static_cast<WorkspaceTab>(opt_.tab - 1));
        if (!opt_.listen.empty()) {
            ListeningSetup st;
            st.kind = opt_.listen == "mushra" ? listening::Kind::Mushra : opt_.listen == "preference" ? listening::Kind::Preference : listening::Kind::Abx;
            st.stimuli = {"original", model_.result() ? "restored" : "anchor_3k5"};
            st.seed = 1;
            report("listening test", listen_.start(st));
            if (listen_.session()) {
                report("listening play", listen_.play(st.kind == listening::Kind::Abx ? "X" : st.kind == listening::Kind::Preference ? "1" : "REF"));
                view_.setTab(WorkspaceTab::Listening);
            }
        }
        auto kindOf = [](const std::string& k) { return k == "b" ? SpectrumKind::Restored : k == "c" ? SpectrumKind::Difference : SpectrumKind::Original; };
        if (!opt_.spectrum.empty()) view_.setSpectrumKind(kindOf(opt_.spectrum));
        if (!opt_.source.empty()) {
            const Source s = opt_.source == "b" ? Source::Restored : opt_.source == "c" ? Source::RestoredDifference : Source::Before;
            if (engine_.sourceAvailable(s)) engine_.selectSource(s);
        }
    }

    // --compete quick|full: the COMPETITION LAB tab's RUN button, waiting for the result.
    void automateCompetition() {
        if (opt_.compete.empty()) return;
        std::error_code ec;
        const std::string out = opt_.competeOut.empty() ? pathToUtf8(std::filesystem::current_path(ec)) : opt_.competeOut;
        if (auto r = compete_.start(opt_.compete != "full", out); !r) {
            std::fprintf(stderr, "compete: %s\n", r.error().c_str());
            return;
        }
        compete_.waitIdle(7200.0);
        std::fprintf(stderr, "compete: %s\n", compete_.progressText().c_str());
        if (const auto* r = compete_.result()) {
            std::fprintf(stderr, "compete gap repair: %s\ncompete click detection: %s\n", r->gap.verdict.text.c_str(), r->detect.verdict.text.c_str());
            if (!r->folder.empty()) std::fprintf(stderr, "compete results: %s\n", r->folder.c_str());
            if (!r->writeError.empty()) std::fprintf(stderr, "compete results not written: %s\n", r->writeError.c_str());
        }
        if (screen_ != Screen::Quick) view_.setTab(WorkspaceTab::Competition);
    }

    void applyAutomationView() {
        if (opt_.stem >= 1 && session_.stemMode()) focusStem(opt_.stem - 1);
        if (opt_.select >= 1 && opt_.select <= 5) engine_.selectSource(static_cast<Source>(opt_.select - 1));
        if (opt_.zoomA >= 0.0 && opt_.zoomB > opt_.zoomA) {
            viewStart_ = opt_.zoomA;
            viewLen_ = opt_.zoomB - opt_.zoomA;
            view_.setView(viewStart_, viewLen_);
        }
        if (opt_.loopA >= 0.0 && opt_.loopB > opt_.loopA) {
            if (screen_ == Screen::Quick) setLoop(true, opt_.loopA, opt_.loopB);
            else view_.setLoop(true, opt_.loopA, opt_.loopB);
        }
        if (opt_.seek >= 0.0) engine_.seekSeconds(opt_.seek);
        if (opt_.boost > 0.0) { boostDb_ = static_cast<float>(opt_.boost); engine_.setRemovedBoostDb(opt_.boost); }
        if (opt_.play) engine_.play();
        // let the engine take the requests even on a silent machine, so the screenshot shows them
        if (!output_.isOpen()) { std::vector<float> b(256 * 2); for (int k = 0; k < 8; ++k) engine_.render(b.data(), 256, 2); }
    }

    bool busy() const {
        auto rendering = [&](Preset p) { const auto st = session_.render(p).state; return st == RenderState::Running || st == RenderState::Queued; };
        return engine_.isPlaying() || rendering(Preset::GentleClean) || rendering(Preset::DeepClean) || !pendingOpen_.empty() || openingFrames_ > 0 ||
               view_.wantsFrames();
    }

    void frame() {
        handlePendingOpen();
        if (pendingFocus_ != kNoFocus) { const int f = pendingFocus_; pendingFocus_ = kNoFocus; focusStem(f); }
        if (pendingAi_ >= 0) { const bool on = pendingAi_ == 1; pendingAi_ = -1; switchAiRebuild(on); }
        session_.poll();
        model_.update();
        listen_.update();
        if (compete_.update()) status("COMPETITION LAB: " + compete_.progressText(), compete_.state() == CompetitionState::Failed);
        announceRenders();
        followJobs();
        if (screen_ == Screen::Quick) handleKeys();
        else if (screen_ == Screen::Workspace) view_.handleKeys();
        else handleSimpleKeys();

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->Pos);
        ImGui::SetNextWindowSize(vp->Size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::Begin("##studio", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();

        if (screen_ == Screen::Simple) {
            drawStart(vp->Size.x, vp->Size.y);
            ImGui::End();
            return;
        }
        if (screen_ == Screen::Workspace) {
            ViewFonts vf{body_, small_, title_, big_};
            ViewActions va;
            va.importSong = [this] { openDialog(); };
            va.importStems = [this] { openFolderDialog(); };
            va.quickClean = [this] { switchScreen(Screen::Quick); };
            va.simpleScreen = [this] { switchScreen(Screen::Simple); };
            va.status = [this](const std::string& m, bool e) { status(m, e); };
            view_.draw(vf, s_, va, status_, statusError_, audioInfo_);
            ImGui::End();
            return;
        }

        const float W = vp->Size.x, H = vp->Size.y;
        const float pad = 12.0f * s_;
        const float headerH = 64.0f * s_, songH = 54.0f * s_, statusH = 28.0f * s_, reportH = 184.0f * s_, transportH = 126.0f * s_;
        drawHeader(W, headerH);

        ImGui::SetCursorPos(ImVec2(pad, headerH + pad * 0.5f));
        drawSongBar(W - 2 * pad, songH);

        const float mainTop = headerH + songH + pad;
        const float mainH = std::max(200.0f * s_, H - mainTop - reportH - statusH - 2 * pad);
        const float leftW = 330.0f * s_, meterW = 132.0f * s_;
        const float centerW = W - leftW - meterW - 4 * pad;

        ImGui::SetCursorPos(ImVec2(pad, mainTop));
        drawCleanPanel(leftW, mainH);

        ImGui::SetCursorPos(ImVec2(pad * 2 + leftW, mainTop));
        drawWaveformPanel(centerW, mainH - transportH - pad);
        ImGui::SetCursorPos(ImVec2(pad * 2 + leftW, mainTop + mainH - transportH));
        drawTransport(centerW, transportH);

        ImGui::SetCursorPos(ImVec2(pad * 3 + leftW + centerW, mainTop));
        drawMeters(meterW, mainH);

        ImGui::SetCursorPos(ImVec2(pad, mainTop + mainH + pad));
        drawReport(W - 2 * pad, reportH);

        drawStatusBar(W, H, statusH);
        ImGui::End();
    }

    void switchScreen(Screen to) {
        if (to == screen_) return;
        if (model_.busy() && to == Screen::Quick) { status("Wait for the current analysis / restore to finish first.", true); return; }
        if (listen_.running()) { status("Finish the blind test first, or press ABORT TEST.", true); return; }
        screen_ = to;
        if (!statusError_ || to != Screen::Simple) status_.clear();
        statusError_ = statusError_ && !status_.empty();
        const Source now = engine_.requestedSource();
        // every screen plays only what it has a button for, with its own loop; the place in the song stays
        const bool keep = now == Source::Before || (now == Source::Restored && to != Screen::Quick);
        if (!keep) engine_.selectSource(Source::Before);
        if (to == Screen::Quick) engine_.setLoop(loopOn_, loopA_, loopB_);
        else if (to == Screen::Workspace) view_.applyLoop();
        else engine_.setLoop(false, 0.0, 0.0);
        model_.setMatchedListening(to == Screen::Simple); // BEFORE and AFTER at the same loudness; the workspace has its own two gains
    }

    void shutdown() {
        engine_.pause();
        output_.close();
        session_.closeSong();
    }

    // --check-layout: every screen and tab, in every state, at every Windows zoom, on both monitor sizes. Returns how many faults it found.
    int checkLayout();

private:
    // ------------------------------------------------------------ jobs
    // When a job ends, the status line must not go on saying that it is running; and FIX MY SONG lets you hear what it made.
    void followJobs() {
        const bool busy = model_.busy();
        if (wasBusy_ && !busy && !model_.autoRunning()) {
            if (model_.autoStep() == autoSeen_) status(model_.statusText(), !model_.error().empty()); // a job of its own: scan, restore or check
            if (screen_ == Screen::Simple && model_.autoStep() != autoSeen_) {
                view_.autoSeen();
                statusError_ = false;
                status_.clear();
                if (model_.autoStep() == AutoStep::Done && !model_.summary().nothingToHear && engine_.sourceAvailable(Source::Restored)) engine_.selectSource(Source::Restored);
            }
        }
        autoSeen_ = model_.autoStep();
        wasBusy_ = busy;
    }

    // ------------------------------------------------------------ the start screen
    SimpleState simpleState() {
        SimpleState st;
        const SongView& sv = session_.song();
        const bool stems = session_.stemMode();
        st.version = CW_VERSION;
        st.loaded = sv.loaded;
        st.song = sv.name;
        if (sv.loaded) {
            char b[160];
            std::snprintf(b, sizeof b, "%s   \xC2\xB7   %s, %.4g kHz, %s", validation::clockText(sv.durationSeconds).c_str(), sv.formatLabel.c_str(), sv.sampleRate / 1000.0,
                          sv.channels == 1 ? "mono" : sv.channels == 2 ? "stereo" : "multichannel");
            st.info = stems ? std::to_string(session_.stems().size()) + " stems" : std::string(b) + (sv.lossless ? "" : "   \xC2\xB7   the WAV download gives a better result");
            st.peaks = startPeaks();
        }
        st.seconds = sv.durationSeconds;
        st.position = engine_.positionSeconds();
        st.playing = engine_.isPlaying();
        st.fixing = model_.busy() || model_.autoRunning();
        st.canFix = sv.loaded && !st.fixing && !stems;
        const auto p = model_.progress();
        st.progress = p.share;
        st.timeLeft = timeLeftText(p.secondsLeft);
        st.stopping = model_.autoStopping() || !model_.autoRunning();
        const AutoStep step = model_.autoStep();
        st.step = step == AutoStep::Analyzing  ? "Step 1 of 4: finding the problems"
                : step == AutoStep::Restoring  ? "Step 2 of 4: fixing"
                : step == AutoStep::Validating ? "Step 3 of 4: checking the new song"
                                               : "Working on what you started on the ADVANCED screen";
        if (st.stopping && model_.autoRunning()) st.step = "Stopping after this step";

        const Summary sum = model_.summary();
        const bool made = engine_.sourceAvailable(Source::Restored);
        st.canAfter = made;
        st.hearingAfter = engine_.requestedSource() == Source::Restored;
        if (!st.fixing && sum.ready && !sum.headline.empty()) {
            st.done = true;
            st.headline = sum.headline;
            st.detail = sum.detail;
            st.file = sum.file;
            st.reason = sum.reason;
            st.spots = sum.spots;
            st.nothingToHear = sum.nothingToHear;
        }
        if (!st.fixing && sv.loaded && step == AutoStep::Stopped) {
            st.done = true;
            st.headline = "Stopped. No new file was saved.";
            st.detail = made ? "AFTER plays what is done so far. Press FIX MY SONG to do it again." : "Press FIX MY SONG to start again.";
            st.file = "Your song is as it was.";
            st.reason.clear();
            st.spots.clear();
        } else if (!st.fixing && sv.loaded && step == AutoStep::Failed) {
            st.done = true;
            st.headline = "That did not work. No new file was saved.";
            st.detail = model_.autoText();
            st.file = "Your song is as it was.";
            st.reason.clear();
            st.spots.clear();
            st.trouble = true;
        }
        st.canFolder = st.done;

        // the bottom line: what to press next
        if (statusError_ && !status_.empty()) { st.bottom = status_; st.trouble = true; }
        else if (openingFrames_ > 0) st.bottom = "Opening your song...";
        else if (!sv.loaded) st.bottom = "Press OPEN SONG to start.";
        else if (stems) st.bottom = "These are stems. Press ADVANCED, then QUICK CLEAN: stems are cleaned there.";
        else if (st.fixing) st.bottom = "Working on your song. Nothing to press.";
        else if (!st.done) st.bottom = "Press FIX MY SONG.";
        else if (st.trouble || step == AutoStep::Stopped) st.bottom = "Press FIX MY SONG to try again.";
        else if (!st.reason.empty()) st.bottom = st.spots.empty() ? "The app's own check found something. Listen before you use this file."
                                                                  : "The app's own check found something. Click a time or an orange mark and listen before you use this file.";
        else if (st.nothingToHear) st.bottom = sum.saved ? "All done. You can keep using your own file, or the new one." : "All done. You can keep using your own file.";
        else st.bottom = "All done. Press BEFORE and AFTER to hear the difference.";
        return st;
    }

    std::vector<float> startPeaks() {
        const Overview* ov = session_.overview(Slot::Original);
        const Track* o = session_.track(Slot::Original);
        if (!ov || !o) return {};
        if (ov == peaksOf_ && !peaks_.empty()) return peaks_;
        peaks_.assign(static_cast<std::size_t>(kSimpleColumns), 0.0f);
        for (std::size_t i = 0; i < peaks_.size(); ++i) {
            const std::size_t f0 = o->frames * i / peaks_.size(), f1 = std::max(f0 + 1, o->frames * (i + 1) / peaks_.size());
            const ColumnPeak c = overviewRange(*ov, f0, f1, o, nullptr);
            peaks_[i] = std::max(std::fabs(c.mn), std::fabs(c.mx));
        }
        peaksOf_ = ov;
        return peaks_;
    }

    void drawStart(float W, float H) {
        double to = 0.0;
        const SimpleAction a = drawSimple(sampleStart_ ? *sampleStart_ : simpleState(), SimpleFonts{small_, body_, big_, title_, huge_}, s_, W, H, &to);
        switch (a) {
        case SimpleAction::None: break;
        case SimpleAction::OpenSong: openDialog(); break;
        case SimpleAction::Fix:
            status_.clear();
            statusError_ = false;
            if (auto r = model_.startAuto(); !r) status(r.error(), true);
            break;
        case SimpleAction::Stop: model_.stopAuto(); break;
        case SimpleAction::Before: selectSource(Source::Before); break;
        case SimpleAction::After: selectSource(Source::Restored); break;
        case SimpleAction::PlayPause: togglePlay(); break;
        case SimpleAction::Seek: engine_.seekSeconds(to); break;
        case SimpleAction::Listen: engine_.seekSeconds(to); engine_.play(); break;
        case SimpleAction::OpenFolder: platform::revealInFolder(!model_.autoFiles().empty() ? model_.autoFiles().front() : session_.song().path); break;
        case SimpleAction::Advanced: switchScreen(Screen::Workspace); break;
        }
    }

    void handleSimpleKeys() {
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsKeyPressed(ImGuiKey_O, false) && io.KeyCtrl && !model_.busy()) openDialog();
        if (!session_.song().loaded) return;
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) togglePlay();
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) engine_.seekSeconds(0.0);
        if (ImGui::IsKeyPressed(ImGuiKey_1, false)) selectSource(Source::Before);
        if (ImGui::IsKeyPressed(ImGuiKey_2, false)) selectSource(Source::Restored);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) engine_.seekSeconds(engine_.positionSeconds() - 5.0);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) engine_.seekSeconds(engine_.positionSeconds() + 5.0);
    }

    // ------------------------------------------------------------ actions
    void handlePendingOpen() {
        if (pendingOpen_.empty()) return;
        if (openingFrames_ == 0) { openingFrames_ = 2; status("Opening " + pendingOpen_ + " ...", false); return; }
        if (--openingFrames_ > 0) return;
        const std::string path = std::move(pendingOpen_);
        pendingOpen_.clear();
        openSong(path);
    }

    void openSong(const std::string& path) {
        std::error_code ec;
        if (std::filesystem::is_directory(pathFromUtf8(path), ec)) { openStems(path); return; }
        engine_.pause();
        output_.close(); // the audio callback must be stopped while tracks are swapped
        auto r = session_.openFile(path);
        if (!r) {
            status("Could not open the song: " + r.error(), true);
            if (session_.song().loaded) openOutput();
            return;
        }
        engine_.selectSource(Source::Before);
        engine_.setFadeMilliseconds(10.0);
        engine_.setLoop(false, 0.0, 0.0);
        loopOn_ = false;
        viewStart_ = 0.0;
        viewLen_ = session_.song().durationSeconds;
        openOutput();
        view_.onSongOpened();
        levelCache_.clear();
        peaks_.clear();
        status(screen_ == Screen::Quick ? "Loaded " + session_.song().name + ". Nothing is processed until you ask: press RENDER on Gentle or Deep Clean. SPACE plays the original."
                      : "Loaded " + session_.song().name + ". Zero state: nothing is processed. Press ANALYZE to scan the whole song.",
               false);
    }

    void openStems(const std::string& folder) {
        engine_.pause();
        output_.close(); // the audio callback must be stopped while tracks are swapped
        auto r = session_.openStemFolder(folder);
        if (!r) {
            status("Could not open the stem folder: " + r.error(), true);
            if (session_.song().loaded) openOutput();
            return;
        }
        engine_.selectSource(Source::Before);
        engine_.setFadeMilliseconds(10.0);
        engine_.setLoop(false, 0.0, 0.0);
        loopOn_ = false;
        viewStart_ = 0.0;
        viewLen_ = session_.song().durationSeconds;
        openOutput();
        std::string aiNote;
        if (opt_.aiRebuild && !aiFromArgsDone_) {
            aiFromArgsDone_ = true;
            if (auto a = session_.setAiRebuild(true); !a) aiNote = " AI Rebuild could not start: " + a.error();
        }
        view_.onSongOpened();
        levelCache_.clear();
        peaks_.clear();
        screen_ = Screen::Quick; // stem folders are handled on the quick clean screen
        model_.setMatchedListening(false);
        if (!aiNote.empty()) { status("Loaded " + std::to_string(session_.stems().size()) + " stems." + aiNote, true); return; }
        if (session_.aiRebuild() && !session_.aiRebuildTargets().empty()) {
            status("Loaded " + std::to_string(session_.stems().size()) + " stems. AI REBUILD is ON: press RENDER and the AI re-renders " + std::to_string(session_.aiRebuildTargets().size()) +
                       " stems first (several minutes each), then the rest are cleaned.", false);
            return;
        }
        status("Loaded " + std::to_string(session_.stems().size()) + " stems. Nothing is processed until you ask: press RENDER on Gentle or Deep Clean. SPACE plays the song.", false);
    }

    void focusStem(int index) {
        if (index == session_.focusedStem()) return;
        const bool wasPlaying = engine_.isPlaying();
        const double pos = engine_.positionSeconds();
        const Source src = engine_.requestedSource();
        engine_.pause();
        output_.close(); // tracks are swapped: the audio callback must not run
        auto r = session_.focusStem(index);
        openOutput();
        if (!r) { status("Could not switch stems: " + r.error(), true); return; }
        engine_.selectSource(engine_.sourceAvailable(src) ? src : Source::Before);
        engine_.seekSeconds(pos);
        if (wasPlaying) engine_.play();
        status(index < 0 ? std::string("Listening to the whole song.")
                         : "Listening to the " + session_.stems()[static_cast<std::size_t>(index)].label + " stem only: 1 BEFORE, 2 GENTLE, 3 DEEP, 4/5 what was removed.", false);
    }

    void switchAiRebuild(bool on) {
        const bool wasPlaying = engine_.isPlaying();
        const double pos = engine_.positionSeconds();
        engine_.pause();
        output_.close(); // tracks are swapped: the audio callback must not run
        auto r = session_.setAiRebuild(on);
        openOutput();
        engine_.selectSource(Source::Before);
        engine_.seekSeconds(pos);
        if (wasPlaying) engine_.play();
        if (!r) { status("AI Rebuild: " + r.error(), true); return; }
        session_.startRender(Preset::GentleClean);
        session_.startRender(Preset::DeepClean);
        status(on ? "AI REBUILD ON: the AI re-renders " + std::to_string(session_.aiRebuildTargets().size()) +
                        " stems (several minutes each), then Gentle and Deep clean the rest. Keep listening meanwhile."
                  : std::string("AI Rebuild OFF: re-rendering with the normal cleaning only."),
               false);
    }

    void aiRebuildCard(float w) {
        const bool on = session_.aiRebuild();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, hem::toVec(on ? hem::rgb(0x22, 0x1A, 0x10) : hem::rgb(0x12, 0x15, 0x1A)));
        ImGui::PushStyleColor(ImGuiCol_Border, hem::toVec(on ? hem::kAmber : hem::kTitanium));
        ImGui::BeginChild("##airebuild", ImVec2(w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        ImGui::PushFont(big_);
        ImGui::TextColored(hem::toVec(on ? hem::kAmber : hem::kText), "AI REBUILD");
        ImGui::PopFont();
        ImGui::PushFont(small_);
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(hem::toVec(hem::kTextDim), "%s",
                           "Optional. AI re-renders each stem that has a model: vocals, guitar, bass, keys, synth, strings, drums, percussion. "
                           "Generative: it can change the sound. Slow: minutes per stem.");
        const double now = ImGui::GetTime();
        if (now - aiCheckedAt_ > 2.0) {
            aiProblem_ = session_.aiRebuildProblem();
            aiTargets_ = session_.aiRebuildTargets();
            aiCheckedAt_ = now;
        }
        if (aiProblem_.empty() && !aiTargets_.empty()) {
            std::string t = "Will rebuild: ";
            for (std::size_t i = 0; i < aiTargets_.size(); ++i) t += (i ? ", " : "") + aiTargets_[i];
            ImGui::TextColored(hem::toVec(on ? hem::kAmber : hem::kTextDim), "%s", t.c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::Spacing();
        const bool enabled = (on || aiProblem_.empty()) && !session_.rendering();
        if (hemButton(on ? "AI REBUILD: ON##ai" : "AI REBUILD: OFF##ai", ImVec2(-1, 30 * s_), on, enabled, hem::kAmber)) pendingAi_ = on ? 0 : 1;
        ImGui::PushFont(small_);
        ImGui::PushTextWrapPos(0);
        if (!aiProblem_.empty() && !on) ImGui::TextColored(hem::toVec(hem::kAmber), "%s", aiProblem_.c_str());
        else if (session_.rendering()) ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", "Can be switched when the renders are done.");
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
    }

    void openFolderDialog() {
#ifdef _WIN32
        const std::string p = platform::openFolderDialog(glfwGetWin32Window(win_));
#else
        const std::string p = platform::openFolderDialog(nullptr);
#endif
        if (!p.empty()) pendingOpen_ = p;
        else if (!session_.song().loaded) status("Drag a folder of stems onto this window to open it.", false);
    }

    void openOutput() {
        auto r = output_.open(engine_, session_.song().sampleRate, opt_.nullAudio ? AudioOutput::Backend::Null : AudioOutput::Backend::SystemDefault);
        if (!r) {
            audioInfo_ = "NO AUDIO OUTPUT";
            status("Audio output problem: " + r.error() + ". You can still render and save files.", true);
        } else {
            char b[256];
            std::snprintf(b, sizeof(b), "%s  \xC2\xB7  %s  \xC2\xB7  %.0f Hz", output_.backendName().c_str(), output_.deviceName().c_str(), output_.sampleRate());
            audioInfo_ = b;
        }
    }

    void announceRenders() {
        for (auto p : {Preset::GentleClean, Preset::DeepClean}) {
            const auto v = session_.render(p);
            const int idx = p == Preset::GentleClean ? 0 : 1;
            if (v.state == lastState_[idx]) continue;
            lastState_[idx] = v.state;
            const char* nm = p == Preset::GentleClean ? "GENTLE CLEAN" : "DEEP CLEAN";
            if (v.state == RenderState::Ready)
                status(std::string(nm) + " is ready (" + std::to_string(static_cast<int>(v.elapsedSeconds + 0.5)) + " s). Press " +
                       (idx == 0 ? "2" : "3") + " to hear it, " + (idx == 0 ? "4" : "5") + " to hear what it removed.", false);
            else if (v.state == RenderState::Failed)
                status(std::string(nm) + " failed: " + v.error, true);
        }
    }

    void selectSource(Source s) {
        if (!engine_.sourceAvailable(s)) return;
        engine_.selectSource(s);
    }

    void togglePlay() {
        if (!session_.song().loaded) return;
        if (engine_.isPlaying()) engine_.pause(); else engine_.play();
    }

    void setLoop(bool on, double a, double b) {
        loopOn_ = on;
        loopA_ = std::min(a, b);
        loopB_ = std::max(a, b);
        engine_.setLoop(on, loopA_, loopB_);
    }

    void handleKeys() {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.WantTextInput) return;
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) togglePlay();
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) engine_.seekSeconds(loopOn_ ? loopA_ : 0.0);
        if (ImGui::IsKeyPressed(ImGuiKey_L, false) && loopB_ > loopA_) setLoop(!loopOn_, loopA_, loopB_);
        if (ImGui::IsKeyPressed(ImGuiKey_O, false) && io.KeyCtrl) openDialog();
        const ImGuiKey keys[5] = {ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4, ImGuiKey_5};
        for (int i = 0; i < 5; ++i)
            if (ImGui::IsKeyPressed(keys[i], false)) selectSource(static_cast<Source>(i));
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) engine_.seekSeconds(engine_.positionSeconds() - 5.0);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) engine_.seekSeconds(engine_.positionSeconds() + 5.0);
    }

    void openDialog() {
#ifdef _WIN32
        const std::string p = platform::openSongDialog(glfwGetWin32Window(win_));
#else
        const std::string p = platform::openSongDialog(nullptr);
#endif
        if (!p.empty()) pendingOpen_ = p;
        else if (!session_.song().loaded) status("Drag a WAV, FLAC or MP3 file onto this window to open it.", false);
    }

    void saveFiles(Preset p) {
        auto r = session_.exportResult(p);
        if (!r) { status("Could not save: " + r.error(), true); return; }
        lastSaved_ = r->front();
        status("Saved " + std::to_string(r->size()) + " files next to the song: " + pathToUtf8(pathFromUtf8(r->front()).filename()) +
                   " (+ DIFFERENCE and report).", false);
    }

    void status(const std::string& msg, bool error) { status_ = msg; statusError_ = error; }

    // ------------------------------------------------------------ drawing helpers
    bool hemButton(const char* label, ImVec2 size, bool active, bool enabled = true, ImU32 accent = hem::kCyan) {
        return fit::button(label, size, active, enabled, accent, s_, false);
    }

    void panelTitle(const char* t, ImU32 col = hem::kTextDim) {
        ImGui::PushFont(small_);
        ImGui::PushStyleColor(ImGuiCol_Text, hem::toVec(col));
        ImGui::TextUnformatted(t);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    // ------------------------------------------------------------ header + song bar
    void drawHeader(float W, float h) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 o = ImGui::GetWindowPos();
        dl->AddRectFilledMultiColor(o, ImVec2(o.x + W, o.y + h), hem::rgb(0x1A, 0x1F, 0x26), hem::rgb(0x12, 0x15, 0x1A), hem::rgb(0x0E, 0x10, 0x14), hem::rgb(0x16, 0x1A, 0x20));
        // brushed-metal streaks
        for (int i = 0; i < 6; ++i) {
            const float y = o.y + h * (0.15f + 0.13f * static_cast<float>(i));
            dl->AddLine(ImVec2(o.x, y), ImVec2(o.x + W, y), hem::rgb(255, 255, 255, 5), 1.0f);
        }
        dl->AddLine(ImVec2(o.x, o.y + h - 1), ImVec2(o.x + W, o.y + h - 1), hem::kTitanium, 1.0f);
        dl->AddLine(ImVec2(o.x, o.y + h), ImVec2(o.x + W * 0.42f, o.y + h), hem::kCyanDim, 2.0f * s_);
        dl->AddLine(ImVec2(o.x + W * 0.42f, o.y + h), ImVec2(o.x + W * 0.52f, o.y + h), hem::kAmberDim, 2.0f * s_);

        // emblem: cyan wave crossed by an amber counter-wave
        const float ex = o.x + 18 * s_, ey = o.y + h * 0.5f, ew = 40 * s_, eh = 14 * s_;
        dl->AddRect(ImVec2(ex - 4 * s_, ey - h * 0.36f), ImVec2(ex + ew + 4 * s_, ey + h * 0.36f), hem::kTitanium, 5.0f * s_, 0, 1.5f);
        ImVec2 pts[33], pts2[33];
        for (int i = 0; i <= 32; ++i) {
            const float t = static_cast<float>(i) / 32.0f;
            pts[i] = ImVec2(ex + t * ew, ey - eh * std::sin(t * 6.2831853f * 1.5f) * (1.0f - 0.5f * t));
            pts2[i] = ImVec2(ex + t * ew, ey + eh * std::sin(t * 6.2831853f * 1.5f) * (0.5f * t));
        }
        dl->AddPolyline(pts, 33, hem::kCyan, 0, 2.0f * s_);
        dl->AddPolyline(pts2, 33, hem::kAmber, 0, 2.0f * s_);

        ImGui::PushFont(title_);
        const char* brand = "HYBRID ELITE MAFIA \xE2\x80\x94 COUNTERWAVE STUDIO";
        const float tx = ex + ew + 20 * s_;
        dl->AddText(title_, title_->FontSize, ImVec2(tx + 1, o.y + 9 * s_ + 1), hem::rgb(0, 0, 0, 160), brand);
        dl->AddText(title_, title_->FontSize, ImVec2(tx, o.y + 9 * s_), hem::kText, brand);
        ImGui::PopFont();
        dl->AddText(small_, small_->FontSize, ImVec2(tx, o.y + 40 * s_), hem::kCyan, "OMEGA CONTINUUM RESTORATION");
        const float tw = small_->CalcTextSizeA(small_->FontSize, 1e9f, 0, "OMEGA CONTINUUM RESTORATION  ").x;
        dl->AddText(small_, small_->FontSize, ImVec2(tx + tw, o.y + 40 * s_), hem::kTextDim, "\xC2\xB7  100% OFFLINE  \xC2\xB7  NOTHING LEAVES THIS COMPUTER");

        const std::string out = "OUTPUT  " + (audioInfo_.empty() ? std::string("opens with the first song") : audioInfo_);
        const std::string ver = std::string("v") + CW_VERSION + "  \xC2\xB7  QUICK CLEAN";
        const float free = o.x + W - 18 * s_ - tx - title_->CalcTextSizeA(title_->FontSize, 1e9f, 0, brand).x - 24 * s_; // what the name of the program leaves
        const float ow = std::min(free, small_->CalcTextSizeA(small_->FontSize, 1e9f, 0, out.c_str()).x);
        const float vw = small_->CalcTextSizeA(small_->FontSize, 1e9f, 0, ver.c_str()).x;
        fit::name(dl, small_, small_->FontSize, ImVec2(o.x + W - ow - 18 * s_, o.y + 14 * s_), ow + 0.5f, output_.isOpen() ? hem::kCyan : hem::kAmber, out, "##outputHit");
        dl->AddText(small_, small_->FontSize, ImVec2(o.x + W - vw - 18 * s_, o.y + 36 * s_), hem::kTextDim, ver.c_str());
    }

    void drawSongBar(float w, float h) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0)); // everything in it is placed by hand
        ImGui::BeginChild("##song", ImVec2(w, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar();
        const float bh = 34 * s_, by = (h - bh) * 0.5f, back = 160 * s_;
        ImGui::SetCursorPos(ImVec2(10 * s_, by));
        if (hemButton("OPEN SONG", ImVec2(130 * s_, bh), false)) openDialog();
        ImGui::SameLine(0, 8 * s_);
        if (hemButton("OPEN STEMS", ImVec2(130 * s_, bh), session_.stemMode())) openFolderDialog();
        ImGui::SetCursorPos(ImVec2(w - back - 10 * s_, by));
        if (hemButton("SIMPLE SCREEN", ImVec2(back, bh), false)) switchScreen(Screen::Simple);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the start screen: OPEN SONG, FIX MY SONG, BEFORE / AFTER, OPEN FOLDER.");
        // the song: the facts keep their width, its name gets the rest
        const SongView& sv = session_.song();
        const ImVec2 o = ImGui::GetWindowPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float x0 = o.x + 296 * s_, x1 = o.x + w - back - 30 * s_, big = big_->FontSize, line = small_->FontSize, yb = o.y + (h - big) * 0.5f, ys = o.y + (h - line) * 0.5f;
        if (!sv.loaded) {
            fit::left(dl, big_, big, ImVec2(x0, yb), x1 - x0, hem::kTextDim, openingFrames_ > 0 ? "Opening..." : "Drop a song (WAV, FLAC, MP3) or a folder of stems here");
        } else {
            char b[200];
            std::snprintf(b, sizeof b, "%s  \xC2\xB7  %.1f kHz  \xC2\xB7  %s  \xC2\xB7  %s  \xC2\xB7  peak %s", sv.formatLabel.c_str(), sv.sampleRate / 1000.0,
                          sv.channels == 1 ? "mono" : sv.channels == 2 ? "stereo" : "multichannel", fmtTime(sv.durationSeconds).c_str(), fmtDb(sv.peakDbfs).c_str());
            const std::string facts = b, mp3 = sv.lossless ? "" : "MP3 SOURCE: use the WAV download for best results";
            const float fw = fit::width(small_, line, facts), mw = mp3.empty() ? 0.0f : fit::width(small_, line, mp3) + 16 * s_;
            std::string stem;
            if (session_.stemMode() && session_.focusedStem() >= 0) {
                stem = "\xC2\xB7  " + session_.stems()[static_cast<std::size_t>(session_.focusedStem())].label + " stem only";
                for (char& c : stem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            const float sw = stem.empty() ? 0.0f : fit::width(big_, big, stem) + 12 * s_;
            const float nw = std::min(fit::width(big_, big, sv.name), std::max(40 * s_, x1 - x0 - fw - mw - sw - 20 * s_));
            fit::name(dl, big_, big, ImVec2(x0, yb), nw + 0.5f, hem::kText, sv.name, "##nameHit");
            float x = x0 + nw;
            if (!stem.empty()) dl->AddText(big_, big, ImVec2(x + 12 * s_, yb), hem::kAmber, stem.c_str());
            x += sw + 20 * s_;
            dl->AddText(small_, line, ImVec2(x, ys), hem::kTextDim, facts.c_str());
            if (!mp3.empty()) dl->AddText(small_, line, ImVec2(x + fw + 16 * s_, ys), hem::kAmber, mp3.c_str());
        }
        ImGui::EndChild();
    }

    // ------------------------------------------------------------ left: cleaning presets
    void presetCard(Preset p, float w) {
        const bool gentle = p == Preset::GentleClean;
        const RenderView v = session_.render(p);
        const Source listen = gentle ? Source::Gentle : Source::Deep;
        const Source removed = gentle ? Source::GentleRemoved : Source::DeepRemoved;
        const Source cur = engine_.requestedSource();
        const bool hearing = cur == listen || cur == removed;

        ImGui::PushStyleColor(ImGuiCol_ChildBg, hem::toVec(hearing ? hem::rgb(0x18, 0x1E, 0x26) : hem::rgb(0x12, 0x15, 0x1A)));
        ImGui::PushStyleColor(ImGuiCol_Border, hem::toVec(hearing ? hem::kCyanDim : hem::kTitanium));
        ImGui::BeginChild(gentle ? "##gentle" : "##deep", ImVec2(w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        ImGui::PushFont(big_);
        ImGui::TextColored(hem::toVec(hearing ? hem::kCyan : hem::kText), "%s", gentle ? "GENTLE CLEAN" : "DEEP CLEAN");
        ImGui::PopFont();
        ImGui::PushFont(small_);
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", gentle ? "Light touch: shimmer, haze, harsh S, ringing, clicks."
                                                                   : "Stronger pass. Same safety checks protect vocals and drums.");
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::Spacing();
        switch (v.state) {
        case RenderState::NotStarted:
            ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", session_.song().loaded ? "Not rendered." : "Waiting for a song.");
            if (session_.song().loaded && hemButton(gentle ? "RENDER##g" : "RENDER##d", ImVec2(-1, 30 * s_), false)) session_.startRender(p);
            break;
        case RenderState::Running: {
            if (session_.stemMode())
                ImGui::TextColored(hem::toVec(hem::kCyan), "Cleaning stems: %d of %zu done  %s", session_.stemsDone(p), session_.stems().size(),
                                   fmtTime(v.elapsedSeconds).c_str());
            else
                ImGui::TextColored(hem::toVec(hem::kCyan), "Rendering...  %s", fmtTime(v.elapsedSeconds).c_str());
            if (!v.progressText.empty()) {
                ImGui::PushFont(small_);
                ImGui::PushTextWrapPos(0);
                ImGui::TextColored(hem::toVec(hem::kAmber), "%s", v.progressText.c_str());
                ImGui::PopTextWrapPos();
                ImGui::PopFont();
            }
            // indeterminate sweep
            const ImVec2 a = ImGui::GetCursorScreenPos();
            const float bw = ImGui::GetContentRegionAvail().x, bh = 6 * s_;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(a, ImVec2(a.x + bw, a.y + bh), hem::rgb(0x0B, 0x0D, 0x10), 3.0f);
            const float t = static_cast<float>(std::fmod(ImGui::GetTime() * 0.6, 1.0));
            const float x0 = a.x + (bw * 1.3f) * t - bw * 0.3f;
            dl->AddRectFilled(ImVec2(std::max(a.x, x0), a.y), ImVec2(std::min(a.x + bw, x0 + bw * 0.3f), a.y + bh), hem::kCyan, 3.0f);
            ImGui::Dummy(ImVec2(bw, bh));
            ImGui::PushFont(small_);
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", session_.stemMode() ? "About a minute per stem, several at once on a big machine. Keep listening meanwhile."
                                                                                  : "About a minute for a 4-minute song. Keep listening meanwhile.");
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
            break;
        }
        case RenderState::Queued:
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(hem::toVec(hem::kTextDim), "Queued: starts when Gentle Clean is done.");
            ImGui::PopTextWrapPos();
            break;
        case RenderState::Failed:
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(hem::toVec(hem::kAmber), "Failed: %s", v.error.c_str());
            ImGui::PopTextWrapPos();
            break;
        case RenderState::Ready: {
            ImGui::PushFont(small_);
            ImGui::TextColored(hem::toVec(hem::kTextDim), "Ready  \xC2\xB7  rendered in %d s", static_cast<int>(v.elapsedSeconds + 0.5));
            if (v.removedRmsDb <= -200.0) ImGui::TextUnformatted("Removed: nothing (song left untouched)");
            else ImGui::Text("Removed: %s below the song", fmtDb(v.removedRmsDb).c_str());
            ImGui::Text("Output peak: %s", fmtDb(v.outputPeakDbfs).c_str());
            ImGui::TextColored(hem::toVec(v.differencePass ? hem::kCyan : hem::kAmber), "Safety check: %s%s", v.differencePass ? "PASS" : "LIMITED",
                               v.backoffSteps > 0 ? (" (eased off " + std::to_string(v.backoffSteps) + "x)").c_str() : "");
            ImGui::PopFont();
            const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (hemButton(gentle ? "LISTEN  [2]" : "LISTEN  [3]", ImVec2(bw, 30 * s_), cur == listen)) selectSource(listen);
            ImGui::SameLine();
            if (hemButton(gentle ? "REMOVED  [4]" : "REMOVED  [5]", ImVec2(bw, 30 * s_), cur == removed, true, hem::kAmber)) selectSource(removed);
            if (session_.stemMode()) {
                if (hemButton(gentle ? "SHOW STEM FILES##g" : "SHOW STEM FILES##d", ImVec2(-1, 30 * s_), false)) {
                    auto f = session_.exportResult(p);
                    if (f && !f->empty()) platform::revealInFolder(f->front());
                }
            } else if (hemButton(gentle ? "SAVE FILES##g" : "SAVE FILES##d", ImVec2(-1, 30 * s_), false)) {
                saveFiles(p);
            }
            break;
        }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
    }

    void drawCleanPanel(float w, float h) {
        ImGui::BeginChild("##clean", ImVec2(w, h), ImGuiChildFlags_Borders);
        // With stems there is a third card and the panel can need its scroll bar. The cards keep clear of the bar's place whether it is there or
        // not: if they got narrower with the bar, their words would need one line more, and the bar would come and go for ever.
        const float inner = session_.stemMode() ? w - 2.0f * ImGui::GetStyle().WindowPadding.x - ImGui::GetStyle().ScrollbarSize : ImGui::GetContentRegionAvail().x;
        if (hemButton("RESTORATION WORKSPACE", ImVec2(inner, 30 * s_), false, !session_.rendering())) switchScreen(Screen::Workspace);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The full restoration screen: 27-module rack, plan, Continuum, A/B/Difference.");
        panelTitle("ONE-CLICK CLEANING  \xC2\xB7  MASTERING BYPASSED");
        ImGui::Spacing();
        presetCard(Preset::GentleClean, inner);
        ImGui::Spacing();
        presetCard(Preset::DeepClean, inner);
        ImGui::Spacing();
        if (session_.stemMode()) {
            aiRebuildCard(inner);
            ImGui::Spacing();
        }
        if (!lastSaved_.empty()) {
            ImGui::PushFont(small_);
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(hem::toVec(hem::kTextDim), "Last saved: %s", pathToUtf8(pathFromUtf8(lastSaved_).filename()).c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
            if (hemButton("SHOW IN FOLDER", ImVec2(inner, 28 * s_), false)) platform::revealInFolder(lastSaved_);
        }
        ImGui::EndChild();
    }

    // ------------------------------------------------------------ center: waveform
    void drawLane(ImDrawList* dl, ImVec2 a, ImVec2 b, const Overview* ov, const Track* raw, const Track* rawMinus, ImU32 col, ImU32 glow,
                  float gain, double sr, std::size_t totalFrames) {
        const float midY = (a.y + b.y) * 0.5f, half = (b.y - a.y) * 0.5f - 2.0f;
        dl->AddLine(ImVec2(a.x, midY), ImVec2(b.x, midY), hem::kTitanium, 1.0f);
        if (!ov || sr <= 0.0) return;
        const int cols = static_cast<int>(b.x - a.x);
        const double fpp = viewLen_ * sr / std::max(1, cols);
        for (int x = 0; x < cols; ++x) {
            const double f0d = viewStart_ * sr + x * fpp;
            const auto f0 = static_cast<std::size_t>(std::max(0.0, f0d));
            const auto f1 = std::min(totalFrames, static_cast<std::size_t>(std::max(f0d + fpp, f0d + 1.0)));
            if (f0 >= totalFrames) break;
            const ColumnPeak p = overviewRange(*ov, f0, std::max(f1, f0 + 1), raw, rawMinus);
            const float y0 = midY - std::clamp(p.mx * gain, -1.0f, 1.0f) * half;
            const float y1 = midY - std::clamp(p.mn * gain, -1.0f, 1.0f) * half;
            const float px = a.x + static_cast<float>(x) + 0.5f;
            dl->AddLine(ImVec2(px, y0 - 1.5f), ImVec2(px, y1 + 1.5f), glow, 1.0f);
            dl->AddLine(ImVec2(px, y0), ImVec2(px, std::max(y1, y0 + 1.0f)), col, 1.0f);
        }
    }

    // Display level for a "removed" lane: the 99th percentile of its bucket peaks, so one loud click does not
    // flatten everything else (louder spots simply touch the lane edge). Cached per overview.
    float laneLevel(const Overview* ov) {
        if (!ov) return 0.f;
        for (const auto& c : levelCache_) if (c.first == ov) return c.second;
        std::vector<float> a;
        a.reserve(ov->mn.size());
        for (std::size_t i = 0; i < ov->mn.size(); ++i) a.push_back(std::max(std::fabs(ov->mn[i]), std::fabs(ov->mx[i])));
        float lvl = 0.f;
        if (!a.empty()) {
            const std::size_t k = std::min(a.size() - 1, static_cast<std::size_t>(0.99 * static_cast<double>(a.size())));
            std::nth_element(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(k), a.end());
            lvl = a[k];
        }
        if (levelCache_.size() > 8) levelCache_.clear();
        levelCache_.emplace_back(ov, lvl);
        return lvl;
    }

    void drawWaveformPanel(float w, float h) {
        ImGui::BeginChild("##wave", ImVec2(w, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        const SongView& sv = session_.song();
        const Source audible = engine_.requestedSource();
        panelTitle(sv.loaded ? (std::string("WAVEFORM  \xC2\xB7  showing ") + sourceLabel(audible == Source::GentleRemoved || audible == Source::DeepRemoved ? Source::Before : audible) +
                                "  \xC2\xB7  wheel = zoom, double-click = whole song, click = jump, shift-drag = loop").c_str()
                             : "WAVEFORM");
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float aw = ImGui::GetContentRegionAvail().x;
        const float ah = ImGui::GetContentRegionAvail().y;
        const float rulerH = 20 * s_, scrollH = 10 * s_, gap = 6 * s_;
        const float removedH = std::max(40.0f * s_, (ah - rulerH - scrollH) * 0.17f);
        const float mainH = ah - rulerH - scrollH - 2 * removedH - 3 * gap;
        const ImVec2 ra(origin.x, origin.y), rb(origin.x + aw, origin.y + rulerH);
        const ImVec2 ma(origin.x, rb.y), mb(origin.x + aw, rb.y + mainH);
        const ImVec2 ga(origin.x, mb.y + gap), gb(origin.x + aw, mb.y + gap + removedH);
        const ImVec2 da(origin.x, gb.y + gap), db(origin.x + aw, gb.y + gap + removedH);
        const ImVec2 sa(origin.x, db.y + gap), sb(origin.x + aw, db.y + gap + scrollH);

        dl->AddRectFilled(ma, mb, hem::rgb(0x0D, 0x10, 0x14), 4.0f);
        dl->AddRectFilled(ga, gb, hem::rgb(0x0D, 0x10, 0x14), 4.0f);
        dl->AddRectFilled(da, db, hem::rgb(0x0D, 0x10, 0x14), 4.0f);

        const double dur = sv.durationSeconds;
        if (!sv.loaded || dur <= 0.0) {
            const char* msg = "Drop a song anywhere on this window";
            const ImVec2 ts = ImGui::CalcTextSize(msg);
            dl->AddText(ImVec2((ma.x + mb.x - ts.x) * 0.5f, (ma.y + mb.y - ts.y) * 0.5f), hem::kTextDim, msg);
            ImGui::EndChild();
            return;
        }
        viewLen_ = std::clamp(viewLen_ <= 0.0 ? dur : viewLen_, std::min(dur, 0.02), dur);
        viewStart_ = std::clamp(viewStart_, 0.0, dur - viewLen_);
        auto timeToX = [&](double t) { return ma.x + static_cast<float>((t - viewStart_) / viewLen_) * aw; };
        auto xToTime = [&](float x) { return std::clamp(viewStart_ + static_cast<double>((x - ma.x) / aw) * viewLen_, 0.0, dur); };

        // ruler
        const double targetTicks = aw / (90.0 * s_);
        const double steps[] = {0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120};
        double step = steps[13];
        for (double st : steps) if (viewLen_ / st <= targetTicks) { step = st; break; }
        for (double t = std::ceil(viewStart_ / step) * step; t <= viewStart_ + viewLen_; t += step) {
            const float x = timeToX(t);
            dl->AddLine(ImVec2(x, ra.y + rulerH * 0.55f), ImVec2(x, rb.y), hem::kTitanium, 1.0f);
            dl->AddLine(ImVec2(x, ma.y), ImVec2(x, db.y), hem::rgb(0x2A, 0x30, 0x3C, 70), 1.0f);
            char lab[32];
            if (step < 0.1) std::snprintf(lab, sizeof(lab), "%d:%05.2f", static_cast<int>(t) / 60, std::fmod(t, 60.0));
            else if (step < 1.0) std::snprintf(lab, sizeof(lab), "%s", fmtTime(t).c_str());
            else std::snprintf(lab, sizeof(lab), "%d:%02d", static_cast<int>(t) / 60, static_cast<int>(t) % 60);
            if (x + 3 + fit::width(small_, small_->FontSize, lab) <= rb.x) dl->AddText(small_, small_->FontSize, ImVec2(x + 3, ra.y), hem::kTextDim, lab);
        }

        // loop region
        if (loopB_ > loopA_) {
            const float x0 = timeToX(loopA_), x1 = timeToX(loopB_);
            dl->AddRectFilled(ImVec2(x0, ma.y), ImVec2(x1, db.y), loopOn_ ? hem::rgb(0xFF, 0x8C, 0x00, 26) : hem::rgb(0xFF, 0x8C, 0x00, 10));
            dl->AddLine(ImVec2(x0, ra.y), ImVec2(x0, db.y), loopOn_ ? hem::kAmber : hem::kAmberDim, 2.0f);
            dl->AddLine(ImVec2(x1, ra.y), ImVec2(x1, db.y), loopOn_ ? hem::kAmber : hem::kAmberDim, 2.0f);
            dl->AddTriangleFilled(ImVec2(x0, ra.y), ImVec2(x0 + 8 * s_, ra.y), ImVec2(x0, ra.y + 8 * s_), hem::kAmber);
            dl->AddTriangleFilled(ImVec2(x1, ra.y), ImVec2(x1 - 8 * s_, ra.y), ImVec2(x1, ra.y + 8 * s_), hem::kAmber);
        }

        const std::size_t total = session_.track(Slot::Original)->frames;
        const double sr = sv.sampleRate;
        // main lane: what is being heard (the original while a "removed" source plays)
        Slot mainSlot = Slot::Original;
        if (audible == Source::Gentle && session_.track(Slot::Gentle)) mainSlot = Slot::Gentle;
        if (audible == Source::Deep && session_.track(Slot::Deep)) mainSlot = Slot::Deep;
        const bool removedListening = audible == Source::GentleRemoved || audible == Source::DeepRemoved;
        dl->PushClipRect(ma, mb, true);
        drawLane(dl, ma, mb, session_.overview(mainSlot), session_.track(mainSlot), nullptr, removedListening ? hem::kCyanDim : hem::kCyan,
                 hem::kCyanGlow, 1.0f, sr, total);
        dl->PopClipRect();
        const auto plate = [&](float x, float y, const char* words) { // dark behind the words, so the waveform does not run through them
            dl->AddRectFilled(ImVec2(x - 4, y - 2), ImVec2(x + fit::width(small_, small_->FontSize, words) + 6 * s_, y + small_->FontSize + 2), hem::rgb(0x0C, 0x0E, 0x12, 0xD8), 3.0f);
        };
        const std::string shows = sourceLabel(mainSlot == Slot::Original ? Source::Before : audible);
        plate(ma.x + 6, ma.y + 4, shows.c_str());
        dl->AddText(small_, small_->FontSize, ImVec2(ma.x + 6, ma.y + 4), hem::kCyan, shows.c_str());

        // removed lanes, scaled up so the removed material is visible; label says how much
        for (int k = 0; k < 2; ++k) {
            const Preset p = k == 0 ? Preset::GentleClean : Preset::DeepClean;
            const ImVec2 a = k == 0 ? ga : da, b = k == 0 ? gb : db;
            const Overview* rov = session_.removedOverview(p);
            const Track* ct = session_.track(k == 0 ? Slot::Gentle : Slot::Deep);
            const bool hot = audible == (k == 0 ? Source::GentleRemoved : Source::DeepRemoved);
            char lab[160];
            if (rov && ct) {
                const float m = laneLevel(rov);
                const float g = m > 0.f ? std::min(1000.0f, 0.9f / m) : 1.0f;
                dl->PushClipRect(a, b, true);
                drawLane(dl, a, b, rov, session_.track(Slot::Original), ct, hot ? hem::kAmber : hem::rgb(0xFF, 0x8C, 0x00, 170), hem::kAmberGlow, g, sr, total);
                dl->PopClipRect();
                std::snprintf(lab, sizeof(lab), "WHAT %s REMOVED  \xC2\xB7  shown %.0f dB louder", k == 0 ? "GENTLE" : "DEEP", 20.0 * std::log10(g));
            } else {
                const RenderView v = session_.render(p);
                std::snprintf(lab, sizeof(lab), "WHAT %s REMOVED  \xC2\xB7  %s", k == 0 ? "GENTLE" : "DEEP",
                              v.state == RenderState::Running ? "rendering..." : v.state == RenderState::Queued ? "queued" : v.state == RenderState::Failed ? "render failed" : "not rendered");
            }
            plate(a.x + 6, a.y + 3, lab);
            dl->AddText(small_, small_->FontSize, ImVec2(a.x + 6, a.y + 3), hot ? hem::kAmber : hem::kTextDim, lab);
            if (hot) dl->AddRect(a, b, hem::kAmber, 4.0f, 0, 1.5f);
        }
        if (!removedListening) dl->AddRect(ma, mb, hem::kCyanDim, 4.0f, 0, 1.5f);

        // playhead
        const double pos = engine_.positionSeconds();
        if (pos >= viewStart_ && pos <= viewStart_ + viewLen_) {
            const float x = timeToX(pos);
            dl->AddLine(ImVec2(x, ra.y), ImVec2(x, db.y), hem::kAmberGlow, 6.0f * s_);
            dl->AddLine(ImVec2(x, ra.y), ImVec2(x, db.y), hem::kAmber, 1.5f * s_);
            dl->AddTriangleFilled(ImVec2(x - 6 * s_, ra.y), ImVec2(x + 6 * s_, ra.y), ImVec2(x, ra.y + 9 * s_), hem::kAmber);
        }
        // follow the playhead when it leaves a zoomed view
        if (engine_.isPlaying() && viewLen_ < dur && !dragging_ && (pos > viewStart_ + viewLen_ || pos < viewStart_)) viewStart_ = std::clamp(pos - viewLen_ * 0.05, 0.0, dur - viewLen_);

        // interaction
        ImGui::SetCursorScreenPos(ra);
        ImGui::InvisibleButton("##waveHit", ImVec2(aw, db.y - ra.y));
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsItemHovered()) {
            const float mx = io.MousePos.x;
            dl->AddLine(ImVec2(mx, ma.y), ImVec2(mx, db.y), hem::rgb(255, 255, 255, 40), 1.0f);
            const std::string t = fmtTime(xToTime(mx));
            dl->AddText(small_, small_->FontSize, ImVec2(mx + 4, mb.y - small_->FontSize - 3), hem::kText, t.c_str());
            if (io.MouseWheel != 0.0f) {
                const double anchor = xToTime(mx);
                const double factor = io.MouseWheel > 0 ? 0.8 : 1.25;
                const double nl = std::clamp(viewLen_ * factor, std::min(dur, 0.02), dur);
                viewStart_ = std::clamp(anchor - (anchor - viewStart_) * (nl / viewLen_), 0.0, dur - nl);
                viewLen_ = nl;
            }
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { viewStart_ = 0.0; viewLen_ = dur; }
        }
        if (ImGui::IsItemActivated()) {
            dragAnchor_ = xToTime(io.MousePos.x);
            dragging_ = io.KeyShift;
            if (!dragging_) engine_.seekSeconds(dragAnchor_);
        }
        if (ImGui::IsItemActive() && dragging_) {
            const double t = xToTime(io.MousePos.x);
            loopA_ = std::min(dragAnchor_, t);
            loopB_ = std::max(dragAnchor_, t);
        }
        if (ImGui::IsItemDeactivated() && dragging_) {
            dragging_ = false;
            if (loopB_ - loopA_ > 0.05) { setLoop(true, loopA_, loopB_); engine_.seekSeconds(loopA_); }
        }

        // overview scrollbar
        dl->AddRectFilled(sa, sb, hem::rgb(0x0D, 0x10, 0x14), 4.0f);
        const float k0 = sa.x + static_cast<float>(viewStart_ / dur) * aw, k1 = sa.x + static_cast<float>((viewStart_ + viewLen_) / dur) * aw;
        dl->AddRectFilled(ImVec2(k0, sa.y), ImVec2(std::max(k1, k0 + 6.0f), sb.y), viewLen_ < dur ? hem::kCyanDim : hem::kTitanium, 4.0f);
        dl->AddLine(ImVec2(sa.x + static_cast<float>(pos / dur) * aw, sa.y), ImVec2(sa.x + static_cast<float>(pos / dur) * aw, sb.y), hem::kAmber, 2.0f);
        ImGui::SetCursorScreenPos(sa);
        ImGui::InvisibleButton("##scroll", ImVec2(aw, scrollH));
        if (ImGui::IsItemActive()) viewStart_ = std::clamp(static_cast<double>((io.MousePos.x - sa.x) / aw) * dur - viewLen_ * 0.5, 0.0, dur - viewLen_);
        ImGui::EndChild();
    }

    // ------------------------------------------------------------ transport
    void drawTransport(float w, float h) {
        ImGui::BeginChild("##transport", ImVec2(w, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        panelTitle("LISTEN  \xC2\xB7  switches instantly, same spot in the song  \xC2\xB7  keys 1-5");
        const Source cur = engine_.requestedSource();
        const float gapX = ImGui::GetStyle().ItemSpacing.x;
        const float bw = (ImGui::GetContentRegionAvail().x - 4 * gapX) / 5.0f;
        const char* labels[5] = {"1  BEFORE", "2  GENTLE CLEAN", "3  DEEP CLEAN", "4  GENTLE REMOVED", "5  DEEP REMOVED"};
        for (int i = 0; i < 5; ++i) {
            if (i) ImGui::SameLine();
            const Source s = static_cast<Source>(i);
            if (hemButton(labels[i], ImVec2(bw, 32 * s_), cur == s, engine_.sourceAvailable(s), i >= 3 ? hem::kAmber : hem::kCyan)) selectSource(s);
        }
        ImGui::Spacing();
        const bool loaded = session_.song().loaded;
        if (hemButton(engine_.isPlaying() ? "PAUSE" : "PLAY", ImVec2(90 * s_, 30 * s_), engine_.isPlaying(), loaded)) togglePlay();
        ImGui::SameLine();
        if (hemButton("STOP", ImVec2(70 * s_, 30 * s_), false, loaded)) engine_.stop();
        ImGui::SameLine();
        if (hemButton("LOOP", ImVec2(70 * s_, 30 * s_), loopOn_, loaded && loopB_ > loopA_, hem::kAmber)) setLoop(!loopOn_, loopA_, loopB_);
        ImGui::SameLine(0, 18 * s_);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2 * s_);
        ImGui::PushFont(big_);
        ImGui::TextColored(hem::toVec(hem::kCyan), "%s", fmtTime(engine_.positionSeconds()).c_str());
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextColored(hem::toVec(hem::kTextDim), "/ %s", fmtTime(session_.song().durationSeconds).c_str());
        ImGui::SameLine(0, 24 * s_);
        ImGui::SetNextItemWidth(150 * s_);
        if (ImGui::SliderFloat("##vol", &monitorDb_, -40.0f, 0.0f, "Volume %.0f dB")) engine_.setMonitorGainDb(monitorDb_);
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { monitorDb_ = 0.0f; engine_.setMonitorGainDb(0.0); }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(190 * s_);
        if (ImGui::SliderFloat("##boost", &boostDb_, 0.0f, 30.0f, "Removed boost +%.0f dB")) engine_.setRemovedBoostDb(boostDb_);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Makes the REMOVED sources louder so you can hear what was taken out.\nOnly affects listening, never the saved files.");
        ImGui::EndChild();
    }

    // ------------------------------------------------------------ meters
    void drawMeters(float w, float h) {
        ImGui::BeginChild("##meters", ImVec2(w, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        panelTitle("OUTPUT");
        const MeterSnapshot m = engine_.meters();
        const float dt = ImGui::GetIO().DeltaTime;
        for (int c = 0; c < 2; ++c) {
            const float pk = engine_.isPlaying() ? m.peak[c] : 0.0f;
            const float rm = engine_.isPlaying() ? m.rms[c] : 0.0f;
            peakDisp_[c] = std::max(pk, peakDisp_[c] * std::pow(10.0f, -20.0f * dt / 20.0f)); // 20 dB/s fall
            rmsDisp_[c] = rmsDisp_[c] + (rm - rmsDisp_[c]) * std::min(1.0f, dt * 8.0f);
            if (pk >= peakHold_[c]) { peakHold_[c] = pk; holdAge_[c] = 0.0f; }
            holdAge_[c] += dt;
            if (holdAge_[c] > 2.0f) peakHold_[c] = std::max(peakDisp_[c], peakHold_[c] * std::pow(10.0f, -10.0f * dt / 20.0f));
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float aw = ImGui::GetContentRegionAvail().x;
        const float ah = ImGui::GetContentRegionAvail().y - 46 * s_;
        const float barW = 18 * s_, scaleW = aw - 2 * barW - 10 * s_;
        const float top = o.y + 6 * s_, bot = o.y + ah;
        constexpr float kFloor = -48.0f;
        auto yOf = [&](float db) { return bot - (std::clamp(db, kFloor, 0.0f) - kFloor) / -kFloor * (bot - top); };
        for (float db : {0.0f, -3.0f, -6.0f, -12.0f, -18.0f, -24.0f, -36.0f, -48.0f}) {
            char t[8];
            std::snprintf(t, sizeof(t), "%.0f", db);
            const float y = yOf(db);
            dl->AddText(small_, small_->FontSize, ImVec2(o.x, y - small_->FontSize * 0.5f), hem::kTextDim, t);
            dl->AddLine(ImVec2(o.x + scaleW - 4 * s_, y), ImVec2(o.x + aw, y), hem::rgb(0x2A, 0x30, 0x3C, 120), 1.0f);
        }
        for (int c = 0; c < 2; ++c) {
            const float x0 = o.x + scaleW + static_cast<float>(c) * (barW + 6 * s_);
            dl->AddRectFilled(ImVec2(x0, top), ImVec2(x0 + barW, bot), hem::rgb(0x0B, 0x0D, 0x10), 3.0f);
            dl->AddRect(ImVec2(x0, top), ImVec2(x0 + barW, bot), hem::kTitanium, 3.0f);
            const float pdb = static_cast<float>(linToDb(peakDisp_[c]));
            const float rdb = static_cast<float>(linToDb(rmsDisp_[c]));
            if (pdb > kFloor) {
                dl->AddRectFilledMultiColor(ImVec2(x0 + 2, yOf(pdb)), ImVec2(x0 + barW - 2, bot), hem::kCyan, hem::kCyan, hem::rgb(0x00, 0x60, 0x70), hem::rgb(0x00, 0x60, 0x70));
                if (pdb > -6.0f) dl->AddRectFilled(ImVec2(x0 + 2, yOf(pdb)), ImVec2(x0 + barW - 2, yOf(-6.0f)), hem::kAmber);
            }
            if (rdb > kFloor) dl->AddRectFilled(ImVec2(x0 + 2, yOf(rdb) - 1.5f * s_), ImVec2(x0 + barW - 2, yOf(rdb) + 1.5f * s_), hem::kText);
            const float hdb = static_cast<float>(linToDb(peakHold_[c]));
            if (hdb > kFloor) dl->AddLine(ImVec2(x0 + 1, yOf(hdb)), ImVec2(x0 + barW - 1, yOf(hdb)), hdb > 0.0f ? hem::kOver : hem::kAmber, 2.0f * s_);
            dl->AddText(small_, small_->FontSize, ImVec2(x0 + barW * 0.5f - 4 * s_, bot + 4 * s_), hem::kTextDim, c == 0 ? "L" : "R");
        }
        ImGui::SetCursorScreenPos(ImVec2(o.x, bot + 22 * s_));
        ImGui::PushFont(small_);
        const double hold = linToDb(std::max(peakHold_[0], peakHold_[1]));
        ImGui::TextColored(hem::toVec(hold > 0.0 ? hem::kOver : hem::kTextDim), "peak %s", fmtDb(hold).c_str());
        if (ImGui::IsItemClicked()) peakHold_[0] = peakHold_[1] = 0.0f;
        ImGui::PopFont();
        ImGui::EndChild();
    }

    // ------------------------------------------------------------ report + status
    void drawStemList(float w, float h) {
        ImGui::BeginChild("##stems", ImVec2(w, h), ImGuiChildFlags_Borders);
        const bool busy = session_.rendering();
        panelTitle(busy ? "STEMS  \xC2\xB7  click a stem to hear it alone once cleaning is done" : "STEMS  \xC2\xB7  click a stem to hear it alone");
        ImGui::PushFont(small_);
        const auto& rows = session_.stems();
        const int focus = session_.focusedStem();
        // the clickable part of a row reaches exactly to the next row
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 2.0f * ImGui::GetStyle().CellPadding.y));
        if (ImGui::BeginTable("##stemtable", 4, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("STEM", ImGuiTableColumnFlags_WidthStretch, 2.2f);
            ImGui::TableSetupColumn("PEAK", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("GENTLE TOOK", ImGuiTableColumnFlags_WidthStretch, 1.3f);
            ImGui::TableSetupColumn("DEEP TOOK", ImGuiTableColumnFlags_WidthStretch, 1.3f);
            ImGui::TableHeadersRow();
            auto took = [](double db) { return db <= -200.0 ? std::string("-") : fmtDb(db); };
            for (int i = -1; i < static_cast<int>(rows.size()); ++i) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                const bool sel = i == focus;
                std::string label = i < 0 ? std::string("WHOLE SONG (all stems)") : rows[static_cast<std::size_t>(i)].label;
                if (i >= 0 && rows[static_cast<std::size_t>(i)].silent) label += "  (silent, skipped)";
                if (i >= 0 && (rows[static_cast<std::size_t>(i)].aiRebuilt[0] || rows[static_cast<std::size_t>(i)].aiRebuilt[1])) label += "  (AI rebuilt)";
                label += "##stem" + std::to_string(i);
                ImGui::PushStyleColor(ImGuiCol_Text, hem::toVec(sel ? hem::kCyan : (i >= 0 && rows[static_cast<std::size_t>(i)].silent) ? hem::kTextDim : hem::kText));
                ImGui::BeginDisabled(busy);
                if (ImGui::Selectable(label.c_str(), sel, ImGuiSelectableFlags_SpanAllColumns)) pendingFocus_ = i;
                ImGui::EndDisabled();
                ImGui::PopStyleColor();
                if (i < 0) continue;
                const auto& r = rows[static_cast<std::size_t>(i)];
                ImGui::TableSetColumnIndex(1);
                ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", fmtDb(r.peakDbfs).c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextColored(hem::toVec(hem::kCyan), "%s", took(r.removedDb[0]).c_str());
                ImGui::TableSetColumnIndex(3);
                ImGui::TextColored(hem::toVec(hem::kAmber), "%s", took(r.removedDb[1]).c_str());
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
        ImGui::PopFont();
        ImGui::EndChild();
    }

    void drawReport(float w, float h) {
        if (session_.stemMode()) {
            const float sw = std::min(520.0f * s_, w * 0.45f);
            drawStemList(sw, h);
            ImGui::SameLine(0, 8 * s_);
            w -= sw + 8 * s_;
        }
        ImGui::BeginChild("##report", ImVec2(w, h), ImGuiChildFlags_Borders);
        const auto pick = [this](int i) -> ImGuiTabItemFlags { return reportPick_ == i ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None; };
        if (ImGui::BeginTabBar("##tabs")) {
            for (auto p : {Preset::GentleClean, Preset::DeepClean}) {
                if (ImGui::BeginTabItem(p == Preset::GentleClean ? "GENTLE CLEAN REPORT" : "DEEP CLEAN REPORT", nullptr, pick(p == Preset::GentleClean ? 0 : 1))) {
                    const RenderView v = session_.render(p);
                    ImGui::BeginChild("##rtext", ImVec2(0, 0), ImGuiChildFlags_None);
                    ImGui::PushFont(small_);
                    ImGui::PushTextWrapPos(0.0f); // a line longer than the page goes on in the next one
                    if (v.state == RenderState::Ready) ImGui::TextUnformatted(v.reportText.c_str());
                    else ImGui::TextColored(hem::toVec(hem::kTextDim), "%s", v.state == RenderState::Running ? "Rendering... the report appears here when it is done."
                                                                       : v.state == RenderState::Failed ? v.error.c_str() : "No render yet.");
                    ImGui::PopTextWrapPos();
                    ImGui::PopFont();
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
            }
            if (ImGui::BeginTabItem("HOW TO USE", nullptr, pick(2))) {
                ImGui::BeginChild("##help", ImVec2(0, 0), ImGuiChildFlags_None);
                ImGui::PushFont(small_);
                ImGui::TextUnformatted(
                    "1. Drop a song (WAV, FLAC or MP3) onto the window, or press OPEN SONG.\n"
                    "2. Press RENDER on Gentle Clean and / or Deep Clean (about a minute each for a 4-minute song). Nothing is processed before you ask. SPACE plays the original meanwhile.\n"
                    "3. Press 1 BEFORE, 2 GENTLE, 3 DEEP to compare at the same spot. 4 and 5 play only what each one removed.\n"
                    "4. Shift-drag over the waveform to loop a section; L turns the loop on/off. Mouse wheel zooms, double-click shows the whole song.\n"
                    "5. SAVE FILES writes <song>_GENTLE_CLEAN.wav (or DEEP), the DIFFERENCE file and a report next to your song. Your original is never changed.\n"
                    "STEMS: drop a folder holding one song's stems (12-13 WAVs, e.g. Suno's 'Song (Vocals).wav', plus 'Song.wav' if you have it) or press OPEN STEMS.\n"
                    "   Every stem is cleaned and saved into HEM_GENTLE_CLEAN_STEMS / HEM_DEEP_CLEAN_STEMS inside that folder. GENTLE / DEEP play the rebuilt song\n"
                    "   (your mix minus exactly what cleaning removed). Click a stem in the list to hear just that stem before and after.\n"
                    "AI REBUILD (stems only, off unless you turn it on): the AI re-renders every stem it has a model for instead of the normal cleaning.\n"
                    "   It needs the AI_PACK folder next to the program. Each AI stem and a DIFFERENCE file (everything the AI changed) go into HEM_AI_REBUILD.\n"
                    "Arrows jump 5 seconds. Home / Enter goes back to the start (or the loop start). Ctrl+O opens a song.");
                ImGui::Dummy(ImVec2(1, 2 * s_));
                ImGui::PopFont();
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::EndChild();
    }

    void drawStatusBar(float W, float H, float h) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 o = ImGui::GetWindowPos();
        const ImVec2 a(o.x, o.y + H - h), b(o.x + W, o.y + H);
        dl->AddRectFilled(a, b, hem::kGunmetal);
        dl->AddLine(a, ImVec2(b.x, a.y), hem::kTitanium);
        dl->AddCircleFilled(ImVec2(a.x + 14 * s_, a.y + h * 0.5f), 4 * s_, statusError_ ? hem::kAmber : hem::kCyan);
        const std::string msg = status_.empty() ? std::string("Ready. Drop a song or a folder of stems to begin.") : status_;
        const char* keys = "SPACE play  \xC2\xB7  1-5 listen  \xC2\xB7  SHIFT-DRAG loop  \xC2\xB7  WHEEL zoom";
        const float kw = small_->CalcTextSizeA(small_->FontSize, 1e9f, 0, keys).x;
        dl->AddText(small_, small_->FontSize, ImVec2(b.x - kw - 14 * s_, a.y + (h - small_->FontSize) * 0.5f), hem::kTextDim, keys);
        fit::name(dl, small_, small_->FontSize, ImVec2(a.x + 26 * s_, a.y + (h - small_->FontSize) * 0.5f), b.x - kw - 38 * s_ - a.x - 26 * s_, statusError_ ? hem::kAmber : hem::kText, msg, "##statusHit");
    }

    GLFWwindow* win_;
    float s_ = 1.0f;
    float forcedZoom_ = 0.0f; // the layout test's Windows zoom
    Options opt_;
    ImVector<ImWchar> ranges_;
    ImFont *body_ = nullptr, *small_ = nullptr, *title_ = nullptr, *big_ = nullptr, *huge_ = nullptr;

    PlaybackEngine engine_;
    StudioSession session_{engine_};
    AudioOutput output_;
    RestorationModel model_{session_, engine_};
    ListeningLabModel listen_{session_, engine_, model_};
    CompetitionLabModel compete_;
    RestorationView view_{session_, engine_, model_, listen_, compete_};
    Screen screen_ = Screen::Simple;
    bool wasBusy_ = false;
    AutoStep autoSeen_ = AutoStep::Off;
    std::vector<float> peaks_;             // the start screen's waveform
    const Overview* peaksOf_ = nullptr;
    const SimpleState* sampleStart_ = nullptr; // the layout test only: show this instead
    int reportPick_ = -1;                      // the layout test only: the report tab to open on the quick clean screen

    std::string pendingOpen_;
    static constexpr int kNoFocus = -1000;
    int pendingFocus_ = kNoFocus;
    int pendingAi_ = -1; // 0 = turn off, 1 = turn on (done at the start of the next frame)
    bool aiFromArgsDone_ = false;
    double aiCheckedAt_ = -10.0;
    std::string aiProblem_;
    std::vector<std::string> aiTargets_;
    int openingFrames_ = 0;
    std::string status_, audioInfo_, lastSaved_;
    bool statusError_ = false;
    RenderState lastState_[2] = {RenderState::NotStarted, RenderState::NotStarted};

    double viewStart_ = 0.0, viewLen_ = 0.0;
    bool loopOn_ = false;
    double loopA_ = 0.0, loopB_ = 0.0, dragAnchor_ = 0.0;
    bool dragging_ = false;
    int autoFrame_ = -1;
    std::vector<std::pair<const Overview*, float>> levelCache_;
    float monitorDb_ = 0.0f, boostDb_ = 0.0f;
    float peakDisp_[2] = {0, 0}, rmsDisp_[2] = {0, 0}, peakHold_[2] = {0, 0}, holdAge_[2] = {0, 0};
};

int StudioApp::checkLayout() {
    namespace fs = std::filesystem;
    const auto started = std::chrono::steady_clock::now();
    const fs::path out = pathFromUtf8(opt_.checkLayout), work = out / "work";
    std::error_code ec;
    fs::create_directories(work / "stems", ec);
    opt_.nullAudio = true;
    layout::Report report;
    const auto wins = layout::windows(kSmallestWindowW, kSmallestWindowH);
    int pages = 0;
    std::string troubles; // what went wrong apart from the layout: a page that could not be reached or drawn
    const auto trouble = [&](const std::string& what) {
        troubles += "LAYOUT TEST " + what + ": FAIL\n";
        std::fprintf(stderr, "LAYOUT TEST %s: FAIL\n", what.c_str());
    };
    layout::listen(true);

    const auto look = [&](const std::string& page, bool everyPicture = false) {
        ++pages;
        bool shown = false;
        double quickest = 1e9; // seconds the page took to put together, the best of all its frames
        for (const auto& w : wins) {
            forcedZoom_ = w.zoom;
            std::vector<layout::Panel> before;
            std::vector<layout::Fault> restless;
            for (int k = 0; k < 10; ++k) { // Dear ImGui needs a few frames until every panel has its size; after that nothing may move any more
                fitTo(w.w, w.h);
                ImGui_ImplOpenGL3_NewFrame();
                ImGuiIO& io = ImGui::GetIO();
                io.DisplaySize = ImVec2(w.w, w.h);
                io.DisplayFramebufferScale = ImVec2(1, 1);
                io.DeltaTime = 1.0f / 60.0f;
                layout::newFrame();
                ImGui::NewFrame();
                const auto t0 = std::chrono::steady_clock::now();
                frame();
                quickest = std::min(quickest, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                ImGui::Render();
                auto now = layout::panels();
                if (k > 6 && restless.empty()) restless = layout::moved(before, now);
                before = std::move(now);
            }
            layout::Count seen;
            auto faults = layout::judge(&seen);
            faults.insert(faults.end(), restless.begin(), restless.end());
            report.add(page, w, faults, seen);
            const bool sample = w.picture && (everyPicture || (w.w == 1920.0f && w.zoom == 1.5f));
            if (!sample && (faults.empty() || shown)) continue;
            shown = shown || !faults.empty();
            std::string name = (pages < 10 ? "0" : "") + std::to_string(pages) + "_" + page + "_" + w.name + (faults.empty() ? "" : "_FAULT") + ".png";
            for (char& c : name) if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-') c = '_';
            if (!layout::writePicture(pathToUtf8(out / pathFromUtf8(name)), static_cast<int>(w.w), static_cast<int>(w.h))) trouble("could not write the picture " + name);
        }
        std::fprintf(stderr, "%02d %s", pages, report.page(page).c_str());
        if (quickest > 0.1) trouble("the page is slow, " + std::to_string(quickest) + " s for every picture of it: " + page);
    };
    const auto need = [&](const char* what, bool ok, const std::string& why = {}) { // a page that cannot be reached is a failed test, not a skipped one
        if (!ok) trouble(std::string("could not reach ") + what + (why.empty() ? "" : " (" + why + ")"));
    };
    const auto why = [](const std::expected<void, std::string>& r) { return r ? std::string() : r.error(); };
    const auto run = [&](const char* what, const std::expected<void, std::string>& r) {
        need(what, r.has_value(), why(r));
        need(what, model_.waitIdle(1800.0) && model_.error().empty(), model_.error());
    };
    static const char* tabs[kWorkspaceTabs] = {"ANALYSIS", "SPECTRAL SURGERY", "WAVEFORM", "STEM VIEW", "COMPETITION LAB", "LISTENING LAB", "REPORTS"};
    const auto everyTab = [&](const std::string& state, bool everyPicture = false) {
        for (int i = 0; i < kWorkspaceTabs; ++i) {
            view_.setTab(static_cast<WorkspaceTab>(i));
            look("advanced, " + state + ", " + tabs[i], everyPicture && i == 0);
            need("the tab the page is named after", view_.tab() == static_cast<WorkspaceTab>(i), state + ", " + tabs[i]);
        }
    };

    // ---- nothing open
    screen_ = Screen::Simple;
    look("start, nothing open");
    switchScreen(Screen::Workspace);
    everyTab("nothing open");
    switchScreen(Screen::Quick);
    for (reportPick_ = 0; reportPick_ < 3; ++reportPick_) look("quick clean, nothing open, report " + std::to_string(reportPick_ + 1));
    reportPick_ = -1;
    switchScreen(Screen::Simple);

    // ---- a song with a long name
    const std::string song = pathToUtf8(work / pathFromUtf8("The Longest Song Name Anybody Ever Gave a File (Final Master v7, Radio Edit, Louder, With the New Vocals) \xC3\x9C\xC3\xB1\xC3\xAE - Copy (3).wav"));
    need("the test song", layout::writeSong(song, 32.0, 1));
    openSong(song);
    need("the open song", session_.song().loaded, status_);
    look("start, song open", true);
    const SimpleState base = simpleState();
    std::vector<validation::Spot> two{{8.4, "click", 0}, {22.0, "click", 1}}, many;
    for (int i = 0; i < 40; ++i) many.push_back({0.5 + 0.78 * i, "crackle", i % 2});
    const std::string longReason = "The app's own check hears 12 new crackles and 3 new clicks there. One change is longer than usual: an S sound turned down 4.2 dB at 0:55 for 0.169 s. "
                                   "The check counts more than before (pulses 2 to 5), but the repair did not make them: they were in the song and stand out more now.";
    const std::string list = "125 crackles, 12 clicks, 8 pulses, 3 clipped peaks, a low hum, hiss, ringing, shimmer and harsh S sounds";
    const auto sample = [&](const char* name, const std::function<void(SimpleState&)>& change, bool everyPicture = false) {
        SimpleState st = base;
        change(st);
        sampleStart_ = &st;
        look(std::string("start, ") + name, everyPicture);
        sampleStart_ = nullptr;
    };
    const auto finished = [&](SimpleState& st) {
        st.done = st.canAfter = st.canFolder = true;
        st.headline = "Done. Fixed: 4 crackles, 2 clicks and harsh S sounds";
        st.detail = "Press BEFORE and AFTER to compare. Both play at the same loudness.";
        st.file = "New file: " + base.song + "_RESTORED.wav";
        st.bottom = "All done. Press BEFORE and AFTER to hear the difference.";
    };
    sample("fixing, just begun", [](SimpleState& st) { st.fixing = true; st.canFix = false; st.step = "Step 1 of 4: finding the problems"; st.timeLeft = timeLeftText(-1.0); st.progress = 0.004; st.bottom = "Working on your song. Nothing to press."; });
    sample("fixing, half way", [](SimpleState& st) { st.fixing = true; st.canFix = false; st.step = "Step 2 of 4: fixing"; st.timeLeft = timeLeftText(740.0); st.progress = 0.47; st.position = 12.0; st.playing = true; }, true);
    sample("fixing, a job from the advanced screen", [](SimpleState& st) { st.fixing = st.stopping = true; st.canFix = false; st.step = "Working on what you started on the ADVANCED screen"; st.timeLeft = timeLeftText(3500.0); st.progress = 1.0; });
    sample("done", [&](SimpleState& st) { finished(st); st.hearingAfter = true; });
    sample("done, long list", [&](SimpleState& st) { finished(st); st.headline = "Done. Fixed: " + list; });
    sample("done, listen at two spots", [&](SimpleState& st) { finished(st); st.hearingAfter = true; st.position = 14.0; st.spots = two; st.reason = "The app's own check hears 2 new clicks there."; st.bottom = "The app's own check found something. Click a time or an orange mark and listen before you use this file."; }, true);
    sample("done, listen at forty spots", [&](SimpleState& st) { finished(st); st.spots = many; st.reason = longReason; });
    sample("already clean, new file saved", [&](SimpleState& st) { finished(st); st.nothingToHear = true; st.headline = "This song was already clean."; st.detail = "You probably won't hear a difference. Only tiny things were touched: " + list + "."; st.file = "A new file was saved anyway: " + base.song + "_RESTORED.wav"; });
    sample("already clean, no new file", [&](SimpleState& st) { finished(st); st.canAfter = false; st.nothingToHear = true; st.headline = "This song was already clean."; st.detail = "You probably won't hear a difference. The scan found nothing to fix."; st.file = "No new file was saved. Your song is as it was."; });
    sample("did not work", [&](SimpleState& st) { finished(st); st.canAfter = false; st.trouble = true; st.headline = "That did not work. No new file was saved."; st.detail = "AUTO stopped: export failed: cannot write C:/Users/A Person With a Long Name/Music/A Folder With a Long Name/" + base.song; st.file = "Your song is as it was."; st.bottom = "Audio output problem: no device could be opened (the loudspeakers are in use by another program). You can still render and save files."; });

    // ---- the full screen before, during and after the work
    switchScreen(Screen::Workspace);
    everyTab("song open");
    const Progress half{true, 0.47, 740.0}, early{true, 0.01, -1.0};
    view_.setTab(WorkspaceTab::Analysis);
    status("Analyzing the whole song...", false);
    view_.setLayoutSample(nullptr, &early);
    look("advanced, working, just begun");
    status("AUTO 2/4: repairing what the scan found (every stage checked against the Musical DNA)...", false);
    view_.setLayoutSample(nullptr, &half);
    look("advanced, working, half way");
    view_.setLayoutSample(nullptr, nullptr);
    run("ANALYZE", model_.startAnalyze());
    look("advanced, planned, ANALYSIS");
    need("the assistant", model_.diagnose("I hear clicks and the voice is harsh on every S").has_value());
    view_.setTab(WorkspaceTab::Reports);
    for (int i = 0; i < 5; ++i) { view_.setReport(i); look("advanced, planned, REPORTS " + std::to_string(i + 1)); }
    {
        const auto box = surgeon::parseBox("3.10-3.42,2300-3700,down");
        need("a box", box && model_.addBox(*box));
        view_.setTab(WorkspaceTab::Spectral);
        look("advanced, boxes drawn, SPECTRAL SURGERY");
        view_.selectBox(0);
        look("advanced, box selected, SPECTRAL SURGERY");
        view_.selectBox(-1);
        need("no boxes", model_.clearBoxes().has_value());
    }
    run("AUTO RESTORE", model_.startAuto());
    need("AUTO RESTORE", model_.autoStep() == AutoStep::Done || model_.autoStep() == AutoStep::NothingToDo, model_.autoText());
    for (int i = 0; i < 2000 && model_.spectrumPending(); ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); model_.update(); }
    look("advanced, just finished"); // the screen goes to the result by itself, once
    everyTab("restored", true);
    for (const double len : {0.25, 3.0}) { // zoomed in: longer times on the ruler, and one that ends right at the edge
        view_.setView(14.0, len);
        for (const auto t : {WorkspaceTab::Analysis, WorkspaceTab::Spectral, WorkspaceTab::Waveform}) {
            view_.setTab(t);
            look("advanced, zoomed in to " + std::to_string(static_cast<int>(len * 1000.0)) + " ms, " + tabs[static_cast<int>(t)]);
        }
    }
    view_.setView(0.0, session_.song().durationSeconds);
    view_.setTab(WorkspaceTab::Reports);
    for (int i = 0; i < 5; ++i) { view_.setReport(i); look("advanced, restored, REPORTS " + std::to_string(i + 1)); }
    {
        Summary warn = model_.summary();
        warn.reason = longReason;
        warn.spots = many;
        view_.setLayoutSample(&warn, nullptr);
        everyTab("listen at forty spots", true);
        view_.setLayoutSample(nullptr, nullptr);
    }
    switchScreen(Screen::Simple);
    look("start, after a real AUTO RESTORE");

    // ---- the blind tests
    switchScreen(Screen::Workspace);
    static const char* kinds[3] = {"ABX", "preference", "MUSHRA"};
    for (int k = 0; k < 3; ++k) {
        view_.setTab(WorkspaceTab::Listening);
        view_.setListeningKind(k);
        look(std::string("advanced, blind test, choosing, ") + kinds[k]);
        ListeningSetup st;
        st.kind = k == 0 ? listening::Kind::Abx : k == 1 ? listening::Kind::Preference : listening::Kind::Mushra;
        st.stimuli = {"original", model_.result() ? "restored" : "anchor_3k5"};
        st.repeats = 1;
        st.seed = 1;
        const auto r = listen_.start(st);
        need("the blind test", r.has_value(), why(r));
        look(std::string("advanced, blind test, running, ") + kinds[k]);
        for (int i = 0; i < 100 && listen_.running(); ++i) {
            if (k == 0) (void)listen_.answerAbx(0);
            else if (k == 1) (void)listen_.answerPreference(2);
            else (void)listen_.answerMushra(std::vector<double>(listen_.session()->config().stimuli.size(), 80.0));
        }
        need("the end of the blind test", listen_.finished());
        look(std::string("advanced, blind test, finished, ") + kinds[k]);
        listen_.abort();
    }

    // ---- the competition lab
    view_.setTab(WorkspaceTab::Competition);
    need("the competition lab", compete_.start(true, pathToUtf8(work)).has_value());
    look("advanced, COMPETITION LAB, running");
    compete_.waitIdle(1800.0);
    need("the competition lab's result", compete_.result() != nullptr, compete_.progressText());
    look("advanced, COMPETITION LAB, results");

    // ---- quick clean, with a song and with stems
    switchScreen(Screen::Quick);
    look("quick clean, song open");
    for (const double len : {0.25, 3.0}) {
        viewStart_ = 14.0;
        viewLen_ = len;
        look("quick clean, zoomed in to " + std::to_string(static_cast<int>(len * 1000.0)) + " ms");
    }
    viewStart_ = 0.0;
    viewLen_ = session_.song().durationSeconds;
    session_.startRender(Preset::GentleClean);
    session_.startRender(Preset::DeepClean);
    look("quick clean, rendering");
    session_.waitForRenders(1800.0);
    for (reportPick_ = 0; reportPick_ < 3; ++reportPick_) look("quick clean, rendered, report " + std::to_string(reportPick_ + 1), reportPick_ == 0);
    reportPick_ = -1;
    selectSource(Source::DeepRemoved);
    look("quick clean, listening to what was removed");
    unsigned seed = 2;
    for (const char* s : {"Vocals", "Backing Vocals and Harmonies", "Drums", "Bass", "Synth", "Other"})
        need("a stem", layout::writeSong(pathToUtf8(work / "stems" / pathFromUtf8("The Longest Song Name Anybody Ever Gave a File (" + std::string(s) + ").wav")), 6.0, seed++));
    openStems(pathToUtf8(work / "stems"));
    need("the stems", session_.stemMode(), status_);
    look("quick clean, stems open");
    focusStem(1);
    look("quick clean, one stem alone");
    focusStem(-1);
    session_.startRender(Preset::GentleClean);
    session_.startRender(Preset::DeepClean);
    session_.waitForRenders(1800.0);
    look("quick clean, stems rendered");
    switchScreen(Screen::Simple);
    look("start, stems open");
    switchScreen(Screen::Workspace);
    everyTab("stems open");

    layout::listen(false);
    session_.closeSong();
    fs::remove_all(work, ec);
    std::ofstream(out / "layout_report.txt", std::ios::binary) << report.text() << troubles;
    std::fprintf(stderr, "%s%s", report.total().c_str(), troubles.c_str()); // the pages were printed as they were looked at
    std::fprintf(stderr, "layout test took %.0f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    return report.faults() + (troubles.empty() ? 0 : 1);
}

StudioApp* g_app = nullptr;
void dropCallback(GLFWwindow*, int count, const char** paths) {
    if (g_app && count > 0) g_app->onDrop(paths[0]);
}
// The first window: 1600 x 940 at the Windows zoom, in the middle of the screen. When that does not fit it opens maximized, and going back
// from that gives a window of 85% of the screen.
void placeWindow(GLFWwindow* win) {
    glfwSetWindowSizeLimits(win, kSmallestWindowW, kSmallestWindowH, GLFW_DONT_CARE, GLFW_DONT_CARE);
    GLFWmonitor* mon = glfwGetPrimaryMonitor();
    if (!mon) return;
    int ax = 0, ay = 0, aw = 0, ah = 0, l = 0, t = 0, r = 0, b = 0;
    glfwGetMonitorWorkarea(mon, &ax, &ay, &aw, &ah);
    glfwGetWindowFrameSize(win, &l, &t, &r, &b);
    if (aw <= 0 || ah <= 0) return;
    float sx = 1.0f, sy = 1.0f;
    glfwGetWindowContentScale(win, &sx, &sy);
    const float zoom = std::clamp(std::max(sx, sy), 1.0f, 4.0f);
    int w = static_cast<int>(kFullLayoutW * zoom), h = static_cast<int>(kFullLayoutH * zoom);
    const bool fits = w + l + r <= aw && h + t + b <= ah;
    if (!fits) { w = std::min(w, aw * 85 / 100); h = std::min(h, ah * 85 / 100); }
    w = std::max(w, kSmallestWindowW);
    h = std::max(h, kSmallestWindowH);
    glfwSetWindowSize(win, w, h);
    glfwSetWindowPos(win, ax + std::max(l, (aw - w) / 2), ay + std::max(t, (ah - h) / 2));
    if (!fits) glfwMaximizeWindow(win);
}

void errorCallback(int code, const char* desc) { std::fprintf(stderr, "GLFW error %d: %s\n", code, desc); }

} // namespace
} // namespace cw::studio

int main(int argc, char** argv) {
    using namespace cw::studio;
#ifdef _WIN32
    // Windows hands main() the arguments in the local code page; take them from the UTF-16 command line instead
    // so "Open with" and songs in folders with non-English names work.
    std::vector<std::string> utf8Args;
    std::vector<char*> utf8Argv;
    {
        int wargc = 0;
        LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
        if (wargv) {
            for (int i = 0; i < wargc; ++i) utf8Args.push_back(pathToUtf8(std::filesystem::path(wargv[i])));
            LocalFree(wargv);
            for (auto& a : utf8Args) utf8Argv.push_back(a.data());
            argc = static_cast<int>(utf8Argv.size());
            argv = utf8Argv.data();
        }
    }
#endif
    Options opt = parseArgs(argc, argv);
    glfwSetErrorCallback(errorCallback);
    if (!glfwInit()) {
#ifdef _WIN32
        MessageBoxW(nullptr, L"Could not start the graphics system (GLFW).", L"HEM CounterWave Studio", MB_ICONERROR);
#endif
        return 1;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, opt.width > 0 ? GLFW_FALSE : GLFW_TRUE); // a window dragged to a monitor with another zoom changes its size with it
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); // shown when its size and place are right
    const int w = opt.width > 0 ? opt.width : 1600, h = opt.height > 0 ? opt.height : 940;
    GLFWwindow* win = glfwCreateWindow(w, h, "HEM CounterWave Studio " CW_VERSION " \xE2\x80\x94 Hybrid Elite Mafia", nullptr, nullptr);
    if (!win) {
#ifdef _WIN32
        MessageBoxW(nullptr, L"Could not open an OpenGL 3.0 window. Please update the graphics driver.", L"HEM CounterWave Studio", MB_ICONERROR);
#endif
        glfwTerminate();
        return 1;
    }
    if (opt.width <= 0) placeWindow(win);
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // no settings files written next to the program
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    auto* app = new StudioApp(win, opt);
    g_app = app;
    int failed = 0;
    if (!opt.checkLayout.empty()) {
        failed = app->checkLayout();
    } else {
        glfwSetDropCallback(win, dropCallback);
        glfwShowWindow(win);
        int frameNo = 0;
        bool quit = false, drawing = false;
        const std::function<void()> drawFrame = [&] {
            int fw = 0, fh = 0, ww = 0, wh = 0;
            glfwGetFramebufferSize(win, &fw, &fh);
            glfwGetWindowSize(win, &ww, &wh);
            if (drawing || fw <= 0 || fh <= 0 || ww <= 0 || wh <= 0) return;
            drawing = true;
            app->fitTo(static_cast<float>(ww), static_cast<float>(wh)); // the zoom or the window size may have changed since the last frame
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            app->frame();
            ImGui::Render();
            glViewport(0, 0, fw, fh);
            const ImVec4 bg = hem::toVec(hem::kObsidian);
            glClearColor(bg.x, bg.y, bg.z, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            quit = quit || app->automation(frameNo, fw, fh);
            glfwSwapBuffers(win);
            ++frameNo;
            drawing = false;
        };
        // Windows does not come back from glfwPollEvents while the window edge is being dragged: draw from here, so the page follows the edge.
        glfwSetWindowUserPointer(win, const_cast<std::function<void()>*>(&drawFrame));
        glfwSetWindowRefreshCallback(win, [](GLFWwindow* w0) { (*static_cast<std::function<void()>*>(glfwGetWindowUserPointer(w0)))(); });
        while (!glfwWindowShouldClose(win) && !quit) {
            // near-zero CPU when idle; full frame rate while playing or rendering
            if (app->busy() || !opt.screenshot.empty()) glfwPollEvents();
            else glfwWaitEventsTimeout(0.25);
            if (glfwGetWindowAttrib(win, GLFW_ICONIFIED)) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); continue; }
            drawFrame();
        }
        glfwSetWindowRefreshCallback(win, nullptr);
    }
    app->shutdown();
    g_app = nullptr;
    delete app;
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return failed > 0 ? 1 : 0;
}
