#include "tests/qa_harness/DamageCases.h"

#include "core/lab/SpectralDefects.h"
#include "engines/stems/StemSession.h"
#include "tests/qa_harness/LevelDrops.h"
#include "tests/qa_harness/RateChange.h"
#include "tests/qa_harness/SignalGenerators.h"
#include "tests/qa_harness/SignalMetrics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>

namespace qa::cw {
namespace {
using ::cw::AudioBuffer;

AudioBuffer toBuffer(const Signal& s) {
    AudioBuffer b(s.channels(), s.frames(), s.sampleRate);
    for (int c = 0; c < s.channels(); ++c)
        for (std::size_t i = 0; i < s.frames(); ++i) b.channel(c)[i] = s[c][i];
    return b;
}
Signal toSignal(const AudioBuffer& b) {
    Signal s(b.channels(), b.frames(), b.sampleRate());
    for (int c = 0; c < b.channels(); ++c)
        for (std::size_t i = 0; i < b.frames(); ++i) s[c][i] = static_cast<float>(b.channel(c)[i]);
    return s;
}
void addScaled(Signal& x, const AudioBuffer& d) {
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) x[c][i] = static_cast<float>(x[c][i] + d.channel(c)[i]);
}
void addSignal(Signal& x, const Signal& d, double g = 1.0) {
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) x[c][i] = static_cast<float>(x[c][i] + g * d[c][i]);
}
double dbPow(double p) { return 10.0 * std::log10(std::max(p, 1e-300)); }

// Error against the clean original inside one band, dB.
std::function<double(const Signal&)> bandError(const Signal& clean, double lo, double hi) {
    return [clean, lo, hi](const Signal& y) {
        double e = 0.0;
        const std::size_t n = nextPow2(y.frames());
        for (int c = 0; c < y.channels(); ++c) {
            std::vector<std::complex<double>> X(n);
            for (std::size_t i = 0; i < y.frames(); ++i) X[i] = static_cast<double>(y[c][i]) - clean[c][i];
            fft(X, false);
            for (std::size_t k = 1; k < n / 2; ++k) {
                const double f = static_cast<double>(k) * y.sampleRate / static_cast<double>(n);
                if (f >= lo && f < hi) e += std::norm(X[k]);
            }
        }
        return dbPow(e);
    };
}

struct Material {
    Signal clean;
    std::vector<std::size_t> hits;
};

// ---- a voice with natural S sounds ----
// The bed's lead vocal plus an S (5-10 kHz noise, 70-130 ms) in the breath before about every other phrase and at
// phrase ends. A natural S sits 8 dB (+-2 dB) under the vocal's own level: it belongs to the singer and must be kept.
// The damage is the same S sounds made louder by `excessDb`.
struct Sung {
    Signal voice;  // with natural S
    Signal excess; // what a boost adds (add it to get the harsh version)
};
Sung sung(const Signal& lead, double excessDb, std::uint64_t seed) {
    const double fs = lead.sampleRate;
    Rng rng(seed ^ 0x5151u);
    Sung s{lead, Signal(lead.channels(), lead.frames(), fs)};
    const double base = gen::rmsLinear(lead) * std::pow(10.0, -8.0 / 20.0);
    const double boost = std::pow(10.0, excessDb / 20.0) - 1.0;
    for (double t = 0.5; t + 0.5 < lead.seconds(); t += rng.uniform(0.5, 0.9)) {
        const std::size_t t0 = gen::framesFor(fs, t), len = gen::framesFor(fs, rng.uniform(0.07, 0.13));
        std::vector<double> n(len + 512);
        for (auto& v : n) v = rng.gauss();
        const double from = rng.uniform(4800.0, 5600.0); // drawn on its own: which argument is drawn first differs between compilers
        gen::bandpass(n, fs, from, rng.uniform(8500.0, 10500.0));
        double e = 0.0;
        for (std::size_t i = 512; i < n.size(); ++i) e += n[i] * n[i];
        const double g = base * std::pow(10.0, rng.uniform(-2.0, 2.0) / 20.0) / std::sqrt(std::max(e / static_cast<double>(len), 1e-300));
        for (std::size_t i = 0; i < len && t0 + i < lead.frames(); ++i) {
            const double env = std::min({1.0, static_cast<double>(i) / (0.012 * fs), static_cast<double>(len - i) / (0.025 * fs)});
            for (int c = 0; c < lead.channels(); ++c) {
                const double v = g * env * n[512 + i] * (c == 0 ? 0.95 : 0.85);
                s.voice[c][t0 + i] = static_cast<float>(s.voice[c][t0 + i] + v);
                s.excess[c][t0 + i] = static_cast<float>(boost * v);
            }
        }
    }
    return s;
}

// ---- the lead vocal at a normal level for a finished song (Sibilance Zero, full-mix rows only) ----
// In the bed the lead vocal sits far under the band. That is fine as a backdrop for the other rows, but no finished
// song is mixed like that, and a de-esser that is safe on real mixes cannot find its S sounds there. The published
// measure and number: the lead-vocal-to-accompaniment ratio (A-weighted level of the lead vocal over that of
// everything else, taken where the vocal is sung: stretches more than 20 dB under the vocal's loudest are left out)
// of chart songs has stayed around +1 dB since about 1975. Gerdes and Siedenburg, "Lead-vocal level in recordings of
// popular music 1946-2020", JASA Express Letters 3, 043201 (2023), doi 10.1121/10.0017773.
constexpr double kNormalLeadToAccompanimentDb = 1.0;

// A-weighting (IEC 61672) as a power gain; its +2 dB normalisation cancels in a ratio and is left out.
double aWeightPower(double hz) {
    const double f2 = hz * hz;
    const double r = 12194.0 * 12194.0 * f2 * f2 /
                     ((f2 + 20.6 * 20.6) * std::sqrt((f2 + 107.7 * 107.7) * (f2 + 737.9 * 737.9)) * (f2 + 12194.0 * 12194.0));
    return r * r;
}
// A-weighted energy of every 4096-sample frame (hop 2048, Hann window), channels summed.
std::vector<double> aWeightedFrames(const Signal& x) {
    const std::size_t n = 4096, hop = 2048;
    std::vector<double> win(n), weight(n / 2, 0.0), out;
    for (std::size_t i = 0; i < n; ++i) win[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(n));
    for (std::size_t k = 1; k < n / 2; ++k) weight[k] = aWeightPower(static_cast<double>(k) * x.sampleRate / static_cast<double>(n));
    std::vector<std::complex<double>> X(n);
    for (std::size_t a = 0; a + n <= x.frames(); a += hop) {
        double e = 0.0;
        for (int c = 0; c < x.channels(); ++c) {
            for (std::size_t i = 0; i < n; ++i) X[i] = win[i] * static_cast<double>(x[c][a + i]);
            fft(X, false);
            for (std::size_t k = 1; k < n / 2; ++k) e += weight[k] * std::norm(X[k]);
        }
        out.push_back(e);
    }
    return out;
}
// Lead-vocal-to-accompaniment ratio in dB, measured the way the paper above measures it.
double leadToAccompanimentDb(const Signal& lead, const Signal& rest) {
    const auto v = aWeightedFrames(lead), r = aWeightedFrames(rest);
    double top = 0.0, sv = 0.0, sr = 0.0;
    for (double e : v) top = std::max(top, e);
    for (std::size_t i = 0; i < v.size() && i < r.size(); ++i)
        if (v[i] >= 0.01 * top) { sv += v[i]; sr += r[i]; }
    return dbPow(sv) - dbPow(sr);
}
void scaleSignal(Signal& x, double g) {
    for (auto& c : x.ch)
        for (float& v : c) v = static_cast<float>(g * v);
}

// ---- a resonance that rings when the music excites it (two-pole resonator, Q 60) ----
void addRinging(Signal& x, double hz, double peakDb) {
    const double fs = x.sampleRate, w = 2.0 * kPi * hz / fs, al = std::sin(w) / (2.0 * 60.0), a0 = 1.0 + al;
    const double g = std::pow(10.0, peakDb / 20.0) - 1.0;
    for (auto& c : x.ch) {
        auto d = gen::toDouble(c);
        gen::biquadInPlace(d, al / a0, 0.0, -al / a0, -2.0 * std::cos(w) / a0, (1.0 - al) / a0);
        for (std::size_t i = 0; i < c.size(); ++i) c[i] = static_cast<float>(c[i] + g * d[i]);
    }
}

// ---- an 808: long sub-bass notes tuned right around the mains fundamental (A1 55, A#1 58.27, B1 61.74, C2 65.41 Hz) ----
// Each note drops in pitch over its first 30 ms, rings for 2 or 4 beats and is driven a little (2nd and 3rd harmonics
// near 120 and 180 Hz). Centred, as loud as the rest of the mix together. Added to the CLEAN song: it is music.
void add808(Signal& x, std::uint64_t seed) {
    const double fs = x.sampleRate, beat = 60.0 / 132.0;
    const double notes[] = {58.27, 61.74, 55.0, 65.41, 61.74, 58.27};
    Rng rng(seed ^ 0x808u);
    std::vector<double> s(x.frames(), 0.0);
    int k = 0;
    for (double t = 0.0; t < x.seconds();) {
        const double len = beat * (rng.uniform() < 0.5 ? 2.0 : 4.0), f = notes[k++ % 6];
        const std::size_t t0 = gen::framesFor(fs, t), n = gen::framesFor(fs, 0.92 * len);
        double ph = 0.0;
        for (std::size_t i = 0; i < n && t0 + i < s.size(); ++i) {
            const double ti = static_cast<double>(i) / fs;
            ph += 2.0 * kPi * f * (1.0 + 0.6 * std::exp(-ti / 0.03)) / fs;
            const double env = std::min({1.0, ti / 0.004, static_cast<double>(n - i) / (0.02 * fs)}) * std::exp(-ti / 1.6);
            s[t0 + i] += std::tanh(1.4 * env * (std::sin(ph) + 0.18 * std::sin(2.0 * ph)));
        }
        t += len;
    }
    double e = 0.0;
    for (double v : s) e += v * v;
    const double g = gen::rmsLinear(x) / std::sqrt(std::max(e / static_cast<double>(s.size()), 1e-300));
    for (auto& c : x.ch)
        for (std::size_t i = 0; i < c.size(); ++i) c[i] = static_cast<float>(c[i] + g * s[i]);
}

// ---- hum that is there, drops out (8.5 - 15.2 s) and comes back 3 dB quieter; 30 ms fades ----
void addHumWithDropout(Signal& x, double f0, double levelDbReSignal) {
    Signal y = x;
    gen::addHum(y, f0, levelDbReSignal, 3);
    const double fs = x.sampleRate, fade = 0.03;
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double t = static_cast<double>(i) / fs;
            const double g = t < 8.5 ? 1.0 : t < 8.5 + fade ? 1.0 - (t - 8.5) / fade : t < 15.2 ? 0.0 : t < 15.2 + fade ? 0.708 * (t - 15.2) / fade : 0.708;
            x[c][i] = static_cast<float>(x[c][i] + g * (static_cast<double>(y[c][i]) - x[c][i]));
        }
}

const char* kLevels[3] = {"light", "medium", "heavy"};
} // namespace

std::vector<DamageSpec> damageSpecs(double fs, std::uint64_t seed) {
    std::vector<DamageSpec> v;
    using Mat = std::function<Material()>;
    auto mix = [fs](double sec, std::uint64_t sd) -> Mat { return [=] { auto b = gen::musicBed(fs, sec, sd, false, 132.0); return Material{b.mix, b.hits}; }; };
    auto voice = [fs](double sec, std::uint64_t sd, double top) -> Mat { return [=] { return Material{gen::harmonicTone(fs, sec, 196.0, 0.0, sd, 12.0, top), {}}; }; };
    auto stem = [fs](double sec, std::uint64_t sd, std::size_t k) -> Mat {
        return [=] {
            auto b = gen::musicBed(fs, sec, sd, false, 132.0);
            return Material{b.stems[k], k == 3 ? b.hits : std::vector<std::size_t>{}};
        };
    };
    // one row = three cases: plant(signal, level 0..2)
    auto row = [&](const std::string& module, const std::string& slot, const std::string& material, std::function<Material()> mat,
                   std::array<std::string, 3> names, std::function<void(Signal&, int)> plant,
                   std::function<void(ArtifactCase&)> score = {}, std::vector<::cw::surgeon::Box> boxes = {}) {
        for (int l = 0; l < 3; ++l)
            v.push_back({module, slot, material, kLevels[l], [=] {
                             DamageCase d{module, slot, material, kLevels[l], {}, {}, {}};
                             Material m = mat();
                             d.c.name = names[static_cast<std::size_t>(l)];
                             d.c.clean = std::move(m.clean);
                             d.c.dirty = d.c.clean;
                             plant(d.c.dirty, l);
                             if (score) score(d.c);
                             d.hits = std::move(m.hits);
                             d.boxes = boxes;
                             return d;
                         }});
    };
    auto inBand = [](double lo, double hi) {
        return [=](ArtifactCase& c) {
            c.defectDb = bandError(c.clean, lo, hi);
            c.defectUnit = "dB error " + std::to_string(static_cast<int>(lo / 1000.0)) + "-" + std::to_string(static_cast<int>(hi / 1000.0)) + " kHz";
        };
    };

    row("01 Impulse Zero", "declick", "full mix", mix(10, seed), {"1 click a second, quiet", "3 clicks a second", "10 clicks a second, loud"}, [=](Signal& x, int l) {
        const double rate[] = {1.0, 3.0, 10.0}, g[] = {0.4, 1.0, 1.3};
        Signal d(x.channels(), x.frames(), x.sampleRate), ref = x; // clicks sized from the music's peak, then scaled
        gen::addClicks(ref, rate[l], seed + 100);
        for (int c = 0; c < x.channels(); ++c)
            for (std::size_t i = 0; i < x.frames(); ++i) d[c][i] = ref[c][i] - x[c][i];
        addSignal(x, d, g[l]);
    });
    for (int m = 0; m < 2; ++m) {
        const std::string mn = m ? "full mix" : "held voice";
        row("02 Pop Surge", "dethump", mn, m ? mix(12, seed) : voice(12, seed, 6000), {"1 pulse a second, half size", "3 pulses a second", "4 pulses a second, 1.5x size"},
            [=](Signal& x, int l) {
                const double rate[] = {1.0, 3.0, 4.0}, g[] = {0.5, 1.0, 1.5};
                Signal ref = x;
                gen::addHalfSinePulses(ref, rate[l], 6, 64, seed + 102);
                addSignal(ref, x, -1.0);
                addSignal(x, ref, g[l]);
            });
        row("03 Crackle Matrix", "decrackle", mn, m ? mix(8, seed) : voice(8, seed, 6000), {"50 crackles a second", "200 a second", "500 a second"},
            [=](Signal& x, int l) { const double r[] = {50.0, 200.0, 500.0}; gen::addCrackle(x, r[l], seed + 101); });
        row("04 Fizz Eraser", "defizz", mn, m ? mix(10, seed) : voice(10, seed, 16000), {"2 dB flicker", "4 dB flicker", "8 dB flicker"},
            [=](Signal& x, int l) { const double d[] = {2.0, 4.0, 8.0}; gen::addFizz(x, 5000.0, d[l], seed + 104); }, inBand(4000, 20000));
        row("09 Noise Phantom", "denoise", mn, m ? mix(12, seed) : voice(12, seed, 6000), {"hiss at -40 dB", "hiss at -30 dB", "hiss at -20 dB"},
            [=](Signal& x, int l) { gen::addNoise(x, -40.0 + 10.0 * l, seed + 103); });
    }
    row("05 Atmos Air Clean (haze)", "spectral", "full mix", mix(12, seed), {"haze at -36 dB", "haze at -30 dB", "haze at -24 dB"},
        [=](Signal& x, int l) { addScaled(x, ::cw::lab::makeHaze(toBuffer(x), -36.0 + 6.0 * l, seed + 11)); }, inBand(2000, 18000));
    row("05 Atmos Air Clean (shimmer)", "spectral", "full mix", mix(12, seed), {"shimmer at -36 dB", "shimmer at -30 dB", "shimmer at -24 dB"},
        [=](Signal& x, int l) { addScaled(x, ::cw::lab::makeShimmer(toBuffer(x), -36.0 + 6.0 * l, seed + 12)); }, inBand(2000, 18000));
    {
        // bright hats / air above 12 kHz so there is a top band to lose
        auto bright = [=] {
            Material m = mix(8, seed)();
            gen::addSibilance(m.clean, 9000.0, 0.45 * fs, -18.0, 0.25, 60.0, seed + 107);
            return m;
        };
        for (int l = 0; l < 3; ++l) {
            const double cut = l == 0 ? 16000.0 : l == 1 ? 12000.0 : 8000.0;
            const std::string nm = "nothing above " + std::to_string(static_cast<int>(cut / 1000.0)) + " kHz";
            v.push_back({"06 Atmos Air Rebuild", "air", "full mix", kLevels[l], [=] {
                             DamageCase d{"06 Atmos Air Rebuild", "air", "full mix", kLevels[l], {}, {}, {}};
                             Material m = bright();
                             d.hits = m.hits;
                             d.c.name = nm;
                             d.c.clean = m.clean;
                             d.c.dirty = m.clean;
                             const std::size_t n = nextPow2(m.clean.frames());
                             for (auto& ch : d.c.dirty.ch) {
                                 std::vector<std::complex<double>> X(n);
                                 for (std::size_t i = 0; i < ch.size(); ++i) X[i] = ch[i];
                                 fft(X, false);
                                 for (std::size_t k = 0; k < n; ++k)
                                     if (static_cast<double>(std::min(k, n - k)) * fs / static_cast<double>(n) > cut) X[k] = 0.0;
                                 fft(X, true);
                                 for (std::size_t i = 0; i < ch.size(); ++i) ch[i] = static_cast<float>(X[i].real());
                             }
                             // a synthesised band cannot match the lost samples: judged on its level, in 2 kHz strips
                             d.c.defectDb = [clean = d.c.clean, cut](const Signal& y) {
                                 const std::size_t n2 = nextPow2(y.frames());
                                 std::vector<double> a(32, 0.0), b(32, 0.0);
                                 for (int c = 0; c < y.channels(); ++c) {
                                     std::vector<std::complex<double>> P(n2), Q(n2);
                                     for (std::size_t i = 0; i < y.frames(); ++i) { P[i] = y[c][i]; Q[i] = clean[c][i]; }
                                     fft(P, false);
                                     fft(Q, false);
                                     for (std::size_t k = 1; k < n2 / 2; ++k) {
                                         const auto s = static_cast<std::size_t>(static_cast<double>(k) * y.sampleRate / static_cast<double>(n2) / 2000.0);
                                         if (s < 32) { a[s] += std::norm(P[k]); b[s] += std::norm(Q[k]); }
                                     }
                                 }
                                 double sum = 0.0;
                                 int cnt = 0;
                                 for (std::size_t s = static_cast<std::size_t>(cut / 2000.0); s < 10; ++s, ++cnt) sum += std::min(60.0, std::fabs(dbPow(a[s] / std::max(b[s], 1e-300))));
                                 return cnt ? sum / cnt : 0.0;
                             };
                             d.c.defectUnit = "dB level error of the missing band (2 kHz strips)";
                             return d;
                         }});
        }
    }
    row("07 Clip Rebuild", "declip", "full mix", mix(8, seed), {"clipped at 70% of peak", "clipped at 50%", "clipped at 35%"},
        [](Signal& x, int l) { const double f[] = {0.7, 0.5, 0.35}; gen::hardClip(x, f[l]); });
    for (int m = 0; m < 2; ++m)
        for (int l = 0; l < 3; ++l)
            v.push_back({"08 Sibilance Zero", "spectral", m ? "full mix" : "vocal stem", kLevels[l], [=] {
                             DamageCase d{"08 Sibilance Zero", "spectral", m ? "full mix" : "vocal stem", kLevels[l], {}, {}, {}};
                             const auto b = gen::musicBed(fs, 16.0, seed, false, 132.0);
                             Sung s = sung(b.stems[2], 4.0 + 4.0 * l, seed);
                             d.c.name = "S sounds " + std::to_string(4 + 4 * l) + " dB too loud";
                             if (m) {
                                 // Full mix: the lead vocal at a normal level for a finished song (see
                                 // kNormalLeadToAccompanimentDb). The balance changes, the song's level does not;
                                 // the S sounds belong to the singer and move with the vocal.
                                 Signal rest = b.stems[0];
                                 addSignal(rest, b.stems[1]);
                                 addSignal(rest, b.stems[3]);
                                 Signal before = s.voice;
                                 addSignal(before, rest);
                                 const double lift = std::pow(10.0, (kNormalLeadToAccompanimentDb - leadToAccompanimentDb(s.voice, rest)) / 20.0);
                                 Signal after = s.voice;
                                 scaleSignal(after, lift);
                                 addSignal(after, rest);
                                 const double keep = gen::rmsLinear(before) / std::max(gen::rmsLinear(after), 1e-300);
                                 scaleSignal(s.voice, keep * lift);
                                 scaleSignal(s.excess, keep * lift);
                                 d.c.clean = s.voice;
                                 addSignal(d.c.clean, rest, keep);
                                 d.hits = b.hits;
                             } else {
                                 d.c.clean = s.voice;
                             }
                             d.c.dirty = d.c.clean;
                             addSignal(d.c.dirty, s.excess);
                             d.c.defectDb = bandError(d.c.clean, 4000.0, 13000.0);
                             d.c.defectUnit = "dB error 4-13 kHz";
                             return d;
                         }});
    row("10 Hum Null", "hum", "full mix", mix(30, seed), {"60 Hz hum at -25 dB", "60 Hz hum at -15 dB", "60 Hz hum at -5 dB"},
        [](Signal& x, int l) { gen::addHum(x, 60.0, -25.0 + 10.0 * l, 3); });
    // added with the repairs (list item 8): the same hum under an 808 tuned around 60 Hz, and hum that drops out and
    // comes back. Same pass marks as every other row.
    row("10 Hum Null", "hum", "full mix + 808", [=] { Material m = mix(30, seed)(); add808(m.clean, seed); return m; },
        {"60 Hz hum at -25 dB under an 808", "60 Hz hum at -15 dB under an 808", "60 Hz hum at -5 dB under an 808"},
        [](Signal& x, int l) { gen::addHum(x, 60.0, -25.0 + 10.0 * l, 3); });
    row("10 Hum Null", "hum", "mix, hum drops out", mix(30, seed),
        {"60 Hz hum at -25 dB, drops out and comes back", "60 Hz hum at -15 dB, drops out and comes back", "60 Hz hum at -5 dB, drops out and comes back"},
        [](Signal& x, int l) { addHumWithDropout(x, 60.0, -25.0 + 10.0 * l); });
    {
        const char* nm[] = {"bass out of phase", "right side 0.5 ms late", "right side upside down"};
        row("11/21 Phase Architect", "stereo", "full mix", mix(10, seed), {nm[0], nm[1], nm[2]}, [](Signal& x, int l) {
            if (l == 2) { gen::stereoFault(x, true); return; }
            if (l == 1) {
                const std::size_t D = gen::framesFor(x.sampleRate, 0.0005);
                std::rotate(x[1].begin(), x[1].end() - static_cast<long>(D), x[1].end());
                std::fill(x[1].begin(), x[1].begin() + static_cast<long>(D), 0.0f);
                return;
            }
            const std::size_t n = nextPow2(x.frames());
            std::vector<std::complex<double>> X(n);
            for (std::size_t i = 0; i < x.frames(); ++i) X[i] = x[1][i];
            fft(X, false);
            for (std::size_t k = 0; k < n; ++k)
                if (static_cast<double>(std::min(k, n - k)) * x.sampleRate / static_cast<double>(n) < 150.0) X[k] = -X[k];
            fft(X, true);
            for (std::size_t i = 0; i < x.frames(); ++i) x[1][i] = static_cast<float>(X[i].real());
        });
    }
    {
        const std::array<std::string, 3> nm{"0.8 s room, -10 dB", "1.2 s room, -5 dB", "2 s room, 0 dB"};
        auto plant = [=](Signal& x, int l) { const double t[] = {0.8, 1.2, 2.0}; gen::addReverbTail(x, t[l], -10.0 + 5.0 * l, seed + 105); };
        row("14 Space Reclaim", "dereverb", "vocal stem", stem(12, seed, 2), nm, plant);
        row("14 Space Reclaim", "dereverb", "drum stem", stem(12, seed, 3), nm, plant);
        row("14 Space Reclaim", "dereverb", "full mix", mix(12, seed), nm, plant);
    }
    for (int l = 0; l < 3; ++l)
        v.push_back({"15 Transient Forge", "transient", "full mix", kLevels[l], [=] {
                         DamageCase d{"15 Transient Forge", "transient", "full mix", kLevels[l], {}, {}, {}};
                         const double db = -12.0 + 6.0 * l;
                         d.c.name = "drum hits smeared 25 ms early, " + std::to_string(static_cast<int>(db)) + " dB";
                         const auto b = gen::musicBed(fs, 10.0, seed, false, 132.0);
                         d.c.clean = b.mix;
                         d.c.dirty = b.mix;
                         addSignal(d.c.dirty, gen::smearAttacks(b.stems[3], 25.0, db, seed + 106));
                         addSignal(d.c.dirty, b.stems[3], -1.0);
                         d.hits = b.hits;
                         d.c.defectDb = [clean = d.c.clean, hits = b.hits](const Signal& y) {
                             const std::size_t w = gen::framesFor(clean.sampleRate, 0.03);
                             double e = 0.0;
                             for (int ch = 0; ch < clean.channels(); ++ch) {
                                 std::vector<double> q(clean.frames());
                                 for (std::size_t i = 0; i < q.size(); ++i) q[i] = static_cast<double>(y[ch][i]) - clean[ch][i];
                                 gen::highpass(q, clean.sampleRate, 200.0);
                                 for (auto t : hits)
                                     for (std::size_t i = t > w ? t - w : 0; i < t; ++i) e += q[i] * q[i];
                             }
                             return dbPow(e);
                         };
                         d.c.defectUnit = "dB error above 200 Hz in the 30 ms before each hit";
                         return d;
                     }});
    for (int m = 0; m < 2; ++m)
        for (int l = 0; l < 3; ++l)
            v.push_back({"17 Harmonic Integrity", "warble", m ? "voice in a band" : "held voice", kLevels[l], [=] {
                             DamageCase d{"17 Harmonic Integrity", "warble", m ? "voice in a band" : "held voice", kLevels[l], {}, {}, {}};
                             const double cents = 5.0 * (1 << l);
                             d.c.name = std::to_string(static_cast<int>(cents)) + " cents of independent wobble";
                             d.c.clean = gen::harmonicTone(fs, 10.0, 196.0, 0.0, seed);
                             d.c.dirty = gen::harmonicTone(fs, 10.0, 196.0, cents, seed);
                             Signal band(2, d.c.clean.frames(), fs);
                             if (m) {
                                 const auto b = gen::musicBed(fs, 10.0, seed, false, 132.0);
                                 const double g = gen::rmsLinear(d.c.clean) * std::pow(10.0, -6.0 / 20.0) / gen::rmsLinear(b.mix); // the band 6 dB under the voice
                                 for (std::size_t k : {0u, 3u}) addSignal(band, b.stems[k], g); // bass and drums
                                 d.hits = b.hits;
                                 addSignal(d.c.clean, band);
                                 addSignal(d.c.dirty, band);
                             }
                             d.c.defectDb = [band](const Signal& y) {
                                 Signal voiceOnly = y;
                                 addSignal(voiceOnly, band, -1.0);
                                 return 20.0 * std::log10(std::max(lockInCents(voiceOnly, 196.0, 12.0), 1e-3));
                             };
                             d.c.defectUnit = "dB of the lock-in pitch error (cents rms)";
                             return d;
                         }});
    // ---- 18 Alias Guard: a song made at an old sample rate and brought up badly. The clean version is the same conversion without the copies.
    {
        using ::cw::ratechange::Converter;
        auto made = [&](const std::string& material, Mat mat, double oldRate, std::array<Converter, 3> how, std::array<double, 3> leakDb, std::array<std::string, 3> names) {
            for (std::size_t l = 0; l < 3; ++l)
                v.push_back({"18 Alias Guard", "alias", material, kLevels[l], [=] {
                                 DamageCase d{"18 Alias Guard", "alias", material, kLevels[l], {}, {}, {}};
                                 Material m = mat();
                                 const auto p = ::cw::ratechange::change(toBuffer(m.clean), oldRate, how[l], leakDb[l]);
                                 d.c.name = names[l];
                                 d.c.clean = toSignal(p.clean);
                                 d.c.dirty = toSignal(p.dirty);
                                 d.hits = std::move(m.hits);
                                 return d;
                             }});
        };
        constexpr std::array<Converter, 3> leaky{Converter::LeakyFilter, Converter::LeakyFilter, Converter::LeakyFilter};
        const std::array<double, 3> leak{-40.0, -30.0, -20.0};
        made("full mix, 32 kHz", mix(10, seed), 32000.0, leaky, leak, {"filter lets the copies through at -40 dB", "at -30 dB", "at -20 dB"});
        made("vocal stem, 24 kHz", stem(10, seed, 2), 24000.0, leaky, leak, {"filter lets the copies through at -40 dB", "at -30 dB", "at -20 dB"});
        made("full mix, 44.1 kHz", mix(10, seed), 44100.0, {Converter::Cubic, Converter::StraightLine, Converter::NearestSample}, {0.0, 0.0, 0.0}, {"cubic converter", "straight-line converter", "nearest-sample converter"});
    }
    // ---- 20 Dynamic Integrity: the level falls and comes back, six times in 10 seconds at drawn moments (LevelDrops.h)
    {
        auto drops = [&](const std::string& material, Mat mat, int channels) {
            row("20 Dynamic Integrity", "dropout", material, std::move(mat), {"6 drop-outs of 6 dB", "6 drop-outs of 12 dB", "6 drop-outs of 20 dB"},
                [=](Signal& x, int l) {
                    const double db[] = {-6.0, -12.0, -20.0};
                    const auto g = ::cw::leveldrops::gains(x.frames(), x.sampleRate, db[l], 6, seed);
                    for (int c = 0; c < std::min(channels, x.channels()); ++c)
                        for (std::size_t i = 0; i < x.frames(); ++i) x[c][i] = static_cast<float>(x[c][i] * g[i]);
                });
        };
        drops("full mix", mix(10, seed), 2);
        drops("full mix, left channel only", mix(10, seed), 1);
        drops("vocal stem", stem(10, seed, 2), 2);
    }
    row("19 Codec Recovery", "comb", "full mix", mix(10, seed), {"3.1 ms echo at 0.15", "3.1 ms echo at 0.3", "3.1 ms echo at 0.6"},
        [](Signal& x, int l) { const double g[] = {0.15, 0.3, 0.6}; gen::combFilter(x, 3.1, g[l]); });
    // ---- 13 Spectral Surgeon: one noise, one box drawn around it a little too large, as by hand. Levels are re the song's RMS.
    {
        using ::cw::surgeon::Tool;
        // a tone gliding from f0 to f1 Hz between t0 and t1, 10 ms fades, a little quieter on the right
        auto tone = [fs](Signal& x, double t0, double t1, double f0, double f1, double db) {
            const double a = std::sqrt(2.0) * gen::rmsLinear(x) * std::pow(10.0, db / 20.0);
            for (std::size_t i = 0; i < x.frames(); ++i) {
                const double t = static_cast<double>(i) / fs - t0, len = t1 - t0;
                if (t < 0.0 || t >= len) continue;
                const double s = a * std::min({1.0, t / 0.01, (len - t) / 0.01}) * std::sin(2.0 * kPi * (f0 * t + 0.5 * (f1 - f0) / len * t * t));
                x[0][i] = static_cast<float>(x[0][i] + s);
                x[1][i] = static_cast<float>(x[1][i] + 0.8 * s);
            }
        };
        const double db[] = {-20.0, -10.0, 0.0};
        row("13 Spectral Surgeon (turn down)", "surgeon", "full mix", mix(12, seed), {"squeak at -20 dB", "squeak at -10 dB", "squeak at 0 dB"},
            [=](Signal& x, int l) { tone(x, 3.1, 3.4, 2400.0, 3600.0, db[l]); }, {}, {{3.08, 3.42, 2300.0, 3700.0, Tool::TurnDown}});
        row("13 Spectral Surgeon (rebuild)", "surgeon", "full mix", mix(12, seed), {"phone beep at -20 dB", "phone beep at -10 dB", "phone beep at 0 dB"},
            [=](Signal& x, int l) { tone(x, 5.0, 5.5, 1000.0, 1000.0, db[l]); }, {}, {{4.98, 5.52, 900.0, 1100.0, Tool::Rebuild}});
        // in the breath between two sung phrases (the test voice sings 1.6 s and rests 0.4 s). Under the singing itself a noise quieter
        // than the voice cannot be boxed out (Surgeon.h, "Not possible"); that is a limit of the tool, not a case of this gate.
        row("13 Spectral Surgeon (pause)", "surgeon", "vocal stem", stem(12, seed, 2), {"squeak at -20 dB", "squeak at -10 dB", "squeak at 0 dB"},
            [=](Signal& x, int l) { tone(x, 7.68, 7.93, 2000.0, 3500.0, db[l]); }, {}, {{7.66, 7.95, 1900.0, 3700.0, Tool::TurnDown}});
        row("13 Spectral Surgeon (long whistle)", "surgeon", "full mix", mix(12, seed), {"6 s whistle at -30 dB", "6 s whistle at -20 dB", "6 s whistle at -10 dB"},
            [=](Signal& x, int l) { tone(x, 4.0, 10.0, 7300.0, 7300.0, db[l] - 10.0); }, {}, {{3.97, 10.03, 7150.0, 7450.0, Tool::TurnDown}});
    }
    row("23 Resonance Guard (ringing)", "spectral", "full mix", mix(12, seed), {"3150 Hz rings, +12 dB", "3150 Hz rings, +18 dB", "3150 Hz rings, +24 dB"},
        [](Signal& x, int l) { addRinging(x, 3150.0, 12.0 + 6.0 * l); }, inBand(2000, 5000));
    row("23 Resonance Guard (whistle)", "spectral", "full mix", mix(12, seed), {"whistle at -26 dB", "whistle at -20 dB", "whistle at -14 dB"},
        [](Signal& x, int l) { addScaled(x, ::cw::lab::makeWhistle(toBuffer(x), 3150.0, -26.0 + 6.0 * l, 2.0, 8.0)); }, inBand(2000, 5000));
    for (int l = 0; l < 3; ++l)
        v.push_back({"Stem bleed removal", "bleed", "vocal stem", kLevels[l], [=] {
                         DamageCase d{"Stem bleed removal", "bleed", "vocal stem", kLevels[l], {}, {}, {}};
                         const double db = -24.0 + 6.0 * l;
                         const auto b = gen::musicBed(fs, 12.0, seed, false, 132.0);
                         d.c.name = "drums and keys leak in at " + std::to_string(static_cast<int>(db)) + " dB";
                         d.c.clean = b.stems[2];
                         d.c.dirty = b.stems[2];
                         for (std::size_t k : {1u, 3u}) addSignal(d.c.dirty, b.stems[k], std::pow(10.0, db / 20.0));
                         // as STEM VIEW runs it: the whole stem set, Gentle Clean
                         d.run = [st = b.stems](const Signal& vocal) {
                             std::vector<::cw::stems::StemInput> in;
                             const char* nm[] = {"Bass", "Keys", "Lead Vocal", "Drums"};
                             for (std::size_t k = 0; k < 4; ++k) {
                                 ::cw::stems::StemInput si;
                                 si.label = nm[k];
                                 si.audio = toBuffer(k == 2 ? vocal : st[k]);
                                 in.push_back(std::move(si));
                             }
                             Signal out = vocal;
                             ::cw::stems::SessionOptions o;
                             o.maxWorkers = 1;
                             (void)::cw::stems::runStemSession(in, nullptr, ::cw::clean::presetSettings(::cw::clean::Preset::GentleClean), o,
                                 [&](std::size_t i, const AudioBuffer& y, const ::cw::clean::ChainReport&) {
                                     if (i != 2) return;
                                     for (int c = 0; c < 2; ++c)
                                         for (std::size_t n = 0; n < y.frames(); ++n) out[c][n] = static_cast<float>(y.channel(c)[n]);
                                 }, nullptr);
                             return out;
                         };
                         return d;
                     }});
    return v;
}

} // namespace qa::cw
