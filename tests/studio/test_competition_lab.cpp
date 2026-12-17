// COMPETITION LAB tab controller: runs the real competition (core/competition) from the studio in the background.
#include "apps/studio/CompetitionLabModel.h"
#include "tests/TestHarness.h"

#include <filesystem>
#include <thread>

using namespace cw;
using namespace cw::studio;

namespace {
std::filesystem::path tempDir(const char* name) {
    auto d = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(d);
    std::filesystem::create_directories(d);
    return d;
}
} // namespace

TEST(competition_lab_runs_the_real_contest_and_saves_its_files) {
    CompetitionLabModel m;
    CHECK(m.state() == CompetitionState::Idle);
    CHECK(m.result() == nullptr);
    CHECK(!m.exportResults("x").has_value()); // nothing to export before a run
    const auto dir = tempDir("cw_competition_lab");
    auto r = m.start(true, dir.string(), 2);
    CHECK(r.has_value());
    CHECK(m.running());
    CHECK(!m.start(true).has_value()); // one run at a time
    CHECK(m.stepsTotal() == CompetitionLabModel::stepsFor(compete::quickConfig()));
    CHECK(m.waitIdle(900.0));
    CHECK(m.state() == CompetitionState::Finished);
    const auto* res = m.result();
    CHECK(res != nullptr);
    if (!res) return;
    // the same contenders, trials and verdicts the core contest produces (nothing copied from an old table)
    const auto direct = [] {
        auto c = compete::quickConfig();
        c.trialsPerCell = 2;
        return compete::runGapContest(c);
    }();
    CHECK(res->gap.contenders.size() == direct.contenders.size());
    CHECK(res->gap.trials.size() == direct.trials.size());
    for (std::size_t i = 0; i < std::min(res->gap.contenders.size(), direct.contenders.size()); ++i) {
        CHECK(res->gap.contenders[i].id == direct.contenders[i].id);
        CHECK_NEAR(res->gap.contenders[i].pooledSnrDb, direct.contenders[i].pooledSnrDb, 1e-9); // deterministic seeds
    }
    CHECK(res->gap.verdict.winnerId == direct.verdict.winnerId);
    CHECK(!res->gap.verdict.text.empty() && !res->detect.verdict.text.empty());
    CHECK(!res->detect.contenders.empty());
    CHECK(res->seconds > 0.0);
    // files written like counterwave_cli compete
    CHECK(res->files.size() == 5u);
    for (const auto& f : res->files) CHECK(std::filesystem::exists(f) && std::filesystem::file_size(f) > 0);
    CHECK(std::filesystem::path(res->folder).parent_path() == dir);
    INFO("quick run (2 trials): %.1f s, gap verdict: %s", res->seconds, res->gap.verdict.text.c_str());
}

TEST(competition_lab_stop_keeps_nothing) {
    CompetitionLabModel m;
    CHECK(m.start(false).has_value()); // the full lab; stopped long before it ends
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    m.stop();
    CHECK(m.waitIdle(300.0));
    CHECK(m.state() == CompetitionState::Stopped);
    CHECK(m.result() == nullptr);
    // a new run can start after a stop, and destroying the model while running stops and joins the worker
    CHECK(m.start(true).has_value());
}
