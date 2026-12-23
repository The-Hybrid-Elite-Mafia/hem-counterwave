// Phase K ground truth: steady tonal interference (cw.hum).
// Every defect is synthetic and known exactly; gates sit below the values measured on 2026-12-12 (printed by INFO).
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "engines/hum/HumNull.h"
#include "engines/hum/SteadyHum.h"
#include "engines/warble/Warble.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace cw;

namespace {
constexpr double kFs = 48000.0;

double energyOf(const std::vector<double>& v) {
    double s = 0.0;
    for (double x : v) s += x * x;
    return s;
}
double diffEnergy(const std::vector<double>& a, const std::vector<double>& b) {
    double s = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) { const double d = a[i] - b[i]; s += d * d; }
    return s;
}
double db(double r) { return 10.0 * std::log10(std::max(r, 1e-300)); }

// Mains hum: fundamental with harmonics 1,2,3,5 (falling levels), grid-like +-0.02 Hz drift over a 60 s cycle,
// levelDb re the music RMS.
// Returns one component per harmonic (the hum is their sum).
std::vector<std::vector<double>> makeHumParts(std::size_t n, double f0, double musicRms, double levelDb, std::uint64_t seed) {
    lab::Rng rng(seed);
    const double a1 = musicRms * std::sqrt(2.0) * std::pow(10.0, levelDb / 20.0);
    const int ks[] = {1, 2, 3, 5};
    const double rel[] = {1.0, 0.5, 0.35, 0.2};
    std::vector<std::vector<double>> parts(4, std::vector<double>(n, 0.0));
    const double twoPi = 2.0 * std::numbers::pi;
    for (int i = 0; i < 4; ++i) {
        double ph = rng.uniform(0.0, twoPi);
        for (std::size_t t = 0; t < n; ++t) {
            const double drift = 0.02 * std::sin(twoPi * static_cast<double>(t) / (60.0 * kFs));
            ph += twoPi * ks[i] * (f0 + drift) / kFs;
            parts[i][t] = a1 * rel[i] * std::sin(ph);
        }
    }
    return parts;
}
std::vector<double> makeHum(std::size_t n, double f0, double musicRms, double levelDb, std::uint64_t seed) {
    const auto p = makeHumParts(n, f0, musicRms, levelDb, seed);
    std::vector<double> h(n, 0.0);
    for (const auto& c : p)
        for (std::size_t i = 0; i < n; ++i) h[i] += c[i];
    return h;
}
std::vector<double> makeTone(std::size_t n, double f, double musicRms, double levelDb) {
    const double a = musicRms * std::sqrt(2.0) * std::pow(10.0, levelDb / 20.0);
    std::vector<double> h(n);
    for (std::size_t t = 0; t < n; ++t) h[t] = a * std::sin(2.0 * std::numbers::pi * f * static_cast<double>(t) / kFs + 0.3);
    return h;
}
double rms(const std::vector<double>& v) { return std::sqrt(energyOf(v) / static_cast<double>(v.size())); }
bool found(const hum::HumAnalysis& a, double f, double tol) {
    return std::any_of(a.tones.begin(), a.tones.end(), [&](const hum::Tone& t) { return std::fabs(t.freqHz - f) < tol; });
}
} // namespace

TEST(hum_family_found_and_nulled) {
    // Hum at -35 and -22 dB re the music. Harmonics the music fully covers cannot be confirmed (and are masked to the
    // ear as well): the gates are that the exposed harmonics are found and nulled, and that nothing else is removed.
    // Measured 2026-12-12: found harmonics nulled by 25-41 dB; the lab mix hides 150 Hz (plucks) at -35 dB and 300 Hz
    // at -22 dB, which caps the whole-hum figure there at about -9 / -15 dB.
    const auto cfg = hum::configForRate(kFs);
    const int ks[] = {1, 2, 3, 5};
    for (double levelDb : {-35.0, -22.0})
        for (double f0 : {50.0, 60.0})
            for (auto m : {lab::Material::HarmonicVoice, lab::Material::Mix}) {
                const auto clean = lab::makeClean(m, kFs, 30.0, f0 == 50.0 ? 11 : 12);
                const auto parts = makeHumParts(clean.size(), f0, rms(clean), levelDb, 5);
                std::vector<double> x = clean, hum(clean.size(), 0.0), foundHum(clean.size(), 0.0), missedHum(clean.size(), 0.0);
                for (const auto& p : parts)
                    for (std::size_t i = 0; i < x.size(); ++i) { x[i] += p[i]; hum[i] += p[i]; }
                const auto an = hum::analyzeHum(x, kFs, cfg);
                std::vector<int> hs;
                for (const auto& t : an.tones) if (t.harmonic > 0) hs.push_back(t.harmonic);
                int foundCount = 0;
                for (int i = 0; i < 4; ++i) {
                    const bool f = found(an, ks[i] * f0, 0.3);
                    foundCount += f ? 1 : 0;
                    for (std::size_t j = 0; j < x.size(); ++j) (f ? foundHum : missedHum)[j] += parts[static_cast<std::size_t>(i)][j];
                }
                const auto y = hum::subtractLocked(x, kFs, an.familyF0, hs, cfg);
                std::vector<double> target(clean.size());
                for (std::size_t j = 0; j < x.size(); ++j) target[j] = clean[j] + missedHum[j];
                const double nullFound = db(diffEnergy(y, target) / energyOf(foundHum));
                const double nullAll = db(diffEnergy(y, clean) / energyOf(hum));
                INFO("%s + %.0f Hz hum (%.0f dB): family f0 %.3f Hz, %zu tones (%d of 4 injected), found harmonics left %.1f dB, "
                     "whole hum left %.1f dB",
                     lab::toString(m), f0, levelDb, an.familyF0, an.tones.size(), foundCount, nullFound, nullAll);
                for (const auto& t : an.tones)
                    INFO("  tone %.3f Hz (h%d), presence %.2f / quiet %.2f, wander %.3f Hz, steadiness %.2f, %.1f dBFS", t.freqHz,
                         t.harmonic, t.presence, t.quietPresence, t.wanderHz, t.steadiness, t.levelDbfs);
                CHECK(std::fabs(an.familyF0 - f0) < 0.05);
                for (int k : {1, 2}) CHECK(found(an, k * f0, 0.3));
                if (m == lab::Material::HarmonicVoice) CHECK(found(an, 3 * f0, 0.3));
                CHECK(an.tones.size() <= 4); // no music partial is taken for a hum harmonic
                CHECK(nullFound < (levelDb > -30.0 ? -20.0 : m == lab::Material::Mix ? -18.0 : -25.0));
                CHECK(nullAll < (m == lab::Material::Mix ? -8.0 : -12.0));
                if (levelDb > -30.0) { CHECK(foundCount >= 3); CHECK(nullAll < -13.0); }
            }
}

TEST(whine_found_and_nulled) {
    // A 15.734 kHz line whine. Under a continuous hi-hat bed it must be about -40 dB re the music to be confirmed
    // (at -50 dB it is a peak in only ~40% of frames there; measured 2026-12-12).
    const auto cfg = hum::configForRate(kFs);
    const std::pair<lab::Material, double> cases[] = {{lab::Material::HarmonicVoice, -50.0}, {lab::Material::Mix, -40.0}};
    for (const auto& [m, levelDb] : cases) {
        const auto clean = lab::makeClean(m, kFs, 30.0, 21);
        const auto w = makeTone(clean.size(), 15734.0, rms(clean), levelDb);
        std::vector<double> x(clean.size());
        for (std::size_t i = 0; i < x.size(); ++i) x[i] = clean[i] + w[i];
        const auto a = hum::analyzeHum(x, kFs, cfg);
        std::vector<double> freqs;
        for (const auto& t : a.tones) freqs.push_back(t.freqHz);
        const auto y = hum::subtractTones(x, kFs, freqs, cfg);
        const double nullDb = db(diffEnergy(y, clean) / energyOf(w));
        INFO("%s + 15.734 kHz whine (%.0f dB): %zu tones, whine left %.1f dB re injected", lab::toString(m), levelDb, a.tones.size(), nullDb);
        CHECK(a.tones.size() == 1);
        CHECK(found(a, 15734.0, 0.3));
        CHECK(a.familyF0 == 0.0);
        CHECK(nullDb < (m == lab::Material::Mix ? -18.0 : -30.0));
    }
}

TEST(hum_abstains_on_clean_music) {
    const auto cfg = hum::configForRate(kFs);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix})
        for (std::uint64_t seed : {31u, 41u}) {
            const auto clean = lab::makeClean(m, kFs, 30.0, seed);
            const auto a = hum::analyzeHum(clean, kFs, cfg);
            INFO("clean %s seed %llu: %zu steady tones", lab::toString(m), static_cast<unsigned long long>(seed), a.tones.size());
            for (const auto& t : a.tones)
                INFO("  tone %.2f Hz, presence %.2f / quiet %.2f, wander %.3f Hz, neighbour lines %.0f, steadiness %.2f", t.freqHz,
                     t.presence, t.quietPresence, t.wanderHz, t.neighbourLines, t.steadiness);
            CHECK(a.tones.empty());
        }
}

TEST(hum_leaves_rounding_lines_of_a_test_tone_alone) {
    // v1.3.1 (QA harness): a 19 + 20 kHz twin tone stored as 32-bit float has perfectly steady rounding lines every
    // 1 kHz near -150 dBFS. They were offered as steady tones and fitting them added -104 dB of new content.
    AudioBuffer tt(1, static_cast<std::size_t>(kFs * 3), kFs);
    for (std::size_t i = 0; i < tt.frames(); ++i) {
        const double t = static_cast<double>(i) / kFs;
        tt.channel(0)[i] = static_cast<double>(static_cast<float>(0.25 * (std::sin(2.0 * 3.141592653589793 * 19000.0 * t) + std::sin(2.0 * 3.141592653589793 * 20000.0 * t))));
    }
    hum::HumEngine e;
    (void)e.configure(kFs, 1);
    const auto d = e.detect(tt);
    std::size_t repairable = 0, rounding = 0;
    for (const auto& ev : d.events) {
        if (ev.kind != "hum" && ev.kind != "steady-tone") continue;
        ++repairable; // the two real tones are steady tones by design (a whine); nothing else may be offered
        rounding += (std::fabs(ev.peakScore - 19000.0) > 1.0 && std::fabs(ev.peakScore - 20000.0) > 1.0) ? 1 : 0;
        INFO("  offered: %s at %.2f Hz", ev.kind.c_str(), ev.peakScore);
    }
    INFO("twin tone: %zu events, %zu offered for repair, %zu of them rounding lines", d.events.size(), repairable, rounding);
    CHECK(rounding == 0);
}

TEST(hum_removal_leaves_music_alone) {
    // Subtracting hum frequencies from clean music (no hum present) must barely change it.
    const auto cfg = hum::configForRate(kFs);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::Mix}) {
        const auto clean = lab::makeClean(m, kFs, 8.0, 51);
        const auto y = hum::subtractLocked(clean, kFs, 60.0, {1, 2, 3, 5}, cfg);
        const double ch = db(diffEnergy(y, clean) / energyOf(clean));
        INFO("clean %s with 60 Hz family subtracted anyway: change %.1f dB re music", lab::toString(m), ch);
        CHECK(ch < -30.0);
    }
}

TEST(hum_engine_contract) {
    hum::HumEngine e;
    CHECK(e.configure(kFs, 2).has_value());
    CHECK(e.bypassed());
    const auto clean = lab::makeCleanStereo(lab::Material::Mix, kFs, 30.0, 61);
    // Since 2026-12-23 (MainsHum.h) hum is only removed when its drift is proven against the music around it. At -35 dB
    // under the full lab mix that cannot be done (drift 0.078 rad against 0.033 rad of noise, measured): it is reported
    // as "hum-suspected" and the song is left exactly as it is. Before, it was removed, and so were bass notes on the
    // same pitch. The contract below runs at -22 dB, where the hum is proven.
    {
        auto weak = clean;
        const auto hw = makeHum(weak.frames(), 50.0, lab::rmsOf(clean), -35.0, 6);
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < weak.frames(); ++i) weak.channel(c)[i] += hw[i];
        const auto dw = e.detect(weak);
        std::size_t hum = 0, suspected = 0;
        for (const auto& ev : dw.events) { hum += ev.kind == "hum" ? 1 : 0; suspected += ev.kind == "hum-suspected" ? 1 : 0; }
        INFO("hum at -35 dB under the full mix: %zu events (%zu hum, %zu hum-suspected)", dw.events.size(), hum, suspected);
        CHECK(hum == 0);
        CHECK(suspected >= 2);
    }
    auto in = clean;
    const auto h = makeHum(in.frames(), 50.0, lab::rmsOf(in), -22.0, 6);
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) in.channel(c)[i] += h[i];
    const auto det = e.detect(in);
    std::size_t humEv = 0;
    for (const auto& ev : det.events) humEv += ev.kind == "hum" ? 1 : 0;
    INFO("engine: %zu events (%zu hum)", det.events.size(), humEv);
    CHECK(humEv >= 4); // h1 and h2 on both channels at the least
    AudioBuffer out;
    auto r = e.process(in, det, out);
    CHECK(r.has_value());
    for (int c = 0; c < 2; ++c) CHECK(out.channel(c) == in.channel(c)); // bypassed: bit-exact
    e.setBypassed(false);
    CHECK(e.setParameter("strength", 100.0).has_value());
    r = e.process(in, det, out);
    CHECK(r.has_value() && r->eventsRepaired == humEv);
    double before = 0.0, after = 0.0;
    for (int c = 0; c < 2; ++c) { before += energyOf(h); after += diffEnergy(out.channel(c), in.channel(c)); }
    INFO("engine removed %.1f dB re injected hum energy", db(after / before));
    CHECK(std::fabs(db(after / before)) < 1.0);
    CHECK(!e.setParameter("strength", 101.0).has_value());
    const auto s = e.serialize();
    hum::HumEngine b;
    CHECK(b.deserialize(s).has_value());
    CHECK(b.parameter("strength").value() == 100.0);
}

// ---------------------------------------------------------------- warble (Harmonic Integrity)

namespace {
// A sung-like harmonic note sequence whose pitch moves a lot but always as one: deep 6 Hz vibrato (+-50 cents) plus
// random pitch jitter (3 cents rms, ~20 Hz bandwidth) shared by every harmonic.
std::vector<double> makeExpressiveVoice(double seconds, std::uint64_t seed) {
    lab::Rng rng(seed);
    const auto n = static_cast<std::size_t>(seconds * kFs);
    std::vector<double> y(n, 0.0);
    const double notes[] = {174.6, 196.0, 233.1, 261.6};
    double ph[16] = {};
    double jit = 0.0;
    const double a = std::exp(-2.0 * std::numbers::pi * 20.0 / kFs), g = std::sqrt(1.0 - a * a);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / kFs;
        const double f0 = notes[(i / static_cast<std::size_t>(0.8 * kFs)) % 4];
        jit = a * jit + g * rng.gaussian();
        const double cents = 50.0 * std::sin(2.0 * std::numbers::pi * 6.0 * t) + 3.0 * jit;
        const double f = f0 * std::pow(2.0, cents / 1200.0);
        double s = 0.0;
        for (int h = 1; h <= 16; ++h) {
            ph[h - 1] += 2.0 * std::numbers::pi * f * h / kFs;
            s += std::sin(ph[h - 1]) / h;
        }
        y[i] = 0.3 * s;
    }
    return y;
}
double regionScore(const warble::WarbleAnalysis& a, std::size_t s0, std::size_t s1) {
    std::vector<double> v;
    for (std::size_t s = s0; s < s1 && s < a.segments.size(); ++s) v.push_back(a.segments[s].scoreCents);
    std::sort(v.begin(), v.end());
    return v.empty() ? 0.0 : v[v.size() / 2];
}
} // namespace

TEST(warble_abstains_on_natural_pitch_movement) {
    const auto cfg = warble::configForRate(kFs);
    for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix})
        for (std::uint64_t seed : {7u, 17u}) {
            const auto clean = lab::makeCleanStereo(m, kFs, 10.0, seed);
            for (int c = 0; c < 2; ++c) {
                const auto a = warble::analyzeWarble(clean.channel(c), kFs, cfg);
                double worst = 0.0;
                std::size_t flagged = 0;
                for (const auto& s : a.segments) {
                    if (s.pairs >= cfg.minPairs) worst = std::max(worst, s.scoreCents);
                    flagged += (s.pairs >= cfg.minPairs && s.scoreCents >= cfg.thresholdCents) ? 1 : 0;
                }
                if (c == 0)
                    INFO("clean %s seed %llu: %zu harmonic pairs, median %.2f cents, worst measured segment %.2f cents, %zu flagged",
                         lab::toString(m), static_cast<unsigned long long>(seed), a.pairs, a.medianCents, worst, flagged);
                CHECK(flagged == 0);
            }
        }
    // deep vibrato and shared pitch jitter: the note moves a lot, its harmonics move together
    const auto v = makeExpressiveVoice(10.0, 3);
    const auto a = warble::analyzeWarble(v, kFs, cfg);
    double worst = 0.0;
    for (const auto& s : a.segments)
        if (s.pairs >= cfg.minPairs) worst = std::max(worst, s.scoreCents);
    INFO("expressive voice (+-50 cent vibrato, 3 cent shared jitter): %zu pairs, worst segment %.2f cents", a.pairs, worst);
    CHECK(a.pairs > 30);
    CHECK(worst < cfg.thresholdCents);
}

TEST(warble_found_where_injected) {
    const auto cfg = warble::configForRate(kFs);
    for (double depth : {10.0, 7.0}) {
        const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 7);
        const auto x = lab::applyWarble(clean, depth, depth / 10.0, 20.0, 3.0, 7.0, 9);
        warble::WarbleEngine e;
        CHECK(e.configure(kFs, 2).has_value());
        const auto det = e.detect(x);
        std::size_t inside = 0, outside = 0;
        for (const auto& ev : det.events)
            for (std::size_t s = ev.start; s < ev.start + ev.length; s += static_cast<std::size_t>(kFs))
                ((s >= 3 * static_cast<std::size_t>(kFs) && s < 7 * static_cast<std::size_t>(kFs)) ? inside : outside) += 1;
        const auto a = warble::analyzeWarble(x.channel(0), kFs, cfg);
        INFO("voice + %.0f cent warble in 3-7 s: %zu events, %zu of 8 channel-seconds flagged inside, %zu outside; ch0 score %.2f cents",
             depth, det.events.size(), inside, outside, regionScore(a, 3, 7));
        CHECK(inside >= 6);
        CHECK(outside == 0);
    }
}

TEST(warble_repair_reduces_jitter_and_spares_the_rest) {
    const auto cfg = warble::configForRate(kFs);
    const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 7);
    const auto x = lab::applyWarble(clean, 10.0, 1.0, 20.0, 3.0, 7.0, 9);
    const auto& d = x.channel(0);
    const auto s0 = static_cast<std::size_t>(3 * kFs), len = static_cast<std::size_t>(4 * kFs);
    // strength 0: the resynthesis is the identity
    const auto y0 = warble::smoothRegion(d, kFs, s0, len, 0.0, cfg);
    double m = 0.0;
    for (std::size_t i = 0; i < d.size(); ++i) m = std::max(m, std::fabs(y0[i] - d[i]));
    const auto y = warble::smoothRegion(d, kFs, s0, len, 1.0, cfg);
    bool outsideExact = true;
    for (std::size_t i = 0; i < d.size(); ++i)
        if ((i < s0 || i >= s0 + len) && y[i] != d[i]) outsideExact = false;
    const double before = regionScore(warble::analyzeWarble(d, kFs, cfg), 3, 7);
    const double after = regionScore(warble::analyzeWarble(y, kFs, cfg), 3, 7);
    INFO("repair: strength-0 resynthesis max error %.2e; independent harmonic jitter %.2f -> %.2f cents (clean %.2f)", m, before, after,
         regionScore(warble::analyzeWarble(clean.channel(0), kFs, cfg), 3, 7));
    CHECK(m < 1e-9);
    CHECK(outsideExact);
    CHECK(after < 0.65 * before);
}

TEST(warble_engine_contract) {
    warble::WarbleEngine e;
    CHECK(e.configure(kFs, 2).has_value());
    CHECK(e.bypassed());
    const auto clean = lab::makeCleanStereo(lab::Material::HarmonicVoice, kFs, 10.0, 7);
    const auto x = lab::applyWarble(clean, 10.0, 1.0, 20.0, 3.0, 7.0, 9);
    const auto det = e.detect(x);
    AudioBuffer out;
    auto r = e.process(x, det, out);
    CHECK(r.has_value());
    for (int c = 0; c < 2; ++c) CHECK(out.channel(c) == x.channel(c));
    e.setBypassed(false);
    CHECK(e.setParameter("strength", 100.0).has_value());
    r = e.process(x, det, out);
    CHECK(r.has_value() && r->eventsRepaired == det.events.size() && r->samplesModified > 0);
    // nothing approved: bit-exact
    r = e.process(x, DetectionResult{}, out);
    for (int c = 0; c < 2; ++c) CHECK(out.channel(c) == x.channel(c));
    CHECK(!e.setParameter("threshold_cents", 0.1).has_value());
    const auto s = e.serialize();
    warble::WarbleEngine b;
    CHECK(b.deserialize(s).has_value());
    CHECK(b.parameter("strength").value() == 100.0);
}

// ---------------------------------------------------------------- hum or bass note (SteadyHum)

TEST(steady_hum_tells_hum_from_a_bass_note_on_the_same_pitch) {
    const std::size_t n = static_cast<std::size_t>(30.0 * kFs);
    const auto music = lab::makeClean(lab::Material::Mix, kFs, 30.0, 71);
    // notes at 60 Hz with 4 harmonics; `same` = every note restarts at the same phase (120 BPM and 60 Hz do that)
    auto bass = [&](double note, double gap, double from, double to, bool same, double decay, double level) {
        std::vector<double> y(n, 0.0);
        lab::Rng rng(9);
        for (double a = from; a < to - 0.1; a += note + gap) {
            const double b = std::min(a + note, to), ph = same ? 0.4 : rng.uniform(0.0, 2.0 * std::numbers::pi);
            for (auto i = static_cast<std::size_t>(a * kFs); i < std::min(n, static_cast<std::size_t>(b * kFs)); ++i) {
                const double t = static_cast<double>(i) / kFs, u = t - a;
                const double env = std::clamp(std::min(u / 0.005, (b - a - u) / 0.01), 0.0, 1.0) * (decay > 0.0 ? std::exp(-u / decay) : 1.0);
                for (int h = 1; h <= 4; ++h) y[i] += level * env / h * std::sin(2.0 * std::numbers::pi * 60.0 * h * t + ph * h);
            }
        }
        return y;
    };
    struct Case { const char* name; std::vector<double> add; bool hum; };
    const std::vector<Case> cases{
        {"2 s notes, same phase, 0.2 s gaps", bass(1.8, 0.2, 0.0, 30.0, true, 0.0, 0.05), false},
        {"struck every 2 s, same phase, ringing on", bass(2.0, 0.0, 0.0, 30.0, true, 0.9, 0.05), false},
        {"8 s notes, 0.2 s gaps", bass(8.0, 0.2, 0.0, 30.0, false, 0.0, 0.01), false},
        {"one note from 1 s to 29 s", bass(28.0, 0.0, 1.0, 29.0, true, 0.0, 0.05), false},
        {"one note that starts at 0.4 s", bass(29.6, 0.0, 0.4, 30.0, true, 0.0, 0.02), false},
        {"real hum at -35 dB re the music", makeHum(n, 60.0, rms(music), -35.0, 5), true},
        {"real hum at -22 dB re the music", makeHum(n, 60.0, rms(music), -22.0, 5), true}};
    for (const auto& c : cases) {
        auto x = music;
        for (std::size_t i = 0; i < n; ++i) x[i] += c.add[i];
        const auto h = hum::findSteadyHum(x, kFs, 60.0);
        INFO("%s: %d harmonics proven, note %d, swing %.2f, gone for %.2f s, %d short gaps", c.name, h.proven, h.isNote, h.swing, h.missingSec, h.shortBreaks);
        CHECK(h.isHum() == c.hum);
        if (!c.hum) continue;
        auto y = x;
        const auto r = hum::renderSteadyHum(h, n, kFs);
        for (std::size_t i = 0; i < n; ++i) y[i] -= r[i];
        const double left = db(diffEnergy(y, music) / energyOf(c.add));
        INFO("  hum left %.1f dB", left);
        CHECK(left < -12.0);
    }
    // long notes that restart at a random phase: three or four phases can look like one slowly wandering tone
    int eaten = 0;
    for (std::uint64_t seed = 1; seed <= 12; ++seed) {
        lab::Rng rng(seed * 17);
        auto x = music;
        const double note = seed % 2 ? 8.0 : 14.0, level = seed % 3 ? 0.05 : 0.02;
        for (double a = 0.0; a < 29.9; a += note + 0.1) {
            const double b = std::min(a + note, 30.0), ph = rng.uniform(0.0, 2.0 * std::numbers::pi);
            for (auto i = static_cast<std::size_t>(a * kFs); i < std::min(n, static_cast<std::size_t>(b * kFs)); ++i) {
                const double t = static_cast<double>(i) / kFs;
                for (int h = 1; h <= 4; ++h) x[i] += level / h * std::sin(2.0 * std::numbers::pi * 60.0 * h * t + ph * h);
            }
        }
        eaten += hum::findSteadyHum(x, kFs, 60.0).isHum() ? 1 : 0;
    }
    INFO("random restarts taken for hum: %d of 12", eaten);
    CHECK(eaten == 0);
    CHECK(!hum::findSteadyHum(music, kFs, 50.0).isSteady());
    CHECK(!hum::findSteadyHum(music, kFs, 60.0).isSteady());
}
