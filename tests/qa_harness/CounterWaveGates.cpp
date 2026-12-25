#include "tests/qa_harness/CounterWaveGates.h"

#include "apps/studio/CompetitionLabModel.h"
#include "apps/studio/Media.h"
#include "apps/studio/RestorationModel.h"
#include "core/budget/CorrectionBudget.h"
#include "core/continuum/Continuum.h"
#include "core/diagnostics/Diagnostics.h"
#include "core/preservation/MusicalDna.h"
#include "engines/air/Air.h"
#include "engines/clean/AutoChain.h"
#include "engines/alias/AliasEngine.h"
#include "engines/dropout/DropoutEngine.h"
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
#include "engines/stereo/StereoPhase.h"
#include "engines/transient/TransientForge.h"
#include "engines/warble/Warble.h"
#include "tests/qa_harness/CounterWaveAdapters.h"
#include "tests/qa_harness/DamageCases.h"
#include "tests/qa_harness/SignalGenerators.h"
#include "tests/qa_harness/SignalMetrics.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace qa::cw {
namespace {
namespace cwc = ::cw::continuum;
using ::cw::AudioBuffer;
using namespace ::cw::studio;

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

void check(Report& r, const char* gate, const std::string& subj, const std::string& name, bool pass, double value = NAN, double limit = NAN,
           const std::string& unit = {}, const std::string& note = {}) {
    r.add(Check{gate, subj, name, pass, false, value, limit, unit, note});
}
void info(Report& r, const char* gate, const std::string& subj, const std::string& name, double value, const std::string& unit = {}, const std::string& note = {}) {
    r.add(Check{gate, subj, name, true, true, value, NAN, unit, note});
}

const Registered* adapterById(const std::string& id) {
    for (const auto& a : adapters())
        if (a.id == id) return &a;
    return nullptr;
}

ArtifactCase caseFor(const std::string& slot, double fs, std::uint64_t seed) {
    const auto* reg = adapterById(adapterForSlot(slot));
    if (!reg) return {};
    return reg->make()->generateArtifactInput(fs, seed);
}

std::string readFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream o;
    o << f.rdbuf();
    return o.str();
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The body of one C++ function, found by its signature text (balanced braces).
std::string functionBody(const std::string& src, const std::string& signature) {
    const auto at = src.find(signature);
    if (at == std::string::npos) return {};
    const auto open = src.find('{', at);
    if (open == std::string::npos) return {};
    int depth = 0;
    for (std::size_t i = open; i < src.size(); ++i) {
        if (src[i] == '{') ++depth;
        if (src[i] == '}' && --depth == 0) return src.substr(open, i - open + 1);
    }
    return {};
}

bool isSlot(const std::string& s) {
    return std::any_of(std::begin(cwc::kSlots), std::end(cwc::kSlots), [&](const char* k) { return s == k; });
}

// One slot alone through Continuum. `guards`: Musical DNA (always on in Continuum) + the Normal correction budget.
struct SlotRun {
    bool planned = false, proposed = false, ran = false;
    std::string status;
    double keptShare = 0.0;
    std::size_t eventsAtRun = 0;
    bool dnaPass = false, budgetPass = true, anyRejected = false;
    AudioBuffer restored;
    std::string error;
};
SlotRun runSlot(const std::string& slot, const AudioBuffer& x, cwc::Settings st) {
    SlotRun s;
    for (const char* k : cwc::kSlots)
        if (slot != k) st.skip.insert(k);
    auto plan = cwc::analyze(x, st);
    if (!plan) {
        s.error = plan.error();
        return s;
    }
    s.planned = true;
    for (const auto& a : plan->actions)
        if (a.id == slot) s.proposed = a.proposed;
    if (!s.proposed) {
        for (const auto& a : plan->actions)
            if (a.id == slot) s.error = "not proposed: " + a.abstainReason;
        return s;
    }
    if (auto ap = cwc::approve(*plan, slot); !ap) {
        s.error = ap.error();
        return s;
    }
    auto res = cwc::execute(x, *plan, st);
    if (!res) {
        s.error = res.error();
        return s;
    }
    for (const auto& o : res->stages)
        if (o.id == slot) {
            s.ran = true;
            s.status = o.status;
            s.keptShare = o.keptShare;
            s.eventsAtRun = o.eventsAtRun;
        }
    s.dnaPass = res->finalVerdict.pass;
    s.budgetPass = !res->budgetOn || res->finalBudget.pass;
    s.anyRejected = !res->rejected.empty();
    s.restored = std::move(res->restored);
    return s;
}

cwc::Settings optIns(cwc::Settings st, const std::string& slot) {
    if (slot == "transient") st.allowTransientRepair = true;
    if (slot == "glue") st.allowGlue = true;
    if (slot == "surgeon") st.boxes = plantedNoiseBoxes(); // it only works where the user draws
    if (slot == "air") st.allowGenerative = true;
    return st;
}
} // namespace

// ================================================================== G1

void gate1Wiring(Report& r, const std::filesystem::path& root) {
    const char* G = "G1";
    // ---- zero-unsupported policy: every engines/ folder has a registered adapter (and every adapter's folder exists)
    {
        std::set<std::string> dirs, covered;
        for (const auto& e : std::filesystem::directory_iterator(root / "engines"))
            if (e.is_directory()) dirs.insert("engines/" + e.path().filename().string());
        for (const auto& a : adapters()) {
            covered.insert(a.sourceDir);
            check(r, G, a.id, "adapter's source folder exists (" + a.sourceDir + ")", std::filesystem::is_directory(root / a.sourceDir));
        }
        for (const auto& d : dirs) check(r, G, "policy", "engine folder " + d + " has a registered adapter", covered.count(d) > 0);
        check(r, G, "policy", "engine folders found under engines/", dirs.size() >= 17, static_cast<double>(dirs.size()), 17.0);
    }
    // ---- engines declare their capabilities honestly
    {
        struct Cap {
            const char* id;
            ::cw::EngineCapabilities c;
            bool generative;
        };
        const Cap caps[] = {
            {"declick", ::cw::declick::DeclickEngine{}.capabilities(), false}, {"dethump", ::cw::dethump::DethumpEngine{}.capabilities(), false},
            {"decrackle", ::cw::decrackle::DecrackleEngine{}.capabilities(), false}, {"defizz", ::cw::defizz::DefizzEngine{}.capabilities(), false},
            {"air", ::cw::air::AirEngine{}.capabilities(), false}, {"declip", ::cw::declip::DeclipEngine{}.capabilities(), false},
            {"denoise", ::cw::denoise::DenoiseEngine{}.capabilities(), false}, {"hum", ::cw::hum::HumEngine{}.capabilities(), false},
            {"stereo", ::cw::stereo::StereoEngine{}.capabilities(), false}, {"dereverb", ::cw::dereverb::DereverbEngine{}.capabilities(), false},
            {"transient", ::cw::transient::TransientEngine{}.capabilities(), false}, {"warble", ::cw::warble::WarbleEngine{}.capabilities(), false},
            {"dropout", ::cw::dropout::DropoutEngine{}.capabilities(), false}, {"alias", ::cw::alias::AliasEngine{}.capabilities(), false}, {"comb", ::cw::comb::CombEngine{}.capabilities(), false}, {"surgeon", ::cw::surgeon::SurgeonEngine{}.capabilities(), false}, {"glue", ::cw::glue::GlueEngine{}.capabilities(), false},
            {"neural", ::cw::neural::capabilities(), true},
        };
        for (const auto& c : caps) {
            check(r, G, c.id, "capabilities: offline whole-song engine says realtimeCapable = false", !c.c.realtimeCapable);
            check(r, G, c.id, std::string("capabilities: generative = ") + (c.generative ? "true" : "false"), c.c.generative == c.generative);
            check(r, G, c.id, "capabilities: modifies audio, names its algorithm", c.c.modifiesAudio && !c.c.algorithm.empty());
            // Engine.h: generative = learned model only. Air synthesises its band with a fixed rule, so it must say
            // estimatesMissingData instead (and Continuum still treats the slot as generative: permission needed).
            if (std::string(c.id) == "air")
                check(r, G, c.id, "capabilities: says it estimates missing data (the rebuilt band is synthesised)", c.c.estimatesMissingData);
            bool strength = false;
            for (const auto& p : c.c.parameters) strength = strength || p.id == "strength" || p.id == "apply_fixes";
            if (std::string(c.id) != "neural") check(r, G, c.id, "has a strength (or apply_fixes) control starting at its neutral value", strength);
        }
    }
    // ---- the 27 rack modules
    PlaybackEngine eng;
    StudioSession session(eng);
    RestorationModel m(session, eng);
    const auto& table = ::cw::diagnostics::validationTable();
    auto rowOf = [&](const std::string& slot) -> const ::cw::diagnostics::SlotValidation* {
        for (const auto& v : table)
            if (v.slot == slot) return &v;
        return nullptr;
    };
    check(r, G, "rack", "the rack has 27 modules", rack().size() == 27u, static_cast<double>(rack().size()), 27.0);
    std::set<std::string> rackSlots;
    std::map<std::string, std::vector<int>> slotModules;
    int notBuilt = 0;
    for (const auto& mod : rack()) {
        const std::string subj = (mod.number < 10 ? "0" : "") + std::to_string(mod.number) + " " + mod.name;
        m.resetZeroState();
        if (mod.kind == ModuleKind::Engine) {
            const std::string slot = mod.slot;
            check(r, G, subj, "drives a real Continuum slot (" + slot + ")", isSlot(slot));
            rackSlots.insert(slot);
            slotModules[slot].push_back(mod.number);
            if (slot == "air") {
                check(r, G, subj, "generative module refuses power until generative use is allowed", !m.setPower(mod.number, true).has_value());
                m.setAllowGenerative(true);
            }
            const bool on = m.setPower(mod.number, true).has_value();
            const bool st = m.setStrength(mod.number, 60.0).has_value();
            const bool master = m.setPower(27, true).has_value() && m.setStrength(27, 100.0).has_value();
            const auto s = m.settings();
            const auto it = s.slotStrength.find(slot);
            const bool reaches = on && st && master && it != s.slotStrength.end() && std::fabs(it->second - 0.6) < 1e-12 && std::fabs(s.strength - 1.0) < 1e-12;
            check(r, G, subj, "power + strength 60 % reach the Continuum settings (slot strength 0.60)", reaches, it != s.slotStrength.end() ? it->second : NAN, 0.6);
            bool othersOff = true;
            for (const auto& [k, v] : s.slotStrength)
                if (k != slot && v != 0.0) othersOff = false;
            check(r, G, subj, "no other slot is switched on by it", othersOff);
            if (slot == "transient") check(r, G, subj, "switching it on opts in to transient repair", s.allowTransientRepair);
            if (slot == "glue") check(r, G, subj, "switching it on opts in to the glue finish", s.allowGlue);
            (void)m.setPower(mod.number, false);
            const auto s2 = m.settings();
            check(r, G, subj, "power off: slot strength back to 0", s2.slotStrength.at(slot) == 0.0);
            const auto* row = rowOf(slot);
            check(r, G, subj, "listed in the validation table (diagnostics + COMPETITION LAB tab)", row != nullptr, NAN, NAN, {}, row ? row->status : "");
            if (row) {
                const auto tier = ::cw::diagnostics::tierOf(row->status);
                const bool tierRight = (row->status.rfind("validated", 0) == 0) == (tier == ::cw::diagnostics::ValidationTier::Validated) &&
                                       (row->status.rfind("restricted", 0) == 0) == (tier == ::cw::diagnostics::ValidationTier::Restricted);
                check(r, G, subj, "badge tier matches its status text", tierRight, NAN, NAN, {}, row->status);
            }
        } else if (mod.kind == ModuleKind::NotBuilt) {
            ++notBuilt;
            const auto before = m.settings();
            const bool refused = !m.setPower(mod.number, true).has_value() && !m.setStrength(mod.number, 50.0).has_value();
            const auto after = m.settings();
            const bool inert = refused && !m.module(mod.number).power && before.slotStrength == after.slotStrength && before.strength == after.strength;
            if (inert) r.add(Check{G, subj, "NOT BUILT: nothing behind this rack slot", false, false, NAN, NAN, {}, mod.role, true});
            else check(r, G, subj, "a slot marked NOT BUILT must refuse power and change nothing", false, NAN, NAN, {}, mod.role);
        } else if (mod.kind == ModuleKind::Off) {
            // Switched off by the owner, not fixed. Its own checks are not run and not counted; that it is really off, is.
            const auto before = m.settings();
            const bool refused = !m.setPower(mod.number, true).has_value() && !m.setStrength(mod.number, 50.0).has_value();
            const auto after = m.settings();
            const cwc::OffModule* off = nullptr;
            for (const auto& o : cwc::kOffModules)
                if (std::string(o.name) == mod.name) off = &o;
            check(r, G, subj, "OFF: refuses power and strength, changes no setting, is no Continuum slot, says it is not fixed",
                  refused && !m.module(mod.number).power && before.slotStrength == after.slotStrength && before.strength == after.strength && off && !isSlot(off->id) &&
                      !after.slotStrength.count(off->id) && std::string(off->why).find("not fixed") != std::string::npos, NAN, NAN, {}, mod.role);
            if (off) {
                const auto bed = gen::musicBed(48000.0, 4.0, 11);
                cwc::Settings st;
                for (const char* k : cwc::kSlots) st.skip.insert(k);
                auto plan = cwc::analyze(toBuffer(bed.mix), st);
                bool named = false;
                if (plan)
                    for (const auto& a : plan->actions) named = named || a.id == off->id;
                check(r, G, subj, "OFF: the scan does not know it and asking for it by name is refused", plan && !named && !cwc::approve(*plan, off->id).has_value());
            }
            r.add(offRow(G, subj, "OFF in this version, not fixed: its repair checks are not run and not counted", mod.role));
        } else if (mod.kind == ModuleKind::Service) {
            check(r, G, subj, "service module (always on): refuses power, never changes audio", !m.setPower(mod.number, true).has_value());
        } else {
            check(r, G, subj, "master: power + strength set the Continuum master strength", m.setPower(27, true).has_value() && m.setStrength(27, 40.0).has_value() &&
                  std::fabs(m.settings().strength - 0.4) < 1e-12, m.settings().strength, 0.4);
        }
    }
    info(r, G, "rack", "modules on the rack that are NOT BUILT", notBuilt, "modules");
    for (const char* k : cwc::kSlots) check(r, G, "rack", std::string("Continuum slot ") + k + " is on the rack", rackSlots.count(k) > 0);
    for (const char* k : cwc::kSlots) check(r, G, "diagnostics", std::string("validation table has slot ") + k, rowOf(k) != nullptr);
    // ---- every engine slot drives a LIVE stage: its planted defect, that slot alone, guards' budget off
    for (const char* k : cwc::kSlots) {
        const std::string slot = k;
        const ArtifactCase c = caseFor(slot, 48000.0, 11);
        if (c.dirty.frames() == 0) {
            check(r, G, slot, "has a planted-defect case", false);
            continue;
        }
        cwc::Settings st = optIns(cwc::Settings{}, slot);
        st.budget = ::cw::budget::Level::Off;
        const AudioBuffer x = toBuffer(c.dirty);
        const auto run = runSlot(slot, x, st);
        const double change = run.ran ? nullResidualDb(c.dirty, toSignal(run.restored)) : -400.0;
        check(r, G, slot, "rack module drives a live Continuum stage on its defect (" + c.name + ")", run.proposed && run.ran && change > -200.0, change, NAN,
              "dB change re song", run.ran ? run.status : run.error);
    }
    // ---- SIBILANCE ZERO on a full mix was dropped by the owner: loud S sounds in a full mix must come out untouched by it
    {
        for (const auto& s : damageSpecs(48000.0, kDamageSeed)) {
            if (s.module != "08 Sibilance Zero" || s.level != "heavy") continue;
            const auto d = s.make();
            auto cs = ::cw::clean::presetSettings(::cw::clean::Preset::DeepClean);
            for (bool& e : cs.enableStage) e = false;
            cs.enableStage[3] = true;
            AudioBuffer y;
            const auto rep = ::cw::clean::runCleanupStages(toBuffer(d.c.dirty), cs, y, false);
            const bool mix = s.material == "full mix";
            const double change = diffEnergy(d.c.dirty, toSignal(y)) > 0.0 ? nullResidualDb(d.c.dirty, toSignal(y)) : -400.0;
            if (mix)
                check(r, G, "08 SIBILANCE ZERO", "OFF on a full mix: loud S sounds in it are left alone, bit for bit, and it says so", rep.sibilanceLeftMixAlone && change <= -399.0, change, NAN, "dB re song");
            else
                check(r, G, "08 SIBILANCE ZERO", "still on for a vocal stem: the same S sounds are turned down there", !rep.sibilanceLeftMixAlone && !rep.sibilants.empty() && change > -60.0, change, NAN, "dB re song");
        }
        r.add(offRow(G, "08 SIBILANCE ZERO", "OFF on a full mix: those checks are not run and not counted", "Dropped from this version, not fixed. It works on a vocal stem"));
    }
    // ---- source wiring of the COMPETITION LAB tab and the badge colour
    {
        const std::string view = readFile(root / "apps/studio/RestorationView.cpp");
        const std::string tab = functionBody(view, "void RestorationView::tabCompetition(");
        check(r, G, "competition", "COMPETITION LAB tab found in RestorationView.cpp", !tab.empty());
        check(r, G, "competition", "tab starts / stops a real contest (CompetitionLabModel start / stop)",
              tab.find("compete_.start(") != std::string::npos && tab.find("compete_.stop(") != std::string::npos);
        check(r, G, "competition", "tab shows live results from core/competition (gap + detection tables)",
              tab.find("compete_.result()") != std::string::npos || tab.find("compete_.run()") != std::string::npos);
        check(r, G, "competition", "tab lists diagnostics::validationTable() (every slot)", tab.find("validationTable()") != std::string::npos);
        const std::string colour = functionBody(view, "statusColour(");
        check(r, G, "competition", "badge colour comes from diagnostics::tierOf (\"validated (held-out)\" is green)", colour.find("tierOf(") != std::string::npos);
        check(r, G, "competition", "no hardcoded \"== \\\"validated\\\"\" status comparison left", view.find("status == \"validated\"") == std::string::npos);
    }
    // ---- a real Competition Lab run (2 trials a cell, quick configuration)
    {
        CompetitionLabModel lab;
        const auto out = std::filesystem::temp_directory_path() / "cw_qa_competition";
        std::filesystem::remove_all(out);
        std::filesystem::create_directories(out);
        const bool started = lab.start(true, out.string(), 2).has_value();
        const bool idle = started && lab.waitIdle(900.0);
        lab.update();
        const auto* res = lab.result();
        check(r, G, "competition", "Competition Lab runs the real contest to the end", started && idle && res != nullptr && lab.state() == CompetitionState::Finished);
        if (res) {
            check(r, G, "competition", "gap contest has contenders with measured results", !res->gap.contenders.empty(), static_cast<double>(res->gap.contenders.size()));
            check(r, G, "competition", "detection contest has contenders", !res->detect.contenders.empty(), static_cast<double>(res->detect.contenders.size()));
        }
        int files = 0;
        if (std::filesystem::exists(out))
            for (const auto& e : std::filesystem::recursive_directory_iterator(out)) files += e.is_regular_file() ? 1 : 0;
        check(r, G, "competition", "results exported (report, JSON, 3 CSVs)", files >= 5, files, 5.0);
    }
    // ---- NOT BUILT modules: no half-built code hiding in the engines or core
    {
        const std::pair<int, std::vector<std::string>> probes[] = {
            {12, {"vocalreconstruct", "vocal_reconstruct", "vocalrebuild"}},
            {13, {"spectralsurgeon", "spectral_surgeon", "spectraledit", "spectral_edit", "brushselect"}},
            {18, {"aliasguard", "alias_guard", "dealias", "antialiasrepair"}},
            {20, {"dynamicintegrity", "dynamic_integrity", "dynamicsrepair", "upward_expand"}},
        };
        for (const auto& [num, words] : probes) {
            std::vector<std::string> hits;
            for (const char* dir : {"engines", "core", "apps"}) {
                for (const auto& e : std::filesystem::recursive_directory_iterator(root / dir)) {
                    if (!e.is_regular_file()) continue;
                    const auto ext = e.path().extension().string();
                    if (ext != ".cpp" && ext != ".h") continue;
                    if (e.path().filename() == "RestorationModel.cpp") continue; // the rack table names every module
                    const std::string text = lower(readFile(e.path()));
                    for (const auto& w : words)
                        if (text.find(w) != std::string::npos) hits.push_back(e.path().filename().string() + ":" + w);
                }
            }
            if (!hits.empty()) // (nothing found = nothing to report: a missing module is listed as NOT BUILT above, not as a pass)
            check(r, G, "notbuilt", "module " + std::to_string(num) + ": half-built code found in engines/ core/ apps/", false,
                  static_cast<double>(hits.size()), 0.0, "files", [&] {
                      std::string s;
                      for (const auto& h : hits) s += (s.empty() ? "" : ", ") + h;
                      return s;
                  }());
        }
        // 16 GAP RECOVERY, 22 STEM SURGERY, 24 GENERATIVE LAB point to code that is built elsewhere: prove it is wired
        // the rack says 16 is "built into IMPULSE ZERO": true only if the app ever picks declick's method 2 (the arbiter)
        const std::string cont = readFile(root / "core/continuum/Continuum.cpp");
        check(r, G, "notbuilt", "module 16 GAP RECOVERY: the app really switches on the gap arbiter it says is built into IMPULSE ZERO",
              cont.find("setParameter(\"method\", 2") != std::string::npos, NAN, NAN, {}, "declick's method defaults to 0 (no arbiter) and Continuum must set it to 2");
        const std::string app = readFile(root / "apps/studio/StudioSession.cpp") + readFile(root / "apps/studio/StudioApp.cpp");
        check(r, G, "notbuilt", "module 22 STEM SURGERY: the stem session is wired into Stem View", app.find("runStemSession") != std::string::npos);
        check(r, G, "notbuilt", "module 24 GENERATIVE LAB: AI Rebuild is wired into Stem View", app.find("rebuildStem") != std::string::npos ||
              app.find("aiRebuild") != std::string::npos);
    }
}

// ================================================================== G5

void gate5ContinuumGuards(Report& r, const std::filesystem::path& work) {
    const char* G = "G5";
    constexpr double fs = 48000.0;
    // ---- 1. a chained multi-defect song (32-bit float, 48 kHz stereo): clicks + clipping + mains hum + comb
    // (30 s at 132 BPM, comb 3.1 ms, hum -15 dB: inside each engine's design domain, as in their Gate 2 cases)
    const auto bed = gen::musicBed(fs, 30.0, 21, false, 132.0);
    const Signal clean = bed.mix;
    Signal dirty = clean;
    gen::combFilter(dirty, 3.1, 0.25);
    gen::addHum(dirty, 60.0, -15.0, 3);
    gen::hardClip(dirty, 0.6);
    gen::addClicks(dirty, 2.0, 22);
    const AudioBuffer x = toBuffer(dirty);
    const double sdrIn = sdrDb(clean, dirty);
    {
        cwc::Settings st; // as the studio runs it: Musical DNA + the Normal correction budget
        auto plan = cwc::analyze(x, st);
        check(r, G, "continuum", "analyses the multi-defect song", plan.has_value(), NAN, NAN, {}, plan ? "" : plan.error());
        if (plan) {
            std::set<std::string> proposed;
            for (const auto& a : plan->actions)
                if (a.proposed) proposed.insert(a.id);
            for (const char* need : {"declick", "declip", "hum", "comb"})
                check(r, G, "continuum", std::string("proposes a repair for the planted ") + need + " defect", proposed.count(need) > 0);
            (void)cwc::approve(*plan, "all");
            auto res = cwc::execute(x, *plan, st);
            check(r, G, "continuum", "runs every approved stage", res.has_value(), NAN, NAN, {}, res ? "" : res.error());
            if (res) {
                const Signal y = toSignal(res->restored);
                check(r, G, "continuum", "output: same length, finite", y.sameShape(dirty) && !hasNanOrInf(y));
                check(r, G, "continuum", "output time-aligned with the input (no latency added)", bestLag(clean, y, 4096) == 0, static_cast<double>(bestLag(clean, y, 4096)), 0.0, "samples");
                const double sdrOut = sdrDb(clean, y);
                check(r, G, "continuum", "the song gets closer to the clean original (SDR gain)", sdrOut - sdrIn >= 3.0, sdrOut - sdrIn, 3.0, "dB",
                      "SDR " + fmtNum(sdrIn) + " -> " + fmtNum(sdrOut) + " dB");
                check(r, G, "continuum", "final Musical DNA verdict passes", res->finalVerdict.pass, res->finalVerdict.worstRatio, 1.0, "x limit", res->finalVerdict.worstId);
                check(r, G, "continuum", "final correction budget passes", !res->budgetOn || res->finalBudget.pass, res->finalBudget.worstSpent, 1.0, "x limit",
                      res->finalBudget.worstId);
                for (const auto& o : res->stages) {
                    const bool need = o.id == "declick" || o.id == "declip" || o.id == "hum" || o.id == "comb";
                    if (need)
                        check(r, G, "continuum", "stage " + o.id + ": kept, guards left at least half of the repair", o.status.rfind("kept", 0) == 0 && o.keptShare >= 0.5,
                              o.keptShare, 0.5, "share kept", o.status);
                    else
                        info(r, G, "continuum", "stage " + o.id + " (not planted)", o.keptShare, "share kept", o.status);
                }
            }
        }
    }
    // ---- 2. the same song through the studio's one-press AUTO RESTORE
    {
        PlaybackEngine eng;
        StudioSession s(eng);
        RestorationModel m(s, eng);
        const auto dir = work / "auto_restore";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        s.openBuffer(x, (dir / "multi_defect.wav").string(), "WAV", true);
        m.update();
        const bool started = m.startAuto().has_value();
        const bool idle = started && m.waitIdle(1800.0);
        check(r, G, "auto", "AUTO RESTORE runs to Done", idle && m.autoStep() == AutoStep::Done, static_cast<double>(m.autoStep()), NAN, {}, m.autoText());
        if (m.result()) {
            const Signal y = toSignal(m.result()->restored);
            const double sdrOut = sdrDb(clean, y);
            check(r, G, "auto", "AUTO RESTORE brings the song closer to the clean original", sdrOut - sdrIn >= 3.0, sdrOut - sdrIn, 3.0, "dB");
            check(r, G, "auto", "AUTO RESTORE output aligned, same length, finite", y.sameShape(dirty) && !hasNanOrInf(y) && bestLag(clean, y, 4096) == 0);
            int files = 0;
            for (const auto& f : m.autoFiles()) files += std::filesystem::exists(pathFromUtf8(f)) ? 1 : 0;
            check(r, G, "auto", "AUTO RESTORE exported its files next to the song", files > 0 && files == static_cast<int>(m.autoFiles().size()), files);
        }
        // a clean song: AUTO RESTORE must not over-process it
        StudioSession s2(eng);
        RestorationModel m2(s2, eng);
        s2.openBuffer(toBuffer(clean), (dir / "clean.wav").string(), "WAV", true);
        m2.update();
        const bool st2 = m2.startAuto().has_value();
        const bool idle2 = st2 && m2.waitIdle(1800.0);
        double change = -400.0;
        if (m2.result()) change = nullResidualDb(clean, toSignal(m2.result()->restored));
        check(r, G, "auto", "AUTO RESTORE on a clean song: nothing to do, or changes under -60 dB", idle2 && (m2.autoStep() == AutoStep::NothingToDo || change <= -60.0), change, -60.0,
              "dB re song", m2.autoText());
    }
    // ---- 3. every slot alone through Continuum with the guards on: a legitimate repair must survive
    for (const auto& o : cwc::kOffModules)
        r.add(offRow(G, o.id, std::string(o.name) + " is off in this version: not run and not counted", o.why));
    for (const char* k : cwc::kSlots) {
        const std::string slot = k;
        const ArtifactCase c = caseFor(slot, fs, 31);
        if (c.dirty.frames() == 0) continue;
        const cwc::Settings st = optIns(cwc::Settings{}, slot);
        const auto run = runSlot(slot, toBuffer(c.dirty), st);
        if (!run.ran) {
            check(r, G, slot, "planted defect proposed and run with the guards on", false, NAN, NAN, {}, run.error);
            continue;
        }
        const Signal y = toSignal(run.restored);
        const auto* reg = adapterById(adapterForSlot(slot));
        const Reduction red = reg ? reg->make()->verifyArtifactReduction(c, y) : Reduction{};
        const bool finish = slot == "glue";
        if (finish) {
            info(r, G, slot, "a finish: guards report, never reject (share kept)", run.keptShare, "share", run.status);
            continue;
        }
        // the engine alone at 100 % (no guards) on the same case: what the guards could at best keep
        double alone = NAN;
        if (reg) {
            auto ad = reg->make();
            Signal ya;
            if (ad->prepare(c.dirty.sampleRate, c.dirty.channels(), 4096).has_value()) {
                ad->setBypass(false);
                ad->setStrength(1.0f);
                if (runAdapter(*ad, c.dirty, ya).has_value()) alone = ad->verifyArtifactReduction(c, ya).deltaDb();
            }
        }
        // The same two marks for every repair, whatever the engine manages on its own: the defect drops by at least 3 dB
        // with the guards on, and at least 70% of the engine's own improvement survives them. (Until v1.3.1 the mark
        // followed the engine down, and an engine that moved its defect by under 0.1 dB was not judged at all.)
        constexpr double need = 3.0, needShare = 0.7;
        check(r, G, slot, "guards keep the repair (status kept / backed off, not rejected)", run.status.rfind("kept", 0) == 0, run.keptShare, NAN,
              "share of the raw change kept", run.status);
        {
            // a bit-exact repair (stereo polarity) leaves no error at all: the dB figure is then shown as 300 (exact)
            const bool exact = red.deltaDb() > 300.0;
            const double shown = exact ? 300.0 : red.deltaDb();
            const double keptOfAlone = exact ? 1.0 : std::isfinite(alone) && alone > 0.05 ? std::clamp(red.deltaDb() / alone, 0.0, 1.0) : 0.0;
            check(r, G, slot, "the repair still reduces the defect with the guards on (not neutered)", red.deltaDb() >= need, shown, need, "dB",
                  c.defectUnit + (exact ? "; restored exactly, with and without guards"
                                        : "; engine alone without guards " + fmtNum(alone) + " dB, so the guards keep " +
                                              fmtNum(100.0 * keptOfAlone, 0) + "% of its improvement"));
            check(r, G, slot, "at least 70% of the engine's own improvement survives the guards", keptOfAlone >= needShare, keptOfAlone, needShare, "share");
        }
        check(r, G, slot, "final Musical DNA + budget pass", run.dnaPass && run.budgetPass);
    }
    // ---- 4. the guards catch real over-processing
    {
        const AudioBuffer orig = toBuffer(clean);
        auto dna = ::cw::dna::MusicalDna::analyze(orig, ::cw::dna::Settings{});
        check(r, G, "guards", "Musical DNA analyses the clean song", dna.has_value());
        ::cw::budget::CorrectionBudget budget(orig, ::cw::budget::Limits::forLevel(::cw::budget::Level::Normal));
        // a) the top octave dulled by 6 dB (an over-eager de-esser / denoiser)
        Signal dull = clean;
        for (auto& ch : dull.ch) {
            auto v = gen::toDouble(ch), hi = v;
            gen::highpass(hi, fs, 5000.0);
            for (std::size_t i = 0; i < v.size(); ++i) v[i] -= 0.5 * hi[i];
            ch = gen::toFloat(v);
        }
        const auto rb = budget.evaluateStage("spectral", orig, toBuffer(dull));
        check(r, G, "guards", "correction budget rejects a 6 dB top-end cut on clean music", !rb.report.pass, rb.report.worstSpent, 1.0, "x limit", rb.report.worstId);
        if (dna) {
            const auto v = dna->evaluate(toBuffer(dull));
            check(r, G, "guards", "Musical DNA rejects a 6 dB top-end cut on clean music", !v.pass, v.worstRatio, 1.0, "x limit", v.worstId);
            // b) every drum attack flattened (a transient smear the engine would never be allowed to cause)
            const Signal smeared = gen::smearAttacks(bed.stems[3], 25.0, 0.0, 9);
            Signal soft = clean;
            for (int ch = 0; ch < 2; ++ch)
                for (std::size_t i = 0; i < soft.frames(); ++i) soft[ch][i] += smeared[ch][i] - bed.stems[3][ch][i];
            const auto vs = dna->evaluate(toBuffer(soft));
            const auto bs = budget.evaluateStage("transient", orig, toBuffer(soft));
            check(r, G, "guards", "Musical DNA or the budget rejects smearing every drum attack", !vs.pass || !bs.report.pass, std::max(vs.worstRatio, bs.report.worstSpent), 1.0,
                  "x limit", vs.worstId + " / " + bs.report.worstId);
            // d) the bass thinned by 3 dB, e) the body (200-600 Hz) cut by 3 dB, f) the vocal's vibrato flattened: things
            // the guards must go on refusing however much repair they let through
            auto cutBand = [&](double lo, double hi) {
                Signal y = clean;
                for (auto& ch : y.ch) {
                    auto w = gen::toDouble(ch), keep = w;
                    if (lo > 0.0) gen::highpass(w, fs, lo);
                    gen::lowpass(w, fs, hi);
                    for (std::size_t i = 0; i < w.size(); ++i) keep[i] -= 0.2929 * w[i];
                    ch = gen::toFloat(keep);
                }
                return y;
            };
            for (const auto& [nm, y] : {std::pair<const char*, Signal>{"3 dB less bass", cutBand(0.0, 120.0)}, {"a 3 dB cut at 200-600 Hz", cutBand(200.0, 600.0)}}) {
                const auto vb = dna->evaluate(toBuffer(y));
                const auto bb = budget.evaluateStage("spectral", orig, toBuffer(y));
                check(r, G, "guards", std::string("Musical DNA or the budget rejects ") + nm, !vb.pass || !bb.report.pass, std::max(vb.worstRatio, bb.report.worstSpent), 1.0, "x limit",
                      vb.worstId + " / " + bb.report.worstId);
            }
            {
                const Signal sungNote = gen::harmonicTone(fs, 10.0, 196.0, 0.0, 5, 40.0), flat = gen::harmonicTone(fs, 10.0, 196.0, 0.0, 5, 0.0);
                auto dv = ::cw::dna::MusicalDna::analyze(toBuffer(sungNote), ::cw::dna::Settings{});
                if (dv) {
                    const auto vf = dv->evaluate(toBuffer(flat));
                    check(r, G, "guards", "Musical DNA rejects flattening a singer's vibrato", !vf.pass, vf.worstRatio, 1.0, "x limit", vf.worstId);
                }
            }
            // c) the vocal removed (a destructive 'repair')
            Signal novox = clean;
            for (int ch = 0; ch < 2; ++ch)
                for (std::size_t i = 0; i < novox.frames(); ++i) novox[ch][i] -= bed.stems[2][ch][i];
            const auto vv = dna->evaluate(toBuffer(novox));
            check(r, G, "guards", "Musical DNA rejects removing the lead vocal", !vv.pass, vv.worstRatio, 1.0, "x limit", vv.worstId);
        }
    }
}

// ================================================================== G8

void gate8Labels(Report& r, const std::filesystem::path& work) {
    const char* G = "G8";
    // "Really repaired" = the song changed by more than the mark a clean song may change by (-60 dB).
    constexpr double nothing = -60.0;
    struct Song {
        const char* name;
        const char* slot;
        Signal x;
        bool expectRepair;
    };
    std::vector<Song> songs;
    songs.push_back({"clicks", "declick", caseFor("declick", 48000.0, 11).dirty, true}); // a real repair must still say so
    // A song that really cannot be repaired: the Gate 7 test mix clipped at 2% of its peak. Nearly every sample is
    // flat-topped, so what the peaks were is gone and any rebuild is a guess. Clip Rebuild finds the clipping and
    // proposes a rebuild, and the safety checks throw it out at every strength, so the song comes back unchanged.
    // (Until Resonance Guard was repaired this was Gate 7's heavy whistle. That whistle is fixed now, so it no
    // longer is a song where nothing gets repaired; it is still tested in Gate 7.)
    {
        Signal crushed = gen::musicBed(48000.0, 12.0, kDamageSeed, false, 132.0).mix;
        gen::hardClip(crushed, 0.02);
        songs.push_back({"clipped beyond repair", "declip", crushed, false});
    }
    int nothingSeen = 0;
    for (const auto& sg : songs) {
        PlaybackEngine eng;
        StudioSession s(eng);
        RestorationModel m(s, eng);
        const auto dir = work / "labels";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        s.openBuffer(toBuffer(sg.x), (dir / "song.wav").string(), "WAV", true);
        m.update();
        const bool scanned = m.startAnalyze().has_value() && m.waitIdle(600.0);
        (void)m.setPlanLineApproved(sg.slot, true);
        (void)m.setPower(27, true);
        (void)m.setStrength(27, 100.0);
        const auto started = m.startRestore();
        const bool ran = scanned && started.has_value() && m.waitIdle(600.0);
        const std::string subj = std::string("label: ") + sg.name;
        const double change = ran && m.result() ? nullResidualDb(sg.x, toSignal(m.result()->restored)) : -400.0;
        const std::string text = m.statusText(), state = toString(m.state());
        const bool saysRestored = text.rfind("Restored", 0) == 0 || m.state() == WorkState::Restored;
        std::string stage;
        if (m.result())
            for (const auto& o : m.result()->stages)
                if (o.id == sg.slot) stage = o.status;
        if (sg.expectRepair) check(r, G, subj, "a real repair says \"Restored\"", ran && change > nothing && saysRestored, change, nothing, "dB re song", text);
        if (change <= nothing) {
            ++nothingSeen;
            check(r, G, subj, "nothing was really repaired, so the app must not say \"Restored\"", !saysRestored, change, nothing, "dB re song", "it says: " + text + " | state: " + state + " | stage: " + stage);
            if (m.result()) {
                bool wrote = false;
                if (auto f = m.exportAll())
                    for (const auto& n : *f) wrote = wrote || n.find("_RESTORED") != std::string::npos;
                check(r, G, subj, "nothing was really repaired, so no file may be named _RESTORED", !wrote);
            }
        }
    }
    check(r, G, "label", "the test really met a song where nothing was repaired", nothingSeen > 0, nothingSeen, 1.0);
}

} // namespace qa::cw
