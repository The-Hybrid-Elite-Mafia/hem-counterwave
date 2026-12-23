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
    Signal defect;                                     // a planted defect that must still go (empty: none)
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

// The same bass as a list of notes (start, end) in seconds. decay 0 = holds its level.
struct BassNotes {
    double f0 = 60.0, level = 0.16, decay = 0.0, attack = 0.01, release = 0.05;
    std::vector<std::pair<double, double>> notes;
};
Signal bassPart(double fs, double sec, const BassNotes& b, int h, std::uint64_t seed) {
    Signal s(2, gen::framesFor(fs, sec), fs);
    Rng rng(seed);
    for (const auto& [t0, t1] : b.notes) {
        const double ph = rng.uniform(0.0, 2.0 * kPi);
        for (std::size_t i = gen::framesFor(fs, t0); i < std::min(s.frames(), gen::framesFor(fs, t1)); ++i) {
            const double t = static_cast<double>(i) / fs - t0;
            const double env = std::max(0.0, std::min({1.0, t / b.attack, (t1 - t0 - t) / b.release})) * (b.decay > 0.0 ? std::exp(-t / b.decay) : 1.0);
            const auto v = static_cast<float>(b.level * env / h * std::sin(2.0 * kPi * b.f0 * h * t + ph * h));
            s[0][i] += v;
            s[1][i] += v;
        }
    }
    return s;
}
std::vector<std::pair<double, double>> every(double from, double to, double note, double gap) {
    std::vector<std::pair<double, double>> v;
    for (double t = from; t < to - 0.1; t += note + gap) v.push_back({t, std::min(t + note, to)});
    return v;
}
Signal mainsHum(double fs, double sec, double f0, double level, double offFrom, double offTo) { // the damage matrix's kind of hum
    Signal s(2, gen::framesFor(fs, sec), fs);
    const double a[] = {1.0, 0.5, 0.35, 0.2, 0.12};
    double ph = 0.0; // wanders as the grid does (gen::gridWanderHz); hum exact to the sample clock is left alone by design
    for (std::size_t i = 0; i < s.frames(); ++i) {
        const double t = static_cast<double>(i) / fs;
        const double on = std::clamp(std::max((offFrom - t) / 0.005, (t - offTo) / 0.005), 0.0, 1.0);
        ph += 2.0 * kPi * (f0 + gen::gridWanderHz(t)) / fs;
        double v = 0.0;
        for (int h = 1; h <= 5; ++h) v += a[h - 1] * std::sin(h * ph + 0.7 * h);
        s[0][i] = s[1][i] = static_cast<float>(level * on * v);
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

// ---- wide parts of a dry song: no room anywhere, but left and right are not the same sound ----
// One harmonic voice: a note list at `beat` steps, sung or played by one player. Every player has a tuning, a timing and a
// vibrato of his own.
struct Player {
    double cents = 0.0, lateMs = 0.0, vibHz = 0.0, vibCents = 0.0, attack = 0.01, release = 0.05, decay = 0.0, tilt = 1.0, topHz = 5000.0;
};
void play(std::vector<double>& y, double fs, const std::vector<double>& notes, double step, double len, const Player& p, Rng& rng) {
    double t0 = 0.0;
    for (std::size_t n = 0; t0 < static_cast<double>(y.size()) / fs; ++n, t0 = static_cast<double>(n) * step) {
        const double at = std::max(0.0, t0 + (p.lateMs + 0.3 * p.lateMs * rng.gauss()) / 1000.0);
        const double f = notes[n % notes.size()] * std::pow(2.0, (p.cents + 2.0 * rng.gauss()) / 1200.0);
        const int H = std::max(1, static_cast<int>(p.topHz / f));
        std::vector<double> ph(static_cast<std::size_t>(H) + 1);
        for (double& v : ph) v = rng.uniform(0.0, 2.0 * kPi);
        const double lfo = rng.uniform(0.0, 2.0 * kPi);
        double turn = 0.0;
        for (std::size_t i = gen::framesFor(fs, at); i < y.size(); ++i) {
            const double u = static_cast<double>(i) / fs - at;
            if (u >= len) break;
            turn += 2.0 * kPi * f / fs * (1.0 + p.vibCents / 1731.0 * std::sin(2.0 * kPi * p.vibHz * u + lfo));
            const double env = std::min({1.0, u / p.attack, (len - u) / p.release}) * (p.decay > 0.0 ? std::exp(-u / p.decay) : 1.0);
            double v = 0.0;
            for (int h = 1; h <= H; ++h) v += std::sin(h * turn + ph[static_cast<std::size_t>(h)]) / std::pow(h, p.tilt);
            y[i] += env * v;
        }
    }
}
Signal widePart(int kind, double fs, double sec, std::uint64_t seed) {
    Signal s(2, gen::framesFor(fs, sec), fs);
    Rng rng(seed);
    std::vector<double> y[2] = {std::vector<double>(s.frames()), std::vector<double>(s.frames())};
    const double bar = 4.0 * 60.0 / 132.0;
    const std::vector<std::vector<double>> chord{{220.0, 246.94, 196.0, 220.0}, {277.18, 293.66, 246.94, 261.63}, {329.63, 369.99, 293.66, 329.63}};
    if (kind == 0) { // wide pad: every note has its own detuned oscillator left and right
        for (const auto& notes : chord)
            for (int c = 0; c < 2; ++c) play(y[c], fs, notes, bar, bar * 1.15, {c ? 7.0 : -7.0, 0.0, 0.0, 0.0, 0.4, 0.5, 0.0, 1.4, 4000.0}, rng);
    } else if (kind == 1) { // the same riff played twice, one take hard left, one hard right, driven hard
        for (int c = 0; c < 2; ++c) {
            const Player p{c ? 4.0 : -3.0, c ? 14.0 : 6.0, 0.0, 0.0, 0.004, 0.03, 0.8, 0.8, 5000.0};
            play(y[c], fs, {110.0, 110.0, 146.83, 164.81}, bar / 8.0, bar / 8.0 * 0.92, p, rng);
            play(y[c], fs, {164.81, 164.81, 220.0, 246.94}, bar / 8.0, bar / 8.0 * 0.92, p, rng);
            for (double& v : y[c]) v = std::tanh(1.5 * v);
        }
    } else if (kind == 2) { // stereo chorus: one keyboard, a slowly moving copy on each side
        std::vector<double> m(s.frames());
        for (const auto& notes : chord) play(m, fs, notes, bar / 2.0, bar / 2.0 * 0.95, {0.0, 0.0, 0.0, 0.0, 0.01, 0.05, 1.2, 1.3, 5000.0}, rng);
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < m.size(); ++i) {
                const double t = static_cast<double>(i) / fs;
                const double pos = static_cast<double>(i) - fs * (0.012 + 0.004 * std::sin(2.0 * kPi * 0.6 * t + (c ? 0.5 * kPi : 0.0)));
                if (pos < 1.0) continue;
                const auto k = static_cast<std::size_t>(pos);
                const double u = pos - static_cast<double>(k);
                y[c][i] = 0.7 * m[i] + 0.7 * ((1.0 - u) * m[k] + u * m[std::min(k + 1, m.size() - 1)]);
            }
    } else { // backing voices: six singers, three on each side
        for (int v = 0; v < 6; ++v)
            play(y[v % 2], fs, chord[static_cast<std::size_t>(v / 2)], bar / 2.0, bar / 2.0 * 0.85, {rng.gauss() * 8.0, 10.0 + 8.0 * std::fabs(rng.gauss()), 5.0 + 0.4 * rng.gauss(), 15.0, 0.07, 0.12, 0.0, 1.5, 4000.0}, rng);
    }
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < s.frames(); ++i) s[c][i] = static_cast<float>(y[c][i]);
    return s;
}

std::vector<KeepSpec> keepSpecs(double fs, std::uint64_t seed) {
    std::vector<KeepSpec> v;
    struct Form { const char* name; double note, gap; bool plucked; };
    for (double f0 : {60.0, 100.0, 120.0})
        for (const Form& fm : {Form{"plucked, 4 s notes", 3.8, 0.2, true}, Form{"synth, 7.5 s notes", 7.4, 0.1, false}, Form{"synth, one note held all song", 1e9, 0.0, false}}) {
            const std::string nm = "bass held at exactly " + std::to_string(static_cast<int>(f0)) + " Hz (" + fm.name + ")";
            v.push_back({"hum", "10 Hum Null", nm, [=] {
                             KeepCase k{"hum", "10 Hum Null", nm, {}, {}, true, {}};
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
    // Found by the plugin audit and the fix check on 2026-12-22: rests, a late entry, an early end, notes that ring into each
    // other, short gaps, a very quiet bass, and a bass with real hum under it.
    struct Bass { const char* name; BassNotes b; double sec; bool drums; double hum; };
    const std::vector<Bass> bass{
        {"quiet bass, 60 Hz, one 2 s rest", {60.0, 0.02, 0.0, 0.01, 0.05, {{0.0, 20.0}, {22.0, 45.0}}}, 45.0, false, 0.0},
        {"quiet bass, 60 Hz, comes in at 10 s", {60.0, 0.02, 0.0, 0.01, 0.05, {{10.0, 45.0}}}, 45.0, false, 0.0},
        {"quiet bass, 60 Hz, stops at 35 s", {60.0, 0.02, 0.0, 0.01, 0.05, {{0.0, 35.0}}}, 45.0, false, 0.0},
        {"808 at 60 Hz every 2 s, ringing into the next, full mix", {60.0, 0.25, 0.9, 0.005, 0.01, every(0.0, 30.0, 2.0, 0.0)}, 30.0, true, 0.0},
        {"bass at 120 Hz, 3 s notes, 0.05 s gaps", {120.0, 0.1, 0.0, 0.01, 0.02, every(0.0, 30.0, 3.0, 0.05)}, 30.0, false, 0.0},
        {"very quiet bass at 60 Hz, 8 s notes, 0.2 s gaps", {60.0, 0.008, 0.0, 0.01, 0.05, every(0.0, 30.0, 8.0, 0.2)}, 30.0, false, 0.0},
        {"very quiet bass at 120 Hz, 8 s notes, 0.2 s gaps", {120.0, 0.008, 0.0, 0.01, 0.05, every(0.0, 30.0, 8.0, 0.2)}, 30.0, false, 0.0},
        {"bass at 60 Hz, 3 s notes, with real 60 Hz hum under it", {60.0, 0.1, 0.0, 0.01, 0.05, every(0.5, 30.0, 3.0, 0.3)}, 30.0, false, 0.02},
        {"808 at 100 Hz every 2 s, with real 50 Hz hum under it", {100.0, 0.25, 0.9, 0.005, 0.01, every(0.0, 30.0, 2.0, 0.0)}, 30.0, false, 0.02}};
    for (const auto& b : bass)
        v.push_back({"hum", "10 Hum Null", b.name, [=] {
                         KeepCase k{"hum", "10 Hum Null", b.name, {}, {}, b.hum == 0.0, {}};
                         const auto m = gen::musicBed(fs, b.sec, seed, false, 132.0);
                         k.song = m.stems[1];
                         add(k.song, m.stems[2]);
                         add(k.song, m.stems[3]);
                         if (b.drums) add(k.song, m.stems[0]);
                         for (int h = 1; h <= 4; ++h) {
                             Signal p = bassPart(fs, b.sec, b.b, h, seed + 40);
                             add(k.song, p);
                             k.parts.push_back({"harmonic " + std::to_string(h), std::move(p)});
                         }
                         if (b.hum > 0.0) {
                             k.defect = mainsHum(fs, b.sec, b.b.f0 == 100.0 ? 50.0 : 60.0, b.hum, 1e9, 1e9);
                             add(k.song, k.defect);
                         }
                         return k;
                     }});
    // The other side: real hum must still go when it drops out for a moment.
    for (double off : {0.0, 0.1, 0.5})
        for (double f0 : {50.0, 60.0}) {
            const std::string nm = "real " + std::to_string(static_cast<int>(f0)) + " Hz hum" + (off > 0.0 ? ", one dropout of " + std::to_string(off).substr(0, 3) + " s" : ", no dropout") + " (must go)";
            v.push_back({"hum", "10 Hum Null", nm, [=] {
                             KeepCase k{"hum", "10 Hum Null", nm, {}, {}, false, {}};
                             k.song = gen::musicBed(fs, 30.0, seed, false, 132.0).mix;
                             k.defect = mainsHum(fs, 30.0, f0, 0.03, off > 0.0 ? 12.0 : 1e9, 12.0 + off);
                             add(k.song, k.defect);
                             return k;
                         }});
        }
    const char* what[] = {"quiet breaths", "soft cymbals", "reverb tails", "air"};
    for (int m = 0; m < 2; ++m)
        for (int w = 0; w < 4; ++w)
            for (int hiss = 0; hiss < 3; ++hiss) {
                const std::string nm = std::string(what[w]) + (m ? ", full mix" : ", voice and keys") + (hiss == 0 ? ", no hiss" : hiss == 1 ? ", hiss at -50 dB" : ", hiss at -40 dB");
                v.push_back({"denoise", "09 Noise Phantom", nm, [=] {
                                 KeepCase k{"denoise", "09 Noise Phantom", nm, {}, {}, hiss == 0, {}};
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
    // Space Reclaim takes out what has no fixed place between left and right. In a dry song that is music.
    const char* wide[] = {"wide pad", "doubled guitars", "stereo chorus", "wide backing voices"};
    for (int w = 0; w < 4; ++w)
        for (double lv : {-12.0, -3.0, 1e9}) {
            const std::string nm = std::string(wide[w]) + (lv > 100.0 ? ", on its own, dry" : lv < -10.0 ? " under a dry full mix" : ", loud in a dry full mix");
            v.push_back({"dereverb", "14 Space Reclaim", nm, [=] {
                             KeepCase k{"dereverb", "14 Space Reclaim", nm, {}, {}, true, {}};
                             Signal d = widePart(w, fs, 14.0, seed + 60);
                             if (lv < 100.0) {
                                 k.song = gen::musicBed(fs, 14.0, seed, false, 132.0).mix;
                                 setLevel(d, gen::rmsLinear(k.song) * std::pow(10.0, lv / 20.0));
                                 add(k.song, d);
                             } else {
                                 setLevel(d, 0.1);
                                 k.song = d;
                             }
                             k.parts.push_back({wide[w], std::move(d)});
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
                double gone = 0.0;
                if (k.defect.frames() > 0) {
                    gone = -partChangeDb(k.song, y, k.defect);
                    rows[i].checks.push_back(Check{"G9", k.module + ": " + k.name, std::string("the real defect still goes (dB taken out), ") + how, gone >= kMinDropDb, false, gone, kMinDropDb, "dB", g.status});
                }
                const std::lock_guard<std::mutex> l(mx);
                std::printf("  G9 %-62s %-23s part %7.2f dB, song changed %7.1f dB, defect out %6.2f dB  %s\n", k.name.c_str(), how, worst, all, gone,
                            std::fabs(worst) <= kKeepMaxDb && (k.defect.frames() == 0 || gone >= kMinDropDb) && (!k.nothingWrong || all <= kCleanMaxDb) ? "ok" : "FAIL");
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
