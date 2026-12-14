#pragma once
// HEM CounterWave Studio - session model (everything the studio window shows, with no GUI code).
//
// One song at a time. Opening a song decodes it, publishes it to the PlaybackEngine as BEFORE, and lets
// Gentle Clean and Deep Clean render in the background (each on its own thread, both at once). When a render
// finishes, poll() turns it into a playable track and publishes it, so the listener can switch to it at once
// while playback keeps running. Exports write the same files the GENTLE_CLEAN.bat / DEEP_CLEAN.bat tools write.
//
// Threading: every public member is called from the GUI thread only. Render threads touch nothing but their
// own job object. Opening a different song unpublishes the old tracks first; the audio callback must not be
// running at that moment (the studio closes the output device around openFile/openBuffer).
#include "apps/studio/PlaybackEngine.h"
#include "core/audio/AudioBuffer.h"
#include "engines/clean/AutoChain.h"
#include "engines/stems/StemSession.h"
#include "engines/neural/AiRebuild.h"

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

namespace cw::studio {

// Waveform overview: min/max per bucket of frames, all channels combined.
struct Overview {
    std::size_t bucket = 256;
    std::vector<float> mn, mx;
};
Overview buildOverview(const Track& t, std::size_t bucket = 256);
// Overview of (a - b), for "what was removed" lanes.
Overview buildDifferenceOverview(const Track& a, const Track& b, std::size_t bucket = 256);
struct ColumnPeak { float mn = 0.f, mx = 0.f; };
// Min/max over frames [f0, f1). Uses the buckets when the span covers whole buckets, raw samples otherwise.
ColumnPeak overviewRange(const Overview& ov, std::size_t f0, std::size_t f1, const Track* raw, const Track* rawMinus = nullptr);

Track toTrack(const AudioBuffer& b);

enum class RenderState { NotStarted, Queued, Running, Ready, Failed };

struct RenderView {
    RenderState state = RenderState::NotStarted;
    double elapsedSeconds = 0.0;  // running time, or how long the finished render took
    std::string error;
    std::string reportText;       // plain-English chain report
    std::string reportJson;
    double removedRmsDb = -400.0; // level of (original - clean) relative to the original, whole song
    double removedPeakDbfs = -400.0;
    double outputPeakDbfs = -400.0;
    int backoffSteps = 0;
    bool differencePass = true;
    std::string progressText;     // live step text while running (AI Rebuild steps), else empty
};

struct SongView {
    bool loaded = false;
    std::string path;             // UTF-8
    std::string name;             // file name only
    std::string formatLabel;
    bool lossless = true;
    int channels = 0;
    double sampleRate = 0.0;
    double durationSeconds = 0.0;
    double peakDbfs = -400.0;
};

// Stem mode: one song as a folder of separated stems (12-13 typical).
struct StemRow {
    std::string label;
    std::string path;               // source stem (UTF-8)
    double peakDbfs = -400.0;
    bool silent = false;
    double removedDb[2] = {-400.0, -400.0};  // gentle, deep: what cleaning took out, re stem (bleed + cleanup); -400 = not rendered / nothing
    std::string cleanPath[2];       // cleaned stem file per preset, once rendered
    bool aiRebuilt[2] = {false, false}; // the AI Rebuild replaced this stem in that render
};

class StudioSession {
public:
    explicit StudioSession(PlaybackEngine& engine);
    ~StudioSession();
    StudioSession(const StudioSession&) = delete;
    StudioSession& operator=(const StudioSession&) = delete;

    // Decode a WAV / FLAC / MP3 file. The audio callback must not be running (see the header comment).
    std::expected<void, std::string> openFile(const std::string& utf8Path);
    // Same, from audio already in memory (tests, generated material).
    void openBuffer(AudioBuffer audio, const std::string& displayPath, const std::string& formatLabel, bool lossless);
    void closeSong();

    // Stem mode. Opens every WAV in the folder as one song (see stems::scanStemFolder). BEFORE is the full mix when
    // the folder has one, else the stems added up. Renders run the stem session and write their files straight into
    // <folder>/HEM_<PRESET>_CLEAN_STEMS/ (each cleaned stem, REBUILT_MIX, its DIFFERENCE, reports); the GENTLE / DEEP
    // sources play the rebuilt mix. The audio callback must not be running (same rule as openFile).
    std::expected<void, std::string> openStemFolder(const std::string& utf8Folder);
    bool stemMode() const noexcept { return stemMode_; }
    const std::vector<StemRow>& stems() const noexcept { return stemRows_; }
    int focusedStem() const noexcept { return focus_; }   // -1 = whole song
    // Stems finished so far by a running render of this preset (stem mode), for progress display.
    int stemsDone(clean::Preset p) const noexcept;
    // Listen to one stem (-1 = the whole song): BEFORE becomes that stem, GENTLE / DEEP its cleaned versions.
    // Refused while a render is running. The audio callback must not be running.
    std::expected<void, std::string> focusStem(int index);
    bool rendering() const noexcept { return running() > 0 || gentle_.view.state == RenderState::Queued || deep_.view.state == RenderState::Queued; }

    // AI Rebuild (optional, generative, OFF by default). Stem mode only: every stem that has an AI model in the pack
    // (vocals, guitar, bass, keys, synth, strings/brass/woodwinds, drums, percussion; see engines/neural/AiRebuild.h)
    // is re-rendered by the AI instead of the DSP chain; other stems (FX, unknown names) get the normal cleaning. The AI
    // result does not depend on the preset, so it is computed once per stem and shared by the Gentle and Deep renders;
    // it is also saved to <folder>/HEM_AI_REBUILD/ with its DIFFERENCE file. Switching it clears the finished renders
    // (they are re-rendered by startRender) and returns to the whole song. Refused while rendering, when no stem folder
    // is open, or (turning on) when no stem has a model in the pack. The audio callback must not be running (same rule
    // as openFile).
    std::expected<void, std::string> setAiRebuild(bool on);
    bool aiRebuild() const noexcept { return aiRebuild_; }
    // Empty when at least one stem of the open folder can be AI-rebuilt with the pack; otherwise the plain-English reason.
    std::string aiRebuildProblem() const;
    // Labels of the stems the AI Rebuild would handle with the current pack ("Vocals (Vocals)", "Strings (Orchestral)").
    std::vector<std::string> aiRebuildTargets() const;
    // Where to look for the pack (empty = the default search, see neural::findPackDir).
    void setAiPackDir(const std::string& utf8Dir) { aiPackDir_ = utf8Dir; }
    // Use these models instead of the pack on disk (tests). Every recipe counts as available.
    void setAiLoader(neural::ModelLoader loader) { aiLoader_ = std::move(loader); }

    // Start a background render (no-op if already queued, running or ready for this song). Renders run one at a
    // time by default: a full-song render needs several GB of memory, so Deep waits for Gentle unless
    // setParallelRenders(2) allows both at once.
    void startRender(clean::Preset p);
    void setParallelRenders(int n) noexcept { parallel_ = n < 1 ? 1 : n; }
    // Adopt finished renders. Returns true if anything changed (new track published, failure recorded).
    bool poll();
    // Test helper: block until no render is running (or timeout). Calls poll().
    bool waitForRenders(double timeoutSeconds);

    const SongView& song() const noexcept { return song_; }
    // The audio BEFORE plays (whole song, or the focused stem), shared with the restoration workspace.
    std::shared_ptr<const AudioBuffer> originalAudio() const noexcept { return original_; }
    // Changes every time BEFORE changes (open, close, stem focus): the restoration workspace resets on a new value.
    std::uint64_t songSerial() const noexcept { return serial_; }
    RenderView render(clean::Preset p) const;
    const Track* track(Slot s) const noexcept;
    const Overview* overview(Slot s) const noexcept;
    const Overview* removedOverview(clean::Preset p) const noexcept;

    // Writes <song>_<PRESET>_CLEAN.wav (32-bit float), <song>_<PRESET>_CLEAN_DIFFERENCE.wav and the report
    // (.json + .txt) next to the song, or into 'folder' when given. Returns the written paths.
    std::expected<std::vector<std::string>, std::string> exportResult(clean::Preset p, const std::string& folderUtf8 = {}) const;

private:
    struct Job;
    struct Lane {
        std::shared_ptr<Job> job;
        std::unique_ptr<Track> track;
        std::unique_ptr<Overview> overview, removed;
        RenderView view;
    };
    Lane& lane(clean::Preset p) { return p == clean::Preset::GentleClean ? gentle_ : deep_; }
    const Lane& lane(clean::Preset p) const { return p == clean::Preset::GentleClean ? gentle_ : deep_; }
    void resetLanes();
    void launch(clean::Preset p);
    int running() const noexcept;
    void startQueued();
    static void runStemJob(Job& job);
    void adoptLane(clean::Preset p, AudioBuffer out); // build track, overviews and removed level against original_
    void setOriginal(std::shared_ptr<const AudioBuffer> a);

    PlaybackEngine& engine_;
    SongView song_;
    std::shared_ptr<const AudioBuffer> original_;
    std::uint64_t serial_ = 0;
    std::unique_ptr<Track> originalTrack_;
    std::unique_ptr<Overview> originalOverview_;
    Lane gentle_, deep_;
    int parallel_ = 1;

    bool stemMode_ = false;
    std::string stemFolder_;
    std::string stemMixPath_;          // empty = no full mix in the folder
    std::vector<StemRow> stemRows_;
    std::shared_ptr<const AudioBuffer> wholeSong_; // BEFORE of the whole song (mix or stem sum)
    std::string rebuiltPath_[2];       // REBUILT_MIX per preset
    std::vector<std::string> written_[2]; // files a stem render wrote
    int focus_ = -1;

    struct AiCache;
    std::vector<const neural::Recipe*> availableRecipes() const;
    bool aiRebuild_ = false;
    std::string aiPackDir_;
    neural::ModelLoader aiLoader_;
    std::shared_ptr<AiCache> aiCache_;
};

} // namespace cw::studio
