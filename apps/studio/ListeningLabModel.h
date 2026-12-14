#pragma once
// HEM CounterWave Studio - listening lab controller (spec Section 16, phase W). No GUI code; covered by studio_tests.
//
// Runs a blind listening test on the song that is open: ABX (original vs restored), blinded preference, or a
// MUSHRA-style rating with hidden reference and 3.5 kHz anchor. Stimuli are the tracks the studio already holds
// (original, restored, gentle, deep) plus the anchor; each plays through its own blind source of the PlaybackEngine
// at a level-matched gain, at the same song position (sample-aligned switching), looping the trial's excerpt.
// Labels are hidden from the listener until the test is finished and exported.
#include "apps/studio/PlaybackEngine.h"
#include "apps/studio/RestorationModel.h"
#include "apps/studio/StudioSession.h"
#include "core/listening/ListeningTest.h"

#include <chrono>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cw::studio {

struct ListeningSetup {
    listening::Kind kind = listening::Kind::Abx;
    // stimulus ids to include: "original", "restored", "gentle", "deep", "anchor_3k5" (the original low-passed at 3.5 kHz:
    // a listener check; MUSHRA adds it by itself)
    std::vector<std::string> stimuli{"original", "restored"};
    bool useLoop = false;            // excerpt = the given loop region; otherwise 3 automatic 10 s excerpts
    double loopStart = 0.0, loopEnd = 0.0;
    int repeats = 4;
    std::string listener = "listener";
    std::uint64_t seed = 0;          // 0 = from the clock (the operator does not choose the hidden assignments)
};

class ListeningLabModel {
public:
    ListeningLabModel(StudioSession& session, PlaybackEngine& engine, RestorationModel& model);
    ~ListeningLabModel();
    ListeningLabModel(const ListeningLabModel&) = delete;
    ListeningLabModel& operator=(const ListeningLabModel&) = delete;

    // Stimuli that can be used right now, with a reason for the ones that cannot.
    std::vector<std::pair<std::string, std::string>> availability() const; // id -> "" (ok) or why not
    std::expected<void, std::string> start(const ListeningSetup& setup);
    void abort();                       // stops the test, nothing is saved
    bool running() const noexcept { return session_.has_value() && !session_->finished(); }
    bool finished() const noexcept { return session_.has_value() && session_->finished(); }
    const listening::Session* session() const noexcept { return session_ ? &*session_ : nullptr; }

    // Play what a button of the current trial plays (loops the trial's excerpt). Remembers the last button pressed.
    std::expected<void, std::string> play(const std::string& button);
    const std::string& lastButton() const noexcept { return lastButton_; }
    std::expected<void, std::string> answerAbx(int choice, const std::string& note = {});
    std::expected<void, std::string> answerPreference(int choice, const std::string& note = {});
    std::expected<void, std::string> answerMushra(const std::vector<double>& scores, const std::string& note = {});

    // Writes <song>_LISTENING_<kind>_<seed>.json / .csv / .txt next to the song (or into folderUtf8). Finished tests only.
    std::expected<std::vector<std::string>, std::string> exportResults(const std::string& folderUtf8 = {}) const;
    void update(); // call once per frame: drops the test when another song is opened

private:
    void enterTrial();
    std::expected<Slot, std::string> slotFor(const std::string& id) const;

    StudioSession& session_ref_;
    PlaybackEngine& engine_;
    RestorationModel& model_;
    std::optional<listening::Session> session_;
    std::unique_ptr<Track> anchor_;
    std::uint64_t serial_ = ~0ull;
    std::string lastButton_;
    std::chrono::steady_clock::time_point trialStart_ = std::chrono::steady_clock::now();
};

} // namespace cw::studio
