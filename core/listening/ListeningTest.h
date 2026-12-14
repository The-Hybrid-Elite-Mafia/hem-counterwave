#pragma once
// HEM CounterWave listening laboratory (spec Section 16, phase W).
//
// Blind listening tests run by the program, never by the person reporting them:
//   * ABX discrimination (can the listener hear a difference at all?), one-sided binomial test;
//   * blinded PREFERENCE (which of two sounds better, or "no difference"), two-sided sign test, with artifact notes;
//   * MUSHRA-style rating (ITU-R BS.1534 layout: open reference, hidden reference, low-pass anchor, candidates rated
//     0-100), with the BS.1534-3 post-screening rule for the hidden reference.
// The program draws the hidden assignments from a seed, plays stimuli level-matched (BS.1770 loudness over the
// excerpts) and sample-aligned (same song position), records every answer once (no edits), and reveals the mapping
// only in the exported results. For real Suno songs there is no clean original: the reference is the user's file and
// the result is a preference / audibility finding, never "recovered the original".
#include "core/audio/AudioBuffer.h"

#include <cstdint>
#include <expected>
#include <map>
#include <string>
#include <vector>

namespace cw::listening {

enum class Kind { Abx, Preference, Mushra };
const char* toString(Kind k) noexcept;

struct Stimulus {
    std::string id;          // "original", "restored", "gentle", "deep", "anchor_3k5"
    bool reference = false;  // the open / hidden reference (MUSHRA), stimulus A side for ABX
    bool anchor = false;     // low-pass anchor (MUSHRA)
    double gainDb = 0.0;     // level match applied at playback
};

struct Excerpt {
    double start = 0.0, end = 0.0; // seconds in the song
};

struct Config {
    Kind kind = Kind::Abx;
    std::vector<Stimulus> stimuli; // ABX / preference: exactly 2; MUSHRA: 3-12 with exactly one reference
    std::vector<Excerpt> excerpts;
    int repeats = 4;               // trials per excerpt
    std::uint64_t seed = 1;
    std::string listener = "anonymous";
    std::string material;          // song name
    bool cleanOriginalAvailable = false;
};

struct Trial {
    int index = 0, excerpt = 0;
    std::vector<int> order; // ABX: stimulus played as A, as B. Preference: as 1, as 2. MUSHRA: stimulus at each slider.
    int x = -1;             // ABX: stimulus played as X
    bool answered = false;
    int choice = -1;        // ABX: 0 = X is A, 1 = X is B. Preference: 0 = first, 1 = second, 2 = no difference.
    std::vector<double> scores; // MUSHRA: per slider position, 0-100
    std::string note;       // artifact annotation (free text)
    double seconds = 0.0;   // time taken to answer
};

struct MushraScore {
    std::string id;
    double mean = 0.0, ci95 = 0.0;
    int n = 0;
};

struct Results {
    Kind kind = Kind::Abx;
    int trials = 0, answered = 0;
    bool complete = false;
    // ABX
    int abxCorrect = 0;
    double abxPValue = 1.0;  // P(at least this many correct by guessing)
    // preference
    std::map<std::string, int> preferred;
    int noDifference = 0;
    double preferencePValue = 1.0; // two-sided sign test over the trials with a preference
    // MUSHRA
    std::vector<MushraScore> mushra;
    bool listenerExcluded = false;
    std::string exclusionReason;
    std::vector<std::string> findings; // plain English, drawn only from the numbers above
};

class Session {
public:
    static std::expected<Session, std::string> create(const Config& cfg);

    const Config& config() const noexcept { return cfg_; }
    const std::vector<Trial>& trials() const noexcept { return trials_; }
    int current() const noexcept { return current_; } // index of the next trial to answer; == trials().size() when done
    bool finished() const noexcept { return current_ >= static_cast<int>(trials_.size()); }

    // Which stimulus a button of the current trial plays (the hidden mapping, used only by the player).
    // ABX buttons "A", "B", "X"; preference "1", "2"; MUSHRA "REF" and "0".."n-1" (slider positions).
    std::expected<int, std::string> stimulusFor(const std::string& button) const;
    // Buttons the listener sees for the current trial.
    std::vector<std::string> buttons() const;

    // Answers are final: a trial cannot be answered twice and nothing can be edited afterwards.
    std::expected<void, std::string> answerAbx(int choice, const std::string& note = {}, double seconds = 0.0);
    std::expected<void, std::string> answerPreference(int choice, const std::string& note = {}, double seconds = 0.0);
    std::expected<void, std::string> answerMushra(const std::vector<double>& scores, const std::string& note = {}, double seconds = 0.0);

    Results results() const;

private:
    Config cfg_;
    std::vector<Trial> trials_;
    int current_ = 0;
};

// One-sided binomial tail with p = 0.5: P(X >= k) for n trials.
double binomialTailP(int k, int n);
// Gains (dB) that bring every stimulus to the loudness of stimuli[0] over the excerpts (BS.1770 integrated loudness of
// the excerpts joined). A stimulus too quiet to measure gets 0 dB.
std::vector<double> levelMatchGainsDb(const std::vector<const AudioBuffer*>& stimuli, const std::vector<Excerpt>& excerpts);
// BS.1534 low-pass anchor of a reference (default 3.5 kHz).
AudioBuffer makeAnchor(const AudioBuffer& reference, double cutoffHz = 3500.0);
// 'count' excerpts of 'len' seconds spread evenly over the song (skipping the first and last 5%).
std::vector<Excerpt> autoExcerpts(double songSeconds, int count, double len);

std::string toPlainText(const Results& r, const Config& cfg);
// Full record: config, every trial with its hidden mapping revealed, every answer, the results.
std::string toJson(const Session& s);
std::string trialsCsv(const Session& s);

} // namespace cw::listening
