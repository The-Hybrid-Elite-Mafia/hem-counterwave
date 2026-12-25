// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// ALIAS GUARD (cw.alias). A song is brought up from an old sample rate by a bad converter; the true answer (the same
// sound without the copies) is known. The guard must name the old rate exactly, take the copies out, and leave clean
// songs, stems, chip sounds, noise, silence and properly converted songs bit-identical.
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "engines/alias/AliasEngine.h"
#include "tests/TestHarness.h"
#include "tests/qa_harness/RateChange.h"
#include "tests/qa_harness/SignalGenerators.h"

#include <algorithm>
#include <cmath>
#include <random>

using namespace cw;
using ratechange::Converter;

namespace {
constexpr double kFs = 48000.0;

AudioBuffer bed(double sec, std::uint64_t seed, int stem = -1, double fs = kFs) {
    const auto b = qa::gen::musicBed(fs, sec, seed, false, 132.0);
    const auto& s = stem < 0 ? b.mix : b.stems[static_cast<std::size_t>(stem)];
    AudioBuffer x(s.channels(), s.frames(), fs);
    for (int c = 0; c < s.channels(); ++c)
        for (std::size_t i = 0; i < s.frames(); ++i) x.channel(c)[i] = static_cast<double>(s[c][i]);
    return x;
}
double diffDb(const AudioBuffer& a, const AudioBuffer& b, std::size_t from = 0, std::size_t to = ~std::size_t{0}) { // re a
    double e = 0.0, s = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = from; i < std::min(to, a.frames()); ++i) {
            const double d = a.channel(c)[i] - b.channel(c)[i];
            e += d * d;
            s += a.channel(c)[i] * a.channel(c)[i];
        }
    return 10.0 * std::log10(std::max(e, 1e-300) / std::max(s, 1e-300));
}
bool same(const AudioBuffer& a, const AudioBuffer& b) {
    for (int c = 0; c < a.channels(); ++c) if (a.channel(c) != b.channel(c)) return false;
    return true;
}
AudioBuffer repaired(const AudioBuffer& x, double strength = 100.0) {
    alias::AliasEngine e;
    (void)e.configure(x.sampleRate(), x.channels());
    (void)e.setParameter("strength", strength);
    e.setBypassed(false);
    AudioBuffer y;
    CHECK(e.process(x, e.detect(x), y).has_value());
    return y;
}
} // namespace

TEST(alias_guard_names_the_old_rate_and_takes_the_copies_out) {
    struct P { double rate; Converter how; double leakDb, need; const char* what; };
    const P cases[] = {{24000.0, Converter::LeakyFilter, -30.0, 20.0, "24 kHz, filter 30 dB down"}, {32000.0, Converter::LeakyFilter, -20.0, 20.0, "32 kHz, filter 20 dB down"},
                       {44100.0, Converter::StraightLine, 0.0, 20.0, "44.1 kHz, straight line"}, {44100.0, Converter::NearestSample, 0.0, 6.0, "44.1 kHz, nearest sample"},
                       {22050.0, Converter::NearestSample, 0.0, 6.0, "22.05 kHz, nearest sample"}};
    const auto song = bed(10.0, 31);
    for (const auto& p : cases) {
        const auto s = ratechange::change(song, p.rate, p.how, p.leakDb);
        const auto m = alias::fitMirrors(s.dirty);
        const auto y = alias::removeMirrors(s.dirty, m);
        INFO("%-28s found %d, rate %.3f Hz (%s), copies %.1f dB re song; error %.1f -> %.1f dB re song", p.what, m.found, m.oldRate, m.converter, m.imageDb, diffDb(s.clean, s.dirty), diffDb(s.clean, y));
        CHECK(m.found);
        CHECK(std::fabs(m.oldRate - p.rate) < 0.01);
        CHECK(diffDb(s.clean, y) < diffDb(s.clean, s.dirty) - p.need);
        CHECK(!alias::fitMirrors(s.clean).found); // the same song without the copies: nothing to repair
    }
}

TEST(alias_guard_leaves_everything_else_bit_identical) {
    std::vector<std::pair<std::string, AudioBuffer>> all;
    for (std::uint64_t seed : {7u, 31u}) {
        all.push_back({"mix", bed(8.0, seed)});
        for (int k = 0; k < 4; ++k) all.push_back({"stem " + std::to_string(k), bed(8.0, seed, k)});
        for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) all.push_back({lab::toString(m), lab::makeCleanStereo(m, kFs, 8.0, seed)});
    }
    const std::size_t N = static_cast<std::size_t>(6.0 * kFs);
    auto make = [&](const char* name, const std::function<double(std::size_t, int)>& f) {
        AudioBuffer x(2, N, kFs);
        for (int c = 0; c < 2; ++c) for (std::size_t i = 0; i < N; ++i) x.channel(c)[i] = f(i, c);
        all.push_back({name, std::move(x)});
    };
    std::mt19937_64 rng(5);
    std::uniform_real_distribution<double> u(-0.2, 0.2);
    make("silence", [](std::size_t, int) { return 0.0; });
    make("white noise", [&](std::size_t, int) { return u(rng); });
    make("one click", [](std::size_t i, int) { return i == 100000 ? 0.9 : 0.0; });
    make("steady sine", [](std::size_t i, int) { return 0.3 * std::sin(2.0 * std::numbers::pi * 997.0 * static_cast<double>(i) / kFs); });
    // raw chip pulse waves alias by themselves; that is how they sound, and it is not a mirror of the whole song
    make("chip pulses", [](std::size_t i, int) { const double notes[] = {220.0, 277.18, 329.63, 440.0, 392.0, 246.94}; const double t = static_cast<double>(i) / kFs; const double f = notes[static_cast<std::size_t>(t / 0.25) % 6]; return std::fmod(t * f, 1.0) < 0.25 ? 0.2 : -0.2; });
    // raw synth tunes: overtones of tempered and of whole-Hz notes line up under many shifts by accident
    for (int t = 0; t < 6; ++t) {
        std::mt19937_64 g(200 + static_cast<unsigned>(t));
        std::vector<double> notes, phase(2, 0.0);
        for (int i = 0; i < 14; ++i) {
            const double f = 440.0 * std::pow(2.0, (static_cast<double>(g() % 25) - 18.0) / 12.0);
            notes.push_back(t % 2 ? std::round(f) : f);
        }
        make(("synth tune " + std::to_string(t)).c_str(), [&, t](std::size_t i, int c) {
            if (c == 1) return 0.0; // filled below: both channels alike
            const auto step = static_cast<std::size_t>(static_cast<double>(i) / kFs / 0.2);
            double v = 0.0;
            for (std::size_t k = 0; k < 2; ++k) {
                phase[k] = std::fmod(phase[k] + notes[(step + 7 * k) % 7 + 7 * k] / kFs, 1.0);
                v += t % 3 == 0 ? (phase[k] < 0.25 ? 0.1 : -0.1) : t % 3 == 1 ? (phase[k] < 0.5 ? 0.1 : -0.1) : 0.2 * (phase[k] - 0.5);
            }
            return v;
        });
        all.back().second.channel(1) = all.back().second.channel(0);
    }
    for (const auto& [name, x] : all) {
        const auto m = alias::fitMirrors(x);
        INFO("%-16s found %d (explained %.4f, %.1f dB)", name.c_str(), m.found, m.explained, m.imageDb);
        CHECK(!m.found);
        CHECK(same(repaired(x), x));
    }
}

TEST(alias_guard_bypass_zero_and_half) {
    const auto s = ratechange::change(bed(8.0, 7), 32000.0, Converter::LeakyFilter, -25.0);
    alias::AliasEngine e;
    (void)e.configure(kFs, 2);
    AudioBuffer y;
    const auto d = e.detect(s.dirty);
    CHECK(d.events.size() == 1u);
    CHECK(e.process(s.dirty, d, y).has_value() && same(y, s.dirty)); // bypassed, 0 %
    e.setBypassed(false);
    CHECK(e.process(s.dirty, d, y).has_value() && same(y, s.dirty)); // 0 %
    (void)e.setParameter("strength", 100.0);
    CHECK(e.process(s.dirty, DetectionResult{}, y).has_value() && same(y, s.dirty)); // nothing approved
    const auto full = repaired(s.dirty), half = repaired(s.dirty, 50.0);
    double worst = 0.0;
    for (int c = 0; c < 2; ++c) for (std::size_t i = 0; i < full.frames(); ++i) worst = std::max(worst, std::fabs(half.channel(c)[i] - 0.5 * (full.channel(c)[i] + s.dirty.channel(c)[i])));
    CHECK(worst < 1e-12);
}

// A click is a copy of itself. On an exact tempo every hit of a drum machine then fits the copies a converter would leave, by accident: clean loops at these tempos were changed by up to -8 dB
// (found 2026-12-25). The same short samples, on the grid to the sample.
TEST(alias_guard_leaves_a_drum_machine_on_an_exact_tempo_alone) {
    const std::size_t len = 9600;
    for (int kind = 0; kind < 2; ++kind) {
        std::vector<double> kick(len), hat(len), clave(len);
        std::mt19937_64 rng(8);
        std::uniform_real_distribution<double> u(-1.7, 1.7); // level 1, like the other generators here
        for (std::size_t i = 0; i < len; ++i) {
            const double t = static_cast<double>(i) / kFs, w = 2.0 * std::numbers::pi;
            if (kind == 0) {
                kick[i] = 0.7 * std::sin(w * (50.0 * t + 4.0 * (1.0 - std::exp(-t / 0.01)))) * std::exp(-t / 0.12) + (i < 48 ? 0.4 * u(rng) : 0.0);
                hat[i] = 0.3 * u(rng) * std::exp(-t / 0.004);
                clave[i] = 0.5 * std::sin(w * 2500.0 * t) * std::exp(-t / 0.006);
            } else { // the bare ticks of an old analogue machine
                kick[i] = 0.6 * std::exp(-t / 0.0004) - 0.3 * std::exp(-t / 0.0009);
                hat[i] = 0.3 * std::exp(-t / 0.0002);
                clave[i] = 0.4 * std::sin(w * 1800.0 * t + 1.0) * std::exp(-t / 0.002);
            }
        }
        for (double bpm : {65.0, 70.0, 90.0, 120.0, 130.0, 180.0}) {
            AudioBuffer x(2, static_cast<std::size_t>(10.0 * kFs), kFs);
            const double step = 15.0 / bpm; // sixteenths
            for (int n = 0; n * step < 10.0; ++n) {
                const auto t0 = static_cast<std::size_t>(std::llround(n * step * kFs));
                auto hit = [&](const std::vector<double>& s, double left) {
                    for (std::size_t i = 0; i < len && t0 + i < x.frames(); ++i) { x.channel(0)[t0 + i] += left * s[i]; x.channel(1)[t0 + i] += s[i]; }
                };
                if (n % 4 == 0) hit(kick, 1.0);
                if (n % 2 == 0) hit(hat, 0.6);
                if (n % 8 == 4 || n % 8 == 7) hit(clave, 1.0);
            }
            const auto m = alias::fitMirrors(x);
            INFO("%s at %.0f BPM: found %d (rate %.0f Hz, %.1f dB)", kind == 0 ? "kick, hat, clave" : "analogue ticks", bpm, m.found, m.oldRate, m.imageDb);
            CHECK(!m.found);
            CHECK(same(repaired(x), x));
        }
    }
}

TEST(alias_guard_leaves_the_part_of_a_song_that_has_no_copies) {
    const auto s = ratechange::change(bed(16.0, 31), 32000.0, Converter::LeakyFilter, -20.0);
    const auto m = alias::fitMirrors(s.dirty); // the loudest minute of a song has the fault ...
    AudioBuffer x = s.dirty; // ... and another part of it does not
    const std::size_t mid = x.frames() / 2;
    for (int c = 0; c < 2; ++c) std::copy(s.clean.channel(c).begin() + static_cast<std::ptrdiff_t>(mid), s.clean.channel(c).end(), x.channel(c).begin() + static_cast<std::ptrdiff_t>(mid));
    const auto y = alias::removeMirrors(x, m);
    const auto edge = static_cast<std::size_t>(1.5 * kFs);
    INFO("first half: error %.1f -> %.1f dB re song; second half (clean): changed by %.1f dB", diffDb(s.clean, x, 0, mid - edge), diffDb(s.clean, y, 0, mid - edge), diffDb(x, y, mid + edge));
    CHECK(diffDb(s.clean, y, 0, mid - edge) < diffDb(s.clean, x, 0, mid - edge) - 20.0);
    CHECK(diffDb(x, y, mid + edge) < -100.0);
    // half of the minute it looks at is clean: it does not trust itself, and changes nothing (a limit, see the manual)
    CHECK(same(repaired(x), x));
}

TEST(alias_guard_survives_the_safety_checks_in_the_chain) {
    const auto s = ratechange::change(bed(10.0, 31), 44100.0, Converter::StraightLine);
    continuum::Settings st;
    st.strength = 1.0;
    for (const char* id : continuum::kSlots) if (std::string(id) != "alias") st.skip.insert(id);
    auto plan = continuum::analyze(s.dirty, st);
    CHECK(plan.has_value());
    CHECK(continuum::approve(*plan, "alias").has_value());
    const auto r = continuum::execute(s.dirty, *plan, st);
    CHECK(r.has_value());
    for (const auto& a : r->stages) if (a.id == "alias") INFO("%s", a.status.c_str());
    INFO("error %.1f -> %.1f dB re song", diffDb(s.clean, s.dirty), diffDb(s.clean, r->restored));
    CHECK(diffDb(s.clean, r->restored) < diffDb(s.clean, s.dirty) - 20.0);
}
