// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// SPECTRAL SURGERY tab: what the mouse does to a box, the finer picture of a zoomed-in view, and the boxes in the app's model.
#include "apps/studio/BoxEditor.h"
#include "apps/studio/RestorationModel.h"
#include "tests/TestHarness.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <thread>

using namespace cw;
using namespace cw::studio;
using surgeon::Box;
using surgeon::Tool;

namespace {
BoxCanvas canvas() {
    BoxCanvas c;
    c.x0 = 100.0f; c.x1 = 1100.0f; c.y0 = 50.0f; c.y1 = 450.0f;
    c.viewStart = 10.0; c.viewLen = 5.0; c.fLo = 30.0; c.fHi = 24000.0; c.songSeconds = 60.0;
    return c;
}

// 6 s of a held tone and its overtones, with a beep from 3.0 to 3.4 s at 2.5 kHz
AudioBuffer beepSong(bool beep) {
    const double fs = 48000.0;
    AudioBuffer x(2, static_cast<std::size_t>(6.0 * fs), fs);
    for (std::size_t i = 0; i < x.frames(); ++i) {
        const double t = static_cast<double>(i) / fs;
        double v = 0.0;
        for (int h = 1; h < 20; ++h) v += 0.1 / h * std::sin(2.0 * std::numbers::pi * 220.0 * h * t + h);
        if (beep && t >= 3.0 && t < 3.4) v += 0.05 * std::min({1.0, (t - 3.0) / 0.01, (3.4 - t) / 0.01}) * std::sin(2.0 * std::numbers::pi * 2500.0 * t);
        x.channel(0)[i] = x.channel(1)[i] = v;
    }
    return x;
}

double errDb(const AudioBuffer& a, const AudioBuffer& b) {
    double e = 0.0;
    for (std::size_t i = 0; i < a.frames(); ++i) e += (a.channel(0)[i] - b.channel(0)[i]) * (a.channel(0)[i] - b.channel(0)[i]);
    return 10.0 * std::log10(std::max(e, 1e-300));
}
} // namespace

TEST(box_editor_reads_time_and_frequency_off_the_picture) {
    const auto c = canvas();
    CHECK_NEAR(c.timeAt(600.0f), 12.5, 1e-9);
    CHECK_NEAR(c.xOf(12.5), 600.0, 1e-3);
    for (double hz : {40.0, 440.0, 3000.0, 15000.0}) CHECK_NEAR(c.hzAt(c.yOf(hz)) / hz, 1.0, 1e-3);
    CHECK(c.hzAt(450.0f) == 0.0 && c.hzAt(500.0f) == 0.0); // drawn to the bottom edge: all the way down
    CHECK(c.hzAt(50.0f) == 24000.0 && c.hzAt(0.0f) == 24000.0);
    CHECK(c.yOf(0.0) == 450.0f);
}

TEST(box_editor_draws_moves_and_resizes) {
    const auto c = canvas();
    const Box seed{0.0, 0.0, 0.0, 0.0, Tool::Rebuild};
    // drawn in any direction: the same box, with the tool that was picked
    const Box a = dragBox(c, seed, kGrabNew, 300.0f, 200.0f, 400.0f, 300.0f), b = dragBox(c, seed, kGrabNew, 400.0f, 300.0f, 300.0f, 200.0f);
    CHECK(a == b && a.tool == Tool::Rebuild);
    CHECK_NEAR(a.startSec, 11.0, 1e-6);
    CHECK_NEAR(a.endSec, 11.5, 1e-6);
    CHECK(a.loHz < a.hiHz);
    // the mouse left the picture: the box ends at its edge
    const Box out = dragBox(c, seed, kGrabNew, 300.0f, 200.0f, 5000.0f, 5000.0f);
    CHECK_NEAR(out.endSec, 15.0, 1e-6);
    CHECK(out.loHz == 0.0);
    // moved: same length, same height on the picture
    const Box m = dragBox(c, a, kGrabMove, 350.0f, 250.0f, 450.0f, 270.0f);
    CHECK_NEAR(m.startSec, 11.5, 1e-6);
    CHECK_NEAR(m.endSec - m.startSec, 0.5, 1e-9);
    CHECK_NEAR(c.yOf(m.loHz) - c.yOf(m.hiHz), 100.0, 0.01);
    CHECK_NEAR(c.yOf(m.hiHz), 220.0, 0.01);
    // moved only sideways: its frequencies stay exactly what they were
    const Box side = dragBox(c, a, kGrabMove, 350.0f, 250.0f, 450.0f, 250.0f);
    CHECK(side.loHz == a.loHz && side.hiHz == a.hiHz);
    // moved against the ceiling and the start of the song: it stops there and keeps its size
    BoxCanvas s = c;
    s.viewStart = 0.0;
    const Box low{0.2, 0.6, 1000.0, 2000.0, Tool::TurnDown};
    const Box st = dragBox(s, low, kGrabMove, 600.0f, 250.0f, 100.0f, 50.0f);
    CHECK_NEAR(st.startSec, 0.0, 1e-9);
    CHECK_NEAR(st.endSec, 0.4, 1e-9);
    CHECK_NEAR(st.hiHz, 24000.0, 1.0);
    CHECK_NEAR(st.hiHz / st.loHz, 2.0, 0.01);
    // resized; pulled past the other edge it turns round instead of vanishing
    const Box wide = dragBox(c, a, kGrabRight, 400.0f, 250.0f, 500.0f, 250.0f);
    CHECK(wide.startSec == a.startSec && wide.loHz == a.loHz && wide.hiHz == a.hiHz);
    CHECK_NEAR(wide.endSec, 12.0, 1e-6);
    const Box turned = dragBox(c, a, kGrabRight, 400.0f, 250.0f, 200.0f, 250.0f);
    CHECK_NEAR(turned.startSec, 10.5, 1e-6);
    CHECK_NEAR(turned.endSec, 11.0, 1e-6);
    const Box corner = dragBox(c, a, kGrabLeft | kGrabBottom, 300.0f, 300.0f, 250.0f, 350.0f);
    CHECK_NEAR(corner.startSec, 10.75, 1e-6);
    CHECK(corner.loHz < a.loHz && corner.hiHz == a.hiHz && corner.endSec == a.endSec);
}

TEST(box_editor_finds_the_box_under_the_mouse) {
    const auto c = canvas();
    const Box big = dragBox(c, {}, kGrabNew, 200.0f, 100.0f, 800.0f, 400.0f), small = dragBox(c, {}, kGrabNew, 400.0f, 200.0f, 500.0f, 300.0f);
    const std::vector<Box> v{big, small};
    CHECK(hitBox(c, v, -1, 900.0f, 200.0f, 6.0f).index == -1 && hitBox(c, v, -1, 900.0f, 200.0f, 6.0f).grab == kGrabNew);
    CHECK(hitBox(c, v, -1, 250.0f, 150.0f, 6.0f).index == 0);
    CHECK(hitBox(c, v, -1, 450.0f, 250.0f, 6.0f).index == 1); // the smaller one lies on top
    CHECK(hitBox(c, v, 0, 450.0f, 250.0f, 6.0f).index == 0);  // unless the bigger one is in hand
    CHECK(hitBox(c, v, 1, 401.0f, 250.0f, 6.0f).grab == kGrabLeft);
    CHECK(hitBox(c, v, 1, 504.0f, 250.0f, 6.0f).grab == kGrabRight); // a little outside counts too
    CHECK(hitBox(c, v, 1, 401.0f, 201.0f, 6.0f).grab == (kGrabLeft | kGrabTop));
    CHECK(hitBox(c, v, 1, 450.0f, 299.0f, 6.0f).grab == kGrabBottom);
    CHECK(hitBox(c, v, 1, 450.0f, 250.0f, 6.0f).grab == kGrabMove);
    // a tiny box can be hit, and moved by its middle
    const std::vector<Box> tiny{dragBox(c, {}, kGrabNew, 600.0f, 200.0f, 602.0f, 300.0f)};
    CHECK(hitBox(c, tiny, -1, 604.0f, 250.0f, 6.0f).index == 0);
    CHECK(hitBox(c, tiny, 0, 601.0f, 250.0f, 6.0f).grab == kGrabMove);
}

TEST(spectrum_stretch_shows_the_same_levels_finer) {
    const AudioBuffer x = beepSong(true);
    const auto fine = computeSpectrumStretch(x, nullptr, 2.8, 0.9, 900, 320);
    CHECK(fine.valid() && fine.cols == 900 && fine.rows == 320);
    CHECK_NEAR(fine.startSec, 2.8, 1e-9);
    CHECK_NEAR(fine.seconds, 0.9, 1e-9);
    const int row = fine.rowOfHz(2500.0);
    const auto level = [&](double t) {
        float m = -400.0f;
        for (int r = row - 2; r <= row + 2; ++r) m = std::max(m, fine.at(static_cast<int>((t - fine.startSec) / fine.colSeconds), r));
        return m;
    };
    const double want = 20.0 * std::log10(0.05);
    CHECK(level(3.2) > want - 1.6 && level(3.2) < want + 0.6); // the beep at its level (Hann scalloping up to 1.4 dB)
    CHECK(level(2.95) < want - 10.0 && level(3.45) < want - 10.0); // and gone 50 ms outside it, down to the music's overtone next to it (-15 dB)
    // clipped to the song, nothing for a stretch that is not in it, any length down to a few milliseconds
    CHECK_NEAR(computeSpectrumStretch(x, nullptr, 5.5, 3.0).seconds, 0.5, 1e-9);
    CHECK(!computeSpectrumStretch(x, nullptr, 7.0, 1.0).valid());
    CHECK(computeSpectrumStretch(x, nullptr, 3.0, 0.02).valid());
    CHECK(computeSpectrumStretch(x, nullptr, 0.0, 6.0, 40, 160).valid());
    // the difference of a song with itself is empty
    const auto none = computeSpectrumStretch(x, &x, 2.8, 0.9, 50, 100);
    CHECK(none.valid() && none.at(25, 50) <= kSpectrumFloorDb);
}

TEST(restoration_boxes_drawn_on_the_spectrogram_are_repaired) {
    PlaybackEngine eng;
    StudioSession s(eng);
    RestorationModel m(s, eng);
    const Box box{2.98, 3.42, 2300.0, 2700.0, Tool::TurnDown};
    CHECK(!m.addBox(box).has_value()); // no song yet
    const auto dir = std::filesystem::temp_directory_path() / "cw_surgeon_model";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const AudioBuffer clean = beepSong(false), dirty = beepSong(true);
    s.openBuffer(dirty, (dir / "song.wav").string(), "WAV", true);
    m.update();
    CHECK(m.boxes().empty() && !m.module(13).power);
    CHECK(m.startAnalyze().has_value());
    CHECK(!m.addBox(box).has_value()); // busy
    CHECK(m.waitIdle(600.0));
    // the first box switches the module on; nothing else of the rack moves
    const auto i = m.addBox(box);
    CHECK(i.has_value() && *i == 0);
    CHECK(m.module(13).power && m.module(13).strengthPct == 100.0 && m.masterPct() == 100.0);
    for (int n : {1, 5, 8, 14, 15, 17}) CHECK(!m.module(n).power);
    CHECK(m.settings().boxes.size() == 1u);
    bool line = false;
    for (const auto& l : m.planLines())
        if (l.slot == "surgeon") line = l.proposed && m.planLineApproved("surgeon") && l.amount == "1 box";
    CHECK(line);
    CHECK(m.startRestore().has_value());
    CHECK(m.waitIdle(600.0));
    CHECK(m.state() == WorkState::Restored);
    if (!m.result()) return;
    const double gain = errDb(clean, dirty) - errDb(clean, m.result()->restored);
    INFO("beep in a box: %.1f dB closer to the clean song", gain);
    CHECK(gain >= 10.0);
    // the zoomed-in picture of the restored song is measured in the background
    CHECK(m.spectrumDetail(SpectrumKind::Restored, 2.8, 0.9) == nullptr);
    const auto t0 = std::chrono::steady_clock::now();
    const SpectrumImage* d = nullptr;
    while (!d && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(120)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        m.update();
        d = m.spectrumDetail(SpectrumKind::Restored, 2.8, 0.9);
    }
    CHECK(d != nullptr && d->startSec <= 2.8 && d->startSec + d->seconds >= 3.7 - 1e-9);
    // a second box, restored again; undo brings back the first restore with its one box
    CHECK(m.addBox({4.0, 4.3, 500.0, 900.0, Tool::Rebuild}).has_value());
    CHECK(m.startRestore().has_value());
    CHECK(m.waitIdle(600.0));
    CHECK(m.boxes().size() == 2u);
    CHECK(m.undo().has_value());
    CHECK(m.boxes().size() == 1u && m.boxes()[0] == box);
    CHECK(m.redo().has_value());
    CHECK(m.boxes().size() == 2u);
    // edits, refusals, and the end of a box
    CHECK(!m.setBox(0, {3.0, 3.0, 2300.0, 2700.0, Tool::TurnDown}).has_value() && m.boxes()[0] == box); // too small: the old one stays
    CHECK(!m.setBox(7, box).has_value() && !m.removeBox(-1).has_value());
    CHECK(m.removeBox(1).has_value() && m.boxes().size() == 1u);
    CHECK(m.clearBoxes().has_value() && m.boxes().empty());
    CHECK(m.addBox(box).has_value());
    // a new song starts without boxes
    s.openBuffer(clean, (dir / "other.wav").string(), "WAV", true);
    m.update();
    CHECK(m.boxes().empty());
}
