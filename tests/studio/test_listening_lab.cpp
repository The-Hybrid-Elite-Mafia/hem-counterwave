// Phase W: the studio's listening lab plays blind, level-matched stimuli through the playback engine.
#include "apps/studio/ListeningLabModel.h"
#include "core/lab/DegradationLab.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <filesystem>

using namespace cw;
using namespace cw::studio;

TEST(listening_lab_runs_a_blind_abx_through_the_engine) {
    PlaybackEngine eng;
    StudioSession s(eng);
    RestorationModel m(s, eng);
    ListeningLabModel lab(s, eng, m);
    const auto dir = std::filesystem::temp_directory_path() / "cw_listening_lab";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    s.openBuffer(lab::makeCleanStereo(lab::Material::Mix, 48000.0, 40.0, 4), (dir / "song.wav").string(), "WAV", true);
    m.update();
    lab.update();
    // restored is not available before a restore, and the reason says so
    bool restoredBlocked = false;
    for (const auto& [id, why] : lab.availability())
        if (id == "restored") restoredBlocked = !why.empty();
    CHECK(restoredBlocked);
    ListeningSetup bad;
    CHECK(!lab.start(bad).has_value()); // original vs restored: no restore yet
    ListeningSetup st;
    st.stimuli = {"original", "anchor_3k5"};
    st.seed = 77;
    st.repeats = 2;
    CHECK(lab.start(st).has_value());
    CHECK(lab.running() && lab.session() != nullptr);
    const auto& cfg = lab.session()->config();
    CHECK(cfg.stimuli.size() == 2u && cfg.excerpts.size() == 3u && !cfg.cleanOriginalAvailable);
    CHECK(cfg.stimuli[1].gainDb > 0.0); // the low-passed anchor is quieter, so it is raised to match
    CHECK(!eng.isPlaying());           // nothing plays until a button is pressed
    // play X: the engine switches to the blind source of the hidden stimulus, inside the excerpt, looping
    CHECK(lab.play("X").has_value());
    const auto& t0 = lab.session()->trials()[0];
    CHECK(eng.requestedSource() == listenSource(t0.x));
    CHECK(eng.sourceAvailable(listenSource(0)) && eng.sourceAvailable(listenSource(1)));
    const auto& ex = cfg.excerpts[static_cast<std::size_t>(t0.excerpt)];
    std::vector<float> buf(512 * 2);
    for (int k = 0; k < 20; ++k) eng.render(buf.data(), 512, 2);
    CHECK(eng.positionSeconds() >= ex.start - 1e-6 && eng.positionSeconds() <= ex.end + 1e-6);
    CHECK(!lab.play("Q").has_value());
    // a listener who hears it every time
    while (lab.running()) {
        const auto& t = lab.session()->trials()[static_cast<std::size_t>(lab.session()->current())];
        CHECK(lab.answerAbx(t.x == t.order[0] ? 0 : 1).has_value());
    }
    CHECK(lab.finished());
    const auto r = lab.session()->results();
    CHECK(r.abxCorrect == 6 && r.complete);
    CHECK_NEAR(r.abxPValue, 1.0 / 64.0, 1e-12);
    auto files = lab.exportResults();
    CHECK(files.has_value() && files->size() == 3u);
    if (files)
        for (const auto& f : *files) CHECK(std::filesystem::exists(f));
    // a new song drops the test
    s.openBuffer(lab::makeCleanStereo(lab::Material::Mix, 48000.0, 5.0, 5), (dir / "other.wav").string(), "WAV", true);
    lab.update();
    CHECK(!lab.running() && !lab.finished() && lab.session() == nullptr);
    CHECK(!eng.sourceAvailable(listenSource(1)) || eng.published(Slot::Anchor) == nullptr);
}
