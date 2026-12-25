#include "engines/defizz/Defizz.h"
#include "engines/defizz/SteadyHarmonics.h"

#include "core/numerics/StreamingStft.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>
#include <numbers>
#include <tuple>

namespace cw::defizz {

FizzConfig configForRate(double sr) {
    FizzConfig c;
    c.fftSize = sr <= 64000.0 ? 512 : (sr <= 128000.0 ? 1024 : 2048);
    c.hop = c.fftSize / 4;
    c.hiHz = std::min(20000.0, 0.95 * sr / 2.0);
    return c;
}

namespace {

struct BandMap {
    std::vector<std::size_t> k0, k1; // [k0, k1)
};

BandMap makeBands(const FizzConfig& cfg, double sr, FizzAnalysis& a) {
    BandMap m;
    const double binHz = sr / static_cast<double>(cfg.fftSize);
    const double r = std::pow(2.0, 1.0 / 3.0);
    for (double lo = cfg.loHz; lo < cfg.hiHz; lo *= r) {
        const double hi = std::min(lo * r, cfg.hiHz);
        const auto k0 = static_cast<std::size_t>(std::ceil(lo / binHz));
        const auto k1 = static_cast<std::size_t>(std::ceil(hi / binHz));
        if (k1 <= k0 + 1 || k1 > cfg.fftSize / 2 + 1) continue;
        m.k0.push_back(k0);
        m.k1.push_back(k1);
        a.bandLoHz.push_back(lo);
        a.bandHiHz.push_back(hi);
        a.bandCentreHz.push_back(std::sqrt(lo * hi));
    }
    a.bands = m.k0.size();
    return m;
}

std::uint64_t splitmix(std::uint64_t& s) {
    std::uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

} // namespace

FizzAnalysis analyzeFizz(const std::vector<double>& x, double sr, const FizzConfig& cfg) {
    FizzAnalysis a;
    const auto bm = makeBands(cfg, sr, a);
    const std::size_t B = a.bands;
    const double binHz = sr / static_cast<double>(cfg.fftSize);
    const auto kb0 = static_cast<std::size_t>(std::ceil(150.0 / binHz));
    const auto kb1 = std::min(cfg.fftSize / 2, static_cast<std::size_t>(4000.0 / binHz));
    std::vector<double> broad;
    stft::forEachFrame(x, cfg.fftSize, cfg.hop, [&](std::size_t, const std::vector<std::complex<double>>& X) {
        for (std::size_t b = 0; b < B; ++b) {
            double e = 0.0;
            for (std::size_t k = bm.k0[b]; k < bm.k1[b]; ++k) e += std::norm(X[k]);
            a.energyDb.push_back(static_cast<float>(10.0 * std::log10(e + 1e-30)));
        }
        double e = 0.0;
        for (std::size_t k = kb0; k <= kb1; ++k) e += std::norm(X[k]);
        broad.push_back(10.0 * std::log10(e + 1e-30));
    });
    const std::size_t T = broad.size();
    a.frames = T;
    a.spike.assign(T * B, 0);
    a.excessDb.assign(T * B, 0.0);
    if (T < 2 * (cfg.fftSize / cfg.hop) + 1 || B == 0) return a;

    // Neighbours are one full window away (frames overlap; adjacent frames share 75% of their samples).
    const std::size_t D = cfg.fftSize / cfg.hop;
    // broadband attacks (+-guard windows are protected)
    std::vector<unsigned char> attack(T, 0);
    for (std::size_t t = 1; t < T; ++t) {
        double ref = broad[t - 1];
        for (std::size_t j = 2; j <= D && j <= t; ++j) ref = std::min(ref, broad[t - j]);
        if (broad[t] - ref > cfg.attackDb && broad[t] > -200.0) {
            const std::size_t g = cfg.attackGuard * D;
            const std::size_t t0 = t >= g ? t - g : 0, t1 = std::min(T - 1, t + g);
            for (std::size_t j = t0; j <= t1; ++j) attack[j] = 1;
        }
    }
    // high-frequency attacks: a hit (hi-hat, cymbal, consonant) lifts most bands at once; band flicker is independent
    // per band. Frames where at least 60% of the bands rose by attackDb against one window earlier are protected with
    // +-guard windows (the attack's own decay included).
    for (std::size_t t = D; t < T; ++t) {
        std::size_t up = 0;
        for (std::size_t b = 0; b < B; ++b) up += a.energyDb[t * B + b] - a.energyDb[(t - D) * B + b] > cfg.attackDb ? 1 : 0;
        if (static_cast<double>(up) >= 0.6 * static_cast<double>(B)) {
            const std::size_t g = cfg.attackGuard * D;
            const std::size_t t0 = t >= g ? t - g : 0, t1 = std::min(T - 1, t + g);
            for (std::size_t j = t0; j <= t1; ++j) attack[j] = 1;
        }
    }
    for (std::size_t b = 0; b < B; ++b) {
        double mx = -300.0;
        for (std::size_t t = 0; t < T; ++t) mx = std::max(mx, static_cast<double>(a.energyDb[t * B + b]));
        if (mx < -250.0) continue; // band is digital silence throughout
        for (std::size_t t = D; t + D < T; ++t) {
            const double e = a.energyDb[t * B + b];
            if (e < mx - cfg.rangeDb) continue;
            ++a.cells;
            if (attack[t]) continue;
            const double e0 = a.energyDb[(t - D) * B + b], e1 = a.energyDb[(t + D) * B + b];
            if (e - std::max(e0, e1) > cfg.thresholdDb) ++a.spikes; // detection statistic
            // repair target: the neighbours' mean level (dB); every upward excursion beyond repairDb is lowered
            const double over = e - 0.5 * (e0 + e1);
            if (over > cfg.repairDb) {
                a.spike[t * B + b] = 1;
                a.excessDb[t * B + b] = over;
            }
        }
    }
    a.index = a.cells ? static_cast<double>(a.spikes) / static_cast<double>(a.cells) : 0.0;
    return a;
}

double chanceIndex(const FizzConfig& cfg, double sr) {
    using Key = std::tuple<std::size_t, std::size_t, long long, long long, long long, long long>;
    static std::mutex mu;
    static std::map<Key, double> cache;
    const Key key{cfg.fftSize, cfg.hop, std::llround(cfg.loHz), std::llround(cfg.hiHz), std::llround(cfg.thresholdDb * 1e6), std::llround(sr)};
    {
        std::lock_guard<std::mutex> lk(mu);
        if (auto it = cache.find(key); it != cache.end()) return it->second;
    }
    const std::size_t len = static_cast<std::size_t>(8.0 * sr);
    std::vector<double> nz(len);
    std::uint64_t s = 0x46495A5A43484E43ull; // fixed seed
    for (std::size_t i = 0; i < len; i += 2) {
        const double u1 = (static_cast<double>(splitmix(s) >> 11) + 0.5) * (1.0 / 9007199254740992.0);
        const double u2 = (static_cast<double>(splitmix(s) >> 11) + 0.5) * (1.0 / 9007199254740992.0);
        const double r = 0.1 * std::sqrt(-2.0 * std::log(u1));
        nz[i] = r * std::cos(2.0 * std::numbers::pi * u2);
        if (i + 1 < len) nz[i + 1] = r * std::sin(2.0 * std::numbers::pi * u2);
    }
    const double v = analyzeFizz(nz, sr, cfg).index;
    std::lock_guard<std::mutex> lk(mu);
    cache[key] = v;
    return v;
}

std::vector<double> defizzChannel(const std::vector<double>& x, double sr, const FizzConfig& cfg, double strength, DefizzStats* stats) {
    const auto a = analyzeFizz(x, sr, cfg);
    const double w = std::clamp(strength, 0.0, 1.0);
    const std::size_t B = a.bands, bins = cfg.fftSize / 2 + 1;
    const double binHz = sr / static_cast<double>(cfg.fftSize);
    // per-bin interpolation weights between band centres (log frequency)
    std::vector<int> lo(bins, -1);
    std::vector<double> frac(bins, 0.0);
    std::vector<unsigned char> inside(bins, 0);
    if (B > 0)
        for (std::size_t k = 1; k < bins; ++k) {
            const double f = static_cast<double>(k) * binHz;
            if (f < a.bandLoHz.front() || f >= a.bandHiHz.back()) continue;
            inside[k] = 1;
            if (f <= a.bandCentreHz.front()) { lo[k] = 0; frac[k] = 0.0; continue; }
            if (f >= a.bandCentreHz.back()) { lo[k] = static_cast<int>(B - 1); frac[k] = 0.0; continue; }
            std::size_t j = 0;
            while (j + 1 < B && a.bandCentreHz[j + 1] < f) ++j;
            lo[k] = static_cast<int>(j);
            frac[k] = std::log(f / a.bandCentreHz[j]) / std::log(a.bandCentreHz[j + 1] / a.bandCentreHz[j]);
        }
    std::size_t lowered = 0;
    double cutSum = 0.0;
    std::vector<double> gdb(B, 0.0);
    auto y = stft::transform(x, cfg.fftSize, cfg.hop, [&](std::size_t t, std::vector<std::complex<double>>& X) {
        if (t >= a.frames || B == 0) return;
        bool any = false;
        for (std::size_t b = 0; b < B; ++b) {
            gdb[b] = a.spike[t * B + b] ? -w * a.excessDb[t * B + b] : 0.0;
            if (gdb[b] < 0.0) { any = true; ++lowered; cutSum += -gdb[b]; }
        }
        if (!any) return;
        for (std::size_t k = 0; k < bins; ++k) {
            if (!inside[k]) continue;
            const auto j = static_cast<std::size_t>(lo[k]);
            const double g = j + 1 < B ? (1.0 - frac[k]) * gdb[j] + frac[k] * gdb[j + 1] : gdb[j];
            if (g < 0.0) X[k] *= std::pow(10.0, g / 20.0);
        }
    });
    if (stats) {
        stats->spikesLowered = lowered;
        stats->meanCutDb = lowered ? cutSum / static_cast<double>(lowered) : 0.0;
    }
    return y;
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "Share of each spike's excess that is removed"},
        {"threshold_db", "Spike threshold", Unit::Decibels, 1.5, 12.0, 3.0,
         "A band-frame must stand this far above both neighbouring frames"},
        {"low_hz", "Lowest band", Unit::Hertz, 2000.0, 12000.0, 4000.0, "Bands start here (1/3 octave up to 20 kHz)"},
    };
}
} // namespace

DefizzEngine::DefizzEngine() : params_(makeSpecs()) {}

EngineCapabilities DefizzEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.defizz";
    c.name = "CounterWave Fizz";
    c.version = "0.1.0";
    c.algorithm = "Held notes: the note's harmonics over 4 kHz are followed along its pitch line and set back to their own steady level "
                  "(steady harmonics). Elsewhere: 1/3-octave band-energy trajectories above 4 kHz; isolated single-frame spikes (above both neighbours, "
                  "outside broadband attacks) are lowered toward the louder neighbour; chance level calibrated on white noise";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DefizzEngine::configure(double sr, int ch) {
    if (!(sr >= 16000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> DefizzEngine::setParameter(const std::string& id, double v) { return params_.set(id, v); }
std::expected<double, std::string> DefizzEngine::parameter(const std::string& id) const { return params_.get(id); }
void DefizzEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string DefizzEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> DefizzEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

FizzConfig DefizzEngine::config() const {
    auto c = configForRate(sampleRate_);
    c.thresholdDb = params_.at("threshold_db");
    c.loHz = std::min(params_.at("low_hz"), 0.5 * c.hiHz);
    return c;
}

namespace {
constexpr double kProvenShare = 0.67; // a steadied note must shake by a third less when it is measured again

// One thread for every channel; channels do not depend on each other.
template <class F> void inChannels(int channels, const F& f) {
    std::vector<std::thread> crew;
    for (int c = 1; c < channels; ++c) crew.emplace_back([&f, c] { f(c); });
    if (channels > 0) f(0);
    for (auto& t : crew) t.join();
}

// The held notes of the song (SteadyHarmonics.h). A stereo song whose sides are quieter than its middle: looked for once,
// in the middle, and used for both channels. Otherwise every channel is looked at on its own.
std::vector<std::vector<warble::LockedNote>> heldNotes(const AudioBuffer& in) {
    const auto channels = static_cast<std::size_t>(in.channels());
    std::vector<std::vector<warble::LockedNote>> out(channels);
    if (channels == 2) {
        std::vector<double> m(in.frames());
        double em = 0.0, es = 0.0;
        for (std::size_t i = 0; i < m.size(); ++i) {
            const double l = in.channel(0)[i], r = in.channel(1)[i];
            m[i] = 0.5 * (l + r);
            em += m[i] * m[i];
            es += 0.25 * (l - r) * (l - r);
        }
        if (em > es) {
            out[0] = warble::findNotes(m, in.sampleRate(), {});
            out[1] = out[0];
            return out;
        }
    }
    for (std::size_t c = 0; c < channels; ++c) out[c] = warble::findNotes(in.channel(static_cast<int>(c)), in.sampleRate(), {});
    return out;
}
} // namespace

DetectionResult DefizzEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.defizz";
    const auto cfg = config();
    const double chance = chanceIndex(cfg, in.sampleRate());
    r.diagnostics["chance_index_pct"] = 100.0 * chance;
    const auto held = heldNotes(in);
    std::vector<std::vector<FizzNote>> read(held.size()); // every held note measured in every channel
    inChannels(in.channels(), [&](int c) {
        const auto k = static_cast<std::size_t>(c);
        for (const auto& n : held[k]) read[k].push_back(measureNote(in.channel(c), in.sampleRate(), n, {}));
    });
    for (int c = 0; c < in.channels(); ++c) {
        const auto a = analyzeFizz(in.channel(c), in.sampleRate(), cfg);
        const std::string ch = std::to_string(c);
        r.diagnostics["fizz_index_pct_ch" + ch] = 100.0 * a.index;
        r.diagnostics["spikes_ch" + ch] = static_cast<double>(a.spikes);
        // Held notes whose top harmonics flicker: events that carry the note's pitch line.
        std::size_t flickering = 0;
        double worst = 0.0;
        for (const auto& m : read[static_cast<std::size_t>(c)]) {
            if (!hasFizz(m, {})) continue;
            const auto& n = m.note;
            DetectedEvent ev;
            ev.channel = c;
            ev.start = n.start;
            ev.length = n.length;
            ev.kind = "fizz";
            ev.peakScore = m.topShakeDb;
            ev.confidence = std::clamp(0.5 + m.topShakeDb / 4.0, 0.0, 1.0);
            ev.pitchHz = n.f0;
            worst = std::max(worst, m.topShakeDb);
            ++flickering;
            r.events.push_back(std::move(ev));
        }
        r.diagnostics["fizz_notes_ch" + ch] = static_cast<double>(flickering);
        r.diagnostics["worst_note_flicker_db_ch" + ch] = worst;
        if (a.spikes == 0) continue;
        DetectedEvent ev;
        ev.channel = c;
        ev.start = 0;
        ev.length = in.channel(c).size();
        const bool confirmed = a.index >= cfg.minIndex && a.index >= cfg.chanceFactor * chance;
        ev.kind = confirmed ? "fizz" : "fizz-unconfirmed";
        ev.confidence = chance > 0.0 ? std::clamp(a.index / (cfg.chanceFactor * chance) - 0.5, 0.0, 1.0) : 0.5;
        ev.peakScore = 100.0 * a.index;
        r.events.push_back(ev);
    }
    return r;
}

std::expected<ProcessReport, std::string> DefizzEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    const double fs = in.sampleRate();
    struct Steadied {
        std::vector<double> change;
        std::vector<std::pair<std::size_t, std::size_t>> done; // where
        std::size_t unproven = 0, skipped = 0;
        bool spikes = false;
    };
    std::vector<Steadied> all(static_cast<std::size_t>(in.channels()));
    // Held notes first: their top harmonics are set back to their own steady level. Every change is made from the input.
    inChannels(in.channels(), [&](int c) {
        const auto& x = in.channel(c);
        auto& s = all[static_cast<std::size_t>(c)];
        s.change.assign(x.size(), 0.0);
        for (const auto& e : approved.events) {
            if (e.channel != c || e.kind != "fizz") continue;
            if (e.pitchHz.empty()) { s.spikes = true; continue; }
            warble::LockedNote n;
            n.start = e.start;
            n.length = e.length;
            n.f0 = e.pitchHz;
            if (n.length == 0 || n.start + n.length > x.size()) { ++s.skipped; continue; }
            const auto full = steadyChange(x, fs, n, {});
            auto now = x; // proof: the note is measured again after the repair
            for (std::size_t i = 0; i < full.size(); ++i) now[n.start + i] += full[i];
            if (measureNote(now, fs, n, {}).topShakeDb > kProvenShare * measureNote(x, fs, n, {}).topShakeDb) {
                ++s.unproven;
                ++s.skipped;
                continue;
            }
            const auto part = w < 1.0 ? steadyChange(x, fs, n, {}, w) : full;
            for (std::size_t i = 0; i < part.size(); ++i) s.change[n.start + i] += part[i];
            s.done.emplace_back(n.start, n.start + n.length);
        }
    });
    std::size_t steadied = 0, unproven = 0;
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        auto& o = out.channel(c);
        auto& [change, done, bad, skipped, spikes] = all[static_cast<std::size_t>(c)];
        steadied += done.size();
        unproven += bad;
        rep.eventsRepaired += done.size();
        rep.eventsSkipped += skipped;
        if (spikes) {
            // Everywhere else: single spikes are lowered. Faded out over 20 ms where a held note was steadied.
            DefizzStats st;
            const auto y = defizzChannel(x, fs, cfg, w, &st);
            const double ramp = std::max(1.0, 0.02 * fs);
            std::size_t at = 0;
            for (std::size_t i = 0; i < x.size(); ++i) {
                const double d = y[i] - x[i];
                if (std::fabs(d) <= 1e-12) continue;
                while (at < done.size() && i >= done[at].second) ++at;
                double keep = 1.0;
                if (at < done.size() && i >= done[at].first)
                    keep = std::max(0.0, 1.0 - std::min(static_cast<double>(i + 1 - done[at].first), static_cast<double>(done[at].second - i)) / ramp);
                change[i] += keep * d;
            }
            ++rep.eventsRepaired;
            char buf[128];
            std::snprintf(buf, sizeof buf, "channel %d: %zu band spikes lowered, mean cut %.1f dB", c, st.spikesLowered, st.meanCutDb);
            rep.notes.emplace_back(buf);
        }
        for (std::size_t i = 0; i < x.size(); ++i) // samples nothing touched keep their exact original value
            if (change[i] != 0.0) { o[i] = x[i] + change[i]; ++rep.samplesModified; }
    }
    if (steadied + unproven > 0) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "%zu held notes: flicker taken out of their top harmonics; %zu left alone (measured again, they were no better)", steadied, unproven);
        rep.notes.emplace_back(buf);
    }
    for (const auto& e : approved.events) rep.eventsSkipped += e.kind == "fizz" ? 0 : 1;
    return rep;
}

} // namespace cw::defizz
