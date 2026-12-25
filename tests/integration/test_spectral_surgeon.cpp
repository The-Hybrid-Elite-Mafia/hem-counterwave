// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// SPECTRAL SURGEON (rack module 13, repair list item 21): the boxes the user draws. Everything is made here, so the clean
// song and every noise are known. The marks sit below the values measured when the tests were written (printed by INFO);
// they are floors, not targets.
#include "core/continuum/Continuum.h"
#include "core/validation/Metrics.h"
#include "engines/surgeon/Surgeon.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <numbers>
#include <string>

using namespace cw;
using surgeon::Box;
using surgeon::Tool;

namespace {
constexpr double kPi = std::numbers::pi;

struct Rand { // the same numbers on every compiler
    std::uint64_t s;
    double operator()() {
        s += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1.0p-52 - 1.0;
    }
};

// A held chord with overtones up to 8 kHz, a drum hit every half second and a quiet floor.
AudioBuffer song(double fs, double seconds) {
    AudioBuffer b(2, static_cast<std::size_t>(seconds * fs), fs);
    Rand r{77};
    for (std::size_t i = 0; i < b.frames(); ++i) {
        const double t = static_cast<double>(i) / fs, beat = std::fmod(t, 0.5);
        double v = 0.0;
        for (double f0 : {110.0, 164.81, 220.0})
            for (int h = 1; h * f0 < 8000.0; ++h) v += std::sin(2.0 * kPi * h * f0 * t + h) / h;
        const double hit = 0.4 * std::exp(-beat / 0.05) * std::sin(2.0 * kPi * 180.0 * beat);
        b.channel(0)[i] = 0.05 * v + hit + 0.001 * r();
        b.channel(1)[i] = 0.05 * v + hit + 0.001 * r();
    }
    return b;
}

double rms(const AudioBuffer& x) {
    double e = 0.0;
    for (int c = 0; c < x.channels(); ++c)
        for (double v : x.channel(c)) e += v * v;
    return std::sqrt(e / static_cast<double>(x.frames() * static_cast<std::size_t>(x.channels())));
}

// A tone gliding from f0 to f1 Hz between t0 and t1, `db` re the song, quieter on the right.
AudioBuffer withTone(const AudioBuffer& clean, double t0, double t1, double f0, double f1, double db) {
    AudioBuffer x = clean;
    const double a = std::sqrt(2.0) * rms(clean) * std::pow(10.0, db / 20.0), len = t1 - t0;
    for (std::size_t i = 0; i < x.frames(); ++i) {
        const double t = static_cast<double>(i) / x.sampleRate() - t0;
        if (t < 0.0 || t >= len) continue;
        const double s = a * std::min({1.0, t / 0.01, (len - t) / 0.01}) * std::sin(2.0 * kPi * (f0 * t + 0.5 * (f1 - f0) / len * t * t));
        x.channel(0)[i] += s;
        x.channel(1)[i] += 0.8 * s;
    }
    return x;
}

double errDb(const AudioBuffer& a, const AudioBuffer& b) {
    double e = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) e += (a.channel(c)[i] - b.channel(c)[i]) * (a.channel(c)[i] - b.channel(c)[i]);
    return 10.0 * std::log10(std::max(e, 1e-300));
}

// Samples that differ outside [from, to] seconds.
std::size_t changedOutside(const AudioBuffer& a, const AudioBuffer& b, double from, double to) {
    std::size_t n = 0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) {
            const double t = static_cast<double>(i) / a.sampleRate();
            n += (t < from || t > to) && a.channel(c)[i] != b.channel(c)[i];
        }
    return n;
}

AudioBuffer repaired(const AudioBuffer& x, const std::vector<Box>& boxes) {
    AudioBuffer y;
    const auto r = surgeon::repairBoxes(x, boxes, y);
    CHECK(r.has_value());
    CHECK(y.sameShape(x));
    return y;
}

continuum::Settings only(const std::vector<Box>& boxes) {
    continuum::Settings s;
    for (const char* k : continuum::kSlots)
        if (std::string(k) != "surgeon") s.skip.insert(k);
    s.boxes = boxes;
    return s;
}
} // namespace

TEST(surgeon_changes_nothing_without_a_box_in_bypass_and_at_zero) {
    const AudioBuffer x = song(48000.0, 2.0);
    surgeon::SurgeonEngine e;
    CHECK(e.configure(48000.0, 2).has_value());
    CHECK(e.bypassed());
    CHECK(e.detect(x).events.empty()); // it never looks for anything itself
    AudioBuffer y;
    e.setBypassed(false);
    CHECK(e.setParameter("strength", 100.0).has_value());
    CHECK(e.process(x, e.detect(x), y).has_value());
    CHECK(metrics::bitIdentical(x, y)); // no box
    e.setBoxes({{0.5, 0.9, 900.0, 1800.0, Tool::Rebuild}});
    const auto det = e.detect(x);
    CHECK(det.events.size() == 1 && det.events[0].kind == "box-rebuild" && det.events[0].loHz == 900.0 && det.events[0].hiHz == 1800.0);
    CHECK(e.setParameter("strength", 0.0).has_value());
    CHECK(e.process(x, det, y).has_value());
    CHECK(metrics::bitIdentical(x, y)); // 0 %
    CHECK(e.setParameter("strength", 100.0).has_value());
    e.setBypassed(true);
    CHECK(e.process(x, det, y).has_value());
    CHECK(metrics::bitIdentical(x, y)); // bypass
    e.setBypassed(false);
    CHECK(e.process(x, DetectionResult{}, y).has_value());
    CHECK(metrics::bitIdentical(x, y)); // a box that was not approved
    CHECK(e.process(x, det, y).has_value());
    CHECK(!metrics::bitIdentical(x, y));
    // half strength is half the change
    AudioBuffer h;
    CHECK(e.setParameter("strength", 50.0).has_value());
    CHECK(e.process(x, det, h).has_value());
    double worst = 0.0;
    for (std::size_t i = 0; i < x.frames(); ++i) worst = std::max(worst, std::fabs(h.channel(0)[i] - 0.5 * (x.channel(0)[i] + y.channel(0)[i])));
    CHECK(worst < 1e-12);
    // its settings go out and come back, boxes included (like every engine, a loaded one starts bypassed)
    surgeon::SurgeonEngine f;
    CHECK(f.deserialize(e.serialize()).has_value());
    CHECK(f.boxes() == e.boxes() && f.parameter("strength").value_or(-1.0) == 50.0 && f.bypassed());
}

TEST(surgeon_takes_a_noise_out_and_leaves_everything_outside_the_box_alone) {
    struct Noise { const char* name; double t0, t1, f0, f1, db; Box box; double atLeast; };
    const Noise noises[] = {
        {"squeak, turned down", 2.1, 2.4, 2400.0, 3600.0, -10.0, {2.08, 2.42, 2300.0, 3700.0, Tool::TurnDown}, 12.0},
        {"squeak, rebuilt", 2.1, 2.4, 2400.0, 3600.0, -10.0, {2.08, 2.42, 2300.0, 3700.0, Tool::Rebuild}, 10.0},
        {"beep, turned down", 2.6, 3.1, 1000.0, 1000.0, -10.0, {2.58, 3.12, 900.0, 1100.0, Tool::TurnDown}, 10.0},
        {"beep, rebuilt", 2.6, 3.1, 1000.0, 1000.0, -10.0, {2.58, 3.12, 900.0, 1100.0, Tool::Rebuild}, 10.0},
        {"5 s whistle, turned down", 1.0, 6.0, 7300.0, 7300.0, -20.0, {0.97, 6.03, 7150.0, 7450.0, Tool::TurnDown}, 15.0},
    };
    for (double fs : {44100.0, 48000.0, 96000.0}) {
        const AudioBuffer clean = song(fs, 7.0);
        for (const auto& n : noises) {
            const AudioBuffer dirty = withTone(clean, n.t0, n.t1, n.f0, n.f1, n.db);
            const AudioBuffer y = repaired(dirty, {n.box});
            const double gain = errDb(clean, dirty) - errDb(clean, y);
            INFO("%.0f Hz, %s: %.1f dB closer to the clean song", fs, n.name, gain);
            CHECK(gain >= n.atLeast);
            CHECK(changedOutside(dirty, y, n.box.startSec - 0.0035, n.box.endSec + 0.0035) == 0);
            // and in frequency: what changed is the box's own band
            AudioBuffer change = y;
            for (int c = 0; c < 2; ++c)
                for (std::size_t i = 0; i < y.frames(); ++i) change.channel(c)[i] -= dirty.channel(c)[i];
            const double total = rms(change);
            const AudioBuffer in = surgeon::insideBoxes(change, {n.box});
            for (int c = 0; c < 2; ++c)
                for (std::size_t i = 0; i < y.frames(); ++i) change.channel(c)[i] -= in.channel(c)[i];
            CHECK(20.0 * std::log10(std::max(rms(change), 1e-300) / total) < -20.0);
        }
    }
}

TEST(surgeon_turning_down_leaves_ordinary_music_in_the_box_nearly_alone) {
    // no noise at all: a box drawn on clean music by mistake
    const AudioBuffer clean = song(48000.0, 7.0);
    const Box boxes[] = {{2.08, 2.42, 2300.0, 3700.0, Tool::TurnDown}, {2.58, 3.12, 900.0, 1100.0, Tool::TurnDown}, {0.97, 6.03, 7150.0, 7450.0, Tool::TurnDown}};
    for (const auto& b : boxes) {
        const AudioBuffer y = repaired(clean, {b});
        const double change = errDb(clean, y) - 10.0 * std::log10(rms(clean) * rms(clean) * static_cast<double>(2 * clean.frames()));
        INFO("box %.0f to %.0f Hz on clean music: changed by %.1f dB re the song", b.loHz, b.hiHz, change);
        CHECK(change < -40.0);
        // and it is never made louder
        CHECK(rms(y) <= rms(clean) * (1.0 + 1e-6));
    }
}

TEST(surgeon_clears_a_noise_out_of_a_pause_between_two_words) {
    // on both sides of the box somebody sings, in it nobody does: the noise may not be left standing at the voice's level
    const double fs = 48000.0;
    AudioBuffer clean(2, static_cast<std::size_t>(6.0 * fs), fs);
    for (std::size_t i = 0; i < clean.frames(); ++i) {
        const double t = static_cast<double>(i) / fs, p = std::fmod(t, 2.0);
        double v = 0.0;
        for (int h = 1; h <= 30; ++h) v += std::sin(2.0 * kPi * 220.0 * h * t + h * h) / h;
        v *= 0.1 * std::clamp(std::min(p / 0.05, (1.6 - p) / 0.05), 0.0, 1.0);
        clean.channel(0)[i] = clean.channel(1)[i] = v;
    }
    for (Tool tool : {Tool::TurnDown, Tool::Rebuild}) {
        const AudioBuffer dirty = withTone(clean, 3.67, 3.93, 2000.0, 3500.0, -20.0);
        const double gain = errDb(clean, dirty) - errDb(clean, repaired(dirty, {{3.65, 3.95, 1900.0, 3700.0, tool}}));
        INFO("squeak at -20 dB in a pause, %s: %.1f dB closer to the clean song", surgeon::toString(tool), gain);
        CHECK(gain >= 20.0);
    }
}

TEST(surgeon_boxes_are_fitted_to_the_song_and_read_from_text) {
    const auto b = surgeon::parseBox("3.10-3.42,2300-3700,rebuild");
    CHECK(b.has_value() && *b == (Box{3.10, 3.42, 2300.0, 3700.0, Tool::Rebuild}));
    CHECK(surgeon::parseBox("3.1-3.42,2300-3700") == surgeon::parseBox("3.1-3.42,2300-3700,down"));
    for (const char* bad : {"", "3.1", "3.1-3.4", "3.1-3.4,200", "a-b,1-2,down", "3.1-3.4,200-300,up", "3.1-3.4,200-300,"}) CHECK(!surgeon::parseBox(bad).has_value());
    // drawn backwards and over the edges
    const auto f = surgeon::fitBox({9.0, 2.0, 30000.0, -5.0, Tool::TurnDown}, 5.0, 48000.0);
    CHECK(f.has_value() && f->startSec == 2.0 && f->endSec == 5.0 && f->loHz == 0.0 && f->hiHz == 24000.0);
    CHECK(!surgeon::fitBox({1.0, 1.0001, 100.0, 900.0, Tool::TurnDown}, 5.0, 48000.0).has_value());   // a slip of the mouse
    CHECK(!surgeon::fitBox({1.0, 1.5, 100.0, 101.0, Tool::TurnDown}, 5.0, 48000.0).has_value());
    CHECK(!surgeon::fitBox({6.0, 7.0, 100.0, 900.0, Tool::TurnDown}, 5.0, 48000.0).has_value());      // after the end
    CHECK(!surgeon::fitBox({1.0, NAN, 100.0, 900.0, Tool::TurnDown}, 5.0, 48000.0).has_value());
    // boxes at the very start and end of a song, over everything, and over each other: finite, same length
    const AudioBuffer x = song(48000.0, 2.0);
    const AudioBuffer y = repaired(x, {{0.0, 0.3, 0.0, 24000.0, Tool::Rebuild}, {1.7, 2.0, 0.0, 24000.0, Tool::Rebuild}, {0.0, 2.0, 0.0, 24000.0, Tool::TurnDown}, {0.2, 0.5, 500.0, 900.0, Tool::TurnDown}});
    bool finite = true;
    for (double v : y.channel(0)) finite = finite && std::isfinite(v);
    CHECK(finite);
}

TEST(surgeon_repairs_go_through_the_whole_chain_and_follow_the_boxes) {
    const AudioBuffer clean = song(48000.0, 7.0);
    const AudioBuffer dirty = withTone(clean, 2.1, 2.4, 2400.0, 3600.0, -10.0);
    // no box: scanned, nothing proposed, and the song comes back untouched
    auto s = only({});
    auto plan = continuum::analyze(dirty, s);
    CHECK(plan.has_value());
    if (!plan) return;
    const auto action = [&]() -> const continuum::Action& { return *std::find_if(plan->actions.begin(), plan->actions.end(), [](const auto& a) { return a.id == "surgeon"; }); };
    CHECK(!action().proposed && !action().abstainReason.empty());
    CHECK(!continuum::approve(*plan, "surgeon").has_value() || !action().approved);
    // the user draws a box after the scan: the step appears without a new scan
    s.boxes = {{2.08, 2.42, 2300.0, 3700.0, Tool::TurnDown}};
    CHECK(continuum::replanBoxes(*plan, dirty, s).has_value());
    CHECK(action().proposed && action().actionable == 1);
    CHECK(continuum::approve(*plan, "surgeon").has_value());
    const auto r = continuum::execute(dirty, *plan, s);
    CHECK(r.has_value());
    if (!r) return;
    const auto stage = std::find_if(r->stages.begin(), r->stages.end(), [](const auto& o) { return o.id == "surgeon"; });
    CHECK(stage != r->stages.end() && stage->status.rfind("kept", 0) == 0);
    if (stage != r->stages.end()) INFO("stage: %s", stage->status.c_str());
    const double gain = errDb(clean, dirty) - errDb(clean, r->restored);
    INFO("through the whole chain: %.1f dB closer to the clean song", gain);
    CHECK(gain >= 12.0);
    CHECK(changedOutside(dirty, r->restored, 2.0765, 2.4235) == 0);
    // moving the box keeps the approval, deleting it takes the step away
    s.boxes[0].startSec = 2.05;
    CHECK(continuum::replanBoxes(*plan, dirty, s).has_value());
    CHECK(action().approved && action().actionable == 1);
    s.boxes.clear();
    CHECK(continuum::replanBoxes(*plan, dirty, s).has_value());
    CHECK(!action().proposed && !action().approved);
    // a plan made for another song is refused
    s.boxes = {{2.08, 2.42, 2300.0, 3700.0, Tool::TurnDown}};
    CHECK(!continuum::replanBoxes(*plan, song(48000.0, 3.0), s).has_value());
}
