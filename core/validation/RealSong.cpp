#include "core/validation/RealSong.h"

#include "core/budget/CorrectionBudget.h"
#include "core/preservation/MusicalDna.h"
#include "core/validation/Validation.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declip/Declip.h"
#include "engines/decrackle/Decrackle.h"
#include "engines/defizz/Defizz.h"
#include "engines/denoise/Denoise.h"
#include "engines/dethump/Dethump.h"
#include "engines/hum/HumNull.h"
#include "engines/warble/Warble.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <sstream>

namespace cw::validation {

namespace {

struct Probe {
    const char* engine;
    const char* kind;
    const char* kind2;
};

constexpr Probe kProbes[] = {
    {"declip", "clip", nullptr},          {"declick", "click", nullptr},    {"decrackle", "crackle", nullptr},
    {"dethump", "pulse", nullptr},        {"hum", "hum", "steady-tone"},    {"denoise", "noise-floor", nullptr},
    {"defizz", "fizz", nullptr},          {"warble", "warble", nullptr},
};

std::unique_ptr<IEngine> make(const std::string& id) {
    if (id == "declip") return std::make_unique<declip::DeclipEngine>();
    if (id == "declick") return std::make_unique<declick::DeclickEngine>();
    if (id == "decrackle") return std::make_unique<decrackle::DecrackleEngine>();
    if (id == "dethump") return std::make_unique<dethump::DethumpEngine>();
    if (id == "hum") return std::make_unique<hum::HumEngine>();
    if (id == "denoise") return std::make_unique<denoise::DenoiseEngine>();
    if (id == "defizz") return std::make_unique<defizz::DefizzEngine>();
    return std::make_unique<warble::WarbleEngine>();
}

struct Count {
    std::size_t n = 0, low = 0;
    double confSum = 0.0;
};

Count countOf(const Probe& p, const AudioBuffer& x) {
    Count c;
    auto e = make(p.engine);
    if (!e->configure(x.sampleRate(), x.channels())) return c;
    for (const auto& ev : e->detect(x).events) {
        if (ev.kind != p.kind && (p.kind2 == nullptr || ev.kind != p.kind2)) continue;
        ++c.n;
        c.confSum += ev.confidence;
        c.low += ev.confidence < 0.5;
    }
    return c;
}

std::string f(double v, const char* fmt = "%.2f") {
    if (!std::isfinite(v)) return "n/a";
    char b[48];
    std::snprintf(b, sizeof b, fmt, v);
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

std::expected<RealSongReport, std::string> validateRealSong(const AudioBuffer& original, const AudioBuffer& restored) {
    if (!original.sameShape(restored) || original.sampleRate() != restored.sampleRate())
        return std::unexpected("the restored file differs from the original in length, channels or sample rate");
    if (original.frames() == 0) return std::unexpected("the original is empty");
    RealSongReport r;
    r.seconds = original.durationSeconds();
    r.sampleRate = original.sampleRate();
    r.channels = original.channels();
    r.nonFinite = nonFiniteSamples(restored);
    if (r.nonFinite) {
        r.findings.push_back("The restored file holds " + std::to_string(r.nonFinite) + " invalid (NaN/Inf) samples: it must not be used.");
        return r;
    }
    for (const auto& p : kProbes) {
        DetectorDelta d;
        d.engine = p.engine;
        d.kind = p.kind;
        const Count b = countOf(p, original), a = countOf(p, restored);
        d.before = b.n;
        d.after = a.n;
        d.meanConfidenceBefore = b.n ? b.confSum / static_cast<double>(b.n) : std::nan("");
        d.meanConfidenceAfter = a.n ? a.confSum / static_cast<double>(a.n) : std::nan("");
        d.lowConfidenceShareBefore = b.n ? static_cast<double>(b.low) / static_cast<double>(b.n) : std::nan("");
        r.detectors.push_back(d);
    }
    dna::Settings ds;
    if (auto d = dna::MusicalDna::analyze(original, ds)) {
        const auto v = d->evaluate(restored);
        r.dnaPass = v.pass;
        for (const auto& c : v.criteria) {
            if (!c.applicable) continue;
            ++r.dnaApplicable;
            r.dnaPassed += c.pass;
        }
        r.dnaWorst = v.worstId;
    }
    const budget::CorrectionBudget bud(original, budget::Limits::forLevel(budget::Level::Normal));
    const auto br = bud.measure(restored);
    r.budgetPass = br.pass;
    double worst = -1.0;
    for (const auto& it : br.items) {
        ++r.budgetItems;
        r.budgetOver += !it.pass;
        if (it.spent > worst) { worst = it.spent; r.budgetWorst = it.name + " (" + f(100.0 * it.spent, "%.0f") + "% of its limit)"; }
    }
    r.removedDbReSong = correctionEnergyDb(original, restored);
    r.loudnessChangeLu = loudnessLufs(restored) - loudnessLufs(original);
    r.truePeakChangeDb = truePeakDbtp(restored) - truePeakDbtp(original);
    r.spectralDistanceDb = logSpectralDistanceDb(original, restored);

    // findings: only what the numbers say
    std::size_t fewer = 0, more = 0;
    for (const auto& d : r.detectors) {
        if (d.after < d.before) ++fewer;
        if (d.after > d.before) {
            ++more;
            r.findings.push_back("More " + d.kind + " events after restoration (" + std::to_string(d.before) + " -> " + std::to_string(d.after) +
                                 "): the restoration may have created new " + d.kind + " artefacts, or moved the detector's threshold.");
        }
    }
    if (fewer) r.findings.push_back(std::to_string(fewer) + " detector(s) found fewer defects after restoration.");
    if (!fewer && !more) r.findings.push_back("The detectors found the same number of defects before and after.");
    r.findings.push_back(r.dnaPass ? "Musical DNA: the song's character is kept (" + std::to_string(r.dnaPassed) + " of " + std::to_string(r.dnaApplicable) + " checks pass)."
                                   : "Musical DNA: " + std::to_string(r.dnaApplicable - r.dnaPassed) + " check(s) fail; worst: " + r.dnaWorst + ".");
    r.findings.push_back(r.budgetPass ? "Correction budget: within every limit; most spent: " + r.budgetWorst + "."
                                      : "Correction budget: " + std::to_string(r.budgetOver) + " limit(s) exceeded; most spent: " + r.budgetWorst + ".");
    r.findings.push_back("Removed signal: " + f(r.removedDbReSong, "%.1f") + " dB relative to the song; loudness change " + f(r.loudnessChangeLu, "%+.2f") +
                         " LU; true-peak change " + f(r.truePeakChangeDb, "%+.2f") + " dB.");
    r.findings.push_back("No clean reference exists for a real song, so none of this proves the song sounds better: it shows what changed and "
                         "whether the detectors and preservation checks agree. Only listening can confirm improvement.");
    return r;
}

std::string toPlainText(const RealSongReport& r) {
    std::ostringstream o;
    o << "HEM REAL-SONG VALIDATION (no clean reference)\n";
    o << "  " << f(r.seconds, "%.1f") << " s, " << f(r.sampleRate / 1000.0, "%.1f") << " kHz, " << r.channels << " channel(s)\n\n";
    o << "  detector       kind          before  after  mean confidence (before)  uncertain share (before)\n";
    for (const auto& d : r.detectors) {
        char line[200];
        std::snprintf(line, sizeof line, "  %-13s  %-12s  %6zu  %5zu  %24s  %24s\n", d.engine.c_str(), d.kind.c_str(), d.before, d.after,
                      f(d.meanConfidenceBefore).c_str(), f(d.lowConfidenceShareBefore).c_str());
        o << line;
    }
    o << "\n";
    for (const auto& s : r.findings) o << "  - " << s << "\n";
    return o.str();
}

std::string toJson(const RealSongReport& r) {
    std::ostringstream o;
    o << "{\"seconds\":" << num(r.seconds) << ",\"sampleRate\":" << num(r.sampleRate) << ",\"channels\":" << r.channels << ",\"detectors\":[";
    for (std::size_t i = 0; i < r.detectors.size(); ++i) {
        const auto& d = r.detectors[i];
        o << (i ? "," : "") << "{\"engine\":\"" << d.engine << "\",\"kind\":\"" << d.kind << "\",\"before\":" << d.before << ",\"after\":" << d.after
          << ",\"meanConfidenceBefore\":" << num(d.meanConfidenceBefore) << ",\"meanConfidenceAfter\":" << num(d.meanConfidenceAfter)
          << ",\"uncertainShareBefore\":" << num(d.lowConfidenceShareBefore) << "}";
    }
    o << "],\"dna\":{\"pass\":" << (r.dnaPass ? "true" : "false") << ",\"applicable\":" << r.dnaApplicable << ",\"passed\":" << r.dnaPassed
      << ",\"worst\":\"" << esc(r.dnaWorst) << "\"},\"budget\":{\"pass\":" << (r.budgetPass ? "true" : "false") << ",\"items\":" << r.budgetItems
      << ",\"over\":" << r.budgetOver << ",\"mostSpent\":\"" << esc(r.budgetWorst) << "\"},\"removedDbReSong\":" << num(r.removedDbReSong)
      << ",\"loudnessChangeLu\":" << num(r.loudnessChangeLu) << ",\"truePeakChangeDb\":" << num(r.truePeakChangeDb) << ",\"spectralDistanceDb\":"
      << num(r.spectralDistanceDb) << ",\"nonFinite\":" << r.nonFinite << ",\"findings\":[";
    for (std::size_t i = 0; i < r.findings.size(); ++i) o << (i ? "," : "") << "\"" << esc(r.findings[i]) << "\"";
    o << "]}";
    return o.str();
}

} // namespace cw::validation
