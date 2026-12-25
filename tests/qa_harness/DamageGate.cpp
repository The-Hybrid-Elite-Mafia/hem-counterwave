// Gate 7: the damage matrix. See DamageCases.h for the marks (fixed before the first run).
#include "core/continuum/Continuum.h"
#include "engines/clean/AutoChain.h"
#include "tests/qa_harness/CounterWaveAdapters.h"
#include "tests/qa_harness/DamageCases.h"
#include "tests/qa_harness/QaReport.h"
#include "tests/qa_harness/SignalGenerators.h"
#include "tests/qa_harness/SignalMetrics.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace qa::cw {
namespace {
namespace cwc = ::cw::continuum;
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

cwc::Settings factoryFor(const std::string& slot, const std::vector<::cw::surgeon::Box>& boxes) {
    cwc::Settings st; // Musical DNA + the Normal budget, 100%: the app's own defaults
    for (const char* k : cwc::kSlots)
        if (slot != k) st.skip.insert(k);
    // these slots only run once switched on in the rack; switching one on changes nothing else
    if (slot == "transient") st.allowTransientRepair = true;
    if (slot == "air") st.allowGenerative = true;
    st.boxes = boxes;
    return st;
}

struct Guarded {
    Signal out; // the input itself when nothing ran
    std::string status;
};
Guarded runGuarded(const std::string& slot, const Signal& x, const std::vector<::cw::surgeon::Box>& boxes = {}) {
    Guarded g{x, {}};
    const auto st = factoryFor(slot, boxes);
    const AudioBuffer b = toBuffer(x);
    auto plan = cwc::analyze(b, st);
    if (!plan) { g.status = "error: " + plan.error(); return g; }
    for (const auto& a : plan->actions)
        if (a.id == slot && !a.proposed) { g.status = "not found: " + a.detected + (a.detected.empty() ? "" : "; ") + a.abstainReason; return g; }
    if (auto ap = cwc::approve(*plan, slot); !ap) { g.status = "error: " + ap.error(); return g; }
    auto r = cwc::execute(b, *plan, st);
    if (!r) { g.status = "error: " + r.error(); return g; }
    for (const auto& o : r->stages)
        if (o.id == slot) g.status = o.status;
    g.out = toSignal(r->restored);
    return g;
}

// The engine alone: same detection and settings, no Musical DNA, no budget.
Signal runAlone(const std::string& slot, const Signal& x, const std::vector<::cw::surgeon::Box>& boxes) {
    if (slot == "surgeon") {
        AudioBuffer y;
        return ::cw::surgeon::repairBoxes(toBuffer(x), boxes, y) ? toSignal(y) : x;
    }
    if (slot == "spectral") {
        auto s = ::cw::clean::presetSettings(::cw::clean::Preset::GentleClean);
        for (bool& e : s.enableStage) e = false;
        s.enableStage[2] = s.enableStage[3] = s.enableStage[4] = true;
        AudioBuffer y;
        (void)::cw::clean::runCleanupStages(toBuffer(x), s, y, false);
        return toSignal(y);
    }
    for (const auto& a : adapters())
        if (a.id == slot) {
            auto ad = a.make();
            Signal y;
            if (!ad->prepare(x.sampleRate, x.channels(), 4096)) return x;
            ad->setBypass(false);
            ad->setStrength(1.0f);
            if (!ad->process(x, y)) return x;
            return y;
        }
    return x;
}

double bandDb(const Signal& x, double lo, double hi) {
    double e = 0.0;
    for (int c = 0; c < x.channels(); ++c) {
        auto d = gen::toDouble(x[c]);
        if (lo > 0.0) { gen::highpass(d, x.sampleRate, lo); gen::highpass(d, x.sampleRate, lo); }
        gen::lowpass(d, x.sampleRate, hi);
        gen::lowpass(d, x.sampleRate, hi);
        for (double v : d) e += v * v;
    }
    return 10.0 * std::log10(std::max(e, 1e-30));
}
double widthDb(const Signal& x) {
    double m = 0.0, s = 0.0;
    for (std::size_t i = 0; i < x.frames(); ++i) {
        const double a = x[0][i], b = x[1][i];
        m += (a + b) * (a + b);
        s += (a - b) * (a - b);
    }
    return 10.0 * std::log10(std::max(s, 1e-30) / std::max(m, 1e-30));
}
// Level of each hit's first 10 ms above 200 Hz, dB.
std::vector<double> punch(const Signal& x, const std::vector<std::size_t>& hits) {
    std::vector<double> o(hits.size(), 0.0);
    const std::size_t w = gen::framesFor(x.sampleRate, 0.01);
    for (int c = 0; c < x.channels(); ++c) {
        auto d = gen::toDouble(x[c]);
        gen::highpass(d, x.sampleRate, 200.0);
        for (std::size_t h = 0; h < hits.size(); ++h)
            for (std::size_t i = hits[h]; i < std::min(d.size(), hits[h] + w); ++i) o[h] += d[i] * d[i];
    }
    for (double& v : o) v = 10.0 * std::log10(std::max(v, 1e-30));
    return o;
}
double p90(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[(v.size() - 1) * 9 / 10];
}

// The music itself: how much further from the original the repaired version is than the damaged one was (dB, worst of
// drum attacks, bass, body, mids, presence and stereo width). 0 = no part of the music got worse.
struct Harm {
    double worstDb = 0.0;
    std::string where;
};
Harm harm(const DamageCase& d, const Signal& y) {
    Harm h;
    auto add = [&](const std::string& n, double before, double after) {
        if (after - before > h.worstDb) { h.worstDb = after - before; h.where = n; }
    };
    const struct { const char* n; double lo, hi; } bands[] = {{"bass", 0.0, 150.0}, {"body", 150.0, 600.0}, {"mids", 600.0, 2500.0}, {"presence", 2500.0, 6000.0}};
    const double total = bandDb(d.c.clean, 0.0, 20000.0);
    for (const auto& b : bands) {
        const double c = bandDb(d.c.clean, b.lo, b.hi);
        if (c < total - 40.0) continue; // the material has nothing there to protect
        add(b.n, std::fabs(bandDb(d.c.dirty, b.lo, b.hi) - c), std::fabs(bandDb(y, b.lo, b.hi) - c));
    }
    if (d.slot != "stereo") {
        const double c = widthDb(d.c.clean);
        add("stereo width", std::fabs(widthDb(d.c.dirty) - c), std::fabs(widthDb(y) - c));
    }
    if (!d.hits.empty()) {
        const auto c = punch(d.c.clean, d.hits), x = punch(d.c.dirty, d.hits), z = punch(y, d.hits);
        std::vector<double> a, b;
        for (std::size_t i = 0; i < c.size(); ++i) { a.push_back(std::fabs(x[i] - c[i])); b.push_back(std::fabs(z[i] - c[i])); }
        add("drum attacks", p90(a), p90(b));
    }
    return h;
}
constexpr double kMaxHarmDb = 0.5;

struct Row {
    std::string module, slot, material, level, damage, unit, status, harmWhere, error;
    double alone = NAN, guarded = NAN, share = NAN, clean = NAN, harmDb = NAN;
    bool pass = false;
};

double drop(const DamageCase& d, const Signal& y) {
    auto defect = [&](const Signal& s) { return d.c.defectDb ? d.c.defectDb(s) : 10.0 * std::log10(std::max(diffEnergy(d.c.clean, s), 1e-300)); };
    // loudness-matched, so turning the song down earns nothing
    const double before = defect(withGainDb(d.c.dirty, loudnessMatchGainDb(d.c.clean, d.c.dirty)));
    const double after = defect(withGainDb(y, loudnessMatchGainDb(d.c.clean, y)));
    return std::min(before - after, 300.0); // 300 = restored exactly
}
} // namespace

void gate7Damage(Report& r, const std::filesystem::path& outDir, const std::vector<std::string>& only, std::uint64_t seed, int workers) {
    const char* G = "G7";
    std::vector<DamageSpec> specs;
    for (auto& s : damageSpecs(48000.0, seed))
        if (only.empty() || std::any_of(only.begin(), only.end(), [&](const std::string& o) { return s.slot == o || s.module.rfind(o, 0) == 0; })) specs.push_back(std::move(s));
    // Switched off by the owner (2026-12-25), not fixed: one row each, nothing run, nothing counted.
    {
        std::set<std::string> named;
        std::erase_if(specs, [&](const DamageSpec& s) {
            const auto* off = cwc::offModule(s.slot);
            const bool mixSibilance = s.module == "08 Sibilance Zero" && s.material == "full mix";
            if (!off && !mixSibilance) return false;
            const std::string subj = off ? s.module : s.module + ", " + s.material;
            if (named.insert(subj).second)
                r.add(offRow(G, subj, "OFF in this version: not run and not counted", off ? off->why : "Dropped from this version, not fixed. SIBILANCE ZERO works on a vocal stem"));
            return true;
        });
    }
    std::vector<Row> rows(specs.size());
    std::map<std::string, double> cleanDone; // module + material -> change on the undamaged original
    std::mutex mx;
    std::atomic<std::size_t> next{0};
    auto work = [&] {
        for (std::size_t i = next++; i < specs.size(); i = next++) {
            const DamageCase d = specs[i].make();
            Row& w = rows[i];
            w.module = d.module; w.slot = d.slot; w.material = d.material; w.level = d.level; w.damage = d.c.name; w.unit = d.c.defectUnit;
            const auto g = d.run ? Guarded{d.run(d.c.dirty), "stem session, Gentle Clean (its DIFFERENCE check is built in)"} : runGuarded(d.slot, d.c.dirty, d.boxes);
            w.status = g.status;
            w.guarded = drop(d, g.out);
            w.alone = d.run ? w.guarded : drop(d, runAlone(d.slot, d.c.dirty, d.boxes));
            w.share = w.alone > 0.05 ? std::clamp(w.guarded / w.alone, 0.0, 1.0) : 0.0;
            const auto h = harm(d, g.out);
            w.harmDb = h.worstDb;
            w.harmWhere = h.where;
            const std::string key = d.slot + "|" + d.module + "|" + d.material;
            if (d.level == "medium") { // the undamaged original is the same for all three levels
                const auto c = d.run ? Guarded{d.run(d.c.clean), {}} : runGuarded(d.slot, d.c.clean);
                const double change = diffEnergy(d.c.clean, c.out) > 0.0 ? nullResidualDb(d.c.clean, c.out) : -400.0;
                const std::lock_guard<std::mutex> l(mx);
                cleanDone[key] = change;
            }
            {
                const std::lock_guard<std::mutex> l(mx);
                std::printf("  G7 %-32s %-16s %-7s alone %7.2f  guarded %7.2f dB  %s\n", w.module.c_str(), w.material.c_str(), w.level.c_str(), w.alone, w.guarded, w.status.c_str());
                std::fflush(stdout);
            }
        }
    };
    std::vector<std::thread> pool;
    for (int t = 0; t < std::max(1, workers); ++t) pool.emplace_back(work);
    for (auto& t : pool) t.join();

    std::filesystem::create_directories(outDir);
    std::ofstream csv(outDir / "damage_table.csv"), md(outDir / "damage_table.md");
    csv << "module,material,level,damage,engine_alone_db,with_safety_checks_db,kept_share,harm_db,harm_where,clean_change_db,pass,status\n";
    md << "| Repair | Material | Damage | Engine alone | With safety checks | Kept | Music harmed | Clean song change | Result |\n|---|---|---|---|---|---|---|---|---|\n";
    for (auto& w : rows) {
        const std::string subj = w.module + ", " + w.material + ", " + w.level;
        w.clean = cleanDone[w.slot + "|" + w.module + "|" + w.material];
        auto chk = [&](const std::string& n, bool ok, double val, double lim, const std::string& unit, const std::string& note) { r.add(Check{G, subj, n, ok, false, val, lim, unit, note}); };
        const bool a = w.guarded >= kMinDropDb, b = w.share >= kMinShare, c = w.clean <= kCleanMaxDb, h = w.harmDb <= kMaxHarmDb;
        chk("defect drops at least 3 dB (" + w.damage + ")", a, w.guarded, kMinDropDb, "dB", w.unit + "; engine alone " + fmtNum(w.alone) + " dB; " + w.status);
        chk("at least 70% of the engine's own improvement survives the safety checks", b, w.share, kMinShare, "share", w.status);
        chk("drums, bass, tone and stereo no further from the original than before (+0.5 dB)", h, w.harmDb, kMaxHarmDb, "dB", w.harmWhere);
        if (w.level == "medium") chk("the undamaged original changes by no more than -60 dB", c, w.clean, kCleanMaxDb, "dB re song", "");
        w.pass = a && b && c && h;
        std::string st = w.status;
        std::replace(st.begin(), st.end(), ',', ';');
        csv << w.module << ',' << w.material << ',' << w.level << ',' << '"' << w.damage << '"' << ',' << fmtNum(w.alone) << ',' << fmtNum(w.guarded) << ',' << fmtNum(w.share) << ','
            << fmtNum(w.harmDb) << ',' << w.harmWhere << ',' << fmtNum(w.clean, 1) << ',' << (w.pass ? "PASS" : "FAIL") << ",\"" << st << "\"\n";
        md << "| " << w.module << " | " << w.material << " | " << w.level << ": " << w.damage << " | " << fmtNum(w.alone) << " dB | " << fmtNum(w.guarded) << " dB | "
           << fmtNum(100.0 * w.share, 0) << "% | " << fmtNum(w.harmDb) << " dB" << (w.harmDb > kMaxHarmDb ? " (" + w.harmWhere + ")" : "") << " | "
           << (w.clean <= -399.0 ? std::string("untouched") : fmtNum(w.clean, 1) + " dB") << " | " << (w.pass ? "PASS" : "FAIL") << " |\n";
    }
}

} // namespace qa::cw
