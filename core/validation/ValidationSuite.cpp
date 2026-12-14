#include "core/validation/ValidationSuite.h"

#include "core/audio/WavFile.h"
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/ImpulseLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/project/Sha256.h"
#include "engines/air/Air.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declip/Declip.h"
#include "engines/decrackle/Decrackle.h"
#include "engines/defizz/Defizz.h"
#include "engines/denoise/Denoise.h"
#include "engines/dethump/Dethump.h"
#include "engines/hum/HumNull.h"
#include "engines/stereo/StereoPhase.h"
#include "engines/warble/Warble.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <numbers>
#include <random>
#include <sstream>

namespace cw::validation {

const std::vector<std::string> kMetricColumns = {
    "sdr_before", "sdr_after", "sdr_gain", "si_sdr_before", "si_sdr_after", "region_sdr_gain", "lsd_before", "lsd_after",
    "spec_conv_after", "pitch_median_cents", "pitch_p95_cents", "voicing_loss", "harmonic_dev_db", "formant_dev_db",
    "onset_offset_ms", "onset_missed", "stereo_dev", "loudness_dev_lu", "true_peak_dev_db", "precision", "recall", "f1",
    "outside_share", "outside_db", "correction_db", "wall_ms", "cpu_ms", "peak_mb", "non_finite"};

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kFs = 48000.0;

std::unique_ptr<IEngine> engineFor(const std::string& id) {
    if (id == "declip") return std::make_unique<declip::DeclipEngine>();
    if (id == "declick") return std::make_unique<declick::DeclickEngine>();
    if (id == "decrackle") return std::make_unique<decrackle::DecrackleEngine>();
    if (id == "dethump") return std::make_unique<dethump::DethumpEngine>();
    if (id == "hum") return std::make_unique<hum::HumEngine>();
    if (id == "denoise") return std::make_unique<denoise::DenoiseEngine>();
    if (id == "defizz") return std::make_unique<defizz::DefizzEngine>();
    if (id == "warble") return std::make_unique<warble::WarbleEngine>();
    if (id == "stereo") return std::make_unique<stereo::StereoEngine>();
    if (id == "air") return std::make_unique<air::AirEngine>();
    return nullptr;
}

// The event kinds a module repairs (what counts as "a detection" for precision / recall).
bool repairKind(const std::string& module, const std::string& kind) {
    if (module == "declick") return kind == "click";
    if (module == "decrackle") return kind == "crackle";
    if (module == "dethump") return kind == "pulse";
    if (module == "declip") return kind == "clip";
    if (module == "hum") return kind == "hum" || kind == "steady-tone";
    if (module == "denoise") return kind == "noise-floor";
    return false;
}

bool localized(const std::string& module) {
    return module == "declick" || module == "decrackle" || module == "dethump" || module == "declip";
}

std::vector<lab::Material> materialsFor(const SuiteConfig& cfg, const std::string& module) {
    if (module == "continuum") return {lab::Material::Mix, lab::Material::HarmonicVoice};
    // the noise-floor engine needs the hiss exposed between notes; on the continuously ringing lab plucks and the
    // 16th-note hi-hat bed it abstains by design (Phase I), so the voice is always included and the mix shows the limit
    if (module == "denoise") return {lab::Material::HarmonicVoice, lab::Material::Mix};
    if (cfg.quick) return {lab::Material::Mix, lab::Material::PluckedString};
    return {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix};
}

double rmsAll(const AudioBuffer& x) {
    double s = 0.0;
    for (int c = 0; c < x.channels(); ++c)
        for (double v : x.channel(c)) s += v * v;
    return std::sqrt(s / std::max<double>(1.0, static_cast<double>(x.frames()) * x.channels()));
}

void addHum(AudioBuffer& x, double db, const AudioBuffer& like) {
    const double a = rmsAll(like) * std::pow(10.0, db / 20.0);
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) {
            const double t = static_cast<double>(i) / x.sampleRate();
            x.channel(c)[i] += a * (std::sin(2 * std::numbers::pi * 50 * t) + 0.5 * std::sin(2 * std::numbers::pi * 100 * t + 0.3) +
                                    0.3 * std::sin(2 * std::numbers::pi * 150 * t + 1.0));
        }
}

std::vector<Region> clipTo(AudioBuffer& x, double fraction) {
    std::vector<Region> out;
    for (int c = 0; c < x.channels(); ++c) {
        auto& v = x.channel(c);
        double pk = 0.0;
        for (double s : v) pk = std::max(pk, std::fabs(s));
        const double thr = fraction * pk;
        bool in = false;
        std::size_t st = 0;
        for (std::size_t i = 0; i <= v.size(); ++i) {
            const bool over = i < v.size() && std::fabs(v[i]) > thr;
            if (over) v[i] = std::copysign(thr, v[i]);
            if (over && !in) { in = true; st = i; }
            if (!over && in) {
                in = false;
                out.push_back({c, st, i - st});
            }
        }
    }
    return out;
}

std::vector<Region> toRegions(const std::vector<lab::InjectedDefect>& d) {
    std::vector<Region> r;
    for (const auto& e : d) r.push_back({e.channel, e.start, e.length});
    return r;
}

struct Corrupted {
    AudioBuffer x;
    std::vector<Region> truth;
    std::vector<double> truthHz;
};

Corrupted corrupt(const std::string& module, const AudioBuffer& clean, std::uint64_t seed) {
    Corrupted k{clean, {}, {}};
    if (module == "declick") {
        lab::ClickSpec cs;
        cs.clicksPerSecond = 2.0;
        k.truth = toRegions(lab::injectClicks(k.x, cs, seed + 1000));
    } else if (module == "decrackle") {
        lab::CrackleSpec cs;
        cs.perSecond = 100.0;
        k.truth = toRegions(lab::injectCrackle(k.x, cs, seed + 2000));
    } else if (module == "dethump") {
        k.truth = toRegions(lab::injectPulses(k.x, lab::PulseSpec{}, seed + 3000));
    } else if (module == "declip") {
        k.truth = clipTo(k.x, 0.6);
    } else if (module == "hum") {
        addHum(k.x, -30.0, clean);
        k.truthHz = {50.0, 100.0, 150.0};
    } else if (module == "denoise") {
        lab::addInto(k.x, lab::makeHiss(clean, -30.0, false, 0.0, seed + 4000));
    } else if (module == "continuum") {
        lab::ClickSpec cs;
        cs.clicksPerSecond = 2.0;
        k.truth = toRegions(lab::injectClicks(k.x, cs, seed + 5000));
        addHum(k.x, -35.0, clean);
        k.truthHz = {50.0, 100.0, 150.0};
        lab::addInto(k.x, lab::makeHaze(clean, -30.0, seed + 6000));
    }
    return k;
}

struct RunOut {
    AudioBuffer y;
    std::vector<Region> detected;
    std::vector<double> detectedHz;
    std::size_t lineEvents = 0;
    std::string note;
    bool ok = true;
};

RunOut runModule(const std::string& module, const AudioBuffer& in) {
    RunOut o;
    if (module == "continuum") {
        continuum::Settings s;
        auto p = continuum::analyze(in, s);
        if (!p) { o.ok = false; o.note = p.error(); o.y = in; return o; }
        for (const auto& a : p->actions)
            for (const auto& e : a.detection.events) {
                if (a.id == "declick" && e.kind == "click") o.detected.push_back({e.channel, e.start, e.length});
                if (a.id == "hum" && (e.kind == "hum" || e.kind == "steady-tone")) o.detectedHz.push_back(e.peakScore);
            }
        bool any = false;
        for (const auto& a : p->actions) any = any || a.proposed;
        if (!any) { o.y = in; o.note = "nothing proposed"; return o; }
        if (auto ap = continuum::approve(*p, "all"); !ap) { o.ok = false; o.note = ap.error(); o.y = in; return o; }
        auto r = continuum::execute(in, *p, s);
        if (!r) { o.ok = false; o.note = r.error(); o.y = in; return o; }
        o.y = std::move(r->restored);
        for (const auto& st : r->stages)
            if (st.status.rfind("kept", 0) == 0 || st.status.rfind("rejected", 0) == 0) o.note += (o.note.empty() ? "" : "; ") + st.id + ": " + st.status;
        return o;
    }
    auto eng = engineFor(module);
    if (!eng) { o.ok = false; o.note = "unknown module"; o.y = in; return o; }
    if (auto c = eng->configure(in.sampleRate(), in.channels()); !c) { o.ok = false; o.note = c.error(); o.y = in; return o; }
    (void)eng->setParameter("strength", 100.0); // engines start at a safe strength; the lab measures full repair
    eng->setBypassed(false);
    const auto det = eng->detect(in);
    for (const auto& e : det.events) {
        if (!repairKind(module, e.kind)) continue;
        if (module == "hum") o.detectedHz.push_back(e.peakScore);
        else if (module == "denoise") ++o.lineEvents;
        else o.detected.push_back({e.channel, e.start, e.length});
    }
    AudioBuffer out;
    auto rep = eng->process(in, det, out);
    if (!rep) { o.ok = false; o.note = rep.error(); o.y = in; return o; }
    o.y = std::move(out);
    return o;
}

void fill(Trial& t, const AudioBuffer& clean, const Corrupted& k, const RunOut& r, double wallMs, double cpuMs, double peakMb) {
    auto& m = t.m;
    for (const auto& c : kMetricColumns) m[c] = kNaN;
    const bool defect = t.kind == "defect";
    const AudioBuffer& y = r.y;
    m["non_finite"] = static_cast<double>(nonFiniteSamples(y));
    m["wall_ms"] = wallMs;
    m["cpu_ms"] = cpuMs;
    m["peak_mb"] = peakMb;
    if (m["non_finite"] > 0.0) return; // every other number would be meaningless
    m["sdr_before"] = sdrDb(clean, k.x);
    m["sdr_after"] = sdrDb(clean, y);
    if (defect) m["sdr_gain"] = std::min(m["sdr_after"], 200.0) - std::min(m["sdr_before"], 200.0);
    m["si_sdr_before"] = siSdrDb(clean, k.x);
    m["si_sdr_after"] = siSdrDb(clean, y);
    if (defect && !k.truth.empty()) {
        std::vector<Region> grown;
        for (const auto& g : k.truth) grown.push_back({g.channel, g.start > 32 ? g.start - 32 : 0, g.length + 64});
        m["region_sdr_gain"] = std::min(regionSdrDb(clean, y, grown), 200.0) - std::min(regionSdrDb(clean, k.x, grown), 200.0);
    }
    m["lsd_before"] = logSpectralDistanceDb(clean, k.x);
    m["lsd_after"] = logSpectralDistanceDb(clean, y);
    m["spec_conv_after"] = spectralConvergence(clean, y);
    const auto pd = pitchDeviation(clean, y);
    if (pd.frames > 0) {
        m["pitch_median_cents"] = pd.medianCents;
        m["pitch_p95_cents"] = pd.p95Cents;
        m["voicing_loss"] = pd.voicingLoss;
    }
    std::size_t hf = 0;
    const double hd = harmonicTrajectoryDeviationDb(clean, y, &hf);
    if (hf > 0) m["harmonic_dev_db"] = hd;
    m["formant_dev_db"] = formantDeviationDb(clean, y);
    const auto tt = transientTiming(clean, y);
    if (tt.refOnsets > 0) {
        m["onset_offset_ms"] = tt.meanAbsOffsetMs;
        m["onset_missed"] = tt.missedShare;
    }
    m["stereo_dev"] = stereoCoherenceDeviation(clean, y);
    m["loudness_dev_lu"] = loudnessLufs(y) - loudnessLufs(clean);
    m["true_peak_dev_db"] = truePeakDbtp(y) - truePeakDbtp(clean);
    // detection
    if (t.module == "hum" || (t.module == "continuum" && !k.truthHz.empty())) {
        const auto s = scoreLines(defect ? k.truthHz : std::vector<double>{}, r.detectedHz, 1.0);
        if (t.module == "hum") {
            m["precision"] = s.precision;
            m["recall"] = defect ? s.recall : kNaN;
            m["f1"] = defect ? s.f1 : kNaN;
        }
    }
    if (t.module == "denoise") {
        m["precision"] = defect ? 1.0 : (r.lineEvents ? 0.0 : 1.0);
        m["recall"] = defect ? (r.lineEvents ? 1.0 : 0.0) : kNaN;
    } else if (t.module != "hum") {
        const auto s = scoreDetections(k.truth, r.detected, 32);
        m["precision"] = s.precision;
        if (defect && !k.truth.empty()) {
            m["recall"] = s.recall;
            m["f1"] = s.f1;
        }
    }
    // false-positive repair: changes outside the true defects (all of the change, on clean input)
    if (localized(t.module) || t.module == "continuum" || !defect) {
        const auto oc = changesOutside(clean, k.x, y, defect ? k.truth : std::vector<Region>{}, 64);
        if (defect && t.module == "continuum") {
            // continuum also removes hum and haze everywhere: outside-change is not a false positive there
        } else {
            m["outside_share"] = oc.sampleShare;
            m["outside_db"] = oc.energyDbReClean;
        }
    }
    m["correction_db"] = correctionEnergyDb(k.x, y);
}

double xcorrLag(const std::vector<double>& a, const std::vector<double>& b, int maxLag) {
    double best = -1e300;
    int bl = 0;
    for (int l = -maxLag; l <= maxLag; ++l) {
        double s = 0.0;
        for (std::size_t i = static_cast<std::size_t>(std::max(0, l)); i < a.size() && static_cast<long long>(i) - l < static_cast<long long>(b.size()); ++i)
            s += a[i] * b[static_cast<std::size_t>(static_cast<long long>(i) - l)];
        if (s > best) { best = s; bl = l; }
    }
    return bl;
}

std::string fileHash(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return Sha256::hex(s);
}

std::string fmt(double v, const char* f = "%.3g") {
    if (!std::isfinite(v)) return "n/a";
    char b[48];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::string num(double v) {
    if (!std::isfinite(v)) return "null";
    char b[48];
    std::snprintf(b, sizeof b, "%.9g", v);
    return b;
}

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) >= 0x20) o += c;
    }
    return o;
}

} // namespace

std::vector<std::uint64_t> SuiteConfig::seeds() const {
    if (split == "held-out") return quick ? std::vector<std::uint64_t>{101, 102} : std::vector<std::uint64_t>{101, 102, 103, 104};
    return quick ? std::vector<std::uint64_t>{1, 2} : std::vector<std::uint64_t>{1, 2, 3, 4};
}

std::vector<Trial> runTrials(const SuiteConfig& cfgIn, const std::function<void(const std::string&)>& progress) {
    SuiteConfig cfg = cfgIn;
    const double secs = cfg.quick ? 3.0 : cfg.seconds;
    std::vector<std::string> mods = cfg.modules;
    if (mods.empty()) mods.assign(std::begin(kModules), std::end(kModules));
    std::vector<Trial> out;
    for (const auto& module : mods) {
        for (auto mat : materialsFor(cfg, module)) {
            for (auto seed : cfg.seeds()) {
                if (module == "continuum" && seed != cfg.seeds().front() && seed != cfg.seeds()[1]) continue; // 2 seeds (slow)
                const AudioBuffer clean = lab::makeCleanStereo(mat, kFs, module == "denoise" ? std::max(secs, 10.0) : module == "hum" ? std::max(secs, 6.0) : secs, seed);
                for (const char* kind : {"defect", "clean"}) {
                    if (module == "continuum" && std::string(kind) == "clean" && mat != lab::Material::Mix) continue;
                    Trial t;
                    t.module = module;
                    t.material = lab::toString(mat);
                    t.kind = kind;
                    t.split = cfg.split;
                    t.seed = seed;
                    const Corrupted k = std::string(kind) == "defect" ? corrupt(module, clean, seed) : Corrupted{clean, {}, {}};
                    if (progress) progress(module + " / " + t.material + " / seed " + std::to_string(seed) + " / " + kind);
                    if (cfg.memory.active()) cfg.memory.resetPeak();
                    const auto t0 = std::chrono::steady_clock::now();
                    const std::clock_t c0 = std::clock();
                    const RunOut r = runModule(module, k.x);
                    const double cpu = 1000.0 * static_cast<double>(std::clock() - c0) / CLOCKS_PER_SEC;
                    const double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    const double peak = cfg.memory.active() ? static_cast<double>(cfg.memory.peakBytes()) / 1048576.0 : kNaN;
                    t.note = r.note;
                    if (!r.ok) {
                        for (const auto& c : kMetricColumns) t.m[c] = kNaN;
                        t.note = "ERROR: " + r.note;
                    } else {
                        fill(t, clean, k, r, wall, cpu, peak);
                    }
                    out.push_back(std::move(t));
                }
            }
        }
    }
    return out;
}

std::vector<InvariantCheck> runInvariants(const std::string& tempDir) {
    std::vector<InvariantCheck> v;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(tempDir, ec);
    const AudioBuffer mix = lab::makeCleanStereo(lab::Material::Mix, kFs, 2.0, 77);
    const char* engines[] = {"declip", "declick", "decrackle", "dethump", "hum", "denoise", "defizz", "warble", "stereo", "air"};

    // 1. bypass: every engine, bypassed, returns the input bit for bit
    for (const char* id : engines) {
        InvariantCheck c{"bypass_bit_identical", "Bypassed engine returns the input bit for bit", id, true, ""};
        auto e = engineFor(id);
        AudioBuffer out;
        if (auto cf = e->configure(mix.sampleRate(), mix.channels()); !cf) { c.pass = false; c.detail = cf.error(); }
        else {
            e->setBypassed(true);
            auto rep = e->process(mix, e->detect(mix), out);
            if (!rep) { c.pass = false; c.detail = rep.error(); }
            else {
                bool same = out.sameShape(mix);
                for (int ch = 0; same && ch < mix.channels(); ++ch) same = out.channel(ch) == mix.channel(ch);
                c.pass = same;
                c.detail = same ? "identical" : "output differs";
            }
        }
        v.push_back(c);
    }
    // 1b. file pass-through: write -> read -> write -> read is bit-identical in every supported format
    for (auto f : {SampleFormat::Pcm16, SampleFormat::Pcm24, SampleFormat::Pcm32, SampleFormat::Float32, SampleFormat::Float64}) {
        InvariantCheck c{"wav_passthrough", std::string("WAV pass-through is bit-identical (") + toString(f) + ")", "", true, ""};
        EncodeOptions eo;
        eo.format = f;
        const std::string p1 = (fs::path(tempDir) / "inv_a.wav").string(), p2 = (fs::path(tempDir) / "inv_b.wav").string();
        AudioBuffer half = mix;
        for (int ch = 0; ch < 2; ++ch)
            for (double& s : half.channel(ch)) s *= 0.5;
        auto w1 = writeWav(p1, half, eo);
        auto r1 = readWav(p1);
        if (!w1 || !r1) { c.pass = false; c.detail = "could not write/read"; }
        else {
            auto w2 = writeWav(p2, r1->audio, eo);
            auto r2 = readWav(p2);
            c.pass = w2 && r2 && r2->audio.sameShape(r1->audio) && r2->audio.channel(0) == r1->audio.channel(0) && r2->audio.channel(1) == r1->audio.channel(1);
            c.detail = c.pass ? "identical" : "differs";
            if (c.pass) {
                std::ifstream a(p1, std::ios::binary), b(p2, std::ios::binary);
                std::string sa((std::istreambuf_iterator<char>(a)), {}), sb((std::istreambuf_iterator<char>(b)), {});
                if (sa != sb) { c.pass = false; c.detail = "file bytes differ"; }
            }
        }
        v.push_back(c);
    }
    // 2. non-finite output: every engine on hostile inputs
    {
        std::vector<std::pair<std::string, AudioBuffer>> hostile;
        AudioBuffer silence(2, static_cast<std::size_t>(kFs), kFs);
        hostile.push_back({"silence", silence});
        AudioBuffer dc = silence;
        for (int ch = 0; ch < 2; ++ch)
            for (double& s : dc.channel(ch)) s = 0.5;
        hostile.push_back({"DC 0.5", dc});
        AudioBuffer sq = silence;
        for (int ch = 0; ch < 2; ++ch)
            for (std::size_t i = 0; i < sq.frames(); ++i) sq.channel(ch)[i] = (i / 240) % 2 ? 1.0 : -1.0;
        hostile.push_back({"full-scale square", sq});
        AudioBuffer imp = silence;
        imp.channel(0)[1000] = 1.0;
        imp.channel(1)[30000] = -1.0;
        hostile.push_back({"single impulses", imp});
        AudioBuffer nz = silence;
        std::mt19937_64 rng(5);
        std::normal_distribution<double> nd(0.0, 0.5);
        for (int ch = 0; ch < 2; ++ch)
            for (double& s : nz.channel(ch)) s = std::clamp(nd(rng), -1.0, 1.0);
        hostile.push_back({"loud noise", nz});
        hostile.push_back({"100 samples", AudioBuffer(2, 100, kFs)});
        AudioBuffer mono(1, static_cast<std::size_t>(kFs), kFs);
        mono.channel(0) = std::vector<double>(mix.channel(0).begin(), mix.channel(0).begin() + static_cast<long>(kFs));
        hostile.push_back({"mono", mono});
        for (const char* id : engines) {
            InvariantCheck c{"finite_output", "No non-finite output samples on hostile inputs", id, true, ""};
            std::string handled;
            for (const auto& [name, x] : hostile) {
                auto e = engineFor(id);
                if (auto cf = e->configure(x.sampleRate(), x.channels()); !cf) { handled += name + " (declined), "; continue; }
                (void)e->setParameter("strength", 100.0);
                e->setBypassed(false);
                AudioBuffer out;
                auto rep = e->process(x, e->detect(x), out);
                if (!rep) { handled += name + " (declined), "; continue; }
                const std::size_t bad = nonFiniteSamples(out);
                if (bad || !out.sameShape(x)) {
                    c.pass = false;
                    c.detail += name + (bad ? ": " + std::to_string(bad) + " non-finite samples; " : ": shape changed; ");
                }
            }
            if (c.pass) c.detail = "all finite" + (handled.empty() ? std::string() : "; refused cleanly: " + handled.substr(0, handled.size() - 2));
            v.push_back(c);
        }
    }
    // 3. source file never modified
    {
        InvariantCheck c{"source_unmodified", "The source file is never modified", "", true, ""};
        const std::string src = (fs::path(tempDir) / "inv_source.wav").string(), dst = (fs::path(tempDir) / "inv_restored.wav").string();
        AudioBuffer withClicks = mix;
        lab::injectClicks(withClicks, lab::ClickSpec{}, 9);
        EncodeOptions eo;
        eo.format = SampleFormat::Float32;
        (void)writeWav(src, withClicks, eo);
        const std::string h0 = fileHash(src);
        auto rd = readWav(src);
        if (rd) {
            auto e = engineFor("declick");
            (void)e->configure(rd->audio.sampleRate(), rd->audio.channels());
            AudioBuffer out;
            (void)e->process(rd->audio, e->detect(rd->audio), out);
            (void)writeWav(dst, out, eo);
        }
        c.pass = rd.has_value() && fileHash(src) == h0;
        c.detail = c.pass ? "SHA-256 unchanged after read, restore and export" : "hash changed";
        v.push_back(c);
    }
    // 4 + 5. sample rate and channel alignment preserved by every engine
    for (double fsr : {44100.0, 48000.0, 96000.0}) {
        AudioBuffer x = lab::makeCleanStereo(lab::Material::Mix, fsr, 2.0, 31);
        lab::injectClicks(x, lab::ClickSpec{}, 32);
        for (const char* id : engines) {
            InvariantCheck c{"rate_and_alignment", "Sample rate, length and channel alignment preserved at " + fmt(fsr / 1000.0, "%.1f") + " kHz", id, true, ""};
            auto e = engineFor(id);
            if (auto cf = e->configure(x.sampleRate(), x.channels()); !cf) { c.detail = "declined: " + cf.error(); v.push_back(c); continue; }
            (void)e->setParameter("strength", 100.0);
            e->setBypassed(false);
            AudioBuffer out;
            auto rep = e->process(x, e->detect(x), out);
            if (!rep) { c.detail = "declined: " + rep.error(); v.push_back(c); continue; }
            if (out.sampleRate() != x.sampleRate() || !out.sameShape(x)) { c.pass = false; c.detail = "rate or shape changed"; }
            else {
                for (int ch = 0; ch < 2; ++ch) {
                    const double lag = xcorrLag(x.channel(ch), out.channel(ch), 8);
                    if (lag != 0.0) { c.pass = false; c.detail += "channel " + std::to_string(ch) + " shifted by " + fmt(lag, "%.0f") + " samples; "; }
                }
                if (c.pass) c.detail = "same rate, length, lag 0";
            }
            v.push_back(c);
        }
    }
    // 6. no unauthorised generative reconstruction
    {
        InvariantCheck c{"no_unauthorised_generation", "Generative reconstruction never runs without explicit permission", "", true, ""};
        for (const char* id : engines)
            if (engineFor(id)->capabilities().generative) { c.pass = false; c.detail += std::string(id) + " is generative by default; "; }
        const AudioBuffer limited = lab::applyLowpass(lab::makeCleanStereo(lab::Material::Mix, kFs, 3.0, 41), 12000.0);
        continuum::Settings s;
        s.skip = {"declip", "declick", "decrackle", "dethump", "hum", "denoise", "defizz", "spectral", "warble", "stereo"};
        auto p = continuum::analyze(limited, s);
        if (!p) { c.pass = false; c.detail += "continuum scan failed: " + p.error(); }
        else
            for (const auto& a : p->actions)
                if (a.generative && a.proposed) { c.pass = false; c.detail += a.id + " proposed without permission; "; }
        if (c.pass) c.detail = "no engine generative by default; the synthesised air band is found but not proposed without permission";
        v.push_back(c);
    }
    // 7. localized engines change nothing outside their declared regions
    {
        AudioBuffer x = lab::makeCleanStereo(lab::Material::Mix, kFs, 3.0, 51);
        lab::injectClicks(x, lab::ClickSpec{}, 52);
        lab::injectPulses(x, lab::PulseSpec{}, 53);
        lab::CrackleSpec cs;
        cs.perSecond = 50.0;
        lab::injectCrackle(x, cs, 54);
        AudioBuffer xc = x;
        clipTo(xc, 0.7);
        for (const char* id : {"declick", "decrackle", "dethump", "declip"}) {
            const AudioBuffer& in = std::string(id) == "declip" ? xc : x;
            InvariantCheck c{"localized_only", "Changes only inside the declared repair regions", id, true, ""};
            auto e = engineFor(id);
            (void)e->configure(in.sampleRate(), in.channels());
            (void)e->setParameter("strength", 100.0);
            e->setBypassed(false);
            const auto det = e->detect(in);
            AudioBuffer out;
            auto rep = e->process(in, det, out);
            if (!rep) { c.pass = false; c.detail = rep.error(); v.push_back(c); continue; }
            std::vector<Region> declared;
            for (const auto& ev : det.events) declared.push_back({ev.channel, ev.start, ev.length});
            std::size_t outside = 0, changed = 0;
            for (int ch = 0; ch < in.channels(); ++ch)
                for (std::size_t i = 0; i < in.frames(); ++i) {
                    if (out.channel(ch)[i] == in.channel(ch)[i]) continue;
                    ++changed;
                    bool inside = false;
                    for (const auto& r : declared)
                        if (r.channel == ch && i + 64 >= r.start && i < r.start + r.length + 64) { inside = true; break; }
                    outside += !inside;
                }
            c.pass = outside == 0;
            c.detail = std::to_string(changed) + " samples changed, " + std::to_string(outside) + " of them outside the declared events (+-64 samples)";
            v.push_back(c);
        }
    }
    return v;
}

namespace {
double aggregate(const std::vector<double>& vals, const std::string& how) {
    const Summary s = summarize(vals);
    if (s.n == 0) return kNaN;
    if (how == "mean") return s.mean;
    if (how == "median") return s.median;
    if (how == "worst_min") return s.min;
    if (how == "worst_max") return s.max;
    if (how == "ci_low") return s.ciLow;
    if (how == "ci_high") return s.ciHigh;
    return kNaN;
}
} // namespace

std::vector<ModuleVerdict> judge(const CriteriaSet& criteria, const std::vector<Trial>& trials, const std::vector<InvariantCheck>& inv,
                                 const std::string& split) {
    std::vector<ModuleVerdict> out;
    for (const char* mod : kModules) {
        ModuleVerdict mv;
        mv.module = mod;
        bool haveTrials = false;
        for (const auto& t : trials) haveTrials = haveTrials || t.module == mod;
        if (!haveTrials) continue;
        std::string invFail;
        for (const auto& c : inv)
            if (!c.pass && c.module == mod) invFail += c.id + " (" + c.detail + "); ";
        for (const auto& t : trials)
            if (t.module == mod && t.note.rfind("ERROR", 0) == 0) invFail += "run error: " + t.note + "; ";
        for (const auto& c : criteria.criteria) {
            if (c.module != mod) continue;
            // metric "clean:<col>" = measured on the adversarial clean trials, otherwise on the defect trials
            std::string col = c.metric, kind = "defect";
            if (col.rfind("clean:", 0) == 0) { col = col.substr(6); kind = "clean"; }
            std::vector<double> vals;
            for (const auto& t : trials)
                if (t.module == mod && t.kind == kind) {
                    auto it = t.m.find(col);
                    if (it != t.m.end()) vals.push_back(it->second);
                }
            GateResult g;
            g.criterion = c;
            g.value = aggregate(vals, c.aggregate);
            g.n = summarize(vals).n;
            g.pass = std::isfinite(g.value) && (c.op == ">=" ? g.value >= c.threshold : g.value <= c.threshold);
            g.text = c.metric + " " + c.aggregate + " = " + fmt(g.value) + " (needs " + c.op + " " + fmt(c.threshold) + ", n = " + std::to_string(g.n) + ")";
            mv.gates.push_back(std::move(g));
        }
        bool failAcc = false, failPres = false;
        for (const auto& g : mv.gates) {
            if (g.pass) continue;
            if (g.criterion.kind == "preservation" || g.criterion.kind == "performance") failPres = true;
            else failAcc = true;
        }
        if (!invFail.empty()) {
            mv.status = "unavailable";
            mv.reason = "engineering invariant failed: " + invFail;
        } else if (mv.gates.empty()) {
            mv.status = "no criteria";
            mv.reason = "no acceptance criteria defined for this module";
        } else if (failAcc) {
            mv.status = "experimental";
            mv.reason = "fails accuracy or detection gates";
        } else if (failPres) {
            mv.status = "restricted";
            mv.reason = "repairs accurately but fails a musical-preservation or speed gate: use only with review";
        } else {
            mv.status = split == "held-out" ? "validated (held-out)" : "passes development gates (held-out not run)";
            mv.reason = "all gates pass";
        }
        out.push_back(std::move(mv));
    }
    return out;
}

std::expected<void, std::string> checkFrozen(const CriteriaSet& criteria, const std::string& frozenHashText) {
    // the first whitespace-separated token (sha256sum format: "<hash>  <file name>")
    std::string h;
    std::size_t i = 0;
    while (i < frozenHashText.size() && std::isspace(static_cast<unsigned char>(frozenHashText[i]))) ++i;
    for (; i < frozenHashText.size() && !std::isspace(static_cast<unsigned char>(frozenHashText[i])); ++i)
        h += static_cast<char>(std::tolower(static_cast<unsigned char>(frozenHashText[i])));
    if (h.size() != 64 || !std::all_of(h.begin(), h.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }))
        return std::unexpected("the frozen hash file does not hold a SHA-256");
    const std::string now = criteriaHash(criteria);
    if (now != h)
        return std::unexpected("the acceptance criteria were changed after they were frozen (frozen " + h.substr(0, 12) + "..., now " + now.substr(0, 12) +
                               "...): the held-out set stays closed");
    return {};
}

std::string trialsCsv(const std::vector<Trial>& ts) {
    std::ostringstream o;
    o << "module,material,kind,split,seed";
    for (const auto& c : kMetricColumns) o << "," << c;
    o << ",note\n";
    for (const auto& t : ts) {
        o << t.module << "," << t.material << "," << t.kind << "," << t.split << "," << t.seed;
        for (const auto& c : kMetricColumns) {
            auto it = t.m.find(c);
            o << "," << (it != t.m.end() && std::isfinite(it->second) ? num(it->second) : "");
        }
        std::string n = t.note;
        std::replace(n.begin(), n.end(), ',', ';');
        std::replace(n.begin(), n.end(), '\n', ' ');
        o << "," << n << "\n";
    }
    return o.str();
}

std::string toJson(const SuiteResult& r) {
    std::ostringstream o;
    const auto& i = r.info;
    o << "{\"run\":{\"gitCommit\":\"" << esc(i.gitCommit) << "\",\"buildType\":\"" << esc(i.buildType) << "\",\"compiler\":\"" << esc(i.compiler)
      << "\",\"os\":\"" << esc(i.os) << "\",\"cpu\":\"" << esc(i.cpu) << "\",\"simd\":\"" << esc(i.simd) << "\",\"ramBytes\":" << i.ramBytes
      << ",\"hardwareThreads\":" << i.hardwareThreads << ",\"command\":\"" << esc(i.command) << "\",\"startedUtc\":\"" << esc(i.startedUtc)
      << "\",\"seconds\":" << num(r.seconds) << "},";
    o << "\"config\":{\"split\":\"" << r.config.split << "\",\"quick\":" << (r.config.quick ? "true" : "false") << ",\"signalSeconds\":"
      << num(r.config.quick ? 3.0 : r.config.seconds) << ",\"seeds\":[";
    const auto sd = r.config.seeds();
    for (std::size_t k = 0; k < sd.size(); ++k) o << (k ? "," : "") << sd[k];
    o << "]},\"criteria\":{\"version\":\"" << esc(r.criteriaVersion) << "\",\"sha256\":\"" << r.criteriaHash << "\",\"frozen\":"
      << (r.criteriaFrozen ? "true" : "false") << "},\"trials\":[";
    for (std::size_t k = 0; k < r.trials.size(); ++k) {
        const auto& t = r.trials[k];
        o << (k ? "," : "") << "{\"module\":\"" << t.module << "\",\"material\":\"" << t.material << "\",\"kind\":\"" << t.kind << "\",\"seed\":" << t.seed
          << ",\"note\":\"" << esc(t.note) << "\"";
        for (const auto& c : kMetricColumns) {
            auto it = t.m.find(c);
            o << ",\"" << c << "\":" << (it != t.m.end() ? num(it->second) : "null");
        }
        o << "}";
    }
    o << "],\"invariants\":[";
    for (std::size_t k = 0; k < r.invariants.size(); ++k) {
        const auto& c = r.invariants[k];
        o << (k ? "," : "") << "{\"id\":\"" << c.id << "\",\"module\":\"" << c.module << "\",\"pass\":" << (c.pass ? "true" : "false") << ",\"name\":\""
          << esc(c.name) << "\",\"detail\":\"" << esc(c.detail) << "\"}";
    }
    o << "],\"paired\":{";
    bool first = true;
    for (const auto& [mod, p] : r.pairedSdr) {
        o << (first ? "" : ",") << "\"" << mod << "\":{\"n\":" << p.n << ",\"improved\":" << p.positive << ",\"worse\":" << p.negative << ",\"meanGainDb\":"
          << num(p.diff.mean) << ",\"ciLow\":" << num(p.diff.ciLow) << ",\"ciHigh\":" << num(p.diff.ciHigh) << ",\"wilcoxonP\":" << num(p.wilcoxonP)
          << ",\"signP\":" << num(p.signP) << "}";
        first = false;
    }
    o << "},\"verdicts\":[";
    for (std::size_t k = 0; k < r.verdicts.size(); ++k) {
        const auto& v = r.verdicts[k];
        o << (k ? "," : "") << "{\"module\":\"" << v.module << "\",\"status\":\"" << esc(v.status) << "\",\"reason\":\"" << esc(v.reason) << "\",\"gates\":[";
        for (std::size_t g = 0; g < v.gates.size(); ++g) {
            const auto& gr = v.gates[g];
            o << (g ? "," : "") << "{\"metric\":\"" << esc(gr.criterion.metric) << "\",\"aggregate\":\"" << gr.criterion.aggregate << "\",\"op\":\""
              << gr.criterion.op << "\",\"threshold\":" << num(gr.criterion.threshold) << ",\"value\":" << num(gr.value) << ",\"n\":" << gr.n
              << ",\"pass\":" << (gr.pass ? "true" : "false") << ",\"kind\":\"" << gr.criterion.kind << "\"}";
        }
        o << "]}";
    }
    o << "]}";
    return o.str();
}

std::string toMarkdown(const SuiteResult& r) {
    std::ostringstream o;
    const auto& i = r.info;
    o << "# HEM CounterWave validation report (" << r.config.split << " set)\n\n";
    o << "Generated from the raw results (`validation_results.json`, `validation_trials.csv`) of this run. Nothing below was typed in by hand.\n\n";
    o << "## Run facts\n\n| | |\n|---|---|\n| Commit | " << i.gitCommit << " |\n| Build | " << i.buildType << " |\n| Compiler | " << i.compiler
      << " |\n| OS | " << i.os << " |\n| CPU | " << i.cpu << " (" << i.hardwareThreads << " threads, " << i.simd << ") |\n| RAM | "
      << fmt(static_cast<double>(i.ramBytes) / 1073741824.0, "%.1f") << " GB |\n| Command | `" << i.command << "` |\n| Started (UTC) | " << i.startedUtc
      << " |\n| Run time | " << fmt(r.seconds, "%.0f") << " s |\n| Split / seeds | " << r.config.split << " /";
    for (auto s : r.config.seeds()) o << " " << s;
    o << " |\n| Criteria | " << r.criteriaVersion << ", SHA-256 " << r.criteriaHash.substr(0, 16) << "... "
      << (r.criteriaFrozen ? "(frozen before this run)" : "(not frozen: development run)") << " |\n\n";
    o << "## Engineering invariants (Section 18)\n\n| Check | Module | Result | Detail |\n|---|---|---|---|\n";
    std::size_t failed = 0;
    for (const auto& c : r.invariants) {
        failed += !c.pass;
        o << "| " << c.name << " | " << (c.module.empty() ? "all" : c.module) << " | " << (c.pass ? "pass" : "**FAIL**") << " | " << c.detail << " |\n";
    }
    o << "\n" << r.invariants.size() - failed << " of " << r.invariants.size() << " invariant checks pass.\n\n";
    o << "## Module verdicts\n\n| Module | Status | Why |\n|---|---|---|\n";
    for (const auto& v : r.verdicts) o << "| " << v.module << " | **" << v.status << "** | " << v.reason << " |\n";
    o << "\n";
    for (const auto& v : r.verdicts) {
        if (v.gates.empty()) continue;
        o << "### " << v.module << "\n\n| Gate | Kind | Value | Needs | n | Result |\n|---|---|---|---|---|---|\n";
        for (const auto& g : v.gates)
            o << "| " << g.criterion.metric << " (" << g.criterion.aggregate << ") | " << g.criterion.kind << " | " << fmt(g.value) << " | " << g.criterion.op << " "
              << fmt(g.criterion.threshold) << " | " << g.n << " | " << (g.pass ? "pass" : "**FAIL**") << " |\n";
        o << "\n";
    }
    o << "## Paired comparison: SDR after vs before repair (defect trials)\n\n| Module | n | improved / worse | mean gain dB [95% CI] | Wilcoxon p | sign test p |\n|---|---|---|---|---|---|\n";
    for (const auto& [mod, p] : r.pairedSdr)
        o << "| " << mod << " | " << p.n << " | " << p.positive << " / " << p.negative << " | " << fmt(p.diff.mean, "%.2f") << " [" << fmt(p.diff.ciLow, "%.2f") << ", "
          << fmt(p.diff.ciHigh, "%.2f") << "] | " << fmt(p.wilcoxonP, "%.3g") << " | " << fmt(p.signP, "%.3g") << " |\n";
    o << "\n## Per-module summaries\n\nMean / median / worst over trials. \"clean\" rows: adversarial clean input with no defect, so any change is a false-positive repair.\n\n";
    const char* cols[] = {"sdr_gain", "region_sdr_gain", "precision", "recall", "f1", "outside_db", "lsd_after", "harmonic_dev_db", "pitch_p95_cents",
                          "formant_dev_db", "onset_missed", "stereo_dev", "loudness_dev_lu", "true_peak_dev_db", "correction_db", "wall_ms", "peak_mb"};
    for (const char* mod : kModules) {
        bool any = false;
        for (const auto& t : r.trials) any = any || t.module == mod;
        if (!any) continue;
        o << "### " << mod << "\n\n| Metric | defect: mean | median | worst | clean: mean | worst |\n|---|---|---|---|---|---|\n";
        for (const char* c : cols) {
            std::vector<double> d, cl;
            for (const auto& t : r.trials) {
                if (t.module != mod) continue;
                auto it = t.m.find(c);
                if (it == t.m.end()) continue;
                (t.kind == "defect" ? d : cl).push_back(it->second);
            }
            const Summary sd2 = summarize(d), sc = summarize(cl);
            if (sd2.n == 0 && sc.n == 0) continue;
            const bool higherBetter = std::string(c) == "sdr_gain" || std::string(c) == "region_sdr_gain" || std::string(c) == "precision" ||
                                      std::string(c) == "recall" || std::string(c) == "f1";
            o << "| " << c << " | " << fmt(sd2.mean) << " | " << fmt(sd2.median) << " | " << fmt(higherBetter ? sd2.min : sd2.max) << " | " << fmt(sc.mean) << " | "
              << fmt(higherBetter ? sc.min : sc.max) << " |\n";
        }
        std::size_t errors = 0;
        for (const auto& t : r.trials) errors += t.module == mod && t.note.rfind("ERROR", 0) == 0;
        if (errors) o << "\n" << errors << " trial(s) ended in an error (see the CSV notes).\n";
        o << "\n";
    }
    o << "## What this does not cover\n\n- No perceptual metric (PEAQ, PEMO-Q, ViSQOLAudio, HAAQI) is run: no implementation with a suitable licence is "
         "included yet.\n- No human listening test has taken place.\n- No commercial tool comparison (iZotope RX, CEDAR) has been run: no licensed "
         "access.\n- Lab material is synthetic; real Suno songs have no clean reference and are reported separately (measured change, detector "
         "findings, Musical DNA, budget).\n- Engine confidence values are heuristics, not calibrated probabilities.\n";
    return o.str();
}

} // namespace cw::validation
