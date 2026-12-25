#include "core/diagnostics/Diagnostics.h"

#include "core/preservation/MusicalDna.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <sstream>

namespace cw::diagnostics {

namespace {

struct Cue {
    const char* words;
    double weight;
};

struct Lexicon {
    Symptom symptom;
    std::vector<Cue> cues;
};

// Offline terminology table. Cues are matched as lower-case substrings of the description, so "metallic" also
// matches "metallicy" and "clicking" matches "click". Weights only order the symptoms.
const std::vector<Lexicon>& lexicon() {
    static const std::vector<Lexicon> L = {
        {Symptom::Metallic, {{"metallic", 2}, {"metal", 1}, {"robot", 2}, {"tinny", 2}, {"phasey", 2}, {"phasing", 2}, {"flang", 2},
                             {"swirl", 2}, {"warbl", 1}, {"chorus", 1}, {"ringing", 1}, {"shimmer", 2}, {"digital", 1},
                             {"artifact", 1}, {"artefact", 1}, {"glassy", 1}, {"autotune", 1}, {"vocoder", 2}, {"comb", 2}}},
        {Symptom::Underwater, {{"underwater", 3}, {"under water", 3}, {"muffled", 2}, {"muffle", 2}, {"behind a wall", 3},
                               {"in a box", 2}, {"wet", 1}, {"washed", 2}, {"blurry", 2}, {"smear", 2}, {"murky", 2},
                               {"through a pillow", 3}, {"far away", 1}, {"distant", 1}, {"cloudy", 2}, {"hazy", 2},
                               {"reverb", 3}, {"echo", 2}, {"roomy", 2}, {"in a cave", 3}, {"cathedral", 2}, {"bathroom", 2}}},
        {Symptom::Static, {{"static", 3}, {"hiss", 3}, {"noise", 2}, {"noisy", 2}, {"crackl", 2}, {"fuzz", 2}, {"sizzl", 2},
                           {"white noise", 3}, {"tape", 1}, {"vinyl", 1}, {"background", 1}, {"radio", 1}}},
        {Symptom::Clicks, {{"click", 3}, {"pop", 3}, {"tick", 2}, {"glitch", 2}, {"snap", 1}, {"skip", 1}, {"stutter", 1},
                           {"crack", 1}, {"thump", 2}, {"knock", 1}, {"blip", 2}, {"dropout", 3}, {"drop-out", 3}, {"drops out", 3}, {"cuts out", 3}}},
        {Symptom::ArtificialCymbals, {{"cymbal", 3}, {"hi-hat", 3}, {"hihat", 3}, {"hi hat", 3}, {"hats", 1}, {"splash", 1},
                                      {"crash", 1}, {"ride", 1}, {"shaker", 2}, {"fizzy", 2}, {"fizz", 2}}},
        {Symptom::TooMuchAir, {{"too much air", 4}, {"airy", 2}, {"breathy", 2}, {"breath", 1}, {"sibilan", 3}, {"esses", 3},
                               {" s sound", 3}, {"the s sounds", 3}, {"harsh", 2}, {"piercing", 2}, {"sharp", 1}, {"lisp", 2}, {"spitty", 2}}},
        {Symptom::LostAir, {{"lost its air", 4}, {"lost the air", 4}, {"no air", 3}, {"lost air", 4}, {"dull", 2}, {"dark", 1},
                            {"no sparkle", 3}, {"no top", 3}, {"lost the top", 3}, {"no highs", 3}, {"flat", 1}, {"lifeless", 2},
                            {"low quality", 1}, {"mp3", 1}, {"compressed", 1}}},
        {Symptom::UnnaturalVoice, {{"voice", 1}, {"vocal", 1}, {"singer", 1}, {"not natural", 3}, {"not sound natural", 3}, {"n't sound natural", 3}, {"unnatural", 3}, {"fake", 2},
                                   {"artificial", 2}, {"not human", 3}, {"robotic", 2}, {"wobbl", 2}, {"auto-tune", 2},
                                   {"warble", 2}, {"weird", 1}, {"plastic", 2}}},
        {Symptom::DistortedBass, {{"bass", 2}, {"808", 3}, {"sub", 1}, {"low end", 2}, {"kick", 1}, {"boom", 1}, {"fart", 2},
                                  {"flubby", 2}, {"woofy", 2}}},
        {Symptom::StrangeStereo, {{"stereo", 3}, {"one side", 3}, {"left", 1}, {"right", 1}, {"mono", 2}, {"hollow", 2},
                                  {"out of phase", 3}, {"phase", 1}, {"wide", 1}, {"narrow", 1}, {"inside my head", 2},
                                  {"lopsided", 2}, {"panning", 2}, {"headphones", 1}}},
        {Symptom::HumBuzz, {{"hum", 3}, {"buzz", 3}, {"whine", 3}, {"drone", 2}, {"tone", 1}, {"ringing", 1}, {"beep", 2},
                            {"electrical", 2}, {"ground", 1}, {"60 cycle", 3}, {"50 cycle", 3}}},
        {Symptom::Distortion, {{"distort", 3}, {"clipp", 3}, {"crunch", 2}, {"overdrive", 2}, {"broken up", 2},
                               {"too loud", 1}, {"squash", 1}, {"crackly", 1}, {"blown", 2}}},
    };
    return L;
}

std::string lower(const std::string& s) {
    std::string o = s;
    for (char& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

bool contains(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }

const continuum::Action* actionOf(const continuum::Plan& p, const std::string& slot) {
    for (const auto& a : p.actions)
        if (a.id == slot) return &a;
    return nullptr;
}

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::string timeOf(double sec) {
    const int m = static_cast<int>(sec / 60.0);
    return std::to_string(m) + ":" + fmt("%04.1f", sec - 60.0 * m);
}

bool softKind(const std::string& k) {
    return k == "noise-floor-unconfirmed" || k == "fizz-unconfirmed" || k == "steady-tone-masked" || k == "zc-tick" || k == "long-transient";
}

double diag(const continuum::Action& a, const std::string& key) {
    auto it = a.detection.diagnostics.find(key);
    return it == a.detection.diagnostics.end() ? std::nan("") : it->second;
}

// Measured evidence for one slot, only from the scan. Returns (verdict, evidence, confidence).
struct Measured {
    Verdict verdict = Verdict::NotFound;
    std::string evidence;
    double confidence = 0.0;
};

Measured measure(const continuum::Action& a, double sampleRate, const std::string& hypothesisId) {
    Measured m;
    std::map<std::string, std::size_t> kinds;
    double confSum = 0.0;
    std::size_t confN = 0;
    std::vector<std::pair<double, double>> where; // (seconds, score)
    for (const auto& e : a.detection.events) {
        ++kinds[e.kind];
        if (!softKind(e.kind) && e.kind != "protected-transient") {
            confSum += e.confidence;
            ++confN;
            where.push_back({static_cast<double>(e.start) / sampleRate, e.peakScore});
        }
    }
    std::ostringstream ev;
    if (a.id == "spectral") {
        const double ch = diag(a, "change_db_re_song");
        if (std::isfinite(ch)) {
            ev << "the haze / sibilance / resonance stage would change the song by " << fmt("%.1f", ch) << " dB relative to the song, in "
               << static_cast<std::size_t>(diag(a, "regions")) << " region(s)";
            m.verdict = ch > -40.0 ? Verdict::Found : ch > -55.0 ? Verdict::Possible : Verdict::NotFound;
        } else {
            ev << "the spectral stage reported no measurement";
        }
        m.evidence = ev.str();
        m.confidence = std::nan(""); // this stage measures change, it has no detector confidence
        return m;
    }
    if (a.id == "stereo") {
        const double c = diag(a, "correlation"), bc = diag(a, "bass_correlation"), w = diag(a, "width_db"), lag = diag(a, "best_lag_samples");
        if (diag(a, "stereo") == 0.0) {
            m.verdict = Verdict::CannotCheck;
            m.evidence = "the file is not stereo";
            return m;
        }
        ev << "left/right correlation " << fmt("%.2f", c) << ", bass correlation " << fmt("%.2f", bc) << ", width " << fmt("%.1f", w)
           << " dB, best alignment at " << fmt("%.0f", lag) << " samples";
        if (a.actionable > 0) {
            m.verdict = Verdict::Found;
            ev << "; defects:";
            for (const auto& [k, n] : kinds) ev << " " << k << (n > 1 ? " x" + std::to_string(n) : "");
        } else if ((std::isfinite(c) && c < 0.1) || (std::isfinite(bc) && bc < 0.5)) {
            m.verdict = Verdict::Possible;
            ev << " (unusually low, but below the engine's repair threshold)";
        }
        m.evidence = ev.str();
        m.confidence = confN ? confSum / static_cast<double>(confN) : 0.0;
        return m;
    }
    if (a.id == "air") {
        const double cut = diag(a, "cutoff_hz_ch0"), ratio = diag(a, "air_ratio_db_ch0"), slope = diag(a, "treble_slope_db_per_oct_ch0");
        ev << "top-end cutoff " << (std::isfinite(cut) && cut > 0 ? fmt("%.0f Hz", cut) : std::string("none found")) << ", air band "
           << fmt("%.1f", ratio) << " dB re the presence band, treble slope " << fmt("%.1f", slope) << " dB/octave";
        m.verdict = a.actionable > 0 ? Verdict::Found : Verdict::NotFound;
        m.evidence = ev.str();
        m.confidence = confN ? confSum / static_cast<double>(confN) : 0.0;
        return m;
    }
    // event engines
    const std::size_t hard = a.actionable;
    std::size_t soft = 0;
    for (const auto& [k, n] : kinds) soft += softKind(k) ? n : 0;
    if (hard > 0) {
        m.verdict = Verdict::Found;
        ev << hard << " repairable event(s)";
        if (a.id == "hum") {
            ev << " at";
            std::size_t shown = 0;
            std::set<long> seen;
            for (const auto& e : a.detection.events)
                if ((e.kind == "hum" || e.kind == "steady-tone") && seen.insert(std::lround(e.peakScore)).second && shown++ < 6)
                    ev << " " << fmt("%.1f Hz", e.peakScore);
        } else if (!where.empty()) {
            // times in song order, one entry per tenth of a second (both channels often report the same event)
            std::vector<long> tenths;
            for (const auto& w : where) tenths.push_back(std::lround(w.first * 10.0));
            std::sort(tenths.begin(), tenths.end());
            tenths.erase(std::unique(tenths.begin(), tenths.end()), tenths.end());
            ev << (tenths.size() > 5 ? ", first at" : ", at");
            for (std::size_t i = 0; i < std::min<std::size_t>(5, tenths.size()); ++i) ev << " " << timeOf(static_cast<double>(tenths[i]) / 10.0);
        }
        if (a.id == "warble") {
            const double s0 = diag(a, "warble_seconds_ch0"), s1 = diag(a, "warble_seconds_ch1");
            if (std::isfinite(s0)) ev << "; " << fmt("%.1f", s0 + (std::isfinite(s1) ? s1 : 0.0)) << " s of unsteady harmonics";
        }
        if (a.id == "defizz") {
            const double f0 = diag(a, "fizz_index_pct_ch0"), ch = diag(a, "chance_index_pct");
            if (std::isfinite(f0)) ev << "; fizz index " << fmt("%.1f", f0) << "% vs " << fmt("%.1f", ch) << "% expected by chance";
        }
    } else if (soft > 0) {
        m.verdict = Verdict::Possible;
        ev << "only uncertain signs:";
        for (const auto& [k, n] : kinds)
            if (softKind(k)) ev << " " << n << " " << k;
        ev << " (the engine does not repair these on its own)";
    } else {
        ev << "nothing measured";
        std::size_t prot = kinds.count("protected-transient") ? kinds.at("protected-transient") : 0;
        if (prot) ev << " (" << prot << " musical hit(s) were recognised as music and protected)";
    }
    (void)hypothesisId;
    m.evidence = ev.str();
    m.confidence = confN ? confSum / static_cast<double>(confN) : 0.0;
    return m;
}

} // namespace

const char* toString(Symptom s) noexcept {
    switch (s) {
    case Symptom::Metallic: return "metallic";
    case Symptom::Underwater: return "underwater";
    case Symptom::Static: return "static";
    case Symptom::Clicks: return "clicks";
    case Symptom::ArtificialCymbals: return "artificial-cymbals";
    case Symptom::TooMuchAir: return "too-much-air";
    case Symptom::LostAir: return "lost-air";
    case Symptom::UnnaturalVoice: return "unnatural-voice";
    case Symptom::DistortedBass: return "distorted-bass";
    case Symptom::StrangeStereo: return "strange-stereo";
    case Symptom::HumBuzz: return "hum-buzz";
    case Symptom::Distortion: return "distortion";
    case Symptom::Unknown: return "unknown";
    }
    return "unknown";
}

const char* plainName(Symptom s) noexcept {
    switch (s) {
    case Symptom::Metallic: return "a metallic or robotic sound";
    case Symptom::Underwater: return "a muffled, underwater sound";
    case Symptom::Static: return "static or hiss";
    case Symptom::Clicks: return "clicks and pops";
    case Symptom::ArtificialCymbals: return "artificial-sounding cymbals and hi-hats";
    case Symptom::TooMuchAir: return "too much air or harsh S sounds";
    case Symptom::LostAir: return "lost air / missing top end";
    case Symptom::UnnaturalVoice: return "a voice that does not sound natural";
    case Symptom::DistortedBass: return "distorted bass";
    case Symptom::StrangeStereo: return "strange stereo";
    case Symptom::HumBuzz: return "a hum, buzz or whine";
    case Symptom::Distortion: return "distortion";
    case Symptom::Unknown: return "something wrong that is hard to describe";
    }
    return "";
}

const char* toString(Verdict v) noexcept {
    switch (v) {
    case Verdict::Found: return "found";
    case Verdict::Possible: return "possible";
    case Verdict::NotFound: return "not found";
    case Verdict::CannotCheck: return "cannot check";
    }
    return "";
}

std::vector<SymptomMatch> interpret(const std::string& description) {
    const std::string d = lower(description);
    std::vector<SymptomMatch> out;
    for (const auto& lx : lexicon()) {
        SymptomMatch m;
        m.symptom = lx.symptom;
        for (const auto& c : lx.cues)
            if (contains(d, c.words)) {
                m.score += c.weight;
                m.matchedWords += (m.matchedWords.empty() ? "" : ", ") + std::string(c.words);
            }
        // "voice" alone is not a complaint about the voice; it needs a second cue
        if (lx.symptom == Symptom::UnnaturalVoice && m.score < 3.0) m.score = 0.0;
        if (lx.symptom == Symptom::DistortedBass && !(contains(d, "distort") || contains(d, "fart") || contains(d, "clip") ||
                                                      contains(d, "crunch") || contains(d, "flubby") || contains(d, "woofy") ||
                                                      contains(d, "muddy") || contains(d, "broken") || contains(d, "rattl") ||
                                                      contains(d, "buzz") || contains(d, "weird") || contains(d, "wrong")))
            m.score = 0.0;
        if (m.score >= 2.0) out.push_back(m);
    }
    // distorted bass explains "distort" better than whole-mix distortion when the bass is named
    const bool bass = std::any_of(out.begin(), out.end(), [](const SymptomMatch& m) { return m.symptom == Symptom::DistortedBass; });
    if (bass) out.erase(std::remove_if(out.begin(), out.end(), [](const SymptomMatch& m) { return m.symptom == Symptom::Distortion; }), out.end());
    std::stable_sort(out.begin(), out.end(), [](const SymptomMatch& a, const SymptomMatch& b) { return a.score > b.score; });
    if (out.empty()) {
        SymptomMatch u;
        u.symptom = Symptom::Unknown;
        u.matchedWords = description.empty() ? "(no description)" : "(no recognised words)";
        out.push_back(u);
    }
    return out;
}

std::vector<Hypothesis> hypothesesFor(Symptom s) {
    const Hypothesis haze{"haze", "AI haze / shimmer smeared over the high frequencies", "spectral",
                          "Generated audio often carries a thin, smeared high-frequency layer that sounds metallic or washed out."};
    const Hypothesis sib{"sibilance", "over-bright S / T / CH sounds and resonances", "spectral",
                         "Exaggerated sibilance and narrow resonances make vocals and cymbals harsh or airy."};
    const Hypothesis warble{"warble", "unsteady harmonics (each overtone wobbling on its own)", "warble",
                            "When the overtones of a note drift independently the sound turns watery, robotic or metallic; real vibrato moves them together."};
    const Hypothesis tones{"steady-tones", "steady artificial tones or whines", "hum",
                           "Fixed tones that do not follow the music add a ringing, metallic colour."};
    const Hypothesis hum{"hum", "a hum, buzz or steady tone", "hum", "A hum family (50/60 Hz and multiples) or a whine sits under the music."};
    const Hypothesis fizz{"fizz", "fizz: random high-frequency spikes", "defizz",
                          "Short random spikes above about 4 kHz sound like sizzle on cymbals and S sounds."};
    const Hypothesis band{"band-limit", "a cut-off top end (missing air band)", "air",
                          "Audio that stops at a frequency like 16-18 kHz sounds muffled or dull; that information is gone and can only be synthesised."};
    const Hypothesis noise{"noise-floor", "a steady hiss / noise floor", "denoise", "A constant broadband noise floor is heard as hiss or static."};
    const Hypothesis crackle{"crackle", "dense crackle", "decrackle", "Many tiny impulses close together are heard as crackle or static."};
    const Hypothesis clicks{"clicks", "clicks and pops", "declick", "Single short impulses are heard as clicks or pops."};
    const Hypothesis pulses{"pulses", "low thumps and pulses", "dethump", "Low-frequency pulses are heard as thumps or knocks."};
    const Hypothesis clip{"clipping", "hard clipping (flattened peaks)", "declip", "Peaks cut flat by a level limit sound distorted and crunchy."};
    const Hypothesis stereo{"stereo", "polarity, channel delay or out-of-phase bass", "stereo",
                            "A flipped or delayed channel makes the stereo image hollow, lopsided or phasey, and can thin the bass."};
    const Hypothesis soft{"soft-saturation", "soft saturation / harmonic distortion", "",
                          "Rounded (soft) clipping and added harmonics: no CounterWave engine measures this yet."};
    const Hypothesis reverb{"reverb", "too much reverb / room", "dereverb",
                            "Excess diffuse reverb makes a voice sound distant and washed out. SPACE RECLAIM (module 14) measures it "
                            "when it is switched on; reverb in a mix is usually intended, so it is off by default."};
    const Hypothesis comb{"comb", "comb filtering (a fixed short echo inside a channel)", "comb",
                          "A copy of the sound delayed by under 12 ms cuts regular notches into the spectrum: hollow, phasey, metallic."};
    const Hypothesis mirror{"mirror", "mirrored copies from a bad sample-rate change", "alias",
                            "Sound made at another sample rate and converted badly carries copies of itself that do not follow the key: gritty, metallic top end."};
    const Hypothesis drops{"level-drops", "short level drop-outs", "dropout",
                           "For a moment the whole sound falls and comes straight back: heard as a hiccup, a skip or a cut."};
    const Hypothesis smear{"smear", "smeared attacks (pre-echo before hits)", "transient",
                           "Energy that swells in before a drum hit blurs the attack, so the mix sounds soft and washed. TRANSIENT FORGE "
                           "(module 15) measures it when it is switched on."};
    switch (s) {
    case Symptom::Metallic: return {haze, warble, tones, fizz, stereo, comb, mirror};
    case Symptom::Underwater: return {band, haze, warble, stereo, reverb, smear};
    case Symptom::Static: return {noise, crackle, fizz, clicks};
    case Symptom::Clicks: return {clicks, crackle, pulses, clip, drops};
    case Symptom::ArtificialCymbals: return {fizz, sib, haze, band, mirror};
    case Symptom::TooMuchAir: return {sib, haze, noise, fizz};
    case Symptom::LostAir: return {band, sib};
    case Symptom::UnnaturalVoice: return {warble, haze, sib, tones};
    case Symptom::DistortedBass: return {clip, pulses, stereo, soft};
    case Symptom::StrangeStereo: return {stereo, comb, haze};
    case Symptom::HumBuzz: return {hum, tones, noise};
    case Symptom::Distortion: return {clip, crackle, fizz, soft, mirror};
    case Symptom::Unknown: return {clip, clicks, crackle, pulses, hum, noise, fizz, haze, warble, stereo, comb, mirror, drops, band, reverb, smear};
    }
    return {};
}

const std::vector<SlotValidation>& validationTable() {
    // From reports/phase_S/held-out (criteria v1, frozen SHA-256 18db84ea..., seeds 101-104). Slots outside the phase S
    // suite are reported as not validated, never as validated.
    static const std::vector<SlotValidation> t = {
        {"declip", "validated (held-out)", "recall 1.0, precision 1.0, +3.9 dB closer to the clean original"},
        {"denoise", "validated (held-out)", "+3.1 dB where the hiss is exposed; abstains when the hiss hides under dense music"},
        {"declick", "restricted", "repairs well (+4.8 dB) but took 2 hi-hat hits for clicks on clean material"},
        {"decrackle", "experimental", "finds only about a quarter of lab crackles"},
        {"dethump", "experimental", "finds about half of the lab pulses"},
        {"hum", "experimental", "can mistake long sustained plucked notes for steady tones"},
        {"spectral", "not validated", "not in the phase S suite; the budget showed its sibilance part can dull the top end"},
        {"defizz", "not validated", "not in the phase S suite"},
        {"warble", "not validated", "not in the phase S suite; its real-song flags are unconfirmed by ear"},
        {"stereo", "not validated", "not in the phase S suite"},
        {"air", "not validated", "generative: synthesises a new top band"},
        {"comb", "not validated", "not in the phase S suite; lab: planted combs of 0.8-9 ms found within 1 sample and undone (error -9..-14 dB "
                                   "before, -29..-52 dB after); never offered on clean lab material or the tested Suno songs"},
        {"alias", "not validated", "not in the phase S suite; lab: copies left by bad sample-rate changes found with the exact old rate and subtracted; never offered on "
                                    "clean lab material or on properly converted songs; not yet judged by ear, no real song with this fault tested"},
        {"dropout", "not validated", "not in the phase S suite; lab: planted drop-outs of 6-20 dB found where notes run through both edges and undone; never offered on clean lab "
                                      "material; misses those whose edge falls on a hit or a new note; not yet judged by ear, no real song with this fault tested"},
        {"surgeon", "not validated", "not in the phase S suite; works only inside the boxes the user draws; lab: planted squeaks, beeps and whistles "
                                      "turned down or rebuilt, everything outside the box bit-identical; not yet judged by ear"},
        {"dereverb", "not validated", "not in the phase S suite; off unless switched on; lab late-reverb error -1.85 -> -3.66 dB, dry mix kept; "
                                       "not yet judged by ear"},
        {"transient", "not validated", "not in the phase S suite; off unless switched on; lab found 17-19 of 30 smeared hits, smear -1.8 to "
                                        "-2.6 dB, attacks untouched; not yet judged by ear"},
        {"glue", "not validated (finish)", "a finish, not a repair, so it has no clean original to score against; every control measured "
                                            "against its published dial; loudness matched, peak-safe"},
        {"continuum", "restricted", "whole chain: changed a clean lab mix at -35 dB"},
    };
    return t;
}

ValidationTier tierOf(const std::string& status) noexcept {
    if (status.rfind("validated", 0) == 0) return ValidationTier::Validated;
    if (status.rfind("restricted", 0) == 0) return ValidationTier::Restricted;
    return ValidationTier::NotValidated;
}

SlotValidation validationOf(const std::string& slot) {
    for (const auto& v : validationTable())
        if (v.slot == slot) return v;
    return {slot, "not validated", ""};
}

Diagnosis diagnose(const std::string& description, const continuum::Plan& plan, const continuum::Settings& settings) {
    Diagnosis d;
    d.description = description;
    d.symptoms = interpret(description);
    std::set<std::string> doneHyp;
    std::map<std::string, const continuum::Action*> foundSlots;
    double confAcc = 0.0;
    std::size_t confN = 0;
    for (const auto& sm : d.symptoms)
        for (const auto& h : hypothesesFor(sm.symptom)) {
            if (!doneHyp.insert(h.id).second) continue; // one finding per cause, even if two symptoms point at it
            Finding f;
            f.symptom = sm.symptom;
            f.hypothesis = h;
            if (h.slot.empty()) {
                f.verdict = Verdict::CannotCheck;
                f.evidence = "no CounterWave engine measures this yet";
            } else if (settings.skip.count(h.slot)) {
                f.verdict = Verdict::CannotCheck;
                f.evidence = "the " + h.slot + " module is switched off";
            } else if (const auto* a = actionOf(plan, h.slot); a == nullptr) {
                f.verdict = Verdict::CannotCheck;
                f.evidence = "the scan has no result for " + h.slot;
            } else if (a->abstainReason.rfind("off unless you switch it on", 0) == 0) {
                // opt-in modules (Space Reclaim, Transient Forge) are not scanned unless switched on: never report
                // "not found" for something that was not measured
                f.verdict = Verdict::CannotCheck;
                f.evidence = "not measured: " + a->name + " is " + a->abstainReason + ". Switch it on and ANALYZE again to check";
            } else {
                const Measured m = measure(*a, plan.sampleRate, h.id);
                f.verdict = m.verdict;
                f.evidence = m.evidence;
                f.confidence = m.confidence;
                if (f.verdict == Verdict::Found) {
                    foundSlots[h.slot] = a;
                    if (std::isfinite(m.confidence)) { confAcc += m.confidence; ++confN; }
                }
            }
            d.findings.push_back(std::move(f));
        }

    // what was detected / suspected
    for (const auto& f : d.findings) {
        const std::string line = f.hypothesis.cause + ": " + f.evidence + ".";
        if (f.verdict == Verdict::Found) d.detected.push_back(line);
        else if (f.verdict == Verdict::Possible) d.suspected.push_back(line + " " + f.hypothesis.why);
        else if (f.verdict == Verdict::CannotCheck) d.suspected.push_back("Not checked: " + f.hypothesis.cause + " (" + f.evidence + ").");
    }
    // proposals: only found causes, only existing engines the plan can run
    for (const char* slot : continuum::kSlots) {
        auto it = foundSlots.find(slot);
        if (it == foundSlots.end()) continue;
        const auto* a = it->second;
        if (a->generative && !settings.allowGenerative) {
            d.needsSynthesis.push_back(a->name + ": " + a->detected + " Restoring it would mean SYNTHESISING new content (estimated, not "
                                       "recovered). It is only offered when you allow generative reconstruction.");
            continue;
        }
        if (!a->proposed) {
            d.suspected.push_back(a->name + " found something but did not propose a repair" +
                                  (a->abstainReason.empty() ? std::string(".") : ": " + a->abstainReason));
            continue;
        }
        d.proposedSlots.push_back(slot);
        d.proposed.push_back(a->name + ": " + a->change);
        if (!a->preserve.empty()) d.preserved.push_back(a->name + ": " + a->preserve);
        if (!a->estimated.empty()) d.mayBeLost.push_back(a->name + ": " + a->estimated);
        if (a->generative) d.needsSynthesis.push_back(a->name + ": synthesises new content (you allowed this).");
        const auto v = validationOf(slot);
        d.validation.push_back(a->name + ": " + v.status + (v.note.empty() ? "" : " (" + v.note + ")"));
    }
    for (std::size_t i = 0; i < d.proposedSlots.size(); ++i) d.approveArgument += (i ? "," : "") + d.proposedSlots[i];
    d.preserved.push_back("Always: the original file is never changed; every stage is checked against the song's Musical DNA (" +
                          std::string(dna::toString(plan.profile)) + " profile) and the correction budget, and backed off or rejected if it hurts.");
    d.mayBeLost.push_back("Anything removed is kept in the DIFFERENCE file, so you can hear exactly what was taken out.");

    std::size_t found = foundSlots.size(), possible = 0;
    for (const auto& f : d.findings) possible += f.verdict == Verdict::Possible;
    d.doNothing = d.proposedSlots.empty();
    if (d.doNothing) {
        d.confidence = found ? "The scan found something, but nothing it can repair safely without your extra permission."
                     : possible ? "Low: only uncertain signs were measured. The safest choice is to leave the song alone."
                                : "Nothing measurable supports this description. Doing nothing is the correct decision here; if you still "
                                  "hear it, it may be in the music itself or outside what CounterWave can measure.";
    } else {
        bool anyValidated = false;
        for (const auto& s : d.proposedSlots) anyValidated |= tierOf(validationOf(s).status) == ValidationTier::Validated;
        d.confidence = std::string(anyValidated ? "Medium to high" : "Medium") + ": " + std::to_string(found) +
                       " likely cause(s) measured" + (confN ? ", mean detector confidence " + fmt("%.2f", confAcc / static_cast<double>(confN)) : std::string()) +
                       ". Detector confidences are rules of thumb, not calibrated probabilities." +
                       (anyValidated ? "" : " None of the proposed modules has passed the independent validation yet.");
    }
    return d;
}

namespace {
void section(std::ostringstream& o, const char* title, const std::vector<std::string>& v, const char* none) {
    o << title << "\n";
    if (v.empty()) o << "  - " << none << "\n";
    for (const auto& s : v) o << "  - " << s << "\n";
    o << "\n";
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

void jarr(std::ostringstream& o, const char* key, const std::vector<std::string>& v) {
    o << ",\"" << key << "\":[";
    for (std::size_t i = 0; i < v.size(); ++i) o << (i ? "," : "") << "\"" << esc(v[i]) << "\"";
    o << "]";
}
} // namespace

std::string toPlainText(const Diagnosis& d) {
    std::ostringstream o;
    o << "HEM DIAGNOSTIC ASSISTANT\n\nYou said: \"" << d.description << "\"\nI heard that as: ";
    for (std::size_t i = 0; i < d.symptoms.size(); ++i) o << (i ? "; " : "") << plainName(d.symptoms[i].symptom);
    o << ".\nThat is a starting point, not a diagnosis: every possible cause below was checked by measuring the song.\n\n";
    o << "POSSIBLE CAUSES CHECKED\n";
    for (const auto& f : d.findings) o << "  [" << toString(f.verdict) << "] " << f.hypothesis.cause << ": " << f.evidence << "\n";
    o << "\n";
    section(o, "WHAT THE SOFTWARE DETECTED", d.detected, "nothing that matches your description");
    section(o, "WHAT IT SUSPECTS (NOT CONFIRMED)", d.suspected, "nothing else");
    section(o, "WHAT IT PROPOSES TO REPAIR", d.proposed, "nothing: leave the song as it is");
    section(o, "WHAT IT WILL PRESERVE", d.preserved, "");
    section(o, "WHAT MIGHT BE LOST OR ESTIMATED", d.mayBeLost, "");
    section(o, "WHAT WOULD NEED SYNTHESIS", d.needsSynthesis, "nothing: no new content would be invented");
    section(o, "HAS THE PROPOSED PROCESSING BEEN VALIDATED?", d.validation, "nothing is proposed");
    o << "HOW CONFIDENT IT IS\n  " << d.confidence << "\n\n";
    if (!d.approveArgument.empty()) o << "To run exactly this repair: counterwave_cli continuum <song.wav> --out <folder> --approve " << d.approveArgument << "\n";
    return o.str();
}

std::string toJson(const Diagnosis& d) {
    std::ostringstream o;
    o << "{\"description\":\"" << esc(d.description) << "\",\"symptoms\":[";
    for (std::size_t i = 0; i < d.symptoms.size(); ++i)
        o << (i ? "," : "") << "{\"symptom\":\"" << toString(d.symptoms[i].symptom) << "\",\"words\":\"" << esc(d.symptoms[i].matchedWords)
          << "\",\"score\":" << d.symptoms[i].score << "}";
    o << "],\"findings\":[";
    for (std::size_t i = 0; i < d.findings.size(); ++i) {
        const auto& f = d.findings[i];
        o << (i ? "," : "") << "{\"symptom\":\"" << toString(f.symptom) << "\",\"cause\":\"" << f.hypothesis.id << "\",\"slot\":\""
          << f.hypothesis.slot << "\",\"verdict\":\"" << toString(f.verdict) << "\",\"evidence\":\"" << esc(f.evidence) << "\",\"confidence\":";
        if (std::isfinite(f.confidence)) o << f.confidence;
        else o << "null";
        o << "}";
    }
    o << "]";
    jarr(o, "detected", d.detected);
    jarr(o, "suspected", d.suspected);
    jarr(o, "proposed", d.proposed);
    jarr(o, "preserved", d.preserved);
    jarr(o, "mayBeLost", d.mayBeLost);
    jarr(o, "needsSynthesis", d.needsSynthesis);
    jarr(o, "validation", d.validation);
    jarr(o, "proposedSlots", d.proposedSlots);
    o << ",\"confidence\":\"" << esc(d.confidence) << "\",\"approve\":\"" << esc(d.approveArgument) << "\",\"doNothing\":" << (d.doNothing ? "true" : "false") << "}";
    return o.str();
}

} // namespace cw::diagnostics
