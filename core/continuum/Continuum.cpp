#include "core/continuum/Continuum.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/StreamingStft.h"
#include "core/project/Sha256.h"
#include "engines/air/Air.h"
#include "engines/clean/AutoChain.h"
#include "engines/clean/HazeFloor.h"
#include "engines/clean/Sparkle.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declip/Declip.h"
#include "engines/decrackle/Decrackle.h"
#include "engines/defizz/Defizz.h"
#include "engines/denoise/Denoise.h"
#include "engines/dereverb/Dereverb.h"
#include "engines/dethump/Dethump.h"
#include "engines/alias/AliasEngine.h"
#include "engines/dropout/DropoutEngine.h"
#include "engines/comb/CombGuard.h"
#include "engines/glue/GlueBus.h"
#include "engines/transient/TransientForge.h"
#include "engines/hum/HumNull.h"
#include "engines/stereo/StereoPhase.h"
#include "engines/warble/Warble.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <numbers>
#include <sstream>

namespace cw::continuum {

namespace {

double toDb(double e) { return 10.0 * std::log10(std::max(e, 1e-30)); }

struct SlotInfo {
    const char* id;
    const char* name;
    Scale scale;
    residual::Provenance prov;
    bool generative;
    double loHz, hiHz; // working band for the maps (0 = full band; hum uses each tone's own frequency)
    double marginSec, rampSec;
    const char* change;
    const char* preserve;
    const char* estimated;
};

const SlotInfo kInfo[] = {
    {"declip", "Clipping repair", Scale::Microscopic, residual::Provenance::ModelBased, false, 0, 0, 0.005, 0.005,
     "clipped peaks are rebuilt (sparse reconstruction)", "every unclipped sample", "the missing peak tops (model-based)"},
    {"declick", "Click repair (Impulse Zero)", Scale::Microscopic, residual::Provenance::Statistical, false, 0, 0, 0.005, 0.005,
     "only the click samples are replaced", "everything between clicks; dense drum rolls are protected", "the replaced samples (AR interpolation)"},
    {"decrackle", "Crackle repair", Scale::Microscopic, residual::Provenance::Statistical, false, 0, 0, 0.005, 0.005,
     "only the crackle samples are replaced", "transients that look like crackle are protected", "the replaced samples"},
    {"dethump", "Pulse and thump repair", Scale::Microscopic, residual::Provenance::Statistical, false, 0, 0, 0.005, 0.005,
     "only the pulse samples are replaced", "dense rolls are protected", "the replaced samples"},
    {"dropout", "Level drop-out repair (Dynamic Integrity)", Scale::Local, residual::Provenance::Deterministic, false, 0, 0, 0.005, 0.005,
     "moments where the whole channel falls by the same amount with sharp edges and comes back within 0.3 s are brought back up by exactly that amount",
     "everything outside them; dips that keep time, pumping and fades", "the size and the edges of each drop-out (measured on the notes that run through it)"},
    {"hum", "Hum and steady-tone removal (Hum Null)", Scale::Global, residual::Provenance::Deterministic, false, 0, 0, 0.0, 0.0,
     "only the fitted steady tones are subtracted", "everything that is not a never-moving tone", "nothing"},
    {"alias", "Mirror-image removal (Alias Guard)", Scale::Global, residual::Provenance::Deterministic, false, 0, 0, 0.0, 0.0,
     "the mirrored copies a bad sample-rate change left behind are subtracted", "everything that is not such a copy; a second of the song that would not get better by it",
     "the old sample rate and the size of the copies (measured)"},
    {"comb", "Comb filter removal (Comb Guard)", Scale::Global, residual::Provenance::Deterministic, false, 0, 0, 0.0, 0.0,
     "a fixed short copy of the signal inside a channel (hollow, phasey notches) is undone with its exact inverse",
     "everything else: the inverse filter only cancels the measured echo", "the echo delay and strength (measured)"},
    {"surgeon", "Repairs you drew (Spectral Surgeon)", Scale::Local, residual::Provenance::Statistical, false, 0, 0, 0.005, 0.005,
     "only what is inside the boxes you drew on the spectrogram: turned down to the level around the box, or rebuilt from both sides of it",
     "everything outside the boxes", "what is in a REBUILD box (interpolated from the sound around it)"},
    {"denoise", "Noise-floor reduction", Scale::Global, residual::Provenance::Statistical, false, 0, 0, 0.0, 0.0,
     "the steady hiss floor is reduced", "notes and their tails above the floor", "the noise estimate (statistical)"},
    {"dereverb", "Reverb tail reduction (Space Reclaim)", Scale::Global, residual::Provenance::Statistical, false, 120, 0, 0.0, 0.0,
     "diffuse room / reverb sound is turned down where it is clearly decorrelated between left and right",
     "dry, coherent sound (vocals, bass, drums in the centre), attacks, everything below 120 Hz",
     "the reverb estimate (statistical)"},
    {"transient", "Smeared-attack repair (Transient Forge)", Scale::Local, residual::Provenance::Deterministic, false, 0, 0, 0.005, 0.005,
     "the swelling smear just before a smeared hit is turned down to the background",
     "every hit itself and everything after it, held notes, groove and timing", "nothing"},
    {"glue", "Glue Bus (finish)", Scale::Global, residual::Provenance::Deterministic, false, 0, 0, 0.0, 0.0,
     "one linked bus compressor gently rides the whole mix (2:1, 30 ms, auto release), loudness matched",
     "stereo image, timing, tone; the low end does not trigger it (side-chain high-pass)", "nothing"},
    {"defizz", "Fizz smoothing", Scale::Local, residual::Provenance::Deterministic, false, 4000, 0, 0.05, 0.05,
     "flickering high bands are smoothed", "everything below 4 kHz", "nothing"},
    {"spectral", "Haze, sibilance and resonance cleanup", Scale::Local, residual::Provenance::Deterministic, false, 2000, 0, 0.05, 0.05,
     "digital haze, harsh sibilance and ringing resonances are turned down where they occur", "vocal body and drum hits (checked)",
     "nothing"},
    {"warble", "Warble smoothing (Harmonic Integrity)", Scale::Local, residual::Provenance::Statistical, false, 80, 7000, 0.05, 0.05,
     "the harmonics of a warbling note are turned back to the note's own pitch; other stretches with independently jittering harmonics are smoothed",
     "vibrato and slides (they move all harmonics together), the level of every harmonic", "the phase of the harmonics (statistical)"},
    {"stereo", "Stereo and phase fixes", Scale::Global, residual::Provenance::Deterministic, false, 0, 0, 0.0, 0.0,
     "exact polarity, channel-delay or bass-phase fixes", "the stereo image apart from the fault", "nothing"},
    {"air", "Air rebuild (synthesised top band)", Scale::Global, residual::Provenance::Generative, true, 0, 0, 0.0, 0.0,
     "a high band is synthesised above an encoder cutoff", "everything below the cutoff", "the whole added band is SYNTHESISED"},
};

const SlotInfo* infoFor(const std::string& id) {
    for (const auto& s : kInfo)
        if (id == s.id) return &s;
    return nullptr;
}

std::unique_ptr<IEngine> makeEngine(const std::string& id) {
    if (id == "declip") return std::make_unique<declip::DeclipEngine>();
    if (id == "declick") {
        // Rack 16, GAP RECOVERY: for every hole a click leaves, the ways of filling it compete on sound next to it whose original is
        // there, the best one fills it, and where none does well enough the sound stays as it is (engines/declick/GapArbiter.h).
        auto e = std::make_unique<declick::DeclickEngine>();
        if (!e->setParameter("method", 2.0)) return nullptr;
        return e;
    }
    if (id == "decrackle") return std::make_unique<decrackle::DecrackleEngine>();
    if (id == "dethump") return std::make_unique<dethump::DethumpEngine>();
    if (id == "dropout") return std::make_unique<dropout::DropoutEngine>();
    if (id == "hum") return std::make_unique<hum::HumEngine>();
    if (id == "denoise") return std::make_unique<denoise::DenoiseEngine>();
    if (id == "dereverb") return std::make_unique<dereverb::DereverbEngine>();
    if (id == "transient") return std::make_unique<transient::TransientEngine>();
    if (id == "alias") return std::make_unique<alias::AliasEngine>();
    if (id == "comb") return std::make_unique<comb::CombEngine>();
    if (id == "surgeon") return std::make_unique<surgeon::SurgeonEngine>();
    if (id == "glue") return std::make_unique<glue::GlueEngine>();
    if (id == "defizz") return std::make_unique<defizz::DefizzEngine>();
    if (id == "warble") return std::make_unique<warble::WarbleEngine>();
    if (id == "stereo") return std::make_unique<stereo::StereoEngine>();
    if (id == "air") return std::make_unique<air::AirEngine>();
    return nullptr;
}

bool actionable(const std::string& slot, const DetectedEvent& e, bool deep) {
    if (slot == "declick") return e.kind == "click" && e.peakScore >= (deep ? 10.0 : 12.0); // same repair thresholds as the presets
    if (slot == "declip") return e.kind == "clip";
    if (slot == "decrackle") return e.kind == "crackle";
    if (slot == "dethump") return e.kind == "pulse";
    if (slot == "dropout") return e.kind == "level-drop";
    if (slot == "hum") return e.kind == "hum" || e.kind == "steady-tone";
    if (slot == "denoise") return e.kind == "noise-floor";
    if (slot == "dereverb") return e.kind == "excess-reverb";
    if (slot == "transient") return e.kind == "smeared-attack";
    if (slot == "alias") return e.kind == "mirror-images";
    if (slot == "comb") return e.kind == "comb-filter";
    if (slot == "surgeon") return e.kind == "box-turn-down" || e.kind == "box-rebuild";
    if (slot == "glue") return e.kind == "glue-bus";
    if (slot == "defizz") return e.kind == "fizz";
    if (slot == "warble") return e.kind == "warble";
    if (slot == "stereo") return e.kind == "polarity-inverted" || e.kind == "channel-delay" || e.kind == "bass-out-of-phase";
    if (slot == "air") return e.kind == "band-limit";
    if (slot == "spectral") return true;
    return false;
}

// v1.0.1 tuning (benchmark phase V): inside Continuum the hum slot repairs only a real MAINS hum family. On the
// full-length lab songs the Hum Null detector built "hum families" out of music: sustained notes whose upper
// partials sit on a common grid (seed 201: f0 67.6 Hz from lines at 270 / 541 / 1081 Hz; seed 202: f0 60.19 Hz from
// 241 / 723 / 1204 Hz), plus 20-30 lone "steady tones". Removing them changed a clean lab song by -23 dB and cost up to
// 3.4 dB SDR. Mains hum always has energy at its fundamental or its 2nd / 3rd harmonic (rectifier buzz), and mains
// frequency holds within about 0.1 Hz of 50 or 60 Hz. So a hum line is repaired here only when the same channel has
// a hum line within 1 Hz of 50, 100 or 150 Hz (or 60, 120, 180 Hz) AND the line itself sits within 1.5 Hz of a
// multiple of that mains frequency. The test uses the measured LINE frequencies, not the family fit (whose last
// digits differ between compilers' maths libraries). The grouper itself can also differ: on MSVC the lab's 50 / 100 /
// 150 Hz lines came out as separate "steady tones", so those three mains lines count under either label. Other steady
// tones and other families stay in the report and can still be removed on purpose with `counterwave_cli hum`; they
// are just never proposed here.
bool continuumHumActionable(const DetectedEvent& e, const DetectionResult& d) {
    const bool family = e.kind == "hum";
    if (!family && e.kind != "steady-tone") return false;
    for (double mains : {50.0, 60.0}) {
        const double h = std::round(e.peakScore / mains);
        if (h < 1.0 || std::abs(e.peakScore - h * mains) > 1.5) continue;
        // A line the family grouper did not join (it can differ in the last digits between maths libraries) counts
        // only when it is itself the mains fundamental or its 2nd / 3rd harmonic.
        if (!family && (h > 3.0 || std::abs(e.peakScore - h * mains) > 1.0)) continue;
        for (const auto& m : d.events) {
            if ((m.kind != "hum" && m.kind != "steady-tone") || m.channel != e.channel) continue;
            for (int k = 1; k <= 3; ++k)
                if (std::abs(m.peakScore - k * mains) <= 1.0) return true;
        }
    }
    return false;
}

clean::ChainSettings spectralSettings(bool deep) {
    auto s = clean::presetSettings(deep ? clean::Preset::DeepClean : clean::Preset::GentleClean);
    for (bool& b : s.enableStage) b = false;
    s.enableStage[2] = s.enableStage[3] = s.enableStage[4] = true;
    return s;
}

// Frame-level events of the spectral slot: frames where the candidate changes the song by more than -40 dB re the frame
// (below that the change is far under audibility; the haze stage touches almost every frame very slightly).
DetectionResult spectralDetect(const AudioBuffer& x, const AudioBuffer& cand, std::size_t hop) {
    DetectionResult r;
    r.engineId = "cw.clean.spectral";
    const std::size_t N = x.frames();
    double total = 0.0, changed = 0.0;
    std::size_t runStart = 0;
    bool inRun = false;
    for (std::size_t s0 = 0; s0 < N; s0 += hop) {
        const std::size_t s1 = std::min(N, s0 + hop);
        double ex = 0.0, ed = 0.0;
        for (int c = 0; c < x.channels(); ++c)
            for (std::size_t i = s0; i < s1; ++i) {
                const double d = cand.channel(c)[i] - x.channel(c)[i];
                ex += x.channel(c)[i] * x.channel(c)[i];
                ed += d * d;
            }
        total += ex;
        changed += ed;
        const bool act = ed > 1e-4 * ex && ed > 1e-16;
        if (act && !inRun) { runStart = s0; inRun = true; }
        if (!act && inRun) {
            DetectedEvent e;
            e.start = runStart;
            e.length = s0 - runStart;
            e.confidence = 1.0;
            e.kind = "spectral-contamination";
            r.events.push_back(e);
            inRun = false;
        }
    }
    if (inRun) {
        DetectedEvent e;
        e.start = runStart;
        e.length = N - runStart;
        e.confidence = 1.0;
        e.kind = "spectral-contamination";
        r.events.push_back(e);
    }
    r.diagnostics["change_db_re_song"] = toDb(changed / std::max(total, 1e-30));
    r.diagnostics["regions"] = static_cast<double>(r.events.size());
    return r;
}

struct SlotRun {
    DetectionResult detection, approved;
    std::vector<std::pair<std::size_t, std::size_t>> sibilantSpans; // spectral slot: S sounds turned down, in samples
    std::shared_ptr<const clean::HazeFloor> hazeFloor;              // spectral slot: a haze floor found and turned down
    double hazeCutDb = 0.0;                                         // ... by at most this
    std::shared_ptr<const std::vector<clean::Sparkle>> sparkles;    // spectral slot: sparkles (shimmer) subtracted
    double sparkleShare = 0.0;                                      // ... by this much of their level
    std::shared_ptr<const dropout::DropScan> drops;                 // dropout slot: the measured drop-outs, so they are not looked for twice
    std::shared_ptr<const alias::MirrorModel> mirrors;              // alias slot: the fitted copies, so they are not fitted twice
    AudioBuffer candidate; // only filled for the spectral slot during detection, and by process()
    bool haveCandidate = false;
    std::vector<std::string> notes; // what the engine said it did (filled by processSlot)
};

// Detect (and for the spectral slot, also build the candidate).
// How long each search takes against the others (seconds on one core for a 102 s song, measured 2026-12-26). Only for the progress count.
double searchCost(const std::string& id) {
    static const std::map<std::string, double> cost{{"declip", 0.3}, {"declick", 20.0}, {"decrackle", 75.0}, {"dethump", 7.0}, {"dropout", 11.0}, {"hum", 10.0},
        {"alias", 2.0}, {"comb", 10.0}, {"surgeon", 0.5}, {"denoise", 6.0}, {"dereverb", 8.0}, {"transient", 8.0}, {"defizz", 5.0}, {"spectral", 35.0},
        {"warble", 16.0}, {"stereo", 1.3}, {"air", 2.0}, {"glue", 2.0}};
    const auto it = cost.find(id);
    return it != cost.end() ? it->second : 5.0;
}
constexpr double kDnaCost = 7.0, kJudgeCost = 24.0, kFinalCost = 16.0; // the Musical DNA of the song, one safety check, the last check
double songBytes(const AudioBuffer& x) { return static_cast<double>(x.frames()) * x.channels() * sizeof(double); }

std::expected<SlotRun, std::string> detectSlot(const std::string& id, const AudioBuffer& y, const Settings& s, std::size_t hop) {
    SlotRun r;
    if (id == "spectral") {
        const auto chain = clean::runCleanupStages(y, spectralSettings(s.deepSpectral), r.candidate, false);
        r.haveCandidate = true;
        r.detection = spectralDetect(y, r.candidate, hop);
        // Fixed resonances the chain's stage 4 found and undid (engines/clean/ResonanceFit.h): reported with their
        // numbers, and the guards credit the change inside them (footprintFor).
        r.detection.diagnostics["fixed_resonances"] = static_cast<double>(chain.staticResonances.size());
        for (std::size_t i = 0; i < chain.staticResonances.size(); ++i) {
            const std::string n = "fixed_resonance_" + std::to_string(i + 1);
            r.detection.diagnostics[n + "_hz"] = chain.staticResonances[i].hz;
            r.detection.diagnostics[n + "_q"] = chain.staticResonances[i].q;
            r.detection.diagnostics[n + "_found_db"] = chain.staticResonances[i].foundDb;
            r.detection.diagnostics[n + "_cut_db"] = chain.staticResonances[i].cutDb;
        }
        // S sounds the chain's stage 3 found over its line and turned down (CleanStages.h, "line" rule): counted
        // here, and the guards credit the change inside them, in 4-13 kHz (explainedChange).
        {
            double largest = 0.0;
            for (const auto& e : chain.sibilants) {
                largest = std::max(largest, e.cutDb);
                const auto a = static_cast<std::size_t>(std::max(0.0, e.startSec) * y.sampleRate());
                const auto b = std::min(y.frames(), static_cast<std::size_t>(e.endSec * y.sampleRate()));
                if (b > a) r.sibilantSpans.push_back({a, b});
            }
            r.detection.diagnostics["sibilants_turned_down"] = static_cast<double>(chain.sibilants.size());
            r.detection.diagnostics["sibilant_largest_cut_db"] = largest;
        }
        // A haze floor the chain's stage 2 found in the gaps of the song and turned down (engines/clean/HazeFloor.h):
        // reported with its numbers, and the guards credit what that rule took out of each cell (explainedChange).
        r.detection.diagnostics["haze_floor_found"] = chain.haze.found ? 1.0 : 0.0;
        if (chain.haze.found) {
            r.detection.diagnostics["haze_floor_lo_hz"] = chain.haze.loHz;
            r.detection.diagnostics["haze_floor_hi_hz"] = chain.haze.hiHz;
            r.detection.diagnostics["haze_floor_level_db_re_song"] = chain.haze.levelDb;
            r.detection.diagnostics["haze_floor_max_cut_db"] = chain.haze.maxCutDb;
            r.hazeFloor = chain.haze.floor;
            r.hazeCutDb = chain.haze.maxCutDb;
        }
        // Metallic shimmer the chain's stage 2 subtracted, sparkle by sparkle (engines/clean/Sparkle.h): reported with its
        // numbers, and the guards credit exactly the tones that were subtracted (explainedChange).
        r.detection.diagnostics["sparkles_subtracted"] = static_cast<double>(chain.shimmer.count);
        if (chain.shimmer.count > 0) {
            r.detection.diagnostics["sparkles_beyond_doubt"] = static_cast<double>(chain.shimmer.sure);
            r.detection.diagnostics["sparkles_level_db_re_song"] = chain.shimmer.levelDb;
            r.sparkles = chain.shimmer.sparkles;
            r.sparkleShare = chain.shimmer.share;
        }
        r.detection.diagnostics["steady_tones"] = static_cast<double>(chain.steadyTones.size());
        for (std::size_t i = 0; i < chain.steadyTones.size(); ++i) {
            const std::string n = "steady_tone_" + std::to_string(i + 1);
            r.detection.diagnostics[n + "_hz"] = chain.steadyTones[i].hz;
            r.detection.diagnostics[n + "_lo_hz"] = chain.steadyTones[i].loHz;
            r.detection.diagnostics[n + "_hi_hz"] = chain.steadyTones[i].hiHz;
            r.detection.diagnostics[n + "_start_s"] = chain.steadyTones[i].startSec;
            r.detection.diagnostics[n + "_end_s"] = chain.steadyTones[i].endSec;
            r.detection.diagnostics[n + "_found_db"] = chain.steadyTones[i].foundDb;
            r.detection.diagnostics[n + "_cut_db"] = chain.steadyTones[i].cutDb;
        }
        r.approved = r.detection;
        return r;
    }
    auto eng = makeEngine(id);
    if (!eng) return std::unexpected("unknown engine slot " + id);
    if (auto c = eng->configure(y.sampleRate(), y.channels()); !c) return std::unexpected(id + ": " + c.error());
    if (auto* sg = dynamic_cast<surgeon::SurgeonEngine*>(eng.get())) sg->setBoxes(s.boxes);
    if (id == "alias") {
        const FiniteInput finite(y);
        r.mirrors = std::make_shared<const alias::MirrorModel>(alias::fitMirrors(finite.get()));
        r.detection = alias::toDetection(*r.mirrors, y);
    } else if (id == "dropout") {
        const FiniteInput finite(y);
        r.drops = std::make_shared<const dropout::DropScan>(dropout::findDrops(finite.get()));
        r.detection = dropout::toDetection(*r.drops, y);
    } else {
        r.detection = eng->detect(y);
    }
    r.approved.engineId = r.detection.engineId;
    r.approved.diagnostics = r.detection.diagnostics;
    for (const auto& e : r.detection.events) {
        if (!actionable(id, e, s.deepSpectral)) continue;
        if (id == "hum" && !continuumHumActionable(e, r.detection)) continue;
        r.approved.events.push_back(e);
    }
    return r;
}

std::expected<AudioBuffer, std::string> processSlot(const std::string& id, const AudioBuffer& y, SlotRun& run, const Settings& s) {
    if (id == "spectral") return run.candidate;
    auto eng = makeEngine(id);
    if (auto c = eng->configure(y.sampleRate(), y.channels()); !c) return std::unexpected(id + ": " + c.error());
    if (id == "stereo") (void)eng->setParameter("apply_fixes", 1.0);
    else (void)eng->setParameter("strength", 100.0);
    if (id == "glue")
        if (auto g = eng->setParameter("target_gr_db", std::clamp(s.glueAmountDb, 0.5, 8.0)); !g) return std::unexpected("glue: " + g.error());
    eng->setBypassed(false);
    AudioBuffer out;
    const auto* mirror = dynamic_cast<const alias::AliasEngine*>(eng.get());
    const auto* level = dynamic_cast<const dropout::DropoutEngine*>(eng.get());
    auto rep = mirror && run.mirrors ? mirror->process(y, run.approved, *run.mirrors, out)
             : level && run.drops    ? level->process(y, run.approved, *run.drops, out)
                                     : eng->process(y, run.approved, out);
    if (!rep) return std::unexpected(id + ": " + rep.error());
    if (!out.sameShape(y)) return std::unexpected(id + ": engine returned audio of a different shape");
    run.notes = std::move(rep->notes);
    return out;
}

std::vector<std::pair<std::size_t, std::size_t>> eventSpans(const DetectionResult& d, std::size_t n) {
    std::vector<std::pair<std::size_t, std::size_t>> v;
    for (const auto& e : d.events) {
        const std::size_t a = std::min(n, e.start);
        const std::size_t b = std::min(n, e.start + std::max<std::size_t>(1, e.length));
        if (b > a) v.push_back({a, b});
    }
    return v;
}

std::vector<double> slotTrajectory(const SlotInfo& info, const DetectionResult& approved, std::size_t n, double fs, double strength) {
    // Global findings cover the whole song: one constant weight is the honest trajectory for them.
    const std::size_t margin = static_cast<std::size_t>(std::lround(info.marginSec * fs));
    const std::size_t ramp = static_cast<std::size_t>(std::lround(info.rampSec * fs));
    if (info.scale == Scale::Global) {
        if (approved.events.empty()) return std::vector<double>(n, 0.0);
        return std::vector<double>(n, std::clamp(strength, 0.0, 1.0));
    }
    return trajectory(eventSpans(approved, n), n, margin, ramp, strength);
}

std::vector<float> frameMax(const std::vector<double>& w, std::size_t frames, std::size_t hop) {
    std::vector<float> f(frames, 0.0f);
    for (std::size_t t = 0; t < frames; ++t) {
        const long long c = static_cast<long long>(t * hop);
        const long long a = std::max<long long>(0, c - static_cast<long long>(hop / 2));
        const long long b = std::min<long long>(static_cast<long long>(w.size()), c + static_cast<long long>(hop / 2) + 1);
        double m = 0.0;
        for (long long i = a; i < b; ++i) m = std::max(m, w[static_cast<std::size_t>(i)]);
        f[t] = static_cast<float>(m);
    }
    return f;
}

// ---- repair footprints (v1.3.1, QA harness gate 5) ----
// The guards (Musical DNA, correction budget) compare every stage with the ORIGINAL song. That original contains the
// defect, so a perfect repair moves the song away from it: removing 60 Hz hum changed "intelligibility"/"formant", and
// the guards cancelled 99% of a correct hum repair. A repair's footprint is where the engine says the defect is, from
// its own detection: the sample spans of the clicks / crackles / clipped runs / pulses it repairs, the narrow lines of
// the hum it nulls, the steady floor a denoiser removes (per frequency bin, the change up to 1.5x its median level over
// time: noise is steady, removed music follows the notes), or (stereo / comb: an exact all-or-nothing undo of a
// confirmed whole-song fault) its whole change. The change inside the footprint is credited as
// "explained" by the defect; the guards judge everything else (the collateral change) exactly as before, cumulatively:
// they see original + all collateral changes so far. Footprints are bounded so they cannot hide gross damage: spans
// cover at most 50% of the song (each a padded impulse event), at most 64 hum lines of 4 Hz, and a denoiser is
// credited only the steady part of its change (removed music follows the notes and is judged). A warbled note whose
// harmonics were locked to its own pitch is credited the turning of its harmonics; every change of their loudness is
// judged (Footprint::Turned). Shimmer that was subtracted sparkle by sparkle is credited exactly those tones. In
// a box the user drew, the change is what the user asked for and is credited, up to half of the song's time x frequency plane. The full change's DNA
// ratio is reported on the stage line.
constexpr double kResonanceCreditDb = 3.0; // a fixed resonance is credited where it lifted the song by this much
constexpr double kToneCreditHz = 40.0;     // a steady tone is credited this far either side of the pitches it took
constexpr double kLockTopHz = 7500.0;      // the turn of a locked note's harmonics is credited up to here
constexpr double kSteadyLoHz = 3900.0, kSteadyTopHz = 20500.0; // where steady harmonics (fizz) are credited

struct Footprint {
    bool whole = false;
    std::vector<std::pair<std::size_t, std::size_t>> spans; // [start, end), every channel
    std::vector<std::pair<double, double>> bandsHz;         // narrow lines, all of the song
    bool stationary = false; // a steady noise floor: the steady part of the change in each frequency bin
    bool diffuse = false;    // reverb: the change in time-frequency cells where left and right were decorrelated
    double diffuseLoHz = 0.0;
    // S sounds (spectral slot): the change inside these stretches of the song, between cellLoHz and cellHiHz only.
    // May be combined with bandsHz (the rest of the change is then looked at for the bands).
    std::vector<std::pair<std::size_t, std::size_t>> cells;
    double cellLoHz = 0.0, cellHiHz = 0.0;
    // A haze floor (spectral slot): per channel and time-frequency cell, the most the haze rule took out of the song
    // there (magnitude; frames x bins of a transform of hazeFft points, hop hazeFft / 4). The change is credited
    // up to that in every cell. May be combined with cells and bandsHz (those look at what is left).
    std::shared_ptr<const std::vector<std::vector<float>>> hazeAllowed;
    std::size_t hazeFft = 0;
    // Sparkles (spectral slot): short pure tones that were fitted and subtracted. Credited is, per sparkle and channel, the
    // part of the change that is that very tone with that very phase, and no more than was subtracted of it. May be combined
    // with hazeAllowed, cells and bandsHz (those look at what is left).
    std::shared_ptr<const std::vector<clean::Sparkle>> sparkles;
    double sparkleShare = 0.0;
    // Warbled notes whose harmonics were locked to the note's own pitch (HarmonicLock.h): that repair only turns the
    // phase of each harmonic, which moves energy about inside the harmonic's own band (half the pitch either side) and
    // leaves the loudness of that band alone. So in every frame of the note (four pitch periods) and every band the
    // change is credited at the band's OLD loudness. Any change of a band's loudness is not credited, and neither is
    // anything outside the note, below half its pitch or above kLockTopHz: the guards judge that.
    struct Turned {
        int channel = 0;
        std::size_t start = 0, end = 0;
        double loHz = 0.0; // the note's lowest pitch: the transform is long enough to keep its harmonics apart
        std::vector<double> pitchHz;
    };
    std::vector<Turned> turned;
    // Held notes whose top harmonics were set back to their own steady level (SteadyHarmonics.h): that repair takes a
    // flicker of a few milliseconds out of each harmonic over 4 kHz and leaves its average level (in dB, over +-0.1 s)
    // alone. So in every frame of the note (two pitch periods) and every harmonic's band over 4 kHz the change is
    // credited at the band's OLD average level, and only where the band got steadier and the harmonic stands out of
    // what lies between it and the next (a drum in the band is not the note). A band that got quieter or louder, or a slow
    // pumping, is not credited, and neither is anything outside the note, under 4 kHz or over kSteadyTopHz: the guards judge that.
    std::vector<Turned> steadied;
    std::vector<surgeon::Box> boxes; // drawn by the user: the change inside them
    bool any() const {
        return !boxes.empty() || whole || stationary || diffuse || !spans.empty() || !bandsHz.empty() || !cells.empty() || hazeAllowed || sparkles || !turned.empty() || !steadied.empty();
    }
};

// The most the haze rule took out of each cell of each channel: |song| x (1 - the rule's gain). Null when the floor
// does not fit the song (it was found in another buffer).
std::shared_ptr<const std::vector<std::vector<float>>> hazeAllowance(const AudioBuffer& y, const clean::HazeFloor& floor, double maxCutDb) {
    const std::size_t n = floor.fftSize, hop = n / 4, bins = n / 2 + 1;
    if (!floor.found || n == 0 || maxCutDb <= 0.0 || bins != floor.bins || stft::frameCount(y.frames(), n, hop) != floor.frames) return nullptr;
    const std::size_t frames = floor.frames;
    // the magnitude field the chain saw: the mean of the channels' magnitudes
    clean::Field mag(frames, bins, 0.0);
    const double per = 1.0 / static_cast<double>(std::max(1, y.channels()));
    for (int c = 0; c < y.channels(); ++c)
        stft::forEachFrame(y.channel(c), n, hop, [&](std::size_t fr, const std::vector<std::complex<double>>& X) {
            if (fr >= frames) return;
            for (std::size_t k = 0; k < bins; ++k) mag.at(fr, k) += per * std::abs(X[k]);
        });
    const clean::Field g = clean::hazeFloorGains(mag, floor, maxCutDb);
    mag = clean::Field();
    auto out = std::make_shared<std::vector<std::vector<float>>>(static_cast<std::size_t>(y.channels()));
    for (int c = 0; c < y.channels(); ++c) {
        auto& a = (*out)[static_cast<std::size_t>(c)];
        a.assign(frames * bins, 0.0f);
        stft::forEachFrame(y.channel(c), n, hop, [&](std::size_t fr, const std::vector<std::complex<double>>& X) {
            if (fr >= frames) return;
            for (std::size_t k = floor.binLo; k < floor.binHi; ++k) a[fr * bins + k] = static_cast<float>(std::abs(X[k]) * (1.0 - g.at(fr, k)));
        });
    }
    return out;
}

Footprint footprintFor(const std::string& id, const DetectionResult& approved, std::size_t N, double fs) {
    Footprint f;
    if (id == "alias") {
        // The change is a sum of copies of the song itself, shifted by multiples of one old sample rate, whose sizes one
        // half of the song predicted for the other: nothing but that fault is in it, so the whole change is the repair.
        f.whole = !approved.events.empty();
        return f;
    }
    if (id == "stereo" || id == "comb") {
        // exact, all-or-nothing undo of a confirmed whole-song fault (polarity/delay; a feed-forward comb whose delay,
        // gain, persistence and second rahmonic all match): the whole change is the repair
        f.whole = !approved.events.empty();
        return f;
    }
    if (id == "surgeon") {
        double area = 0.0; // boxes that overlap are counted twice, which only makes the bound stricter
        for (const auto& e : approved.events) {
            f.boxes.push_back({static_cast<double>(e.start) / fs, static_cast<double>(e.start + e.length) / fs, e.loHz, e.hiHz, surgeon::Tool::TurnDown});
            area += static_cast<double>(e.length) * (e.hiHz - e.loHz);
        }
        if (area > 0.5 * static_cast<double>(N) * 0.5 * fs) f.boxes.clear(); // too much of the song to credit
        return f;
    }
    if (id == "hum") {
        for (const auto& e : approved.events)
            if (e.peakScore > 0.0) f.bandsHz.push_back({e.peakScore - 2.0, e.peakScore + 2.0});
        if (f.bandsHz.size() > 64) f.bandsHz.clear(); // lines, not a spectrum: at most 64 x 4 Hz can be credited
        return f;
    }
    if (id == "spectral") {
        // A fixed resonance that was fitted and undone with its exact inverse (ResonanceFit.h): the change inside the
        // band where the fitted resonance lifted the song by kResonanceCreditDb or more is the repair. Outside that
        // band, and everything else the spectral stages did, is judged by the guards as before. At most 3 bands.
        const auto get = [&](const std::string& k) {
            const auto it = approved.diagnostics.find(k);
            return it == approved.diagnostics.end() ? 0.0 : it->second;
        };
        const int n = std::min(3, static_cast<int>(get("fixed_resonances")));
        for (int i = 1; i <= n; ++i) {
            const std::string k = "fixed_resonance_" + std::to_string(i);
            const double hz = get(k + "_hz"), q = get(k + "_q"), db = get(k + "_found_db");
            if (!(hz > 0.0 && q > 0.0 && db > kResonanceCreditDb)) continue;
            // boost(x) = (G + x^2) / (1 + x^2), x = 2 (f - hz) / width; boost >= T  <=>  x^2 <= (G - T) / (T - 1)
            const double G = std::pow(10.0, db / 10.0), T = std::pow(10.0, kResonanceCreditDb / 10.0);
            const double half = 0.5 * (hz / q) * std::sqrt((G - T) / (T - 1.0));
            f.bandsHz.push_back({std::max(0.0, hz - half), hz + half});
        }
        // A steady tone that was followed for 3 seconds or more and turned down (SteadyTone.h): the change inside
        // the thin band the line lived in (its lowest to its highest pitch, +-kToneCreditHz) is the repair. At most 4.
        const int tn = std::min(4, static_cast<int>(get("steady_tones")));
        for (int i = 1; i <= tn; ++i) {
            const std::string k = "steady_tone_" + std::to_string(i);
            const double lo = get(k + "_lo_hz"), hi = get(k + "_hi_hz");
            if (lo > 0.0 && hi >= lo && hi - lo < 0.02 * hi) f.bandsHz.push_back({lo - kToneCreditHz, hi + kToneCreditHz});
        }
        return f;
    }
    if (id == "warble") {
        // smoothed segments (events without a pitch line) are judged by the guards as before
        for (const auto& e : approved.events) {
            if (e.pitchHz.empty() || e.length == 0 || e.start >= N) continue;
            const double lo = *std::min_element(e.pitchHz.begin(), e.pitchHz.end());
            if (lo > 0.0) f.turned.push_back({e.channel, e.start, std::min(N, e.start + e.length), lo, e.pitchHz});
        }
        return f;
    }
    if (id == "defizz") {
        // lowered spikes (events without a pitch line) are judged by the guards as before
        for (const auto& e : approved.events) {
            if (e.pitchHz.empty() || e.length == 0 || e.start >= N) continue;
            const double lo = *std::min_element(e.pitchHz.begin(), e.pitchHz.end());
            if (lo > 0.0) f.steadied.push_back({e.channel, e.start, std::min(N, e.start + e.length), lo, e.pitchHz});
        }
        return f;
    }
    if (id == "denoise") {
        // the denoiser only acts on a confirmed steady hiss floor; what it removes should be that floor
        f.stationary = !approved.events.empty();
        return f;
    }
    if (id == "dereverb") {
        // Space Reclaim (opt-in) turns down sound that is decorrelated between left and right above its low cut. The
        // credited part of its change is weighted per time-frequency cell by how diffuse the input was there
        // (1 - L/R coherence); change on coherent (dry, centred) sound is left for the guards to judge.
        f.diffuse = !approved.events.empty();
        if (const auto* info = infoFor("dereverb")) f.diffuseLoHz = info->loHz;
        return f;
    }
    if (id != "declick" && id != "decrackle" && id != "declip" && id != "dethump" && id != "transient" && id != "dropout") return f;
    // 0.25 ms: the repairs stay inside their events. Transient Forge (smeared attacks): its only change is a gain
    // that turns a band down to its background inside the slow part before a hit, eased in and out over one 0.5 ms
    // block, so the change inside the approved slow parts (+1 ms) is the repair. Dynamic Integrity (level drop-outs):
    // its only change is one measured gain between the two edges of each drop-out, so that stretch is the repair.
    const auto pad = static_cast<std::size_t>(std::ceil((id == "transient" ? 0.001 : 0.00025) * fs));
    std::vector<std::pair<std::size_t, std::size_t>> raw;
    for (const auto& e : approved.events) {
        if (e.kind == "protected-transient" || e.kind == "zc-tick" || e.length == 0) continue;
        raw.push_back({e.start > pad ? e.start - pad : 0, std::min(N, e.start + e.length + pad)});
    }
    std::sort(raw.begin(), raw.end());
    std::size_t total = 0;
    for (const auto& r : raw) {
        if (!f.spans.empty() && r.first <= f.spans.back().second) f.spans.back().second = std::max(f.spans.back().second, r.second);
        else f.spans.push_back(r);
    }
    for (const auto& r : f.spans) total += r.second - r.first;
    if (static_cast<double>(total) > 0.5 * static_cast<double>(N)) f.spans.clear(); // too much of the song to credit
    return f;
}

// Plain words for the stage line: which fixed resonances and steady tones the spectral stages found and turned down.
// 'kept' is the back-off the guards applied to the whole stage (1 = none).
std::string fixedResonanceSummary(const DetectionResult& approved, double kept) {
    const auto get = [&](const std::string& k) {
        const auto it = approved.diagnostics.find(k);
        return it == approved.diagnostics.end() ? 0.0 : it->second;
    };
    std::string out;
    char b[200];
    const int n = std::min(3, static_cast<int>(get("fixed_resonances")));
    for (int i = 1; i <= n; ++i) {
        const std::string k = "fixed_resonance_" + std::to_string(i);
        std::snprintf(b, sizeof b, "; fixed resonance at %.0f Hz (+%.1f dB, there for the whole song) turned down %.1f dB", get(k + "_hz"),
                      get(k + "_found_db"), kept * get(k + "_cut_db"));
        out += b;
    }
    const int tn = std::min(4, static_cast<int>(get("steady_tones")));
    for (int i = 1; i <= tn; ++i) {
        const std::string k = "steady_tone_" + std::to_string(i);
        std::snprintf(b, sizeof b, "; steady tone at %.0f Hz from %.1f s to %.1f s turned down %.0f dB", get(k + "_hz"), get(k + "_start_s"),
                      get(k + "_end_s"), kept * get(k + "_cut_db"));
        out += b;
    }
    if (get("haze_floor_found") > 0.0 && get("haze_floor_max_cut_db") > 0.0) {
        std::snprintf(b, sizeof b, "; haze floor from %.1f to %.1f kHz (%.0f dB under the song) turned down by up to %.1f dB", get("haze_floor_lo_hz") / 1000.0,
                      get("haze_floor_hi_hz") / 1000.0, -get("haze_floor_level_db_re_song"), kept * get("haze_floor_max_cut_db"));
        out += b;
    }
    if (const int sn = static_cast<int>(get("sibilants_turned_down")); sn > 0) {
        std::snprintf(b, sizeof b, "; %d S sound(s) over the line turned down, the loudest by %.1f dB", sn, kept * get("sibilant_largest_cut_db"));
        out += b;
    }
    return out;
}

// The part of (after - before) that lies inside the footprint.
AudioBuffer explainedChange(const AudioBuffer& before, const AudioBuffer& after, const Footprint& f, double fs) {
    AudioBuffer r = after;
    for (int c = 0; c < r.channels(); ++c) {
        auto& rc = r.channel(c);
        const auto& bc = before.channel(c);
        for (std::size_t i = 0; i < rc.size(); ++i) rc[i] -= bc[i];
    }
    if (f.whole) return r;
    if (!f.boxes.empty()) return surgeon::insideBoxes(r, f.boxes);
    const std::size_t N = r.frames();
    if (!f.turned.empty()) {
        AudioBuffer turn(r.channels(), N, fs);
        for (const auto& t : f.turned) {
            if (t.channel < 0 || t.channel >= r.channels() || t.end <= t.start) continue;
            std::size_t n = 256; // four periods of the lowest pitch
            while (n < 16384 && static_cast<double>(n) < 4.0 * fs / t.loHz) n *= 2;
            const std::size_t hop = n / 4, a = t.start > 2 * n ? t.start - 2 * n : 0, b = std::min(N, t.end + 2 * n);
            const auto top = std::min(n / 2, static_cast<std::size_t>(kLockTopHz * static_cast<double>(n) / fs));
            const auto& bc = before.channel(t.channel);
            const auto& ch = r.channel(t.channel);
            const std::vector<double> before0(bc.begin() + static_cast<std::ptrdiff_t>(a), bc.begin() + static_cast<std::ptrdiff_t>(b));
            std::vector<double> change(b - a, 0.0); // of this note only
            for (std::size_t i = t.start; i < t.end; ++i) change[i - a] = ch[i];
            std::vector<std::vector<std::complex<float>>> X; // the song before, frame by frame
            stft::forEachFrame(before0, n, hop, [&](std::size_t, const std::vector<std::complex<double>>& Z) {
                auto& row = X.emplace_back(top + 1);
                for (std::size_t k = 0; k <= top; ++k) row[k] = std::complex<float>(Z[k]);
            });
            const auto c = stft::transform(change, n, hop, [&](std::size_t fr, std::vector<std::complex<double>>& D) {
                const double mid = static_cast<double>(a) + static_cast<double>(fr * hop) - static_cast<double>(n - hop) + 0.5 * static_cast<double>(n);
                const double at = (mid - static_cast<double>(t.start)) / static_cast<double>(t.end - t.start) * static_cast<double>(t.pitchHz.size());
                const auto f0 = t.pitchHz[static_cast<std::size_t>(std::clamp(at, 0.0, static_cast<double>(t.pitchHz.size() - 1)))];
                const auto band = [&](std::size_t k) { return static_cast<std::size_t>(static_cast<double>(k) * fs / static_cast<double>(n) / f0 + 0.5); };
                for (std::size_t k = 0; k <= n / 2;) {
                    if (k > top || fr >= X.size() || band(k) == 0) { D[k++] = 0.0; continue; }
                    std::size_t e = k;
                    double was = 0.0, now = 0.0;
                    for (const std::size_t h = band(k); e <= top && band(e) == h; ++e) {
                        const std::complex<double> x0(X[fr][e]);
                        was += std::norm(x0);
                        now += std::norm(x0 + D[e]);
                    }
                    const double g = now > 0.0 ? std::sqrt(was / now) : 0.0; // the band as it is now, at its old loudness
                    for (; k < e; ++k) {
                        const std::complex<double> x0(X[fr][k]);
                        D[k] = now > 0.0 ? (x0 + D[k]) * g - x0 : 0.0;
                    }
                }
            });
            auto& o = turn.channel(t.channel);
            for (std::size_t i = t.start; i < t.end; ++i) o[i] += c[i - a];
        }
        return turn;
    }
    if (!f.steadied.empty()) {
        AudioBuffer steady(r.channels(), N, fs);
        for (const auto& t : f.steadied) {
            if (t.channel < 0 || t.channel >= r.channels() || t.end <= t.start || t.pitchHz.empty()) continue;
            std::size_t n = 256; // two periods of the lowest pitch: short enough to see the flicker itself
            while (n < 16384 && static_cast<double>(n) < 2.0 * fs / t.loHz) n *= 2;
            const std::size_t hop = n / 4, a = t.start > 2 * n ? t.start - 2 * n : 0, b = std::min(N, t.end + 2 * n);
            const auto first = static_cast<std::size_t>(std::ceil(kSteadyLoHz * static_cast<double>(n) / fs));
            const auto top = std::min(n / 2, static_cast<std::size_t>(kSteadyTopHz * static_cast<double>(n) / fs));
            if (first >= top) continue;
            const auto& bc = before.channel(t.channel);
            const auto& ch = r.channel(t.channel);
            const std::vector<double> was(bc.begin() + static_cast<std::ptrdiff_t>(a), bc.begin() + static_cast<std::ptrdiff_t>(b));
            auto now = was; // with the change of this note only
            for (std::size_t i = t.start; i < t.end; ++i) now[i - a] += ch[i];
            const auto pitchAt = [&](std::size_t fr) {
                const double mid = static_cast<double>(a) + static_cast<double>(fr * hop) - static_cast<double>(n - hop) + 0.5 * static_cast<double>(n);
                const double at = (mid - static_cast<double>(t.start)) / static_cast<double>(t.end - t.start) * static_cast<double>(t.pitchHz.size());
                return t.pitchHz[static_cast<std::size_t>(std::clamp(at, 0.0, static_cast<double>(t.pitchHz.size() - 1)))];
            };
            const auto bandOf = [&](std::size_t k, double f0) { return static_cast<std::size_t>(static_cast<double>(k) * fs / static_cast<double>(n) / f0 + 0.5); };
            const std::size_t bands = bandOf(top, t.loHz) + 1;
            // level (nepers) of every harmonic's band, frame by frame, before and after
            using Levels = std::vector<std::vector<double>>;
            const auto levels = [&](const std::vector<double>& x) {
                Levels l;
                stft::forEachFrame(x, n, hop, [&](std::size_t fr, const std::vector<std::complex<double>>& Z) {
                    auto& row = l.emplace_back(bands, 0.0);
                    const double f0 = pitchAt(fr);
                    for (std::size_t k = first; k <= top;) {
                        const std::size_t h = bandOf(k, f0);
                        double e = 1e-24;
                        for (; k <= top && bandOf(k, f0) == h; ++k) e += std::norm(Z[k]);
                        if (h < bands) row[h] = 0.5 * std::log(e);
                    }
                });
                return l;
            };
            const Levels lw = levels(was), ln = levels(now);
            const std::size_t frames = std::min(lw.size(), ln.size());
            // How far each harmonic stands out of what lies half way to its neighbours, after the repair, in frames twice
            // as long: other sound (a drum, breath) in a band is not the note, whatever was done to it.
            const std::size_t m = 2 * n;
            Levels out;
            stft::forEachFrame(now, m, m / 4, [&](std::size_t fr, const std::vector<std::complex<double>>& Z) {
                auto& row = out.emplace_back(bands, 0.0);
                const double per = pitchAt(fr > 0 ? 2 * fr - 1 : 0) * static_cast<double>(m) / fs; // bins from one harmonic to the next
                const auto power = [&](double u) {
                    const auto k = static_cast<std::size_t>(std::lround(u));
                    return k <= m / 2 ? std::norm(Z[k]) : 0.0;
                };
                for (std::size_t h = 1; h < bands; ++h) {
                    const double u = static_cast<double>(h) * per;
                    const double own = std::max({power(u - 0.5), power(u), power(u + 0.5)}), gap = 0.5 * (power(u - 0.5 * per) + power(u + 0.5 * per));
                    row[h] = std::clamp(10.0 * std::log10((own + 1e-24) / (gap + 1e-24)) / 3.0, 0.0, 1.0); // none under 0 dB, all from 3
                }
            });
            // The band's average level over +-0.1 s is put back, and only a change that made the band steadier counts.
            const std::size_t half = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.1 * fs / static_cast<double>(hop))));
            std::vector<double> win(half + 1);
            for (std::size_t j = 0; j <= half; ++j) win[j] = 0.5 + 0.5 * std::cos(std::numbers::pi * static_cast<double>(j) / static_cast<double>(half + 1));
            Levels back(frames, std::vector<double>(bands, 1.0)), count(frames, std::vector<double>(bands, 0.0));
            for (std::size_t h = 0; h < bands; ++h)
                for (std::size_t fr = 0; fr < frames; ++fr) {
                    double q = 0.0, w1 = 0.0, w2 = 0.0, n1 = 0.0, n2 = 0.0;
                    for (std::size_t j = fr > half ? fr - half : 0; j <= std::min(frames - 1, fr + half); ++j) {
                        const double g = win[j > fr ? j - fr : fr - j], u = lw[j][h] - lw[fr][h], v = ln[j][h] - ln[fr][h];
                        q += g;
                        w1 += g * u;
                        w2 += g * u * u;
                        n1 += g * v;
                        n2 += g * v * v;
                    }
                    w1 /= q;
                    n1 /= q;
                    const double shookWas = w2 / q - w1 * w1, shakesNow = n2 / q - n1 * n1;
                    back[fr][h] = std::exp((lw[fr][h] + w1) - (ln[fr][h] + n1));
                    const double steadier = shookWas > 0.0 ? std::clamp((1.0 - shakesNow / shookWas) / 0.3, 0.0, 1.0) : 0.0;
                    count[fr][h] = steadier * (out.empty() ? 0.0 : out[std::min(out.size() - 1, (fr + 1) / 2)][h]);
                }
            const auto inBands = [&](const std::vector<double>& x, bool level) {
                return stft::transform(x, n, hop, [&](std::size_t fr, std::vector<std::complex<double>>& D) {
                    const double f0 = pitchAt(fr);
                    for (std::size_t k = 0; k <= n / 2; ++k) {
                        if (k < first || k > top || fr >= frames) { D[k] = 0.0; continue; }
                        const std::size_t h = std::min(bands - 1, bandOf(k, f0));
                        D[k] *= count[fr][h] * (level ? back[fr][h] : 1.0);
                    }
                });
            };
            const auto old = inBands(was, false), fresh = inBands(now, true);
            auto& o = steady.channel(t.channel);
            for (std::size_t i = t.start; i < t.end; ++i) o[i] += fresh[i - a] - old[i - a];
        }
        return steady;
    }
    if (f.sparkles) {
        AudioBuffer known(r.channels(), N, fs);
        for (const auto& s : *f.sparkles) {
            const auto a = static_cast<std::size_t>(std::max(0.0, std::ceil(s.startSec * fs)));
            const auto b = std::min(N, static_cast<std::size_t>(std::max(0.0, std::floor((s.startSec + s.lengthSec) * fs) + 1.0)));
            if (b <= a) continue;
            AudioBuffer tone(r.channels(), b - a, fs); // what was subtracted, as a change
            clean::Sparkle here = s;
            here.startSec -= static_cast<double>(a) / fs;
            clean::removeSparkles(tone, {here}, f.sparkleShare);
            for (int c = 0; c < r.channels(); ++c) {
                const auto& t = tone.channel(c);
                auto& rc = r.channel(c);
                double rt = 0.0, tt = 0.0;
                for (std::size_t i = 0; i < t.size(); ++i) { rt += rc[a + i] * t[i]; tt += t[i] * t[i]; }
                const double g = tt > 0.0 ? std::clamp(rt / tt, 0.0, 1.0) : 0.0;
                for (std::size_t i = 0; i < t.size(); ++i) { known.channel(c)[a + i] += g * t[i]; rc[a + i] -= g * t[i]; }
            }
        }
        Footprint rest = f;
        rest.sparkles.reset();
        if (!rest.any()) return known;
        // the haze floor, S sounds, fixed resonances and steady tones are looked for in what is left
        AudioBuffer zero(r.channels(), N, fs);
        AudioBuffer more = explainedChange(zero, r, rest, fs);
        for (int c = 0; c < r.channels(); ++c)
            for (std::size_t i = 0; i < N; ++i) more.channel(c)[i] += known.channel(c)[i];
        return more;
    }
    if (f.hazeAllowed) {
        // In every cell: the change, by no more than the haze rule took out of the song there (phase kept).
        const std::size_t n = f.hazeFft, hop = n / 4, bins = n / 2 + 1;
        AudioBuffer inHaze(r.channels(), N, fs);
        for (int c = 0; c < r.channels(); ++c) {
            if (static_cast<std::size_t>(c) >= f.hazeAllowed->size()) break;
            const auto& lim = (*f.hazeAllowed)[static_cast<std::size_t>(c)];
            inHaze.channel(c) = stft::transform(r.channel(c), n, hop, [&](std::size_t fr, std::vector<std::complex<double>>& X) {
                for (std::size_t k = 0; k < bins; ++k) {
                    const double a = std::abs(X[k]);
                    const double l = (fr * bins + k) < lim.size() ? static_cast<double>(lim[fr * bins + k]) : 0.0;
                    if (a > l) X[k] *= a > 0.0 ? l / a : 0.0;
                }
            });
        }
        Footprint rest = f;
        rest.hazeAllowed.reset();
        if (!rest.any()) return inHaze;
        // S sounds, fixed resonances and steady tones are looked for in what the haze rule did not take
        AudioBuffer zero(r.channels(), N, fs), remainder = r;
        for (int c = 0; c < r.channels(); ++c)
            for (std::size_t i = 0; i < N; ++i) remainder.channel(c)[i] -= inHaze.channel(c)[i];
        AudioBuffer more = explainedChange(zero, remainder, rest, fs);
        for (int c = 0; c < r.channels(); ++c)
            for (std::size_t i = 0; i < N; ++i) more.channel(c)[i] += inHaze.channel(c)[i];
        return more;
    }
    if (!f.cells.empty()) {
        // Frame fr of the transform covers samples [fr*hop - (n - hop), fr*hop + hop); it is inside when its middle is.
        const std::size_t n = 2048, hop = 512;
        std::vector<unsigned char> inside(N / hop + 8, 0);
        for (std::size_t fr = 0; fr < inside.size(); ++fr) {
            const std::ptrdiff_t mid = static_cast<std::ptrdiff_t>(fr * hop) - static_cast<std::ptrdiff_t>(n - hop) + static_cast<std::ptrdiff_t>(n / 2);
            for (const auto& [a, b] : f.cells)
                if (mid >= static_cast<std::ptrdiff_t>(a) && mid < static_cast<std::ptrdiff_t>(b)) { inside[fr] = 1; break; }
        }
        const auto k0 = static_cast<std::size_t>(std::ceil(f.cellLoHz * static_cast<double>(n) / fs));
        const auto k1 = std::min<std::size_t>(n / 2, static_cast<std::size_t>(std::floor(f.cellHiHz * static_cast<double>(n) / fs)));
        AudioBuffer inCells(r.channels(), N, fs);
        for (int c = 0; c < r.channels(); ++c)
            inCells.channel(c) = stft::transform(r.channel(c), n, hop, [&](std::size_t fr, std::vector<std::complex<double>>& X) {
                const bool in = fr < inside.size() && inside[fr];
                for (std::size_t k = 0; k <= n / 2; ++k)
                    if (!in || k < k0 || k > k1) X[k] = 0.0;
            });
        Footprint rest = f;
        rest.cells.clear();
        if (!rest.any()) return inCells;
        // the bands (fixed resonances, steady tones) are looked for in what the cells did not take
        AudioBuffer zero(r.channels(), N, fs), remainder = r;
        for (int c = 0; c < r.channels(); ++c)
            for (std::size_t i = 0; i < N; ++i) remainder.channel(c)[i] -= inCells.channel(c)[i];
        AudioBuffer more = explainedChange(zero, remainder, rest, fs);
        for (int c = 0; c < r.channels(); ++c)
            for (std::size_t i = 0; i < N; ++i) more.channel(c)[i] += inCells.channel(c)[i];
        return more;
    }
    if (!f.spans.empty()) {
        // span weight 1 inside, 0.25 ms raised-cosine edges outside
        std::vector<double> m(N, 0.0);
        const auto ramp = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(0.00025 * fs)));
        for (const auto& [a, b] : f.spans) {
            for (std::size_t i = a; i < b; ++i) m[i] = 1.0;
            for (std::size_t k = 1; k <= ramp; ++k) {
                const double w = 0.5 * (1.0 + std::cos(std::numbers::pi * static_cast<double>(k) / static_cast<double>(ramp + 1)));
                if (a >= k) m[a - k] = std::max(m[a - k], w);
                if (b - 1 + k < N) m[b - 1 + k] = std::max(m[b - 1 + k], w);
            }
        }
        for (int c = 0; c < r.channels(); ++c) {
            auto& rc = r.channel(c);
            for (std::size_t i = 0; i < N; ++i) rc[i] *= m[i];
        }
        return r;
    }
    if (f.stationary) {
        const std::size_t n = 2048, hop = 512;
        for (int c = 0; c < r.channels(); ++c) {
            // pass 1: per-bin median magnitude of the change over time
            std::vector<std::vector<float>> mags(n / 2 + 1);
            stft::forEachFrame(r.channel(c), n, hop, [&](std::size_t, const std::vector<std::complex<double>>& X) {
                for (std::size_t k = 0; k <= n / 2; ++k) mags[k].push_back(static_cast<float>(std::abs(X[k])));
            });
            std::vector<double> cap(n / 2 + 1, 0.0);
            for (std::size_t k = 0; k <= n / 2; ++k) {
                auto& m = mags[k];
                if (m.empty()) continue;
                std::nth_element(m.begin(), m.begin() + static_cast<std::ptrdiff_t>(m.size() / 2), m.end());
                cap[k] = 1.5 * m[m.size() / 2];
            }
            // pass 2: keep the steady part (magnitude capped at 1.5x the median, phase kept)
            r.channel(c) = stft::transform(r.channel(c), n, hop, [&](std::size_t, std::vector<std::complex<double>>& X) {
                for (std::size_t k = 0; k <= n / 2; ++k) {
                    const double a = std::abs(X[k]);
                    if (a > cap[k]) X[k] *= cap[k] / a;
                }
            });
        }
        return r;
    }
    if (f.diffuse && r.channels() == 2) {
        const std::size_t n = 2048, hop = 512, bins = n / 2 + 1;
        const std::size_t frames = stft::frameCount(N, n, hop);
        const auto win = stft::hannPeriodic(n);
        const stft::FftPlan plan(n);
        // pass 1: per-cell L/R coherence of the input from cross- and auto-spectra summed over +-4 frames and +-4 bins (about
        // +-43 ms at 48 kHz; a ring of 9 frames keeps memory small), quantised to 8 bits for the credit map
        const std::size_t W = 4, ringN = 2 * W + 1;
        const auto kLo = static_cast<std::size_t>(std::ceil(f.diffuseLoHz * static_cast<double>(n) / fs));
        std::vector<std::complex<double>> ringXY(ringN * bins), sumXY(bins), L(n), R(n);
        std::vector<double> ringXX(ringN * bins, 0.0), ringYY(ringN * bins, 0.0), sumXX(bins, 0.0), sumYY(bins, 0.0);
        std::vector<unsigned char> credit(frames * bins, 0);
        auto analyse = [&](std::size_t fr, std::size_t slot) {
            const std::ptrdiff_t st = static_cast<std::ptrdiff_t>(fr * hop) - static_cast<std::ptrdiff_t>(n - hop);
            for (std::size_t i = 0; i < n; ++i) {
                const std::ptrdiff_t j = st + static_cast<std::ptrdiff_t>(i);
                const bool in = j >= 0 && j < static_cast<std::ptrdiff_t>(N);
                L[i] = in ? before.channel(0)[static_cast<std::size_t>(j)] * win[i] : 0.0;
                R[i] = in ? before.channel(1)[static_cast<std::size_t>(j)] * win[i] : 0.0;
            }
            plan.forward(L);
            plan.forward(R);
            for (std::size_t k = 0; k < bins; ++k) {
                const std::size_t q = slot * bins + k;
                sumXY[k] -= ringXY[q];
                sumXX[k] -= ringXX[q];
                sumYY[k] -= ringYY[q];
                ringXY[q] = L[k] * std::conj(R[k]);
                ringXX[q] = std::norm(L[k]);
                ringYY[q] = std::norm(R[k]);
                sumXY[k] += ringXY[q];
                sumXX[k] += ringXX[q];
                sumYY[k] += ringYY[q];
            }
        };
        auto clearSlot = [&](std::size_t slot) {
            for (std::size_t k = 0; k < bins; ++k) {
                const std::size_t q = slot * bins + k;
                sumXY[k] -= ringXY[q];
                sumXX[k] -= ringXX[q];
                sumYY[k] -= ringYY[q];
                ringXY[q] = 0.0;
                ringXX[q] = 0.0;
                ringYY[q] = 0.0;
            }
        };
        for (std::size_t fr = 0; fr < frames + W; ++fr) {
            if (fr < frames) analyse(fr, fr % ringN);
            else clearSlot(fr % ringN);
            if (fr < W) continue;
            const std::size_t t = fr - W; // the ring now holds frames t-W .. t+W
            for (std::size_t k = kLo; k < bins; ++k) {
                // pooled over +-4 bins as well (as Space Reclaim itself does): 9 x 9 cells keep the estimator's own
                // floor on purely diffuse sound low (about 0.1), so diffuse cells are credited almost fully
                std::complex<double> xy = 0.0;
                double xx = 0.0, yy = 0.0;
                for (std::size_t j = k >= 4 ? k - 4 : 0; j <= std::min(bins - 1, k + 4); ++j) { xy += sumXY[j]; xx += sumXX[j]; yy += sumYY[j]; }
                const double den = std::sqrt(std::max(0.0, xx) * std::max(0.0, yy));
                const double coh = den > 0.0 ? std::min(1.0, std::abs(xy) / den) : 1.0;
                credit[t * bins + k] = static_cast<unsigned char>(std::lround(255.0 * (1.0 - coh)));
            }
        }
        // pass 2: keep the change in each cell in proportion to how diffuse the input was there
        for (int c = 0; c < 2; ++c)
            r.channel(c) = stft::transform(r.channel(c), n, hop, [&](std::size_t fr, std::vector<std::complex<double>>& X) {
                for (std::size_t k = 0; k < bins; ++k) X[k] *= fr < frames ? static_cast<double>(credit[fr * bins + k]) / 255.0 : 0.0;
            });
        return r;
    }
    if (!f.bandsHz.empty()) {
        std::size_t n = 65536;
        while (n > 4096 && N < 2 * n) n /= 2;
        const double binHz = fs / static_cast<double>(n);
        for (int c = 0; c < r.channels(); ++c)
            r.channel(c) = stft::transform(r.channel(c), n, n / 4, [&](std::size_t, std::vector<std::complex<double>>& X) {
                for (std::size_t k = 0; k <= n / 2; ++k) {
                    const double hz = static_cast<double>(k) * binHz;
                    bool in = false;
                    for (const auto& [lo, hi] : f.bandsHz) in |= hz >= lo && hz <= hi;
                    if (!in) X[k] = 0.0;
                }
            });
        return r;
    }
    for (int c = 0; c < r.channels(); ++c) std::fill(r.channel(c).begin(), r.channel(c).end(), 0.0);
    return r;
}

AudioBuffer plus(const AudioBuffer& a, const AudioBuffer& b, double sign = 1.0) {
    AudioBuffer o = a;
    for (int c = 0; c < o.channels(); ++c) {
        auto& oc = o.channel(c);
        const auto& bc = b.channel(c);
        for (std::size_t i = 0; i < oc.size(); ++i) oc[i] += sign * bc[i];
    }
    return o;
}

AudioBuffer weighted(const AudioBuffer& y, const AudioBuffer& cand, const std::vector<double>& w, double scale) {
    AudioBuffer o = y;
    for (int c = 0; c < y.channels(); ++c) {
        auto& oc = o.channel(c);
        const auto& cc = cand.channel(c);
        for (std::size_t i = 0; i < oc.size(); ++i) oc[i] += scale * w[i] * (cc[i] - oc[i]);
    }
    return o;
}

double energy(const AudioBuffer& a) {
    double e = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (double v : a.channel(c)) e += v * v;
    return e;
}

double diffEnergy(const AudioBuffer& a, const AudioBuffer& b) {
    double e = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) { const double d = a.channel(c)[i] - b.channel(c)[i]; e += d * d; }
    return e;
}

std::string fmtSec(double s) {
    char b[32];
    const int m = static_cast<int>(s / 60.0);
    std::snprintf(b, sizeof b, "%d:%05.2f", m, s - 60.0 * m);
    return b;
}

} // namespace

const char* toString(Scale s) noexcept {
    switch (s) {
    case Scale::Microscopic: return "microscopic";
    case Scale::Local: return "local";
    case Scale::Global: return "global";
    }
    return "?";
}

std::vector<double> trajectory(const std::vector<std::pair<std::size_t, std::size_t>>& events, std::size_t n, std::size_t margin,
                               std::size_t ramp, double strength) {
    std::vector<double> w(n, 0.0);
    const double g = std::clamp(strength, 0.0, 1.0);
    for (const auto& [s, e] : events) {
        const long long a = static_cast<long long>(s) - static_cast<long long>(margin);
        const long long b = static_cast<long long>(e) + static_cast<long long>(margin);
        const long long r = static_cast<long long>(ramp);
        for (long long i = std::max<long long>(0, a - r); i < std::min<long long>(static_cast<long long>(n), b + r); ++i) {
            double v = 1.0;
            if (i < a) v = 0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>(i - (a - r)) / static_cast<double>(r));
            else if (i >= b) v = 0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>((b + r) - i) / static_cast<double>(r));
            const std::size_t k = static_cast<std::size_t>(i);
            w[k] = std::max(w[k], v);
        }
    }
    if (g != 1.0)
        for (auto& v : w) v *= g;
    return w;
}

std::string sampleFingerprint(const AudioBuffer& x) {
    std::vector<std::uint8_t> bytes;
    bytes.reserve(static_cast<std::size_t>(x.channels()) * x.frames() * sizeof(double) + 16);
    const double fs = x.sampleRate();
    const auto* pf = reinterpret_cast<const std::uint8_t*>(&fs);
    bytes.insert(bytes.end(), pf, pf + sizeof fs);
    for (int c = 0; c < x.channels(); ++c) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(x.channel(c).data());
        bytes.insert(bytes.end(), p, p + x.frames() * sizeof(double));
    }
    return Sha256::hex(bytes);
}

namespace {
double slotStrengthOf(const Settings& s, const std::string& id) {
    const auto it = s.slotStrength.find(id);
    return it == s.slotStrength.end() ? 1.0 : std::clamp(it->second, 0.0, 1.0);
}

Action blankAction(const SlotInfo& info) {
    Action a;
    a.id = info.id;
    a.name = info.name;
    a.scale = info.scale;
    a.provenance = info.prov;
    a.generative = info.generative;
    a.loHz = info.loHz;
    a.hiHz = info.hiHz;
    a.change = info.change;
    a.preserve = info.preserve;
    a.estimated = info.estimated;
    return a;
}

// Fills in the regions, coverage and mean weight of an action from its trajectory, and whether there is anything to propose.
void whereItActs(Action& a, const std::vector<double>& w, double fs) {
    const std::size_t N = w.size();
    std::size_t on = 0;
    double sum = 0.0;
    bool inR = false;
    std::size_t r0 = 0;
    for (std::size_t i = 0; i < N; ++i) {
        sum += w[i];
        const bool active = w[i] > 0.0;
        on += active;
        if (active && !inR) { r0 = i; inR = true; }
        if (!active && inR) { a.regionsSec.push_back({static_cast<double>(r0) / fs, static_cast<double>(i) / fs}); inR = false; }
    }
    if (inR) a.regionsSec.push_back({static_cast<double>(r0) / fs, static_cast<double>(N) / fs});
    a.coverage = static_cast<double>(on) / static_cast<double>(N);
    a.meanWeight = sum / static_cast<double>(N);
    a.proposed = on > 0;
    if (!a.proposed) a.abstainReason = "strength is 0%";
}

// The step for the boxes the user drew. Their engine measures nothing before it runs: a box is where the user put it.
std::expected<Action, std::string> boxAction(const AudioBuffer& x, const Settings& s) {
    const SlotInfo& info = *infoFor("surgeon");
    Action a = blankAction(info);
    if (s.boxes.empty()) {
        a.abstainReason = "no box drawn: it only works where you draw one on the spectrogram";
        return a;
    }
    auto run = detectSlot("surgeon", x, s, 0);
    if (!run) return std::unexpected(run.error());
    a.detection = run->detection;
    a.engineId = run->detection.engineId;
    a.actionable = run->approved.events.size();
    std::size_t rebuild = 0;
    for (const auto& e : run->approved.events) rebuild += e.kind == "box-rebuild";
    a.detected = std::to_string(a.actionable) + " box(es) you drew: " + std::to_string(a.actionable - rebuild) + " to turn down, " + std::to_string(rebuild) + " to rebuild";
    if (a.actionable == 0) {
        a.abstainReason = "the boxes are too small or lie outside the song";
        return a;
    }
    whereItActs(a, slotTrajectory(info, run->approved, x.frames(), x.sampleRate(), s.strength * slotStrengthOf(s, "surgeon")), x.sampleRate());
    return a;
}
} // namespace

bool repairedAnything(const AudioBuffer& original, const Result& r) {
    if (std::none_of(r.stages.begin(), r.stages.end(), [](const StageOutcome& st) { return st.status.rfind("kept", 0) == 0 || st.status.rfind("backed off", 0) == 0; })) return false;
    if (!r.restored.sameShape(original)) return true;
    double change = 0.0, song = 0.0;
    for (int c = 0; c < original.channels(); ++c)
        for (std::size_t i = 0; i < original.frames(); ++i) {
            const double a = original.channel(c)[i], d = r.restored.channel(c)[i] - a;
            change += d * d;
            song += a * a;
        }
    return change > 1e-12 * song; // 120 dB under the song: rounding, not a repair
}

const OffModule* offModule(const std::string& id) noexcept {
    for (const auto& m : kOffModules)
        if (id == m.id) return &m;
    return nullptr;
}

std::expected<Plan, std::string> analyze(const AudioBuffer& xRaw, const Settings& s) {
    const FiniteInput finite(xRaw); // NaN / Inf read as silence (the fingerprint is of the cleaned samples, as in execute)
    const AudioBuffer& x = finite.get();
    if (x.channels() < 1 || x.frames() == 0) return std::unexpected("Continuum: empty audio");
    for (const auto& id : s.skip)
        if (!infoFor(id)) return std::unexpected("Continuum: unknown slot '" + id + "' (use " + std::string("declip, declick, decrackle, dethump, dropout, hum, alias, comb, surgeon, denoise, dereverb, transient, defizz, spectral, warble, stereo, air, glue)"));
    if (!(s.strength >= 0.0 && s.strength <= 1.0)) return std::unexpected("Continuum: strength must be 0-100%");
    for (const auto& [id, v] : s.slotStrength) {
        if (!infoFor(id)) return std::unexpected("Continuum: unknown slot '" + id + "' in the per-module strengths");
        if (!(v >= 0.0 && v <= 1.0)) return std::unexpected("Continuum: module strength must be 0-100% (" + id + ")");
    }
    Plan p;
    p.sourceFingerprint = sampleFingerprint(x);
    p.seconds = x.durationSeconds();
    p.sampleRate = x.sampleRate();
    p.channels = x.channels();
    p.profile = s.dna.profile;
    // Every engine looks at the same untouched song, so they all search side by side (as many as fit in memory); the plan is put together
    // afterwards, in the order of the chain.
    const auto searches = [&](const std::string& id) {
        return !(s.skip.count(id) || id == "surgeon" || (id == "dereverb" && !s.allowReverbReduction) || (id == "transient" && !s.allowTransientRepair) ||
                 (id == "glue" && !s.allowGlue));
    };
    std::vector<std::string> slots; // that search, the longest first
    for (const char* id : kSlots)
        if (searches(id)) slots.push_back(id);
    std::stable_sort(slots.begin(), slots.end(), [](const std::string& a, const std::string& b) { return searchCost(a) > searchCost(b); });
    std::vector<double> cost{kDnaCost};
    for (const auto& id : slots) cost.push_back(searchCost(id));
    std::expected<dna::MusicalDna, std::string> dnaRes = std::unexpected("not measured");
    std::vector<std::expected<SlotRun, std::string>> found(slots.size());
    const std::size_t dnaHop = dna::frameHop(x.sampleRate());
    par::forEach(cost, [&](std::size_t i) {
        if (i == 0) dnaRes = dna::MusicalDna::analyze(x, s.dna);
        else found[i - 1] = detectSlot(slots[i - 1], x, s, dnaHop);
    }, par::fitting(6.0 * songBytes(x)));
    if (!dnaRes) return std::unexpected(dnaRes.error());
    const auto& D = *dnaRes;
    p.dnaSummary = D.summary();
    p.protection = D.mask();
    p.corruption = p.protection;
    std::fill(p.corruption.p.begin(), p.corruption.p.end(), 0.0f);
    const auto bands = dna::thirdOctaveBands(x.sampleRate());
    const std::size_t T = p.protection.frames, NB = p.protection.bands, hop = p.protection.hop;
    const std::size_t N = x.frames();
    const double fs = x.sampleRate();

    for (const char* id : kSlots) {
        const SlotInfo& info = *infoFor(id);
        Action a = blankAction(info);
        if (s.skip.count(id)) {
            a.abstainReason = "switched off by you";
            p.actions.push_back(std::move(a));
            continue;
        }
        if (id == std::string("surgeon")) { // not in the corruption map: that shows what the engines found, not what you drew
            auto drawn = boxAction(x, s);
            if (!drawn) return std::unexpected(drawn.error());
            p.actions.push_back(std::move(*drawn));
            continue;
        }
        if (id == std::string("dereverb") && !s.allowReverbReduction) {
            a.abstainReason = "off unless you switch it on: reverb in a mix is usually meant to be there";
            p.actions.push_back(std::move(a));
            continue;
        }
        if (id == std::string("transient") && !s.allowTransientRepair) {
            a.abstainReason = "off unless you switch it on: new, not yet judged by ear on real songs";
            p.actions.push_back(std::move(a));
            continue;
        }
        if (id == std::string("glue") && !s.allowGlue) {
            a.abstainReason = "off unless you switch it on: a mastering-style finish, not a repair";
            p.actions.push_back(std::move(a));
            continue;
        }
        auto& run = found[static_cast<std::size_t>(std::find(slots.begin(), slots.end(), id) - slots.begin())];
        if (!run) return std::unexpected(run.error());
        a.detection = run->detection;
        a.engineId = run->detection.engineId;
        a.actionable = run->approved.events.size();
        std::ostringstream det;
        det << run->detection.events.size() << " finding(s), " << a.actionable << " to repair";
        if (id == std::string("spectral")) {
            char cb[64];
            std::snprintf(cb, sizeof cb, " (regions; change %.1f dB re song)", run->detection.diagnostics["change_db_re_song"]);
            det << cb;
        }
        a.detected = det.str();
        if (a.actionable == 0) {
            a.abstainReason = run->detection.events.empty() ? "nothing found" : "only report-only or protected findings";
            p.actions.push_back(std::move(a));
            continue;
        }
        if (info.generative && !s.allowGenerative) {
            a.abstainReason = "generative (synthesises new content): not proposed unless generative reconstruction is allowed";
            p.actions.push_back(std::move(a));
            continue;
        }
        const auto w = slotTrajectory(info, run->approved, N, fs, s.strength * slotStrengthOf(s, id));
        whereItActs(a, w, fs);
        // Corruption map: the action's frame weights over its band (hum: each tone's own third-octave).
        const auto fw = frameMax(w, T, hop);
        std::vector<unsigned char> inBand(NB, 0);
        if (id == std::string("hum")) {
            for (const auto& e : run->approved.events) {
                const double f = e.peakScore;
                for (std::size_t b = 0; b < NB; ++b)
                    if (f >= bands[b].loHz && f < bands[b].hiHz) inBand[b] = 1;
            }
        } else {
            for (std::size_t b = 0; b < NB; ++b)
                inBand[b] = (bands[b].hiHz > info.loHz && (info.hiHz <= 0.0 || bands[b].loHz < info.hiHz)) ? 1 : 0;
        }
        for (std::size_t t = 0; t < T; ++t)
            if (fw[t] > 0.0f)
                for (std::size_t b = 0; b < NB; ++b)
                    if (inBand[b]) p.corruption.p[t * NB + b] = std::max(p.corruption.p[t * NB + b], fw[t]);
        p.actions.push_back(std::move(a));
    }
    p.confidence = p.corruption;
    for (std::size_t i = 0; i < p.confidence.p.size(); ++i) p.confidence.p[i] = p.corruption.p[i] * (1.0f - p.protection.p[i]);
    std::size_t proposed = 0;
    for (const auto& a : p.actions) proposed += a.proposed;
    if (proposed == 0) p.notes.push_back("No engine found anything to repair: the right decision is to leave the song as it is.");
    p.notes.push_back("Nothing has been changed by the scan. Only approved actions run.");
    return p;
}

std::expected<void, std::string> replanBoxes(Plan& p, const AudioBuffer& xRaw, const Settings& s) {
    const FiniteInput finite(xRaw);
    const AudioBuffer& x = finite.get();
    if (x.frames() == 0 || x.channels() != p.channels || x.sampleRate() != p.sampleRate || x.durationSeconds() != p.seconds)
        return std::unexpected("Continuum: the plan was made for different audio");
    for (auto& a : p.actions) {
        if (a.id != "surgeon") continue;
        if (s.skip.count("surgeon")) return {};
        auto drawn = boxAction(x, s);
        if (!drawn) return std::unexpected(drawn.error());
        drawn->approved = a.approved && drawn->proposed;
        a = std::move(*drawn);
        return {};
    }
    return std::unexpected("Continuum: this plan has no Spectral Surgeon step");
}

std::expected<void, std::string> approve(Plan& p, const std::string& which) {
    if (which == "all") {
        for (auto& a : p.actions) a.approved = a.proposed;
        return {};
    }
    std::stringstream ss(which);
    for (std::string id; std::getline(ss, id, ',');) {
        if (id.empty()) continue;
        bool found = false;
        for (auto& a : p.actions)
            if (a.id == id) {
                found = true;
                if (!a.proposed) return std::unexpected("action '" + id + "' was not proposed (" + a.abstainReason + ")");
                a.approved = true;
            }
        if (const auto* off = offModule(id); off && !found) return std::unexpected(std::string(off->name) + " is off in this version. " + off->why);
        if (!found) return std::unexpected("unknown action '" + id + "'");
    }
    return {};
}

std::expected<Result, std::string> execute(const AudioBuffer& xRaw, const Plan& plan, const Settings& s) {
    const FiniteInput finite(xRaw);
    const AudioBuffer& x = finite.get();
    if (sampleFingerprint(x) != plan.sourceFingerprint) return std::unexpected("Continuum: the plan was made for different audio");
    std::size_t approved = 0;
    for (const auto& a : plan.actions) approved += a.approved;
    if (approved == 0) return std::unexpected("Continuum: nothing approved (analysis only: the song was not changed)");
    for (const auto& [id, v] : s.slotStrength)
        if (!(v >= 0.0 && v <= 1.0)) return std::unexpected("Continuum: module strength must be 0-100% (" + id + ")");
    // what every part of the work is worth, for the progress count
    double whole = kDnaCost + kFinalCost;
    for (const auto& a : plan.actions)
        if (a.approved) whole += searchCost(a.id) + kJudgeCost;
    std::expected<dna::MusicalDna, std::string> dnaRes = std::unexpected("not measured");
    {
        const par::Share part(kDnaCost / whole);
        dnaRes = dna::MusicalDna::analyze(x, s.dna);
    }
    if (!dnaRes) return std::unexpected(dnaRes.error());
    const auto& D = *dnaRes;
    const std::size_t hop = D.mask().hop, T = D.mask().frames, N = x.frames();
    const double fs = x.sampleRate();
    const double songE = std::max(energy(x), 1e-30);

    Result R;
    R.ledger.emplace(x);
    std::optional<budget::CorrectionBudget> bud;
    if (s.budget != budget::Level::Off) bud.emplace(x, s.budgetLimits ? *s.budgetLimits : budget::Limits::forLevel(s.budget));
    R.budgetOn = bud.has_value();
    // A try passes when the Musical DNA is kept AND the cumulative correction budget is not exceeded.
    budget::HzRanges allowed; // per stage: the narrow defect lines it is allowed to remove (hum and steady tones)
    // Explained (footprint) change of every kept stage so far: the guards judge  song + explained  = the original plus
    // only the collateral changes (see Footprint).
    AudioBuffer explained = x;
    for (int c = 0; c < explained.channels(); ++c) std::fill(explained.channel(c).begin(), explained.channel(c).end(), 0.0);
    bool anyExplained = false;
    Footprint fp;          // the current stage's footprint
    double fullRatio = 0.0; // the current try's full-change DNA ratio (when a footprint is used)
    auto judge = [&](const std::string& id, const AudioBuffer& before, const AudioBuffer& cand, dna::Verdict& v, budget::StageReport& br) {
        if (!fp.any()) {
            // judged like before, on the collateral view (the earlier stages' credited repairs taken out)
            const AudioBuffer beforeView = plus(before, explained, -1.0);
            const AudioBuffer candView = plus(cand, explained, -1.0);
            par::together({[&] { v = D.evaluate(candView); }, [&] { if (bud) br = bud->evaluateStage(id, beforeView, candView, allowed); }});
            return v.pass && (!bud || br.report.pass);
        }
        const AudioBuffer stageExplained = explainedChange(before, cand, fp, fs);
        // collateral view: what the song would be if only the out-of-footprint part of every kept stage had happened
        const AudioBuffer beforeView = plus(before, explained, -1.0);
        const AudioBuffer candView = plus(plus(cand, explained, -1.0), stageExplained, -1.0);
        dna::Verdict full;
        par::together({[&] { v = D.evaluate(candView); }, [&] { full = D.evaluate(cand); }, [&] { if (bud) br = bud->evaluateStage(id, beforeView, candView, allowed); }});
        // a stereo fix changes the stereo picture by design: its own stereo criteria do not count toward the slack
        fullRatio = 0.0;
        for (const auto& c : full.criteria)
            if (c.applicable && c.limit > 0.0 && !(id == "stereo" && c.id.rfind("stereo", 0) == 0)) fullRatio = std::max(fullRatio, c.measured / c.limit);
        return v.pass && (!bud || br.report.pass);
    };
    AudioBuffer y = x;
    std::optional<AudioBuffer> beforeFinish; // the restoration before the Glue Bus finish (repairs are judged on it)
    for (const auto& a : plan.actions) {
        StageOutcome st;
        st.id = a.id;
        st.name = a.name;
        if (!a.approved) {
            st.status = a.proposed ? "skipped: not approved" : "not proposed (" + a.abstainReason + ")";
            R.stages.push_back(std::move(st));
            continue;
        }
        const par::Share stagePart((searchCost(a.id) + kJudgeCost) / whole);
        const SlotInfo& info = *infoFor(a.id);
        // Re-evaluate on the current audio: earlier stages may have removed what this engine found.
        std::expected<SlotRun, std::string> run = std::unexpected("not searched");
        {
            const par::Share searchPart(searchCost(a.id) / (searchCost(a.id) + kJudgeCost));
            run = detectSlot(a.id, y, s, hop);
        }
        if (!run) return std::unexpected(run.error());
        st.eventsAtRun = run->approved.events.size();
        if (st.eventsAtRun == 0) {
            st.status = "nothing left to repair after the earlier stages";
            R.stages.push_back(std::move(st));
            continue;
        }
        auto cand = processSlot(a.id, y, *run, s);
        if (!cand) return std::unexpected(cand.error());
        auto w = slotTrajectory(info, run->approved, N, fs, s.strength * slotStrengthOf(s, a.id));
        // Stereo fixes (polarity flip, inter-channel delay, out-of-phase bass) are all-or-nothing: half a polarity flip
        // cancels the channel, half a delay fix comb-filters it. So the stage is applied whole or not at all: no
        // partial weight, no protected-region crossfade, no back-off (v1.3.1, QA harness finding).
        // Comb Guard's inverse comb is the same kind of exact undo: a partial blend of it with the input is a comb again.
        const bool wholeOnly = a.id == "stereo" || a.id == "comb";
        if (wholeOnly) {
            const bool on = std::any_of(w.begin(), w.end(), [](double v) { return v > 0.0; });
            std::fill(w.begin(), w.end(), on ? 1.0 : 0.0);
        }
        st.frameWeight = frameMax(w, T, hop);
        allowed.clear();
        if (a.id == "hum")
            for (const auto& e : run->approved.events)
                if (e.peakScore > 0.0) allowed.push_back({e.peakScore - 30.0, e.peakScore + 30.0}); // the fitted line +- the budget's main lobe
        // Try: full trajectory; protected regions restored; backed off. Judged cumulatively against the original.
        fp = (a.id == "glue") ? Footprint{} : footprintFor(a.id, run->approved, N, fs);
        if (a.id == "spectral" && run->hazeFloor && run->hazeCutDb > 0.0) {
            // A haze floor that was found in the gaps of the song and turned down: what that rule took out of each
            // cell is the repair. Everything else the spectral stages did is judged as before.
            fp.hazeAllowed = hazeAllowance(y, *run->hazeFloor, run->hazeCutDb);
            fp.hazeFft = run->hazeFloor->fftSize;
        }
        if (a.id == "spectral" && run->sparkles) {
            // Metallic shimmer that was subtracted sparkle by sparkle: those tones are the repair, nothing else
            fp.sparkles = run->sparkles;
            fp.sparkleShare = run->sparkleShare;
        }
        if (a.id == "spectral" && !run->sibilantSpans.empty()) {
            // S sounds that stood over the de-esser's line and were turned down to it: the change inside them, in the
            // band the de-esser works in, is the repair
            fp.cells = run->sibilantSpans;
            fp.cellLoHz = 4000.0;
            fp.cellHiHz = 13000.0;
        }
        fullRatio = 0.0;
        AudioBuffer tryOut = weighted(y, *cand, w, 1.0);
        const double proposedE = diffEnergy(tryOut, y); // what the engine proposed, before any guard
        dna::Verdict v;
        budget::StageReport br;
        st.judged = true;
        st.budgetJudged = bud.has_value();
        if (a.id == "glue") {
            // A finish the user asked for: it changes dynamics on purpose, so the DNA and budget results are reported
            // (in the stage verdict) but never used to reject or back it off. Not charged to the repair budget.
            v = D.evaluate(plus(tryOut, explained, -1.0));
            if (bud) br = bud->evaluateStage(a.id, plus(y, explained, -1.0), plus(tryOut, explained, -1.0), allowed);
            st.verdict = v;
            st.budget = br;
            st.changeDbReSong = toDb(diffEnergy(tryOut, y) / songE);
            st.status = std::string("applied (a finish, not a repair; Musical DNA ") + (v.pass ? "kept" : "reports a dynamics change") + ")";
            std::vector<std::pair<std::string, double>> gp{{"strength", s.strength}, {"glue_amount_db", s.glueAmountDb}};
            auto addedG = R.ledger->addStage(a.id, a.name, "cw.glue", "continuum-1.0", a.provenance, gp, y, tryOut);
            if (!addedG) return std::unexpected(addedG.error());
            beforeFinish = y;
            y = std::move(tryOut);
            R.stages.push_back(std::move(st));
            continue;
        }
        bool ok = judge(a.id, y, tryOut, v, br);
        if (!ok && !wholeOnly) {
            auto masked = dna::applyProtection(y, tryOut, D.mask());
            if (!masked) return std::unexpected(masked.error());
            const AudioBuffer full = std::move(*masked);
            dna::Verdict vm;
            budget::StageReport bm;
            if (judge(a.id, y, full, vm, bm)) {
                tryOut = full;
                v = vm;
                br = bm;
                ok = true;
                st.masked = true;
            } else {
                v = vm;
                br = bm;
                for (double k : {0.7, 0.5, 0.35, 0.25}) {
                    AudioBuffer b = weighted(y, full, std::vector<double>(N, 1.0), k);
                    dna::Verdict vb;
                    budget::StageReport bb;
                    const bool okb = judge(a.id, y, b, vb, bb);
                    v = vb;
                    br = bb;
                    if (okb) {
                        tryOut = std::move(b);
                        ok = true;
                        st.masked = true;
                        st.weightScale = k;
                        break;
                    }
                }
            }
        }
        st.verdict = v;
        st.budget = br;
        if (!ok) {
            const bool dnaFail = !v.pass;
            st.status = dnaFail ? "rejected and skipped: it damaged the music at every strength (" + std::string(v.worstId) + ")"
                                : "rejected and skipped: it went over the correction budget at every strength (" + br.report.worstId + ")";
            R.rejected.push_back(a.id + (dnaFail ? ": failed the Musical DNA check" : ": went over the correction budget"));
            R.stages.push_back(std::move(st));
            continue;
        }
        if (bud) bud->commit(br.charge);
        if (a.id == "spectral") R.budgetBasis.sSounds = run->sibilantSpans;
        const double keptE = diffEnergy(tryOut, y);
        st.changeDbReSong = toDb(keptE / songE);
        st.keptShare = proposedE > 0.0 ? std::min(1.0, std::sqrt(keptE / proposedE)) : 1.0; // by level (RMS), like a strength
        char b[320];
        if (st.weightScale < 1.0) std::snprintf(b, sizeof b, "kept, protected regions restored, backed off to %.0f%%", 100.0 * st.weightScale);
        else std::snprintf(b, sizeof b, "%s", st.masked ? "kept, protected regions restored" : "kept");
        st.status = b;
        // Say how much of the repair the guards left, so a stage the guards all but cancelled never reads as done.
        if (st.masked) {
            std::snprintf(b, sizeof b, "; about %.0f%% of the proposed change remains%s", 100.0 * st.keptShare,
                          st.keptShare < 0.1 ? " (the Musical DNA / budget guards kept almost none of this repair)" : "");
            st.status += b;
        }
        if (fp.any()) {
            const AudioBuffer ex = explainedChange(y, tryOut, fp, fs);
            const double exE = energy(ex);
            explained = plus(explained, ex);
            anyExplained = true;
            st.footprintShare = keptE > 0.0 ? std::min(1.0, exE / keptE) : 0.0;
            std::snprintf(b, sizeof b, "; %.0f%% of its change is inside the defect it found (credited), the rest was judged by the guards (the full change measures %.1fx the Musical DNA limits against the damaged original)",
                          100.0 * st.footprintShare, fullRatio);
            st.status += b;
        }
        if (a.id == "spectral") st.status += fixedResonanceSummary(run->approved, st.weightScale);
        if (a.id == "surgeon") { // what was done in each box
            for (std::size_t i = 0; i < run->notes.size() && i < 8; ++i) st.status += "; " + run->notes[i];
            if (run->notes.size() > 8) st.status += "; and " + std::to_string(run->notes.size() - 8) + " more";
        }
        std::vector<std::pair<std::string, double>> params{{"events", static_cast<double>(st.eventsAtRun)}, {"strength", s.strength},
                                                           {"back_off", st.weightScale}, {"protected_regions_restored", st.masked ? 1.0 : 0.0}};
        auto added = R.ledger->addStage(a.id, a.name, run->detection.engineId.empty() ? a.id : run->detection.engineId, "continuum-1.0",
                                        a.provenance, params, y, tryOut);
        if (!added) return std::unexpected(added.error());
        y = std::move(tryOut);
        R.stages.push_back(std::move(st));
    }
    R.restored = std::move(y);
    // The final Musical DNA verdict and budget judge the REPAIRS; a Glue Bus finish is reported on its own stage line.
    // (the repairs' credited footprint changes are taken out: the final guards judge the collateral changes)
    const AudioBuffer judgedSong = plus(beforeFinish ? *beforeFinish : R.restored, explained, -1.0);
    R.explainedDbReSong = toDb(std::max(energy(explained), 1e-300) / songE);
    // Everything done on purpose, the finish too, goes into the budget's basis: the validation then measures by the same rule.
    if (bud) { R.budgetBasis.limits = bud->limits(); R.budgetBasis.history = bud->history(); }
    if (beforeFinish) explained = plus(R.restored, judgedSong, -1.0);
    if (anyExplained || beforeFinish) R.budgetBasis.onPurpose = std::move(explained);
    R.dnaSettings = s.dna;
    par::together({[&] {
                       auto judged = dna::judge(D, R.restored, R.budgetBasis.onPurpose);
                       R.finalVerdict = std::move(judged.counted);
                       R.dnaNote = std::move(judged.note);
                   },
                   [&] { R.verification = R.ledger->verify(); },
                   [&] {
                       if (!bud) return;
                       auto spent = budget::spend(x, R.restored, R.budgetBasis);
                       R.finalBudget = std::move(spent.counted);
                       R.wholeBudget = std::move(spent.whole);
                       R.budgetNote = std::move(spent.note);
                   },
                   [&] { R.overlaps = budget::findOverlaps(*R.ledger); }});
    return R;
}

// ------------------------------------------------------------------ reports

std::string toPlainText(const Plan& p) {
    std::ostringstream o;
    char b[400];
    std::snprintf(b, sizeof b, "HEM CONTINUUM RESTORATION PLAN (%.1f s, %d ch, %.0f Hz, %s profile)\nsource fingerprint %s...\n", p.seconds, p.channels,
                  p.sampleRate, dna::toString(p.profile), p.sourceFingerprint.substr(0, 16).c_str());
    o << b;
    std::size_t k = 0;
    for (const auto& a : p.actions) {
        ++k;
        if (!a.proposed) {
            o << "  " << k << ". " << a.name << ": no action (" << a.abstainReason << ")" << (a.detected.empty() ? "" : ". " + a.detected) << "\n";
            continue;
        }
        std::snprintf(b, sizeof b, "  %zu. %s [%s, %s scale, class %c]%s\n", k, a.name.c_str(), a.id.c_str(), toString(a.scale),
                      residual::toLetter(a.provenance), a.approved ? "  APPROVED" : "  (waiting for approval)");
        o << b;
        o << "     found: " << a.detected << "\n";
        std::snprintf(b, sizeof b, "     where: %.1f%% of the song, %zu region(s), mean strength %.1f%%", 100.0 * a.coverage, a.regionsSec.size(), 100.0 * a.meanWeight);
        o << b;
        for (std::size_t i = 0; i < a.regionsSec.size() && i < 6; ++i) o << (i ? ", " : ": ") << fmtSec(a.regionsSec[i].first) << "-" << fmtSec(a.regionsSec[i].second);
        if (a.regionsSec.size() > 6) o << ", ...";
        o << "\n     changes: " << a.change << "\n     keeps: " << a.preserve << "\n     estimated or synthesised: " << a.estimated << "\n";
    }
    double cov = 0.0, conf = 0.0;
    for (float v : p.corruption.p) cov += v > 0.0f;
    for (float v : p.confidence.p) conf += v;
    if (!p.corruption.p.empty()) {
        std::snprintf(b, sizeof b, "Maps: suspected corruption in %.1f%% of the time-frequency map; musical protection covers %.1f%%; safe-to-correct weight %.1f%%.\n",
                      100.0 * cov / static_cast<double>(p.corruption.p.size()), 100.0 * p.protection.coverage(), 100.0 * conf / static_cast<double>(p.confidence.p.size()));
        o << b;
    }
    for (const auto& n : p.notes) o << n << "\n";
    return o.str();
}

std::string toJson(const Plan& p) {
    std::ostringstream o;
    o << "{\"fingerprint\":\"" << p.sourceFingerprint << "\",\"seconds\":" << p.seconds << ",\"profile\":\"" << dna::toString(p.profile) << "\",\"actions\":[";
    for (std::size_t i = 0; i < p.actions.size(); ++i) {
        const auto& a = p.actions[i];
        if (i) o << ",";
        o << "{\"id\":\"" << a.id << "\",\"scale\":\"" << toString(a.scale) << "\",\"class\":\"" << residual::toLetter(a.provenance)
          << "\",\"proposed\":" << (a.proposed ? "true" : "false") << ",\"approved\":" << (a.approved ? "true" : "false")
          << ",\"findings\":" << a.detection.events.size() << ",\"actionable\":" << a.actionable << ",\"coverage\":" << a.coverage
          << ",\"meanWeight\":" << a.meanWeight << ",\"regions\":[";
        for (std::size_t r = 0; r < a.regionsSec.size(); ++r) o << (r ? "," : "") << "[" << a.regionsSec[r].first << "," << a.regionsSec[r].second << "]";
        o << "],\"abstain\":\"" << a.abstainReason << "\"}";
    }
    o << "],\"dna\":" << dna::toJson(p.dnaSummary, p.profile) << "}";
    return o.str();
}

std::string toPlainText(const Result& r) {
    std::ostringstream o;
    o << "HEM CONTINUUM RESTORATION\n";
    for (const auto& s : r.stages) {
        o << "  " << s.name << ": " << s.status;
        if (s.changeDbReSong > -399.0) {
            char b[80];
            std::snprintf(b, sizeof b, " (%zu events, change %.1f dB re song)", s.eventsAtRun, s.changeDbReSong);
            o << b;
        }
        o << "\n";
    }
    if (!r.rejected.empty()) {
        o << "Skipped (rejected by the guards; the song was left as it was before each of them, later stages still ran):";
        for (std::size_t i = 0; i < r.rejected.size(); ++i) o << (i ? "; " : " ") << r.rejected[i];
        o << "\n";
    }
    o << "Final check against the original: " << r.finalVerdict.text << "\n";
    if (!r.dnaNote.empty()) o << "  " << r.dnaNote << "\n";
    o << "Residual check: " << r.verification.text << "\n";
    if (r.budgetOn) o << "Correction budget against the untouched original: " << budget::toPlainText(r.finalBudget);
    if (r.budgetOn && !r.budgetNote.empty()) o << "  " << r.budgetNote << "\n";
    for (const auto& f : r.overlaps) o << "Overlap: " << f.text << "\n";
    return o.str();
}

std::string toJson(const Result& r) {
    std::ostringstream o;
    o << "{\"rejected\":[";
    for (std::size_t i = 0; i < r.rejected.size(); ++i) o << (i ? "," : "") << "\"" << r.rejected[i] << "\"";
    o << "],\"stages\":[";
    for (std::size_t i = 0; i < r.stages.size(); ++i) {
        const auto& s = r.stages[i];
        if (i) o << ",";
        o << "{\"id\":\"" << s.id << "\",\"status\":\"" << s.status << "\",\"events\":" << s.eventsAtRun << ",\"backOff\":" << s.weightScale << ",\"keptShare\":" << s.keptShare
          << ",\"masked\":" << (s.masked ? "true" : "false") << ",\"changeDb\":" << (s.changeDbReSong > -399.0 ? s.changeDbReSong : -400.0);
        if (s.judged) o << ",\"verdict\":" << dna::toJson(s.verdict);
        if (s.budgetJudged) o << ",\"budget\":" << budget::toJson(s.budget.report);
        o << "}";
    }
    o << "],\"final\":" << dna::toJson(r.finalVerdict);
    if (!r.dnaNote.empty()) o << ",\"finalNote\":\"" << r.dnaNote << "\"";
    o << ",\"verified\":" << (r.verification.pass ? "true" : "false");
    if (r.budgetOn) o << ",\"budget\":" << budget::toJson(r.finalBudget);
    if (r.budgetOn && !r.budgetNote.empty()) o << ",\"budgetNote\":\"" << r.budgetNote << "\",\"budgetWhole\":" << budget::toJson(r.wholeBudget);
    o << ",\"overlaps\":[";
    for (std::size_t i = 0; i < r.overlaps.size(); ++i)
        o << (i ? "," : "") << "{\"stageA\":\"" << r.overlaps[i].idA << "\",\"stageB\":\"" << r.overlaps[i].idB << "\",\"repeatedShare\":"
          << r.overlaps[i].repeatedShare << ",\"beneficial\":" << (r.overlaps[i].beneficial ? "true" : "false") << "}";
    o << "]}";
    return o.str();
}

} // namespace cw::continuum
