#pragma once
// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// SPECTRAL SURGEON (rack module 13): repairs the boxes the user draws on the spectrogram. It never looks for anything
// itself: no box, no change.
//
// A box is a stretch of time and a stretch of frequency. Two tools:
//   TURN DOWN   every cell of the box that is clearly louder than what surrounds it is turned down to that level (up to
//               4.8 dB over it is left alone, from 9.5 dB over it comes right down); nothing is ever turned up and the
//               phase is kept. For a noise that lies on top of music that is still there.
//               The level comes from the same frequencies just before and just after the box, eased from one to the
//               other across it. A box longer than kLongBoxSec, or one with nothing usable on either side, takes it from
//               the frequencies just below and just above instead (a whistle or a hum line through a whole passage).
//               In a pause (a breath between two words) the bands around the box fall silent and the level falls with them.
//   REBUILD     every cell of the box that stands out like that is thrown away and made again from both sides: in every
//               frequency bin the notes are carried across by autoregressive interpolation of the bin's complex values (a
//               held tone comes back in phase with itself on both sides), and where that ends up quieter than the
//               surroundings, noise of the missing level fills it. For something that has to go entirely. A box of up to
//               20 ms (a tick) is filled as a gap in the wave itself, the way Impulse Zero repairs a click, and only the
//               box's band of that is used. Up to kLongBoxSec; a longer box is turned down instead, and the report says so.
//
// The published counterparts (docs/REPAIR_RESEARCH.md, item 21): "attenuate" and "replace / partials + noise" of a
// spectral repair tool, and least-squares AR interpolation run in sub-bands.
//
// Outside the box: nothing changes in time beyond a 3 ms ease at each end, and in frequency the change dies away within
// two bins of the transform, whose length follows the box (short and tall: short; long and flat: long).
// Not possible: bringing back a drum hit or a word that was under the noise. Nothing on either side knows it was there. That
// is why a noise under a singing voice only gets better when it is about as loud as the voice there: the voice moves from
// note to note inside the box, and what is taken out with the noise costs more than a quiet noise did.
#include "core/audio/AudioBuffer.h"
#include "core/engine/Engine.h"

#include <expected>
#include <string>
#include <vector>

namespace cw::surgeon {

enum class Tool : int { TurnDown = 0, Rebuild = 1 };
const char* toString(Tool t) noexcept; // "turn down" / "rebuild"

struct Box {
    double startSec = 0.0, endSec = 0.0;
    double loHz = 0.0, hiHz = 0.0;
    Tool tool = Tool::TurnDown;
    bool operator==(const Box&) const = default;
};

inline constexpr double kLongBoxSec = 4.0;
inline constexpr double kMinBoxSec = 0.002; // smaller boxes are a slip of the mouse
inline constexpr double kMinBoxHz = 20.0;

// The box as it can be used on a song of this length and rate (ends swapped if drawn backwards, clipped to the song and to
// half the sample rate), or why it cannot.
std::expected<Box, std::string> fitBox(Box b, double songSeconds, double sampleRate);

// "3.10-3.42,2300-3700,down" (seconds, Hz, down or rebuild; a missing tool means down): the form the command line uses.
std::expected<Box, std::string> parseBox(const std::string& text);

struct BoxReport {
    Box box;
    bool rebuilt = false;            // false: turned down
    std::string from;                // "both sides", "before", "after", "above and below"
    std::string why;                 // set when the box was left alone or got the other tool
    bool changed = false;
    std::size_t fftSize = 0;
    double changeDb = 0.0;           // level of the box's own band and time, after against before
};

// Repairs the boxes one after another. out has the shape of in.
std::expected<std::vector<BoxReport>, std::string> repairBoxes(const AudioBuffer& in, const std::vector<Box>& boxes, AudioBuffer& out);

// The part of a change (after - before, whole song) that lies inside the boxes: their time with the 3 ms ease, their band with
// the two bins the change dies away in. The safety checks credit it: that is what the user pointed at. A box is seen with the
// transform its repair used.
AudioBuffer insideBoxes(const AudioBuffer& change, const std::vector<Box>& boxes);

class SurgeonEngine final : public IEngine {
public:
    SurgeonEngine();
    void setBoxes(std::vector<Box> boxes) { boxes_ = std::move(boxes); }
    const std::vector<Box>& boxes() const noexcept { return boxes_; }

    EngineCapabilities capabilities() const override;
    std::expected<void, std::string> configure(double sampleRateHz, int channels) override;
    std::expected<void, std::string> setParameter(const std::string& id, double value) override;
    std::expected<double, std::string> parameter(const std::string& id) const override;
    bool bypassed() const override { return bypassed_; }
    void setBypassed(bool b) override { bypassed_ = b; }
    // One event per usable box, both channels, kind "box-turn-down" or "box-rebuild", band in loHz / hiHz.
    DetectionResult detect(const AudioBuffer& in) const override;
    std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved, AudioBuffer& out) const override;
    std::size_t latencySamples() const override { return 0; }
    void reset() override {}
    std::string serialize() const override;
    std::expected<void, std::string> deserialize(const std::string& state) override;

private:
    ParameterSet params_;
    std::vector<Box> boxes_;
    bool bypassed_ = true;
    double sampleRate_ = 0.0;
    int channels_ = 0;
};

} // namespace cw::surgeon
