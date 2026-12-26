// Phase U: restoration workspace model (27-module rack, analyze / plan / restore / validate / assistant / export).
#include "apps/studio/Media.h"
#include "apps/studio/RestorationModel.h"
#include "core/lab/DegradationLab.h"
#include "core/validation/Validation.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <chrono>
#include <iterator>
#include <set>
#include <thread>

using namespace cw;
using namespace cw::studio;

namespace {
constexpr double kFs = 48000.0;

AudioBuffer cleanSong(std::uint64_t seed = 21) { return lab::makeCleanStereo(lab::Material::Mix, kFs, 5.0, seed); }

AudioBuffer clickySong(std::uint64_t seed = 21) {
    AudioBuffer x = cleanSong(seed);
    lab::ClickSpec cs;
    cs.clicksPerSecond = 3.0;
    lab::injectClicks(x, cs, seed + 1);
    return x;
}

std::filesystem::path tempDir(const char* name) {
    auto d = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(d);
    std::filesystem::create_directories(d);
    return d;
}
} // namespace

TEST(restoration_rack_is_honest_and_complete) {
    CHECK(rack().size() == 27u);
    std::set<std::string> slots;
    int notBuilt = 0, off = 0;
    for (int i = 0; i < kRackSize; ++i) {
        const auto& m = rack()[static_cast<std::size_t>(i)];
        CHECK(m.number == i + 1);
        CHECK(std::string(m.name).size() > 0 && std::string(m.role).size() > 0);
        if (m.kind == ModuleKind::Engine) {
            const bool real = std::any_of(std::begin(continuum::kSlots), std::end(continuum::kSlots), [&](const char* k) { return std::string(k) == m.slot; });
            CHECK(real); // every engine module drives a real Continuum slot
            slots.insert(m.slot);
        }
        notBuilt += m.kind == ModuleKind::NotBuilt;
        if (m.kind == ModuleKind::Off) { // switched off by the owner: says so, says it is not fixed, and reaches no slot
            ++off;
            CHECK(std::string(m.slot).empty() && std::string(m.role).find("not fixed") != std::string::npos);
            CHECK(std::any_of(std::begin(continuum::kOffModules), std::end(continuum::kOffModules), [&](const auto& o) { return std::string(o.name) == m.name; }));
        }
    }
    CHECK(slots.size() == 16u); // every Continuum engine slot is on the rack (v1.2.0: + transient 15; v1.3.0: + comb 19, glue 26; repairs-clean-start: + surgeon 13, alias 18, dropout 20)
    CHECK(off == static_cast<int>(std::size(continuum::kOffModules)) && off == 2); // repairs-clean-start: 04 (Fizz Eraser, parked), 14 (Space Reclaim, dropped)
    CHECK(slots.size() == std::size(continuum::kSlots));
    CHECK(notBuilt == 4); // v1.3.0: 19 (Comb Guard) and 26 (Glue Bus) are built; repairs-clean-start: 13 (Spectral Surgeon), 18 (Alias Guard), 20 (Dynamic Integrity)
}

TEST(restoration_zero_state_and_controls) {
    PlaybackEngine eng;
    StudioSession s(eng);
    RestorationModel m(s, eng);
    s.openBuffer(clickySong(), "song.wav", "WAV", true);
    m.update();
    // importing never processes; everything starts at zero
    CHECK(m.state() == WorkState::Idle && !m.busy());
    for (int n = 1; n <= kRackSize; ++n) CHECK(!m.module(n).power && m.module(n).strengthPct == 0.0);
    CHECK(m.inputGainDb() == 0.0 && m.outputGainDb() == 0.0);
    for (int g = 0; g < kDnaGroups; ++g) CHECK(m.dnaGroup(static_cast<DnaGroup>(g)));
    const auto zs = m.settings();
    CHECK(zs.strength == 0.0);
    for (const auto& [slot, v] : zs.slotStrength) CHECK(v == 0.0);
    CHECK(zs.dna.overrides.disabled.empty());
    // modules that do not exist cannot be switched on; the ledger service is always on; generative needs permission
    CHECK(!m.setPower(12, true).has_value());
    CHECK(!m.setStrength(12, 50.0).has_value());
    CHECK(m.setPower(13, true).has_value() && m.settings().boxes.empty()); // Spectral Surgeon is real; without a box it has nothing to do
    CHECK(m.setPower(13, false).has_value());
    for (const int n : {4, 14}) { // Fizz Eraser and Space Reclaim are off in this version: no switch, no strength, no setting
        const auto p = m.setPower(n, true);
        CHECK(!p.has_value() && p.error().find("off in this version") != std::string::npos);
        CHECK(!m.setStrength(n, 50.0).has_value());
        CHECK(!m.module(n).power && m.module(n).strengthPct == 0.0);
    }
    CHECK(!m.settings().allowReverbReduction && !m.settings().slotStrength.count("dereverb") && !m.settings().slotStrength.count("defizz"));
    CHECK(m.setPower(15, true).has_value() && m.settings().allowTransientRepair); // Transient Forge is real and opt-in
    CHECK(m.setPower(15, false).has_value() && !m.settings().allowTransientRepair);
    CHECK(!m.setPower(25, true).has_value());
    CHECK(!m.setPower(6, true).has_value());
    m.setAllowGenerative(true);
    CHECK(m.setPower(6, true).has_value());
    // linked modules share one engine
    CHECK(m.setStrength(5, 40.0).has_value());
    CHECK(m.module(8).strengthPct == 40.0 && m.module(23).strengthPct == 40.0);
    CHECK(m.linkedModules(11) == std::vector<int>{21});
    CHECK(!m.setStrength(1, 120.0).has_value());
    // DNA groups switch criteria off in the settings
    m.setDnaGroup(DnaGroup::Effects, false);
    CHECK(m.settings().dna.overrides.disabled.count("distortion_texture") == 1);
    // presets
    CHECK(m.applyPreset("Deep (Continuum)").has_value());
    CHECK(m.deepSpectral() && m.module(1).power && m.module(5).power && m.module(7).power && m.masterPct() == 100.0);
    m.bypassAll();
    CHECK(!m.module(1).power && m.module(1).strengthPct == 100.0);
    CHECK(m.applyPreset("Zero state").has_value());
    CHECK(m.masterPct() == 0.0 && !m.deepSpectral());
    CHECK(!m.applyPreset("nonsense").has_value());
}

TEST(restoration_full_workflow_on_clicks) {
    PlaybackEngine eng;
    StudioSession s(eng);
    RestorationModel m(s, eng);
    const AudioBuffer clean = cleanSong();
    const AudioBuffer dirty = clickySong();
    s.openBuffer(dirty, (tempDir("cw_restoration_model") / "song.wav").string(), "WAV", true);
    m.update();
    CHECK(!m.startRestore().has_value()); // no analysis yet
    CHECK(m.startAnalyze().has_value());
    CHECK(m.waitIdle(300.0));
    CHECK(m.state() == WorkState::Analyzed);
    CHECK(m.plan() != nullptr);
    bool sawClicks = false;
    for (const auto& l : m.planLines())
        if (l.slot == "declick") {
            sawClicks = l.proposed && !l.modules.empty() && l.modules.front() == 1;
        }
    CHECK(sawClicks);
    CHECK(m.loudness(false).valid);
    // zero state: restore refuses until something is switched on
    CHECK(!m.startRestore().has_value());
    // the assistant measures, then proposes only what it found
    CHECK(m.diagnose("there is clicking and popping").has_value());
    CHECK(m.diagnosis() != nullptr);
    CHECK(m.applyDiagnosis().has_value());
    CHECK(m.module(1).power && m.module(1).strengthPct == 100.0 && m.masterPct() == 100.0);
    CHECK(m.planLineApproved("declick"));
    CHECK(m.startRestore().has_value());
    CHECK(m.waitIdle(300.0));
    CHECK(m.state() == WorkState::Restored);
    CHECK(m.restoredTrack() != nullptr && m.differenceOverview() != nullptr);
    CHECK(eng.sourceAvailable(Source::Restored) && eng.sourceAvailable(Source::RestoredDifference));
    const double before = validation::sdrDb(clean, dirty);
    const double after = validation::sdrDb(clean, m.result()->restored);
    CHECK(after > before + 1.0);
    CHECK(m.removedDbReSong() < -20.0);
    CHECK(m.loudness(true).valid);
    const double fullChange = m.removedDbReSong();
    // solo: hear only what the click module changed
    CHECK(m.hasStage(1));
    CHECK(!m.hasStage(10));
    CHECK(m.setSolo(1).has_value());
    CHECK(eng.sourceAvailable(Source::Solo) && m.solo() == 1);
    CHECK(!m.setSolo(10).has_value());
    CHECK(m.setSolo(0).has_value());
    // the RESULT page is worked out once with the restore, not again every time the screen is drawn; word for word the same
    {
        const std::string fresh = continuum::toPlainText(*m.result()) + residual::toPlainText(*m.result()->ledger);
        const auto t0 = std::chrono::steady_clock::now();
        bool same = true;
        for (int i = 0; i < 60; ++i) same = same && m.resultText() == fresh; // one second of a moving screen
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(same);
        CHECK(took < 0.1);
        INFO("RESULT page: %zu letters, 60 times in %.4f s", fresh.size(), took);
    }
    // validation of the real result
    CHECK(m.startValidate().has_value());
    CHECK(m.waitIdle(300.0));
    CHECK(m.validationReport() != nullptr);
    // half strength changes less
    for (int n : {1, 2, 3, 4, 7, 9, 10, 17}) (void)m.setStrength(n, 50.0); // every module the assistant may have switched on
    CHECK(m.startRestore().has_value());
    CHECK(m.waitIdle(300.0));
    if (!(m.removedDbReSong() < fullChange - 3.0)) INFO("full %.2f half %.2f\n%s", fullChange, m.removedDbReSong(), m.resultText().c_str());
    CHECK(m.removedDbReSong() < fullChange - 3.0);
    const double halfChange = m.removedDbReSong();
    // undo / redo walk back through the restores; past the first one you hear the original again
    CHECK(m.versionCount() == 2 && m.currentVersion() == 1);
    CHECK(m.canUndo() && !m.canRedo());
    CHECK(m.undo().has_value());
    CHECK(m.currentVersion() == 0 && m.removedDbReSong() == fullChange && m.module(1).strengthPct == 100.0);
    CHECK(m.spectrum(SpectrumKind::Restored) != nullptr && m.spectrum(SpectrumKind::Difference) != nullptr);
    CHECK(m.undo().has_value());
    CHECK(m.currentVersion() == -1 && m.result() == nullptr && !eng.sourceAvailable(Source::Restored));
    CHECK(m.state() == WorkState::Analyzed && m.spectrum(SpectrumKind::Restored) == nullptr);
    CHECK(!m.undo().has_value());
    CHECK(m.redo().has_value() && m.redo().has_value());
    CHECK(m.currentVersion() == 1 && m.removedDbReSong() == halfChange && m.module(1).strengthPct == 50.0);
    CHECK(eng.sourceAvailable(Source::Restored) && !m.canRedo());
    // the original's spectrogram arrives in the background and never changes the song
    for (int k = 0; k < 2000 && m.spectrumPending(); ++k) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); m.update(); }
    CHECK(m.spectrum(SpectrumKind::Original) != nullptr);
    // export: restored, difference and reports, never the original
    const auto out = tempDir("cw_restoration_export");
    auto files = m.exportAll(out.string());
    CHECK(files.has_value() && files->size() == 4u);
    if (files)
        for (const auto& f : *files) CHECK(std::filesystem::exists(f));
    // a new song resets everything to zero
    s.openBuffer(cleanSong(5), "other.wav", "WAV", true);
    m.update();
    CHECK(m.state() == WorkState::Idle && m.plan() == nullptr && m.restoredTrack() == nullptr);
    CHECK(!m.module(1).power && m.masterPct() == 0.0);
    CHECK(!eng.sourceAvailable(Source::Restored));
}

TEST(restoration_auto_restore_one_press) {
    PlaybackEngine eng;
    StudioSession s(eng);
    RestorationModel m(s, eng);
    CHECK(!m.startAuto().has_value()); // no song
    const AudioBuffer clean = cleanSong();
    const AudioBuffer dirty = clickySong();
    const auto dir = tempDir("cw_restoration_auto");
    s.openBuffer(dirty, (dir / "song.wav").string(), "WAV", true);
    m.update();
    CHECK(m.autoStep() == AutoStep::Off);
    // one press: analyze -> approve -> restore -> validate -> export, with no other call
    CHECK(m.startAuto().has_value());
    CHECK(m.autoRunning() && m.autoStep() == AutoStep::Analyzing);
    CHECK(!m.startAuto().has_value()); // a second press while running is refused
    CHECK(m.waitIdle(600.0));
    if (m.autoStep() != AutoStep::Done) INFO("auto ended in step %d: %s", static_cast<int>(m.autoStep()), m.autoText().c_str());
    CHECK(m.autoStep() == AutoStep::Done);
    CHECK(m.planLineApproved("declick"));
    CHECK(m.masterPct() == 100.0);
    CHECK(m.result() != nullptr && m.validationReport() != nullptr);
    CHECK(validation::sdrDb(clean, m.result()->restored) > validation::sdrDb(clean, dirty) + 1.0);
    CHECK(!m.autoFiles().empty());
    bool restoredWritten = false;
    for (const auto& f : m.autoFiles()) {
        CHECK(std::filesystem::exists(cw::studio::pathFromUtf8(f)));
        if (f.find("_RESTORED.wav") != std::string::npos) restoredWritten = true;
    }
    CHECK(restoredWritten);
    CHECK(m.autoText().find("Done. ") == 0 && m.autoText().find("repairs kept") != std::string::npos);
    // what the start screen says: what was fixed, and the name of the file that is really there
    {
        const Summary sum = m.summary();
        INFO("%s | %s | %s | %s", sum.headline.c_str(), sum.detail.c_str(), sum.file.c_str(), sum.warning.c_str());
        CHECK(sum.ready && sum.saved);
        CHECK(sum.headline.find("click") != std::string::npos || sum.detail.find("click") != std::string::npos);
        const std::string name = m.version(m.currentVersion())->savedAs;
        CHECK(!name.empty() && sum.file.size() > name.size() && sum.file.compare(sum.file.size() - name.size(), name.size(), name) == 0);
        CHECK(std::filesystem::exists(dir / pathFromUtf8(name)));
        CHECK(sum.file.find(sum.nothingToHear ? "A new file was saved anyway: " : "New file: ") == 0);
        CHECK(sum.warning == validation::warningText(*m.validationReport()) && sum.spots.size() == m.validationReport()->spots.size());
        // BEFORE and AFTER at the same loudness: the louder one is turned down by the difference, never up; the advanced screen's own levels come back
        const double lb = m.loudness(false).lufs, la = m.loudness(true).lufs;
        CHECK(std::fabs((lb + m.matchedDb(false)) - (la + m.matchedDb(true))) < 0.05); // under 0.05 dB apart both play untouched
        CHECK(m.matchedDb(false) <= 0.0 && m.matchedDb(true) <= 0.0 && std::max(m.matchedDb(false), m.matchedDb(true)) == 0.0);
        // going back to the original: the text follows, and says nothing about a file
        CHECK(m.undo().has_value());
        CHECK(!m.summary().saved);
        CHECK(m.redo().has_value());
        CHECK(m.summary().file == sum.file);
        // a scan of its own afterwards is not an AUTO run any more
        CHECK(m.startAnalyze().has_value());
        CHECK(m.autoStep() == AutoStep::Off);
        m.update();
        CHECK(m.progress().running);
        CHECK(m.waitIdle(600.0));
        CHECK(!m.progress().running);
    }

    // stop: requested during the scan, the run ends after it with nothing restored or exported
    StudioSession s2(eng);
    RestorationModel m2(s2, eng);
    s2.openBuffer(dirty, (dir / "song2.wav").string(), "WAV", true);
    m2.update();
    CHECK(m2.startAuto().has_value());
    CHECK(!m2.autoStopping());
    m2.stopAuto();
    CHECK(m2.autoStopping());
    CHECK(m2.waitIdle(600.0));
    CHECK(m2.autoStep() == AutoStep::Stopped);
    CHECK(m2.result() == nullptr && m2.autoFiles().empty());

    // a clean song with nothing proposed is left untouched and nothing is written
    StudioSession s3(eng);
    RestorationModel m3(s3, eng);
    AudioBuffer silence(2, 48000 * 3, 48000.0);
    s3.openBuffer(silence, (dir / "silence.wav").string(), "WAV", true);
    m3.update();
    CHECK(m3.startAuto().has_value());
    CHECK(m3.waitIdle(600.0));
    if (m3.autoStep() != AutoStep::NothingToDo) INFO("silence auto ended in step %d: %s", static_cast<int>(m3.autoStep()), m3.autoText().c_str());
    CHECK(m3.autoStep() == AutoStep::NothingToDo);
    CHECK(m3.result() == nullptr && m3.autoFiles().empty());
    // ... and it says so in plain words, with whether a file was saved
    const Summary quiet = m3.summary();
    CHECK(quiet.ready && quiet.nothingToHear && !quiet.saved);
    CHECK(quiet.headline == "This song was already clean.");
    CHECK(quiet.detail.find("You probably won't hear a difference.") == 0);
    CHECK(quiet.file == "No new file was saved. Your song is as it was.");
    CHECK(quiet.warning.empty() && quiet.spots.empty());
}

TEST(restoration_time_left_is_only_said_when_it_is_known) {
    CHECK(timeLeftText(-1.0) == "working out the time");
    CHECK(timeLeftText(2.0) == "almost done");
    CHECK(timeLeftText(38.0) == "about 40 seconds left");
    CHECK(timeLeftText(62.0) == "about 1 minute left");
    CHECK(timeLeftText(125.0) == "about 2 minutes left");
    CHECK(timeLeftText(740.0) == "about 12 minutes left");
    // a real run: the bar only grows, the time is unknown at first, and once it is said it is a real number
    PlaybackEngine eng;
    StudioSession s(eng);
    RestorationModel m(s, eng);
    s.openBuffer(clickySong(), (tempDir("cw_restoration_time") / "song.wav").string(), "WAV", true);
    m.update();
    CHECK(!m.progress().running);
    CHECK(m.startAuto().has_value());
    m.update();
    CHECK(m.progress().running && m.progress().secondsLeft < 0.0);
    const auto t0 = std::chrono::steady_clock::now();
    double last = 0.0;
    int back = 0, said = 0;
    std::vector<std::pair<double, double>> guesses; // when, how much was left
    while (m.autoRunning()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        m.update();
        const Progress p = m.progress();
        if (!p.running) continue;
        back += p.share < last - 1e-9;
        last = std::max(last, p.share);
        CHECK(p.share >= 0.0 && p.share <= 1.0);
        if (p.secondsLeft >= 0.0) { ++said; guesses.emplace_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), p.secondsLeft); }
    }
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double mean = 0.0;
    for (const auto& [at, left] : guesses) mean += std::fabs(at + left - took) / took;
    INFO("%.1f s in all, last share %.2f, went back %d times, time said %d times, off by %.0f%% of the whole on average", took, last, back, said, guesses.empty() ? 0.0 : 100.0 * mean / static_cast<double>(guesses.size()));
    CHECK(back == 0);
    CHECK(last > 0.5);
}

TEST(restoration_opt_in_module_switched_on_after_the_scan_is_not_a_silent_no_op) {
    PlaybackEngine eng;
    StudioSession s(eng);
    RestorationModel m(s, eng);
    s.openBuffer(clickySong(31), (tempDir("cw_restoration_optin") / "song.wav").string(), "WAV", true);
    m.update();
    CHECK(m.startAnalyze().has_value()); // module 15 (TRANSIENT FORGE) is off: not scanned
    CHECK(m.waitIdle(300.0));
    CHECK(m.applyPreset("Clicks only").has_value());
    CHECK(m.setPower(15, true).has_value());
    CHECK(m.setStrength(15, 100.0).has_value());
    const auto r = m.startRestore();
    CHECK(!r.has_value());
    CHECK(!r.has_value() && r.error().find("15 TRANSIENT FORGE") != std::string::npos && r.error().find("ANALYZE again") != std::string::npos);
    // analyze again with it on: it is scanned now, so RESTORE runs (it may or may not find a smeared hit)
    CHECK(m.startAnalyze().has_value());
    CHECK(m.waitIdle(300.0));
    bool scanned = false;
    for (const auto& a : m.plan()->actions)
        if (a.id == "transient") scanned = a.abstainReason.rfind("off unless", 0) != 0;
    CHECK(scanned);
    CHECK(m.startRestore().has_value());
    CHECK(m.waitIdle(300.0));
    CHECK(m.state() == WorkState::Restored);
}
