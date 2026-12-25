// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// DYNAMIC INTEGRITY (cw.dropout). The level of a song falls for a moment and comes back; the true answer (the song before) is known. The repair must name the right gain, bring the song back, touch nothing
// else, and leave clean songs, stems, synth tunes and every dip that is meant (gates, pumping, tremolo, stops) bit-identical.
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "engines/dropout/DropoutEngine.h"
#include "tests/TestHarness.h"
#include "tests/qa_harness/LevelDrops.h"
#include "tests/qa_harness/SignalGenerators.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <random>

using namespace cw;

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
double errDb(const AudioBuffer& a, const AudioBuffer& b) { // re a
    double e = 0.0, s = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) {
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
AudioBuffer repaired(const AudioBuffer& x, const dropout::DropScan& scan, double strength = 100.0) {
    dropout::DropoutEngine e;
    (void)e.configure(x.sampleRate(), x.channels());
    (void)e.setParameter("strength", strength);
    e.setBypassed(false);
    AudioBuffer y;
    CHECK(e.process(x, dropout::toDetection(scan, x), scan, y).has_value());
    return y;
}
AudioBuffer repaired(const AudioBuffer& x) { return repaired(x, dropout::findDrops(x)); }
AudioBuffer shaped(AudioBuffer x, const std::function<double(double)>& gain, int channels = 2) {
    for (int c = 0; c < std::min(channels, x.channels()); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) x.channel(c)[i] *= gain(static_cast<double>(i) / x.sampleRate());
    return x;
}
AudioBuffer damaged(AudioBuffer x, double db, int count, std::uint64_t seed, std::vector<leveldrops::Planted>& where, int channels = 2) {
    const auto g = leveldrops::gains(x.frames(), x.sampleRate(), db, count, seed, &where);
    for (int c = 0; c < std::min(channels, x.channels()); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) x.channel(c)[i] *= g[i];
    return x;
}
} // namespace

TEST(level_dropouts_are_found_named_and_brought_back) {
    // Drawn moments, so some fall on a hit or a new note and are missed. What is found must be right, and what is not found must be left as it is.
    struct P { const char* what; AudioBuffer song; };
    std::vector<P> all;
    for (std::uint64_t seed : {11u, 12u}) {
        all.push_back({"keys", bed(12.0, seed, 1)});
        all.push_back({"bass", bed(12.0, seed, 2)});
        all.push_back({"full mix", bed(12.0, seed)});
        all.push_back({"harmonic voice", lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 12.0, seed)});
        all.push_back({"plucked strings", lab::makeCleanStereo(lab::Material::PluckedString, kFs, 12.0, seed)});
        all.push_back({"lab mix", lab::makeCleanStereo(lab::Material::Mix, kFs, 12.0, seed)});
    }
    std::size_t found = 0, planted = 0;
    std::uint64_t seed = 900;
    for (const auto& p : all)
        for (double db : {-6.0, -12.0, -20.0}) {
            std::vector<leveldrops::Planted> where;
            const auto x = damaged(p.song, db, 6, ++seed, where);
            const auto s = dropout::findDrops(x);
            const auto y = repaired(x, s);
            double worst = 0.0, least = 99.0;
            for (const auto& d : s.drops) {
                const bool real = std::any_of(where.begin(), where.end(), [&](const auto& w) { return std::fabs(d.start / kFs - w.start) < 0.008 && std::fabs(d.end / kFs - w.end) < 0.008; });
                CHECK(real);
                worst = std::max(worst, std::fabs(d.gainDb - db));
                double was = 0.0, is = 0.0; // the damage around this drop-out, before and after
                for (auto i = static_cast<std::size_t>(d.start - 0.010 * kFs); i < static_cast<std::size_t>(d.end + 0.010 * kFs); ++i) {
                    const double c = p.song.channel(d.channel)[i];
                    was += (x.channel(d.channel)[i] - c) * (x.channel(d.channel)[i] - c);
                    is += (y.channel(d.channel)[i] - c) * (y.channel(d.channel)[i] - c);
                }
                least = std::min(least, 10.0 * std::log10(was / is));
            }
            INFO("%-16s %5.0f dB: %2zu of 12 found, each at least %.1f dB nearer to the clean song, gain off by up to %.2f dB, song error %.1f -> %.1f dB re song", p.what, db, s.drops.size(), s.drops.empty() ? 0.0 : least, worst, errDb(p.song, x), errDb(p.song, y));
            CHECK(least > 6.0); // no repair may leave more than half of the damage
            CHECK(errDb(p.song, y) <= errDb(p.song, x));
            found += s.drops.size();
            planted += 12;
        }
    INFO("%zu of %zu found", found, planted);
    CHECK(10 * found >= 6 * planted);
}

TEST(level_dropouts_leave_clean_sound_and_meant_dips_bit_identical) {
    std::vector<std::pair<std::string, AudioBuffer>> all;
    const double beat = 60.0 / 132.0;
    for (std::uint64_t seed : {7u, 31u}) {
        all.push_back({"mix", bed(8.0, seed)});
        for (int k = 0; k < 4; ++k) all.push_back({"stem " + std::to_string(k), bed(8.0, seed, k)});
        for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) all.push_back({lab::toString(m), lab::makeCleanStereo(m, kFs, 8.0, seed)});
        for (int k : {-1, 0, 1, 2}) {
            const auto x = bed(8.0, seed, k);
            const std::string n = k < 0 ? "mix" : "stem " + std::to_string(k);
            all.push_back({n + ", pumping", shaped(x, [&](double t) { const double u = std::fmod(t, beat); return u < 0.002 ? 1.0 - u / 0.002 * 0.7 : 1.0 - 0.7 * std::exp(-(u - 0.002) / 0.09); })});
            all.push_back({n + ", tremolo", shaped(x, [&](double t) { return std::pow(10.0, (-5.0 + 5.0 * std::sin(2.0 * std::numbers::pi * 6.0 * t)) / 20.0); })});
            all.push_back({n + ", gate on the 16ths", shaped(x, [&](double t) {
                const double st = beat / 4.0, u = std::fmod(t, st) / st, w = 0.003 / st;
                return 0.2 + 0.8 * (u < 0.5 ? std::min(1.0, u / w) : std::max(0.0, 1.0 - (u - 0.5) / w));
            })});
            all.push_back({n + ", stop at the end of a bar", shaped(x, [&](double t) {
                const double u = std::fmod(t, 4.0 * beat), e = 4.0 * beat - 0.15;
                return u < e ? 1.0 : u < e + 0.003 ? 1.0 - (u - e) / 0.003 : u > 4.0 * beat - 0.003 ? (u - 4.0 * beat + 0.003) / 0.003 : 0.0;
            })});
        }
    }
    const std::size_t N = static_cast<std::size_t>(6.0 * kFs);
    auto make = [&](const std::string& name, const std::function<double(std::size_t)>& f) {
        AudioBuffer x(2, N, kFs);
        for (std::size_t i = 0; i < N; ++i) x.channel(0)[i] = x.channel(1)[i] = f(i);
        all.push_back({name, std::move(x)});
    };
    std::mt19937_64 rng(5);
    std::uniform_real_distribution<double> u(-0.2, 0.2);
    make("silence", [](std::size_t) { return 0.0; });
    make("white noise", [&](std::size_t) { return u(rng); });
    make("one click", [](std::size_t i) { return i == 100000 ? 0.9 : 0.0; });
    make("steady sine", [](std::size_t i) { return 0.3 * std::sin(2.0 * std::numbers::pi * 997.0 * static_cast<double>(i) / kFs); });
    make("one long quiet part", [](std::size_t i) { const double t = static_cast<double>(i) / kFs; return (t > 2.0 && t < 3.0 ? 0.1 : 0.3) * std::sin(2.0 * std::numbers::pi * 220.0 * t); });
    // synth notes let go and struck again on an oscillator that never stops
    for (int k = 0; k < 6; ++k) {
        std::mt19937_64 g(700 + static_cast<unsigned>(k));
        const auto draw = [&](double lo, double hi) { return lo + (hi - lo) * static_cast<double>(g() >> 11) / 9007199254740992.0; };
        const double step = draw(0.1, 0.28), gate = draw(0.4, 0.9), rel = draw(0.002, 0.03), rest = k % 2 ? draw(0.1, 0.4) : 0.0;
        std::vector<double> note(64);
        for (auto& f : note) f = 110.0 * std::pow(2.0, static_cast<double>(g() % 13) / 12.0);
        double ph = 0.0, soft = 0.0;
        make("synth tune " + std::to_string(k), [&, k](std::size_t i) {
            const double t = static_cast<double>(i) / kFs, q = std::fmod(t, step);
            const double a = q < gate * step ? std::min(1.0, rest + (1.0 - rest) * q / 0.002) : rest + (1.0 - rest) * std::max(0.0, 1.0 - (q - gate * step) / rel);
            ph = std::fmod(ph + note[static_cast<std::size_t>(t / step) % 64] / kFs, 1.0);
            soft += 0.3 * ((k % 3 == 0 ? 2.0 * ph - 1.0 : k % 3 == 1 ? (ph < 0.5 ? 1.0 : -1.0) : std::sin(2.0 * std::numbers::pi * ph)) - soft);
            return 0.25 * a * soft;
        });
    }
    for (const auto& [name, x] : all) {
        const auto s = dropout::findDrops(x);
        INFO("%-36s %zu found, %zu dips in time left alone", name.c_str(), s.drops.size(), s.rhythmic);
        CHECK(s.drops.empty());
        CHECK(same(repaired(x, s), x));
    }
}

TEST(level_dropouts_bypass_zero_and_half) {
    std::vector<leveldrops::Planted> where;
    const auto x = damaged(bed(8.0, 7, 1), -12.0, 5, 3, where);
    dropout::DropoutEngine e;
    (void)e.configure(kFs, 2);
    AudioBuffer y;
    const auto d = e.detect(x);
    CHECK(!d.events.empty());
    CHECK(e.process(x, d, y).has_value() && same(y, x)); // bypassed, 0 %
    e.setBypassed(false);
    CHECK(e.process(x, d, y).has_value() && same(y, x)); // 0 %
    (void)e.setParameter("strength", 100.0);
    CHECK(e.process(x, DetectionResult{}, y).has_value() && same(y, x)); // nothing approved
    const auto s = dropout::findDrops(x);
    const auto full = repaired(x, s), half = repaired(x, s, 50.0);
    double worst = 0.0;
    for (int c = 0; c < 2; ++c) for (std::size_t i = 0; i < x.frames(); ++i) worst = std::max(worst, std::fabs(half.channel(c)[i] - 0.5 * (full.channel(c)[i] + x.channel(c)[i])));
    CHECK(worst < 1e-12);
    std::size_t outside = 0; // samples changed further than 10 ms from every planted drop-out
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double t = static_cast<double>(i) / kFs;
            if (full.channel(c)[i] != x.channel(c)[i] && std::none_of(where.begin(), where.end(), [&](const auto& w) { return t > w.start - 0.01 && t < w.end + 0.01; })) ++outside;
        }
    CHECK(outside == 0);
}

TEST(level_dropouts_in_one_channel_and_at_other_sample_rates) {
    for (double fs : {44100.0, 48000.0, 96000.0}) {
        std::vector<leveldrops::Planted> where;
        const auto song = bed(10.0, 12, 1, fs);
        const auto x = damaged(song, -12.0, 5, 4, where, 1);
        const auto s = dropout::findDrops(x);
        const auto y = repaired(x, s);
        INFO("%.0f Hz: %zu of 5 found, error %.1f -> %.1f dB re song", fs, s.drops.size(), errDb(song, x), errDb(song, y));
        CHECK(s.drops.size() >= 3);
        CHECK(std::all_of(s.drops.begin(), s.drops.end(), [](const auto& d) { return d.channel == 0; }));
        CHECK(y.channel(1) == x.channel(1));
        CHECK(errDb(song, y) < errDb(song, x) - 3.0);
    }
}

// Small steps in a full mix. A drum hit in the middle hides the edge from each channel, not from what the two channels differ by; and where only one channel fell, the other one shows what the
// song did. Both only help in stereo.
TEST(level_dropouts_of_6_db_in_a_full_mix) {
    double both = 0.0, single = 0.0;
    std::size_t foundBoth = 0, foundOne = 0;
    int songs = 0;
    for (std::uint64_t seed : {31u, 1u, 2u, 3u}) {
        const auto song = bed(10.0, seed);
        ++songs;
        for (int channels : {2, 1}) {
            std::vector<leveldrops::Planted> where;
            const auto x = damaged(song, -6.0, 6, seed + 40, where, channels);
            const auto s = dropout::findDrops(x);
            const auto y = repaired(x, s);
            for (const auto& d : s.drops) {
                CHECK(std::any_of(where.begin(), where.end(), [&](const auto& w) { return d.start / kFs < w.end && d.end / kFs > w.start; }));
                CHECK(channels == 2 || d.channel == 0); // the channel that did not fall is not touched
            }
            const double nearer = errDb(song, x) - errDb(song, y);
            INFO("seed %2u, %s: %2zu of %d found, %.1f dB nearer to the clean song", static_cast<unsigned>(seed), channels == 2 ? "both channels fall" : "left channel falls ", s.drops.size(), 6 * channels, nearer);
            CHECK(nearer >= 0.0);
            (channels == 2 ? both : single) += nearer;
            (channels == 2 ? foundBoth : foundOne) += s.drops.size();
        }
    }
    CHECK(foundBoth >= 24);              // of 48
    CHECK(foundOne >= 18);               // of 24
    CHECK(both / songs >= 3.0);
    CHECK(single / songs >= 6.0);
}

TEST(level_dropouts_leave_one_sided_playing_alone) {
    // One part played softer for a moment, one side turned down slowly, an effect on one side that keeps time: the channels differ, and nothing is broken.
    for (std::uint64_t seed : {5u, 6u, 22u}) {
        const auto b = qa::gen::musicBed(kFs, 12.0, seed, false, 120.0);
        for (std::size_t part : {std::size_t{1}, std::size_t{2}}) {
            const auto soft = shaped(bed(12.0, seed, static_cast<int>(part)), [](double t) { return t > 5.64 && t < 5.84 ? 0.36 : 1.0; });
            AudioBuffer x(2, soft.frames(), kFs);
            for (int c = 0; c < 2; ++c)
                for (std::size_t i = 0; i < x.frames(); ++i) {
                    x.channel(c)[i] = soft.channel(c)[i];
                    for (std::size_t k = 0; k < b.stems.size(); ++k)
                        if (k != part) x.channel(c)[i] += static_cast<double>(b.stems[k][c][i]);
                }
            const auto s = dropout::findDrops(x);
            INFO("seed %u, stem %zu softer for 0.2 s: %zu found", static_cast<unsigned>(seed), part, s.drops.size());
            CHECK(s.drops.empty());
        }
        const auto song = bed(12.0, seed);
        CHECK(dropout::findDrops(shaped(song, [](double t) { return 1.0 - 0.5 * std::clamp((t - 4.0) / 0.4, 0.0, 1.0); }, 1)).drops.empty());
        CHECK(dropout::findDrops(shaped(song, [](double t) { return std::fmod(t, 0.25) < 0.125 ? 1.0 : 0.3; }, 1)).drops.empty());
    }
}

TEST(level_dropouts_survive_the_safety_checks_in_the_chain) {
    std::vector<leveldrops::Planted> where;
    const auto song = bed(10.0, 12);
    const auto x = damaged(song, -12.0, 5, 5, where);
    continuum::Settings st;
    st.strength = 1.0;
    for (const char* id : continuum::kSlots) if (std::string(id) != "dropout") st.skip.insert(id);
    auto plan = continuum::analyze(x, st);
    CHECK(plan.has_value());
    CHECK(continuum::approve(*plan, "dropout").has_value());
    const auto r = continuum::execute(x, *plan, st);
    CHECK(r.has_value());
    for (const auto& a : r->stages) if (a.id == "dropout") INFO("%s", a.status.c_str());
    const auto alone = repaired(x);
    INFO("error %.1f dB re song; engine alone %.1f; in the chain %.1f", errDb(song, x), errDb(song, alone), errDb(song, r->restored));
    CHECK(errDb(song, x) - errDb(song, r->restored) >= 0.95 * (errDb(song, x) - errDb(song, alone)));
}
