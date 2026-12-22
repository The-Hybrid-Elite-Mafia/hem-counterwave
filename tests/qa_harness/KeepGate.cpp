// Gate 9: music that looks like a defect must survive the repair. See DamageCases.h for the marks (fixed before the first run).
#include "tests/qa_harness/DamageCases.h"
#include "tests/qa_harness/QaReport.h"
#include "tests/qa_harness/SignalGenerators.h"
#include "tests/qa_harness/SignalMetrics.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>

namespace qa::cw {
namespace {

struct KeepCase {
    std::string slot, module, name;
    Signal song;                                       // what goes in, the kept parts included
    std::vector<std::pair<std::string, Signal>> parts; // the parts that must survive
    bool nothingWrong = true;                          // no defect planted: the whole song must stay as it is
};
struct KeepSpec {
    std::string slot, module, name;
    std::function<KeepCase()> make;
};

void add(Signal& x, const Signal& d, double g = 1.0) {
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) x[c][i] = static_cast<float>(x[c][i] + g * d[c][i]);
}
void setLevel(Signal& d, double targetRms) {
    const double g = targetRms / std::max(gen::rmsLinear(d), 1e-30);
    for (auto& c : d.ch)
        for (float& v : c) v = static_cast<float>(g * v);
}

// Level change of a known part inside the song, dB: the change (out - in) projected onto the part.
double partChangeDb(const Signal& in, const Signal& out, const Signal& part) {
    double a = 0.0, e = 0.0;
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) {
            const double p = part[c][i];
            a += (static_cast<double>(out[c][i]) - in[c][i]) * p;
            e += p * p;
        }
    return 20.0 * std::log10(std::max(std::fabs(1.0 + a / std::max(e, 1e-300)), 1e-6));
}

// One harmonic of a bass note at f0, played as notes of `noteSec` with `gapSec` between them, from 1 s to 1 s before the
// end. A plucked note dies away (tau 2.5 s); a synth note holds its level. Every note starts at its own phase.
Signal bassHarmonic(double fs, double sec, double f0, int h, double noteSec, double gapSec, bool plucked, std::uint64_t seed) {
    Signal s(2, gen::framesFor(fs, sec), fs);
    Rng rng(seed);
    for (double t0 = 1.0; t0 < sec - 1.0; t0 += noteSec + gapSec) {
        const double t1 = std::min(t0 + noteSec, sec - 1.0), ph = rng.uniform(0.0, 2.0 * kPi);
        for (std::size_t i = gen::framesFor(fs, t0); i < gen::framesFor(fs, t1); ++i) {
            const double t = static_cast<double>(i) / fs - t0;
            const double env = std::min({1.0, t / 0.01, (t1 - t0 - t) / 0.05}) * (plucked ? std::exp(-t / 2.5) : 1.0);
            const auto v = static_cast<float>(0.16 * env / h * std::sin(2.0 * kPi * f0 * h * t + ph * h));
            s[0][i] = v;
            s[1][i] = v;
        }
    }
    return s;
}

Signal breaths(const Signal& like, std::uint64_t seed) { // in the voice's own gaps: 1.6 s sung, 0.4 s breath
    Signal d(2, like.frames(), like.sampleRate);
    Rng rng(seed);
    const double fs = like.sampleRate;
    std::vector<double> n(like.frames());
    for (auto& v : n) v = rng.gauss();
    gen::bandpass(n, fs, 1000.0, 7000.0);
    for (std::size_t i = 0; i < n.size(); ++i) {
        const double p = std::fmod(static_cast<double>(i) / fs, 2.0) - 1.62;
        const double env = p > 0.0 && p < 0.36 ? std::pow(std::sin(kPi * p / 0.36), 2.0) : 0.0;
        for (int c = 0; c < 2; ++c) d[c][i] = static_cast<float>(env * n[i]);
    }
    return d;
}
Signal cymbals(const Signal& like, std::uint64_t seed) {
    Signal d(2, like.frames(), like.sampleRate);
    Rng rng(seed);
    const double fs = like.sampleRate;
    for (int c = 0; c < 2; ++c) {
        std::vector<double> n(like.frames());
        for (auto& v : n) v = rng.gauss();
        gen::highpass(n, fs, 4000.0);
        gen::highpass(n, fs, 4000.0);
        for (std::size_t i = 0; i < n.size(); ++i) {
            const double t = std::fmod(static_cast<double>(i) / fs + 3.5, 4.0);
            d[c][i] = static_cast<float>(std::min(1.0, t / 0.005) * std::exp(-t / 0.9) * n[i]);
        }
    }
    return d;
}
Signal air(const Signal& voice, std::uint64_t seed) { // breath noise above 10 kHz that comes and goes with the voice
    Signal d(2, voice.frames(), voice.sampleRate);
    Rng rng(seed);
    const double fs = voice.sampleRate;
    std::vector<double> n(voice.frames()), e(voice.frames());
    for (auto& v : n) v = rng.gauss();
    gen::highpass(n, fs, 10000.0);
    gen::highpass(n, fs, 10000.0);
    double s = 0.0;
    const double a = std::exp(-1.0 / (0.03 * fs));
    for (std::size_t i = 0; i < n.size(); ++i) {
        s = a * s + (1.0 - a) * std::fabs(static_cast<double>(voice[0][i]));
        for (int c = 0; c < 2; ++c) d[c][i] = static_cast<float>(s * n[i]);
    }
    return d;
}
Signal tail(const Signal& voice, std::uint64_t seed) {
    Signal w = voice;
    gen::addReverbTail(w, 1.8, -12.0, seed);
    add(w, voice, -1.0);
    return w;
}

std::vector<KeepSpec> keepSpecs(double fs, std::uint64_t seed) {
    std::vector<KeepSpec> v;
    struct Form { const char* name; double note, gap; bool plucked; };
    for (double f0 : {60.0, 100.0, 120.0})
        for (const Form& fm : {Form{"plucked, 4 s notes", 3.8, 0.2, true}, Form{"synth, 7.5 s notes", 7.4, 0.1, false}, Form{"synth, one note held all song", 1e9, 0.0, false}}) {
            const std::string nm = "bass held at exactly " + std::to_string(static_cast<int>(f0)) + " Hz (" + fm.name + ")";
            v.push_back({"hum", "10 Hum Null", nm, [=] {
                             KeepCase k{"hum", "10 Hum Null", nm, {}, {}, true};
                             const auto b = gen::musicBed(fs, 30.0, seed, false, 132.0);
                             k.song = b.stems[1];
                             add(k.song, b.stems[2]);
                             add(k.song, b.stems[3]);
                             for (int h = 1; h <= 4; ++h) {
                                 Signal p = bassHarmonic(fs, 30.0, f0, h, fm.note, fm.gap, fm.plucked, seed + 40);
                                 add(k.song, p);
                                 k.parts.push_back({"harmonic " + std::to_string(h), std::move(p)});
                             }
                             return k;
                         }});
        }
    const char* what[] = {"quiet breaths", "soft cymbals", "reverb tails", "air"};
    for (int m = 0; m < 2; ++m)
        for (int w = 0; w < 4; ++w)
            for (int hiss = 0; hiss < 3; ++hiss) {
                const std::string nm = std::string(what[w]) + (m ? ", full mix" : ", voice and keys") + (hiss == 0 ? ", no hiss" : hiss == 1 ? ", hiss at -50 dB" : ", hiss at -40 dB");
                v.push_back({"denoise", "09 Noise Phantom", nm, [=] {
                                 KeepCase k{"denoise", "09 Noise Phantom", nm, {}, {}, hiss == 0};
                                 const auto b = gen::musicBed(fs, 14.0, seed, false, 132.0);
                                 k.song = b.stems[2];
                                 add(k.song, b.stems[1]);
                                 if (m) { add(k.song, b.stems[0]); add(k.song, b.stems[3]); }
                                 const double lvl = gen::rmsLinear(k.song);
                                 Signal d = w == 0 ? breaths(k.song, seed + 41) : w == 1 ? cymbals(k.song, seed + 42) : w == 2 ? tail(b.stems[2], seed + 43) : air(b.stems[2], seed + 44);
                                 setLevel(d, lvl * std::pow(10.0, -30.0 / 20.0));
                                 add(k.song, d);
                                 k.parts.push_back({what[w], std::move(d)});
                                 if (hiss) gen::addNoise(k.song, hiss == 1 ? -50.0 : -40.0, seed + 45);
                                 return k;
                             }});
            }
    return v;
}
} // namespace

void gate9Keep(Report& r, const std::vector<std::string>& only, std::uint64_t seed, int workers) {
    std::vector<KeepSpec> specs;
    for (auto& s : keepSpecs(48000.0, seed))
        if (only.empty() || std::any_of(only.begin(), only.end(), [&](const std::string& o) { return s.slot == o || s.module.rfind(o, 0) == 0; })) specs.push_back(std::move(s));
    struct Row { std::string text; std::vector<Check> checks; };
    std::vector<Row> rows(specs.size());
    std::atomic<std::size_t> next{0};
    std::mutex mx;
    auto work = [&] {
        for (std::size_t i = next++; i < specs.size(); i = next++) {
            const KeepCase k = specs[i].make();
            const auto g = runGuarded(k.slot, k.song);
            const std::pair<const char*, Signal> outs[] = {{"with the safety checks", g.out}, {"engine alone", runAlone(k.slot, k.song)}};
            for (const auto& [how, y] : outs) {
                double worst = 0.0;
                std::string which;
                for (const auto& [n, p] : k.parts)
                    if (const double c = partChangeDb(k.song, y, p); std::fabs(c) > std::fabs(worst)) { worst = c; which = n; }
                const double all = diffEnergy(k.song, y) > 0.0 ? nullResidualDb(k.song, y) : -400.0;
                rows[i].checks.push_back(Check{"G9", k.module + ": " + k.name, std::string("survives at 100%, ") + how, std::fabs(worst) <= kKeepMaxDb, false, worst, kKeepMaxDb, "dB", which + (g.status.empty() ? "" : "; " + g.status)});
                if (k.nothingWrong)
                    rows[i].checks.push_back(Check{"G9", k.module + ": " + k.name, std::string("a song with nothing wrong stays as it is, ") + how, all <= kCleanMaxDb, false, all, kCleanMaxDb, "dB re song", g.status});
                const std::lock_guard<std::mutex> l(mx);
                std::printf("  G9 %-62s %-23s part %7.2f dB, song changed %7.1f dB  %s\n", k.name.c_str(), how, worst, all,
                            std::fabs(worst) <= kKeepMaxDb && (!k.nothingWrong || all <= kCleanMaxDb) ? "ok" : "FAIL");
                std::fflush(stdout);
            }
        }
    };
    std::vector<std::thread> pool;
    for (int t = 0; t < std::max(1, workers); ++t) pool.emplace_back(work);
    for (auto& t : pool) t.join();
    for (auto& w : rows)
        for (auto& c : w.checks) r.add(std::move(c));
}

} // namespace qa::cw
