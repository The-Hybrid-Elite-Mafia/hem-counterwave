#pragma once
// HEM CounterWave Studio - real-time playback engine (A/B listening transport).
//
// Pure C++ (no audio API): an audio device wrapper calls render() from its real-time callback,
// and the GUI thread controls it through atomics only.
//
// Real-time rules kept by render():
//   * no heap allocation, no locks, no system calls, no exceptions;
//   * unity gain: the BEFORE source at 0 dB monitor volume reproduces the source samples exactly (float);
//   * every discontinuity (source switch, seek, loop wrap, play/pause, end of song, a new BEFORE / output level) is
//     smoothed by a short linear crossfade or gain ramp, so switching what you hear never clicks.
//
// Track ownership contract: a Track published with publish() must stay alive and unchanged until it is
// unpublished AND the audio callback is known not to run (device stopped), or until the engine is destroyed.
// Publishing into an EMPTY slot is always safe while playing (that is how a finished render appears).
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cw::studio {

// Interleaved 32-bit float audio, what the device plays.
struct Track {
    int channels = 0;
    std::size_t frames = 0;
    double sampleRate = 0.0;
    std::vector<float> interleaved; // frames * channels
    float sample(std::size_t frame, int ch) const noexcept {
        return interleaved[frame * static_cast<std::size_t>(channels) + static_cast<std::size_t>(ch)];
    }
};

// What the listener hears.
enum class Source : int {
    Before = 0,       // the original song
    Gentle = 1,       // Gentle Clean result
    Deep = 2,         // Deep Clean result
    GentleRemoved = 3, // original - Gentle Clean  (exactly what Gentle took out)
    DeepRemoved = 4,   // original - Deep Clean
    Restored = 5,      // the restoration workspace's result (Continuum)
    RestoredDifference = 6, // original - restored (what the restoration removed or added)
    Solo = 7,          // one module's own residual (what that stage alone changed), with the listen boost
    Listen0 = 8,       // listening lab: blind stimuli. Each plays one slot with its own level-matching gain
    Listen1 = 9,       // (setListenSource), so the listener cannot tell them apart by label or level.
    Listen2 = 10,
    Listen3 = 11,
    Listen4 = 12,
    Listen5 = 13,
};
constexpr int kSourceCount = 14;
constexpr int kListenSources = 6;
inline Source listenSource(int i) noexcept { return static_cast<Source>(static_cast<int>(Source::Listen0) + i); }
const char* sourceLabel(Source s) noexcept;

// Track slots: 0 = original, 1 = gentle, 2 = deep, 3 = restored (restoration workspace), 4 = solo (one stage's residual),
// 5 = anchor (listening lab: low-pass anchor of the original).
enum class Slot : int { Original = 0, Gentle = 1, Deep = 2, Restored = 3, Solo = 4, Anchor = 5 };
constexpr int kSlotCount = 6;

struct MeterSnapshot {
    float peak[2] = {0.f, 0.f};   // linear peak of the last block per output channel
    float rms[2] = {0.f, 0.f};    // linear RMS of the last block
    std::uint64_t blocks = 0;     // render() calls so far
};

class PlaybackEngine {
public:
    PlaybackEngine();

    // ----- GUI thread -----
    void publish(Slot slot, const Track* track) noexcept;  // nullptr unpublishes
    const Track* published(Slot slot) const noexcept;
    bool sourceAvailable(Source s) const noexcept;

    void play() noexcept;
    void pause() noexcept;
    void stop() noexcept;                 // pause + rewind to 0
    bool isPlaying() const noexcept;      // true while playing or fading out
    void seekSeconds(double t) noexcept;
    void selectSource(Source s) noexcept; // ignored by render() until the source's tracks are published
    Source requestedSource() const noexcept;
    Source audibleSource() const noexcept;
    void setMonitorGainDb(double db) noexcept;    // default 0 dB (unity)
    void setRemovedBoostDb(double db) noexcept;   // listen boost for the "removed" sources only, default 0 dB
    void setInputGainDb(double db) noexcept;      // level of the BEFORE source only, default 0 dB (unity, bit-exact)
    void setOutputGainDb(double db) noexcept;     // level of every other source, default 0 dB (unity, bit-exact)
    // Listening lab: blind source i (0..kListenSources-1) plays 'slot' at 'gainDb' (times the output gain).
    void setListenSource(int i, Slot slot, double gainDb) noexcept;
    void setLoop(bool enabled, double startSeconds, double endSeconds) noexcept;
    double positionSeconds() const noexcept;
    double durationSeconds() const noexcept;
    MeterSnapshot meters() const noexcept;      // what leaves the program (after monitor volume)
    // INPUT meters: the original song at the play position, times the input gain, over the frames played in the
    // last block (zero while stopped). Independent of the monitor volume and of the source being heard.
    MeterSnapshot inputMeters() const noexcept;

    // Length of every click-free transition (default 10 ms).
    void setFadeMilliseconds(double ms) noexcept;

    // ----- audio thread -----
    // Fills 'frames' interleaved frames of 'outChannels' channels. Mono tracks feed both outputs;
    // tracks with more channels than the output are folded to the first outputs. Silence when nothing is published.
    void render(float* out, std::uint32_t frames, int outChannels) noexcept;

private:
    enum class Mode : int { Stopped, Playing, FadeOutPause, FadeOutSeek };

    // One output sample of a source at a frame, for output channel oc (mapped to a track channel).
    float sourceSample(Source s, std::size_t frame, int trackCh, const Track* const* t) const noexcept;
    // ls: the listen-source slots in force (the audio thread takes them once per block, so a GUI change can never
    // make it read a slot it did not check).
    static bool sourceReady(Source s, const Track* const* t, const int* ls) noexcept;
    static int slotOf(Source s, const int* ls) noexcept; // the track slot a source reads besides the original (0 = only the original)
    void publishMeters(const float* out, std::uint32_t frames, int outChannels) noexcept;

    std::atomic<const Track*> slots_[kSlotCount];

    // GUI -> audio requests
    std::atomic<int> requestedSource_{0};
    std::atomic<bool> wantPlay_{false};
    std::atomic<std::int64_t> seekRequest_{-1};
    std::atomic<float> monitorGain_{1.0f};
    std::atomic<float> removedGain_{1.0f};
    std::atomic<float> inputGain_{1.0f};
    std::atomic<float> outputGain_{1.0f};
    std::atomic<int> listenSlot_[kListenSources];
    std::atomic<float> listenGain_[kListenSources];
    int blockListenSlot_[kListenSources] = {};      // audio thread: taken once per block
    float blockListenGain_[kListenSources] = {};
    std::atomic<bool> loopOn_{false};
    std::atomic<std::int64_t> loopStart_{0}, loopEnd_{0};
    std::atomic<int> fadeLen_{480};

    // audio-thread state (mirrored to atomics for the GUI)
    Mode mode_ = Mode::Stopped;
    int current_ = 0;           // source being played
    int fadingFrom_ = -1;       // source being crossfaded out, -1 = none
    int xfadePos_ = 0;          // progress of the source crossfade
    float gain_ = 0.f;          // play/pause/seek ramp gain
    float inGainNow_ = 1.0f, outGainNow_ = 1.0f; // the BEFORE and output levels in force; they glide to a new setting while playing
    std::int64_t pendingSeek_ = -1;
    std::size_t pos_ = 0;
    std::atomic<std::size_t> posOut_{0};
    std::atomic<int> audibleOut_{0};
    std::atomic<bool> playingOut_{false};

    std::atomic<float> meterPeak_[2];
    std::atomic<float> meterRms_[2];
    std::atomic<float> inPeak_[2];
    std::atomic<float> inRms_[2];
    std::atomic<std::uint64_t> blocks_{0};
};

} // namespace cw::studio
