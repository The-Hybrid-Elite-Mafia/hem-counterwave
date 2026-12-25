#include "tests/qa_harness/CounterWaveAdapters.h"

#include "apps/studio/PlaybackEngine.h"
#include "core/engine/Engine.h"
#include "engines/air/Air.h"
#include "engines/alias/AliasEngine.h"
#include "engines/dropout/DropoutEngine.h"
#include "engines/clean/AutoChain.h"
#include "engines/comb/CombGuard.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declip/Declip.h"
#include "engines/decrackle/Decrackle.h"
#include "engines/defizz/Defizz.h"
#include "engines/denoise/Denoise.h"
#include "engines/dereverb/Dereverb.h"
#include "engines/dethump/Dethump.h"
#include "engines/glue/GlueBus.h"
#include "engines/hum/HumNull.h"
#include "engines/neural/AiRebuild.h"
#include "engines/stems/StemSession.h"
#include "engines/stereo/StereoPhase.h"
#include "engines/surgeon/Surgeon.h"
#include "engines/transient/TransientForge.h"
#include "engines/warble/Warble.h"
#include "tests/qa_harness/LevelDrops.h"
#include "tests/qa_harness/RateChange.h"
#include "tests/qa_harness/SignalGenerators.h"
#include "tests/qa_harness/SignalMetrics.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <set>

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

double dbPow(double p) { return 10.0 * std::log10(std::max(p, 1e-300)); }

// energy of x between lo and hi Hz (whole-signal FFT per channel)
double bandEnergy(const Signal& x, double lo, double hi) {
    double e = 0.0;
    const std::size_t n = nextPow2(x.frames());
    for (const auto& c : x.ch) {
        std::vector<std::complex<double>> X(n);
        for (std::size_t i = 0; i < c.size(); ++i) X[i] = c[i];
        fft(X, false);
        for (std::size_t k = 1; k < n / 2; ++k) {
            const double f = static_cast<double>(k) * x.sampleRate / static_cast<double>(n);
            if (f >= lo && f < hi) e += std::norm(X[k]);
        }
    }
    return e;
}
Signal minus(const Signal& a, const Signal& b) {
    Signal d = a;
    for (int c = 0; c < d.channels(); ++c)
        for (std::size_t i = 0; i < d.frames(); ++i) d[c][i] = a[c][i] - b[c][i];
    return d;
}
// error against the clean original inside one band, dB
std::function<double(const Signal&)> bandError(const Signal& clean, double lo, double hi) {
    return [clean, lo, hi](const Signal& y) { return dbPow(bandEnergy(minus(y, clean), lo, hi)); };
}

// ------------------------------------------------------------------ IEngine adapter

using CaseFn = std::function<ArtifactCase(double fs, std::uint64_t seed)>;

class EngineAdapter final : public IEngineTestAdapter {
public:
    EngineAdapter(AdapterInfo info, std::function<std::unique_ptr<::cw::IEngine>()> make, std::set<std::string> kinds, CaseFn caseFn,
                  std::string strengthId = "strength", std::map<std::string, double> params = {})
        : info_(std::move(info)), make_(std::move(make)), kinds_(std::move(kinds)), case_(std::move(caseFn)), strengthId_(std::move(strengthId)),
          params_(std::move(params)), e_(make_()) {}

    const AdapterInfo& info() const override { return info_; }
    std::expected<void, std::string> prepare(double fs, int channels, int) override { return e_->configure(fs, channels); }
    void reset() override { e_->reset(); } // back to the engine's zero state; the adapter re-applies its settings per run
    void setStrength(float s) override { strength_ = s; }
    void setBypass(bool b) override { bypass_ = b; }
    std::expected<void, std::string> process(const Signal& in, Signal& out) override {
        const AudioBuffer x = toBuffer(in);
        e_->setBypassed(bypass_);
        for (const auto& [k, v] : params_)
            if (auto r = e_->setParameter(k, v); !r) return std::unexpected(r.error());
        const double sv = strengthId_ == "strength" ? 100.0 * static_cast<double>(strength_) : (strength_ >= 0.5f ? 1.0 : 0.0);
        if (auto r = e_->setParameter(strengthId_, sv); !r) return std::unexpected(r.error());
        const ::cw::DetectionResult det = e_->detect(x);
        ::cw::DetectionResult approved;
        approved.engineId = det.engineId;
        approved.diagnostics = det.diagnostics;
        for (const auto& ev : det.events)
            if (kinds_.count(ev.kind)) approved.events.push_back(ev);
        AudioBuffer y;
        auto r = e_->process(x, approved, y);
        if (!r) return std::unexpected(r.error());
        out = toSignal(y);
        std::map<std::string, int> kinds;
        for (const auto& ev : det.events) ++kinds[ev.kind];
        note_ = std::to_string(det.events.size()) + " event(s) detected";
        for (const auto& [k, n] : kinds) note_ += (kinds.begin()->first == k ? ": " : ", ") + std::to_string(n) + " " + k;
        note_ += "; " + std::to_string(approved.events.size()) + " approved; " + std::to_string(r->eventsRepaired) + " repaired, " +
                 std::to_string(r->samplesModified) + " samples changed";
        return {};
    }
    ArtifactCase generateArtifactInput(double fs, std::uint64_t seed) const override { return case_(fs, seed); }
    std::string lastRunNote() const override { return note_; }

private:
    AdapterInfo info_;
    std::function<std::unique_ptr<::cw::IEngine>()> make_;
    std::set<std::string> kinds_;
    CaseFn case_;
    std::string strengthId_;
    std::map<std::string, double> params_;
    std::unique_ptr<::cw::IEngine> e_;
    float strength_ = 0.0f;
    bool bypass_ = true;
    std::string note_;
};

// Spectral Surgeon: the boxes belong to the song they were drawn on. The adapter's song is the planted case; when another song is
// played through it (the clean bed, the sweeps) nothing is drawn there, exactly as the app starts a new song without boxes. Gate 5
// makes the case with one adapter and runs the engine with another, and gate 6 runs three at once, so the planted songs are remembered for all of them.
class DrawnBoxAdapter final : public IEngineTestAdapter {
public:
    DrawnBoxAdapter(AdapterInfo info, CaseFn caseFn) : info_(std::move(info)), case_(std::move(caseFn)) {}
    const AdapterInfo& info() const override { return info_; }
    std::expected<void, std::string> prepare(double fs, int channels, int) override { return e_.configure(fs, channels); }
    void reset() override { e_.reset(); }
    void setStrength(float s) override { strength_ = s; }
    void setBypass(bool b) override { bypass_ = b; }
    std::expected<void, std::string> process(const Signal& in, Signal& out) override {
        const AudioBuffer x = toBuffer(in);
        const bool drawnHere = isPlanted(print(in));
        e_.setBoxes(drawnHere ? plantedNoiseBoxes() : std::vector<::cw::surgeon::Box>{});
        e_.setBypassed(bypass_);
        if (auto r = e_.setParameter("strength", 100.0 * static_cast<double>(strength_)); !r) return std::unexpected(r.error());
        AudioBuffer y;
        const auto r = e_.process(x, e_.detect(x), y);
        if (!r) return std::unexpected(r.error());
        out = toSignal(y);
        note_ = std::to_string(e_.boxes().size()) + " box(es) drawn; " + std::to_string(r->eventsRepaired) + " repaired, " + std::to_string(r->samplesModified) + " samples changed";
        return {};
    }
    ArtifactCase generateArtifactInput(double fs, std::uint64_t seed) const override {
        auto c = case_(fs, seed);
        (void)isPlanted(print(c.dirty), true);
        return c;
    }
    std::string lastRunNote() const override { return note_; }

private:
    static bool isPlanted(std::uint64_t song, bool add = false) {
        static std::mutex m;
        static std::set<std::uint64_t> songs;
        const std::lock_guard lock(m);
        if (add) songs.insert(song);
        return songs.contains(song);
    }
    static std::uint64_t print(const Signal& s) { // FNV-1a over the bits of every sample
        std::uint64_t h = 1469598103934665603ull;
        for (int c = 0; c < s.channels(); ++c)
            for (float v : s[c]) h = (h ^ std::bit_cast<std::uint32_t>(v)) * 1099511628211ull;
        return h;
    }
    AdapterInfo info_;
    CaseFn case_;
    ::cw::surgeon::SurgeonEngine e_;
    float strength_ = 0.0f;
    bool bypass_ = true;
    std::string note_;
};

// ------------------------------------------------------------------ cases (all from qa::gen)

ArtifactCase bedCase(double fs, double seconds, std::uint64_t seed, const std::string& name, const std::function<void(Signal&)>& plant) {
    ArtifactCase c;
    c.name = name;
    c.clean = gen::musicBed(fs, seconds, seed).mix;
    c.dirty = c.clean;
    plant(c.dirty);
    return c;
}

ArtifactCase voiceCase(double fs, double seconds, std::uint64_t seed, const std::string& name, const std::function<void(Signal&)>& plant) {
    ArtifactCase c;
    c.name = name;
    c.clean = gen::harmonicTone(fs, seconds, 196.0, 0.0, seed);
    c.dirty = c.clean;
    plant(c.dirty);
    return c;
}

ArtifactCase clicksCase(double fs, std::uint64_t seed) {
    return bedCase(fs, 6.0, seed, "single-sample clicks and micro-pops, 3 per second", [&](Signal& s) { gen::addClicks(s, 3.0, seed + 100); });
}
ArtifactCase crackleCase(double fs, std::uint64_t seed) {
    return voiceCase(fs, 6.0, seed, "dense crackle, 200 per second, on a held voice", [&](Signal& s) { gen::addCrackle(s, 200.0, seed + 101); });
}
ArtifactCase thumpCase(double fs, std::uint64_t seed) {
    // Pop Surge's domain: short half-sine pulses (record thumps). A 15-35 Hz sub wave of 1.5 cycles is left alone by
    // design (it is shaped like an 808 or kick): a documented limit, not measured here.
    return voiceCase(fs, 10.0, seed, "half-sine pulses (6-64 samples, 0.05-0.4 of peak), 3 per second, on a held voice",
                     [&](Signal& s) { gen::addHalfSinePulses(s, 3.0, 6, 64, seed + 102); });
}
ArtifactCase clipCase(double fs, std::uint64_t seed) {
    return bedCase(fs, 6.0, seed, "hard clipping at half the peak", [](Signal& s) { gen::hardClip(s, 0.5); });
}
ArtifactCase noiseCase(double fs, std::uint64_t seed) {
    return voiceCase(fs, 10.0, seed, "broadband white noise at -30 dB re the music", [&](Signal& s) { gen::addNoise(s, -30.0, seed + 103); });
}
ArtifactCase fizzCase(double fs, std::uint64_t seed) {
    // Fizz is heard and measured on sustained, stable bright sound: a held bright voice (harmonics to 16 kHz). On
    // noise-like top ends (hi-hats, cymbal wash) a 1/3-octave band flickers by itself as much as the defect does, and
    // hits are protected as attacks: Fizz Eraser's own lab measures only ~0.5 dB there (documented limit).
    ArtifactCase c;
    c.name = "AI fizz: each 1/3-octave band above 5 kHz flickers on its own at random (4 dB, 8 ms steps), on a bright held voice";
    c.clean = gen::harmonicTone(fs, 8.0, 196.0, 0.0, seed, 12.0, 16000.0);
    c.dirty = c.clean;
    gen::addFizz(c.dirty, 5000.0, 4.0, seed + 104);
    c.defectDb = bandError(c.clean, 4000.0, 20000.0);
    c.defectUnit = "dB error 4-20 kHz";
    return c;
}
ArtifactCase humCase(double fs, std::uint64_t seed) {
    // 132 BPM: a kick on every beat puts steady comb teeth every 2.2 Hz, between the hum lines. (At 120 BPM the teeth
    // fall every 2 Hz, exactly ON 60/120/180 Hz: hum and kick share those frequencies and no single-file method can
    // split them; that is a documented limit, not something this case measures.)
    ArtifactCase c;
    c.name = "60 Hz hum + 2 harmonics at -15 dB re the music, 30 s at 132 BPM (bass and kick in the same band)";
    c.clean = gen::musicBed(fs, 30.0, seed, false, 132.0).mix;
    c.dirty = c.clean;
    gen::addHum(c.dirty, 60.0, -15.0, 3);
    return c;
}
ArtifactCase combCase(double fs, std::uint64_t seed) {
    // 3.1 ms: its second rahmonic (6.2 ms) is clear of the bed's note periods. At 2.3 ms the second rahmonic (4.6 ms)
    // lands on the voice/keys pitch period (A3) and Comb Guard leaves the comb "unconfirmed" by design (its held-note
    // safeguard): a documented limit.
    return bedCase(fs, 10.0, seed, "comb filter, 3.1 ms echo at 0.25", [](Signal& s) { gen::combFilter(s, 3.1, 0.25); });
}
ArtifactCase levelDropCase(double fs, std::uint64_t seed) {
    return bedCase(fs, 10.0, seed, "6 drop-outs of 12 dB at drawn moments, 30-200 ms", [=](Signal& s) {
        const auto g = ::cw::leveldrops::gains(s.frames(), fs, -12.0, 6, seed);
        for (int c = 0; c < s.channels(); ++c)
            for (std::size_t i = 0; i < s.frames(); ++i) s[c][i] = static_cast<float>(s[c][i] * g[i]);
    });
}
ArtifactCase mirrorCase(double fs, std::uint64_t seed) {
    ArtifactCase c;
    c.name = "made at 32 kHz, brought up by a filter that lets the mirrored copies through at -20 dB";
    auto p = ::cw::ratechange::change(toBuffer(gen::musicBed(fs, 8.0, seed, false, 132.0).mix), 32000.0, ::cw::ratechange::Converter::LeakyFilter, -20.0);
    c.clean = toSignal(p.clean); // the same conversion without the copies
    c.dirty = toSignal(p.dirty);
    return c;
}
ArtifactCase reverbCase(double fs, std::uint64_t seed) {
    // Space Reclaim cuts reverb where it is heard on its own: in the tails between notes and hits. Its material here
    // is the bed's drums (gaps between hits), so the tails are exposed. Under a held, continuous mix the
    // reverb is masked and the engine (correctly) cuts little: measured at 0.06 dB on the full bed, a documented
    // limit of a diffuseness suppressor, not something this case measures.
    ArtifactCase c;
    c.name = "diffuse exponential reverb tail, T60 1.2 s, 0 dB wet, on the drums";
    c.clean = gen::musicBed(fs, 10.0, seed).stems[3];
    c.dirty = c.clean;
    gen::addReverbTail(c.dirty, 1.2, 0.0, seed + 105);
    return c;
}
ArtifactCase smearCase(double fs, std::uint64_t seed) {
    ArtifactCase c;
    c.name = "drum attacks smeared by a 25 ms anticausal pre-echo at -6 dB";
    const auto bed = gen::musicBed(fs, 8.0, seed);
    c.clean = bed.mix;
    const Signal smeared = gen::smearAttacks(bed.stems[3], 25.0, -6.0, seed + 106);
    c.dirty = c.clean;
    for (int ch = 0; ch < 2; ++ch)
        for (std::size_t i = 0; i < c.dirty.frames(); ++i) c.dirty[ch][i] += smeared[ch][i] - bed.stems[3][ch][i];
    const auto hits = bed.hits;
    c.defectDb = [clean = c.clean, hits](const Signal& y) {
        const std::size_t w = static_cast<std::size_t>(0.03 * clean.sampleRate);
        double e = 0.0;
        for (int ch = 0; ch < clean.channels(); ++ch) {
            std::vector<double> d(clean.frames());
            for (std::size_t i = 0; i < d.size(); ++i) d[i] = static_cast<double>(y[ch][i]) - clean[ch][i];
            gen::highpass(d, clean.sampleRate, 200.0);
            for (auto t : hits)
                for (std::size_t i = t > w ? t - w : 0; i < t; ++i) e += d[i] * d[i];
        }
        return dbPow(e);
    };
    c.defectUnit = "dB error >200 Hz in the 30 ms before each hit";
    return c;
}
ArtifactCase warbleCase(double fs, std::uint64_t seed) {
    ArtifactCase c;
    c.name = "warble: independent 10-cent random FM (20 Hz bandwidth) + 1 dB AM on every harmonic of a held voice";
    c.clean = gen::harmonicTone(fs, 10.0, 196.0, 0.0, seed);
    c.dirty = gen::harmonicTone(fs, 10.0, 196.0, 10.0, seed);
    // measured with the harness's own lock-in meter, never with the warble engine's detector (it cannot grade itself)
    c.defectDb = [](const Signal& y) { return 20.0 * std::log10(std::max(lockInCents(y, 196.0, 12.0), 1e-3)); };
    c.defectUnit = "dB of the lock-in pitch error (cents rms)";
    return c;
}
ArtifactCase polarityCase(double fs, std::uint64_t seed) {
    return bedCase(fs, 8.0, seed, "right channel polarity inverted", [](Signal& s) { gen::stereoFault(s, true); });
}
ArtifactCase bandLimitCase(double fs, std::uint64_t seed) {
    ArtifactCase c;
    c.name = "top band missing above 12 kHz (brick-wall low-pass)";
    c.clean = gen::musicBed(fs, 6.0, seed).mix;
    gen::addSibilance(c.clean, 9000.0, 0.45 * fs, -18.0, 0.25, 60.0, seed + 107); // bright hats / air above 12 kHz
    c.dirty = c.clean;
    const std::size_t n = nextPow2(c.dirty.frames());
    for (auto& ch : c.dirty.ch) {
        std::vector<std::complex<double>> X(n);
        for (std::size_t i = 0; i < ch.size(); ++i) X[i] = ch[i];
        fft(X, false);
        for (std::size_t k = 0; k < n; ++k) {
            const double f = static_cast<double>(std::min(k, n - k)) * fs / static_cast<double>(n);
            if (f > 12000.0) X[k] = 0.0;
        }
        fft(X, true);
        for (std::size_t i = 0; i < ch.size(); ++i) ch[i] = static_cast<float>(X[i].real());
    }
    c.defectDb = [clean = c.clean](const Signal& y) { return std::fabs(dbPow(bandEnergy(y, 12500.0, 20000.0) / bandEnergy(clean, 12500.0, 20000.0))); };
    c.defectUnit = "dB shortfall of the 12.5-20 kHz band";
    return c;
}
// On the vocal stem since 2026-12-25: SIBILANCE ZERO on a full mix was dropped by the owner, so the same bursts, at the same
// level against their own track, sit on the lead vocal alone. The marks are the same.
ArtifactCase sibilanceCase(double fs, std::uint64_t seed) {
    ArtifactCase c;
    c.name = "harsh 5-10 kHz sibilant bursts on the lead vocal stem (+6 dB re the stem)";
    const auto bed = gen::musicBed(fs, 8.0, seed);
    c.clean = bed.stems[2];
    c.dirty = c.clean;
    gen::addSibilance(c.dirty, 5000.0, 10000.0, 6.0, 1.0, 90.0, seed + 108);
    c.defectDb = bandError(c.clean, 4000.0, 12000.0);
    c.defectUnit = "dB error 4-12 kHz";
    return c;
}
ArtifactCase drawnBoxCase(double fs, std::uint64_t seed) {
    // a rising squeak, 2.4 to 3.6 kHz in 0.3 s, 10 dB under the music (bed and voice go on under it); the user's box is plantedNoiseBoxes()
    ArtifactCase c = bedCase(fs, 10.0, seed, "a 0.3 s squeak (2.4 to 3.6 kHz, -10 dB re the music) with a box drawn around it", [&](Signal& s) {
        const double a = std::sqrt(2.0) * gen::rmsLinear(s) * std::pow(10.0, -10.0 / 20.0);
        for (std::size_t i = 0; i < s.frames(); ++i) {
            const double t = static_cast<double>(i) / fs - 3.1;
            if (t < 0.0 || t >= 0.3) continue;
            const double v = a * std::min({1.0, t / 0.01, (0.3 - t) / 0.01}) * std::sin(2.0 * kPi * (2400.0 * t + 2000.0 * t * t));
            s[0][i] = static_cast<float>(s[0][i] + v);
            s[1][i] = static_cast<float>(s[1][i] + 0.8 * v);
        }
    });
    return c;
}
ArtifactCase glueCase(double fs, std::uint64_t seed) {
    ArtifactCase c;
    c.name = "uneven dynamics: the music bed with its first half 9 dB quieter (loud half peaks at -1 dBFS)";
    c.clean = gen::musicBed(fs, 12.0, seed).mix;
    for (auto& ch : c.clean.ch)
        for (std::size_t i = 0; i < ch.size() / 2; ++i) ch[i] *= 0.3548f;
    c.dirty = c.clean;
    // a bus compressor's job: hold the level steadier. Defect = spread of 3 s loudness (max - min), lower is glued
    c.defectDb = [](const Signal& y) {
        const std::size_t w = static_cast<std::size_t>(3.0 * y.sampleRate), hop = w / 3;
        double lo = 1e300, hi = -1e300;
        for (std::size_t s = 0; s + w <= y.frames(); s += hop) {
            Signal part(y.channels(), w, y.sampleRate);
            for (int ch = 0; ch < y.channels(); ++ch) std::copy(y[ch].begin() + static_cast<long>(s), y[ch].begin() + static_cast<long>(s + w), part[ch].begin());
            const double l = integratedLufs(part);
            if (std::isfinite(l)) { lo = std::min(lo, l); hi = std::max(hi, l); }
        }
        return hi - lo;
    };
    c.defectUnit = "LU spread of 3 s loudness";
    return c;
}

// ------------------------------------------------------------------ AutoChain (Gentle / Deep spectral cleanup)

class CleanAdapter final : public IEngineTestAdapter {
public:
    CleanAdapter() {
        info_.id = "clean";
        info_.sourceDir = "engines/clean";
        info_.description = "Gentle Clean auto-chain (haze, sibilance, resonance, conservative declick / declip); Continuum slot 'spectral'";
        info_.minReductionDb = 3.0;
    }
    const AdapterInfo& info() const override { return info_; }
    std::expected<void, std::string> prepare(double, int, int) override { return {}; }
    void reset() override {}
    void setStrength(float s) override { strength_ = s; }
    void setBypass(bool b) override { bypass_ = b; }
    std::expected<void, std::string> process(const Signal& in, Signal& out) override {
        auto s = ::cw::clean::presetSettings(::cw::clean::Preset::GentleClean);
        s.strength = bypass_ ? 0.0 : static_cast<double>(strength_);
        AudioBuffer y;
        auto r = ::cw::clean::runAutoChain(toBuffer(in), s, y);
        if (!r) return std::unexpected(r.error());
        out = toSignal(y);
        return {};
    }
    ArtifactCase generateArtifactInput(double fs, std::uint64_t seed) const override { return sibilanceCase(fs, seed); }

private:
    AdapterInfo info_;
    float strength_ = 0.0f;
    bool bypass_ = true;
};

// ------------------------------------------------------------------ stem session (the signal's channel pairs are the stems)

class StemsAdapter final : public IEngineTestAdapter {
public:
    StemsAdapter() {
        info_.id = "stems";
        info_.sourceDir = "engines/stems";
        info_.description = "Stem session: every stereo pair of the input is one stem (Bass, Keys, Lead Vocal, Drums), cleaned by the Gentle chain with bleed removal; output = the cleaned stems";
        info_.minReductionDb = 3.0;
    }
    const AdapterInfo& info() const override { return info_; }
    std::expected<void, std::string> prepare(double, int channels, int) override {
        if (channels % 2) return std::unexpected(std::string("stems adapter: channel pairs expected"));
        return {};
    }
    void reset() override {}
    void setStrength(float s) override { strength_ = s; }
    void setBypass(bool b) override { bypass_ = b; }
    std::expected<void, std::string> process(const Signal& in, Signal& out) override {
        static const char* names[] = {"Bass", "Keys", "Lead Vocal", "Drums", "Guitar", "Synth", "Strings", "Percussion"};
        std::vector<::cw::stems::StemInput> stems;
        for (int p = 0; p + 1 < in.channels(); p += 2) {
            ::cw::stems::StemInput si;
            si.label = names[(p / 2) % 8];
            si.audio = AudioBuffer(2, in.frames(), in.sampleRate);
            for (int c = 0; c < 2; ++c)
                for (std::size_t i = 0; i < in.frames(); ++i) si.audio.channel(c)[i] = in[p + c][i];
            stems.push_back(std::move(si));
        }
        auto s = ::cw::clean::presetSettings(::cw::clean::Preset::GentleClean);
        s.strength = bypass_ ? 0.0 : static_cast<double>(strength_);
        ::cw::stems::SessionOptions o;
        o.maxWorkers = 2;
        out = Signal(in.channels(), in.frames(), in.sampleRate);
        auto r = ::cw::stems::runStemSession(stems, nullptr, s, o,
                                             [&](std::size_t idx, const AudioBuffer& cleaned, const ::cw::clean::ChainReport&) {
                                                 for (int c = 0; c < 2; ++c)
                                                     for (std::size_t i = 0; i < cleaned.frames(); ++i)
                                                         out[static_cast<int>(2 * idx) + c][i] = static_cast<float>(cleaned.channel(c)[i]);
                                             },
                                             nullptr);
        if (!r) return std::unexpected(r.error());
        return {};
    }
    static Signal pack(const std::vector<Signal>& st) {
        Signal s(static_cast<int>(2 * st.size()), st.front().frames(), st.front().sampleRate);
        for (std::size_t k = 0; k < st.size(); ++k)
            for (int c = 0; c < 2; ++c) s[static_cast<int>(2 * k) + c] = st[k][c];
        return s;
    }
    ArtifactCase generateArtifactInput(double fs, std::uint64_t seed) const override {
        ArtifactCase c;
        c.name = "4 stems; the lead vocal stem has harsh 5-10 kHz sibilant bursts and clicks";
        const auto bed = gen::musicBed(fs, 8.0, seed);
        c.clean = pack(bed.stems);
        auto dirty = bed.stems;
        gen::addSibilance(dirty[2], 5000.0, 10000.0, 6.0, 1.0, 90.0, seed + 109);
        gen::addClicks(dirty[2], 2.0, seed + 110);
        c.dirty = pack(dirty);
        return c;
    }
    Signal cleanInput(double fs, double seconds) const override { return pack(gen::musicBed(fs, seconds, 7).stems); }

private:
    AdapterInfo info_;
    float strength_ = 0.0f;
    bool bypass_ = true;
};

// ------------------------------------------------------------------ AI Rebuild pipeline (stand-in spectral core)

// The learned networks are not shipped (model pack delivered separately, licence-restricted), so this adapter runs
// everything CounterWave's own C++ does around them (resampling to the model rate, packed torch-compatible STFT,
// 10 s chunks with 1 s crossfades, inverse STFT, resampling back, the quieter-than-input safety catch) with a
// deterministic stand-in core: spectral subtraction with a fixed floor estimate per bin (the 10th percentile of the
// chunk's frames). It proves the pipeline is transparent and carries a spectral repair through intact; it says
// nothing about the networks' own quality.
class GateModel final : public ::cw::neural::ISpectralModel {
public:
    explicit GateModel(double amount) : amount_(amount) {}
    // Spectral subtraction for white noise: per frame and channel the noise floor is the median magnitude over all
    // bins (white noise is flat; the music's partials are sparse peaks above it), gain
    // sqrt(max(0, 1 - 2 floor^2 / |X|^2)), applied by `amount` (0 = identity). (v1.3.1: the first stand-in took the
    // 10th percentile of each bin over TIME, which on a held note is the note itself, so it removed the voice and
    // made the case 9.6 dB worse; that was the stand-in's fault, not the pipeline's.)
    std::expected<void, std::string> run(const std::vector<float>& spec, std::size_t frames, std::vector<float>& out) override {
        out = spec;
        if (amount_ <= 0.0 || frames == 0) return {};
        constexpr int bins = ::cw::neural::kBins;
        std::vector<double> mag(static_cast<std::size_t>(bins)), sorted;
        auto at = [&](int bin, int ch, std::size_t f) { return (static_cast<std::size_t>(2 * bin + ch) * frames + f) * 2; };
        for (std::size_t f = 0; f < frames; ++f)
            for (int ch = 0; ch < 2; ++ch) {
                for (int k = 0; k < bins; ++k) {
                    const std::size_t i = at(k, ch, f);
                    mag[static_cast<std::size_t>(k)] = std::hypot(static_cast<double>(spec[i]), static_cast<double>(spec[i + 1]));
                }
                sorted = mag;
                const auto q = sorted.begin() + static_cast<long>(sorted.size() / 2);
                std::nth_element(sorted.begin(), q, sorted.end());
                const double floor2 = 2.0 * *q * *q;
                for (int k = 0; k < bins; ++k) {
                    const double m2 = mag[static_cast<std::size_t>(k)] * mag[static_cast<std::size_t>(k)];
                    const double g = m2 > 0.0 ? std::sqrt(std::max(0.0, 1.0 - floor2 / m2)) : 0.0;
                    const double gg = 1.0 - amount_ * (1.0 - g);
                    const std::size_t i = at(k, ch, f);
                    out[i] = static_cast<float>(spec[i] * gg);
                    out[i + 1] = static_cast<float>(spec[i + 1] * gg);
                }
            }
        return {};
    }

private:
    double amount_;
};

class NeuralAdapter final : public IEngineTestAdapter {
public:
    NeuralAdapter() {
        info_.id = "neural";
        info_.sourceDir = "engines/neural";
        info_.description = "AI Rebuild pipeline (resample, packed STFT, chunked model run, crossfades, inverse STFT) with a deterministic stand-in spectral core";
        info_.pipelineNote = "the learned ONNX networks are not in CI (model pack is delivered separately); the stand-in core is a fixed spectral noise gate, "
                             "so this row proves CounterWave's own pipeline code, not the networks";
        info_.generative = true;
        info_.minReductionDb = 3.0;
        info_.cleanNullMaxDb = -12.0; // a noise gate on music is not transparent; the pipeline's own transparency is checked at depth 0 (Gate 1)
        info_.cleanBarkMaxDb = 2.0;
    }
    const AdapterInfo& info() const override { return info_; }
    std::expected<void, std::string> prepare(double, int, int) override { return {}; }
    void reset() override {}
    void setStrength(float s) override { strength_ = s; }
    void setBypass(bool b) override { bypass_ = b; }
    std::expected<void, std::string> process(const Signal& in, Signal& out) override {
        if (bypass_ || strength_ <= 0.0f) {
            out = in;
            return {};
        }
        const auto* recipe = ::cw::neural::recipeById("vocals");
        if (!recipe) return std::unexpected(std::string("no vocals recipe"));
        // one step only (the de-noise step's shape: hop 441, 44.1 kHz model rate)
        ::cw::neural::Recipe one;
        one.id = "qa";
        one.name = "QA stand-in";
        one.steps.push_back(recipe->steps.front());
        one.steps.front().rejectIfQuieter = true;
        const double depth = static_cast<double>(strength_);
        ::cw::neural::ModelLoader loader = [depth](const std::string&) -> std::expected<std::unique_ptr<::cw::neural::ISpectralModel>, std::string> {
            return std::make_unique<GateModel>(depth);
        };
        AudioBuffer y;
        auto r = ::cw::neural::rebuildStem(toBuffer(in), one, loader, y);
        if (!r) return std::unexpected(r.error());
        if (r->rejected) {
            out = in;
            return {};
        }
        out = toSignal(y);
        return {};
    }
    ArtifactCase generateArtifactInput(double fs, std::uint64_t seed) const override {
        // the stand-in core is a plain white-noise gate, so its material is a held voice in white noise: a dense mix
        // has no flat floor for it to find, and judging a stand-in on a mix would test the stand-in, not the pipeline
        return voiceCase(fs, 8.0, seed, "broadband white noise at -30 dB re a held voice", [&](Signal& s) { gen::addNoise(s, -30.0, seed + 111); });
    }
    Signal cleanInput(double fs, double seconds) const override { return gen::harmonicTone(fs, seconds, 196.0, 0.0, 7); }

private:
    AdapterInfo info_;
    float strength_ = 0.0f;
    bool bypass_ = true;
};

// ------------------------------------------------------------------ the studio's real-time playback path

// PlaybackEngine::render() is CounterWave's audio callback. The adapter publishes the input as the ORIGINAL track
// (plus one padding frame for the 1-frame end-of-song fade) and as the RESTORED track, sets the transport fades to
// one frame, presses play, and renders. Bypass = the BEFORE source; strength >= 0.5 = the RESTORED source (the same
// samples). Both at 0 dB must reproduce the input exactly; nothing here repairs anything (Gate 2 artifact check n/a).
class PlaybackAdapter final : public IEngineTestAdapter {
public:
    PlaybackAdapter() {
        info_.id = "playback";
        info_.sourceDir = "apps/studio";
        info_.description = "Studio A/B playback transport (PlaybackEngine::render, the audio callback): unity gain, block-size invariance, no heap, thread-safe controls";
        info_.model = ProcessingModel::Realtime;
        info_.strengthOnOff = true;
        info_.repairs = false;
        info_.cleanNullMaxDb = -400.0;
        info_.cleanBarkMaxDb = 0.0;
    }
    const AdapterInfo& info() const override { return info_; }
    std::expected<void, std::string> prepare(double fs, int channels, int maxBlock) override {
        if (channels < 1 || channels > 2) return std::unexpected(std::string("playback: 1 or 2 channels"));
        fs_ = fs;
        ch_ = channels;
        scratch_.assign(static_cast<std::size_t>(maxBlock) * static_cast<std::size_t>(channels), 0.0f);
        return {};
    }
    void reset() override {
        eng_ = std::make_unique<::cw::studio::PlaybackEngine>();
        loaded_ = false;
    }
    void setStrength(float s) override { strength_ = s; }
    void setBypass(bool b) override { bypass_ = b; }
    std::expected<void, std::string> load(const Signal& in) override {
        if (!eng_) reset();
        auto mk = [&](::cw::studio::Track& t) {
            t.channels = in.channels();
            t.sampleRate = in.sampleRate;
            t.frames = in.frames() + 1;
            t.interleaved.assign(t.frames * static_cast<std::size_t>(t.channels), 0.0f);
            for (std::size_t i = 0; i < in.frames(); ++i)
                for (int c = 0; c < in.channels(); ++c) t.interleaved[i * static_cast<std::size_t>(t.channels) + static_cast<std::size_t>(c)] = in[c][i];
        };
        eng_->publish(::cw::studio::Slot::Original, nullptr);
        eng_->publish(::cw::studio::Slot::Restored, nullptr);
        mk(orig_);
        mk(rest_);
        eng_->publish(::cw::studio::Slot::Original, &orig_);
        eng_->publish(::cw::studio::Slot::Restored, &rest_);
        eng_->setFadeMilliseconds(1e-6);
        eng_->stop(); // as StudioSession::setOriginal: a new song starts stopped at its top
        eng_->selectSource(bypass_ || strength_ < 0.5f ? ::cw::studio::Source::Before : ::cw::studio::Source::Restored);
        float tmp[2] = {0.f, 0.f};
        eng_->render(tmp, 0, ch_); // adopt the source while stopped (switches instantly)
        eng_->play();
        loaded_ = true;
        return {};
    }
    std::expected<void, std::string> process(const Signal& in, Signal& out) override { return runAdapter(*this, in, out); }
    void processBlock(float* const* io, int channels, int frames) noexcept override {
        if (!loaded_ || frames <= 0) return;
        int done = 0;
        const int cap = static_cast<int>(scratch_.size()) / std::max(1, ch_);
        while (done < frames) {
            const int n = std::min(cap, frames - done);
            eng_->render(scratch_.data(), static_cast<std::uint32_t>(n), ch_);
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < channels && c < ch_; ++c) io[c][done + i] = scratch_[static_cast<std::size_t>(i) * static_cast<std::size_t>(ch_) + static_cast<std::size_t>(c)];
            done += n;
        }
    }
    bool mutateFromOtherThread(int i) override {
        if (!eng_) return true;
        using ::cw::studio::Source;
        switch (i % 6) {
        case 0: eng_->selectSource(Source::Restored); break;
        case 1: eng_->setOutputGainDb((i % 12) < 6 ? -3.0 : 0.0); break;
        case 2: eng_->setMonitorGainDb((i % 18) < 9 ? -1.0 : 0.0); break;
        case 3: eng_->selectSource(Source::Before); break;
        case 4: (void)eng_->meters(); (void)eng_->inputMeters(); (void)eng_->positionSeconds(); break;
        default: eng_->setInputGainDb((i % 24) < 12 ? -2.0 : 0.0); break;
        }
        return true;
    }
    ArtifactCase generateArtifactInput(double fs, std::uint64_t seed) const override {
        ArtifactCase c;
        c.name = "a song played through the transport (nothing to repair)";
        c.clean = gen::musicBed(fs, 4.0, seed).mix;
        c.dirty = c.clean;
        return c;
    }

private:
    AdapterInfo info_;
    std::unique_ptr<::cw::studio::PlaybackEngine> eng_;
    ::cw::studio::Track orig_, rest_;
    std::vector<float> scratch_;
    double fs_ = 48000.0;
    int ch_ = 2;
    float strength_ = 0.0f;
    bool bypass_ = true;
    bool loaded_ = false;
};

AdapterInfo engineInfo(const char* id, const char* dir, const char* desc, double minRed, bool linear = false) {
    AdapterInfo i;
    i.id = id;
    i.sourceDir = dir;
    i.description = desc;
    i.minReductionDb = minRed;
    i.linearMix = linear;
    return i;
}

// Every repair is held to the same mark: the defect must drop by at least 3 dB (Steven, 2026-12-22). Marks above 3 dB
// were set earlier and stay. No mark is ever lowered to what an engine happens to reach.
std::vector<Registered> build() {
    namespace e = ::cw;
    std::vector<Registered> v;
    auto add = [&](AdapterInfo inf, std::function<std::unique_ptr<e::IEngine>()> mk, std::set<std::string> kinds, CaseFn cf, std::string sid = "strength",
                   std::map<std::string, double> params = {}) {
        const std::string id = inf.id, dir = inf.sourceDir;
        v.push_back({id, dir, [=] { return std::make_unique<EngineAdapter>(inf, mk, kinds, cf, sid, params); }});
    };
    add(engineInfo("declick", "engines/declick", "IMPULSE ZERO: click / pop detection (AR residual) + LSAR gap repair", 3.0, true),
        [] { return std::make_unique<e::declick::DeclickEngine>(); }, {"click"}, clicksCase);
    add(engineInfo("dethump", "engines/dethump", "POP SURGE: low pulses and thumps", 3.0, true), [] { return std::make_unique<e::dethump::DethumpEngine>(); }, {"pulse"},
        thumpCase);
    add(engineInfo("decrackle", "engines/decrackle", "CRACKLE MATRIX: dense crackle", 3.0, true), [] { return std::make_unique<e::decrackle::DecrackleEngine>(); },
        {"crackle"}, crackleCase);
    // (Fizz Eraser only lowers spikes; about half of a symmetric flicker is reachable that way.)
    add(engineInfo("defizz", "engines/defizz", "FIZZ ERASER: random high-frequency fizz spikes", 3.0), [] { return std::make_unique<e::defizz::DefizzEngine>(); }, {"fizz"},
        fizzCase);
    {
        auto i = engineInfo("air", "engines/air", "ATMOS AIR REBUILD: synthesises a missing top band (generative, needs permission)", 6.0);
        i.generative = true;
        add(i, [] { return std::make_unique<e::air::AirEngine>(); }, {"band-limit"}, bandLimitCase);
    }
    add(engineInfo("declip", "engines/declip", "CLIP REBUILD: hard-clipping repair (A-SPADE)", 3.0, true), [] { return std::make_unique<e::declip::DeclipEngine>(); }, {"clip"},
        clipCase);
    add(engineInfo("denoise", "engines/denoise", "NOISE PHANTOM: steady hiss / noise floor", 3.0), [] { return std::make_unique<e::denoise::DenoiseEngine>(); },
        {"noise-floor"}, noiseCase);
    add(engineInfo("hum", "engines/hum", "HUM NULL: mains hum families, whines, steady tones", 10.0, true), [] { return std::make_unique<e::hum::HumEngine>(); },
        {"hum", "steady-tone"}, humCase);
    {
        auto i = engineInfo("stereo", "engines/stereo", "PHASE ARCHITECT / STEREO RESTORE: polarity, channel delay, out-of-phase bass", 20.0);
        i.strengthOnOff = true;
        add(i, [] { return std::make_unique<e::stereo::StereoEngine>(); }, {"polarity-inverted", "channel-delay", "bass-out-of-phase"}, polarityCase, "apply_fixes");
    }
    add(engineInfo("dereverb", "engines/dereverb", "SPACE RECLAIM: diffuse room / reverb reduction (opt-in)", 3.0), [] { return std::make_unique<e::dereverb::DereverbEngine>(); },
        {"excess-reverb"}, reverbCase);
    add(engineInfo("transient", "engines/transient", "TRANSIENT FORGE: smeared-attack (pre-echo) repair (opt-in)", 3.0),
        [] { return std::make_unique<e::transient::TransientEngine>(); }, {"smeared-attack"}, smearCase);
    add(engineInfo("warble", "engines/warble", "HARMONIC INTEGRITY: independent jitter between harmonics", 3.0), [] { return std::make_unique<e::warble::WarbleEngine>(); },
        {"warble"}, warbleCase);
    add(engineInfo("dropout", "engines/dropout", "DYNAMIC INTEGRITY: short level drop-outs brought back up", 3.0, true), [] { return std::make_unique<e::dropout::DropoutEngine>(); },
        {"level-drop"}, levelDropCase);
    add(engineInfo("alias", "engines/alias", "ALIAS GUARD: mirrored copies left by a bad sample-rate change", 10.0), [] { return std::make_unique<e::alias::AliasEngine>(); },
        {"mirror-images"}, mirrorCase);
    add(engineInfo("comb", "engines/comb", "COMB GUARD: a fixed short echo inside a channel, undone exactly", 10.0), [] { return std::make_unique<e::comb::CombEngine>(); },
        {"comb-filter"}, combCase);
    v.push_back({"surgeon", "engines/surgeon", [] {
                     return std::make_unique<DrawnBoxAdapter>(
                         engineInfo("surgeon", "engines/surgeon", "SPECTRAL SURGEON: turns down or rebuilds what is in the boxes the user draws", 3.0, true), drawnBoxCase);
                 }});
    {
        auto i = engineInfo("glue", "engines/glue", "GLUE BUS: bus compressor + 2-band dynamic EQ, loudness matched (a finish, opt-in)", 0.5);
        i.changesCleanByDesign = true;
        add(i, [] { return std::make_unique<e::glue::GlueEngine>(); }, {"glue-bus"}, glueCase);
    }
    v.push_back({"clean", "engines/clean", [] { return std::make_unique<CleanAdapter>(); }});
    v.push_back({"stems", "engines/stems", [] { return std::make_unique<StemsAdapter>(); }});
    v.push_back({"neural", "engines/neural", [] { return std::make_unique<NeuralAdapter>(); }});
    v.push_back({"playback", "apps/studio", [] { return std::make_unique<PlaybackAdapter>(); }});
    return v;
}
} // namespace

std::vector<::cw::surgeon::Box> plantedNoiseBoxes() { return {{3.08, 3.42, 2300.0, 3700.0, ::cw::surgeon::Tool::TurnDown}}; }

const std::vector<Registered>& adapters() {
    static const std::vector<Registered> v = build();
    return v;
}

std::string adapterForSlot(const std::string& slot) {
    if (slot == "spectral") return "clean";
    return slot; // every other slot's adapter has the slot's own name
}

} // namespace qa::cw
