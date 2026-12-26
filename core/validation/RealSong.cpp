#include "core/validation/RealSong.h"

#include "core/budget/CorrectionBudget.h"
#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Parallel.h"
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <span>
#include <sstream>

namespace cw::validation {

namespace {

struct Probe {
    const char* engine;
    const char* kind;
    const char* kind2;
    double cost; // seconds on one core for a 102 s song (progress count only)
};

constexpr Probe kProbes[] = {
    {"declip", "clip", nullptr, 0.3},     {"declick", "click", nullptr, 20.0}, {"decrackle", "crackle", nullptr, 75.0},
    {"dethump", "pulse", nullptr, 7.0},   {"hum", "hum", "steady-tone", 10.0}, {"denoise", "noise-floor", nullptr, 6.0},
    {"defizz", "fizz", nullptr, 5.0},     {"warble", "warble", nullptr, 16.0},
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
    std::vector<DetectedEvent> places; // clicks, crackles and thumps only: where they are (every kind the engine lists there, kept or protected)
};

bool shortDefect(const Probe& p) { return std::string_view(p.kind) == "click" || std::string_view(p.kind) == "crackle" || std::string_view(p.kind) == "pulse"; }

Count countOf(const Probe& p, const AudioBuffer& x) {
    Count c;
    auto e = make(p.engine);
    if (!e->configure(x.sampleRate(), x.channels())) return c;
    auto found = e->detect(x);
    if (shortDefect(p)) c.places = found.events;
    for (const auto& ev : found.events) {
        if (ev.kind != p.kind && (p.kind2 == nullptr || ev.kind != p.kind2)) continue;
        ++c.n;
        c.confSum += ev.confidence;
        c.low += ev.confidence < 0.5;
    }
    return c;
}

// Is this defect of the restored song made of what the restoration changed? The song around the place is whitened (a prediction from the
// samples just before, so that music cancels and a click stays), and so is the change: made when at least half of the click is the change.
// Judged in the channel itself and in the side signal, where a repair of the other channel alone shows up.
bool madeByRestoration(const AudioBuffer& original, const AudioBuffer& restored, const DetectedEvent& ev) {
    constexpr std::size_t p = 32;
    const std::size_t N = restored.frames(), context = static_cast<std::size_t>(0.017 * restored.sampleRate());
    const std::size_t s0 = std::min(N, ev.start), s1 = std::min(N, ev.start + ev.length), a = s0 > context ? s0 - context : 0, b = std::min(N, s1 + context);
    if (s1 <= s0 || ev.channel < 0 || ev.channel >= restored.channels()) return false;
    for (int view = 0; view < (restored.channels() == 2 ? 2 : 1); ++view) {
        std::vector<double> now(b - a), change(b - a);
        for (std::size_t n = a; n < b; ++n) {
            const auto of = [&](const AudioBuffer& s) { return view == 0 ? s.channel(ev.channel)[n] : 0.5 * (s.channel(0)[n] - s.channel(1)[n]); };
            now[n - a] = of(restored);
            change[n - a] = now[n - a] - of(original);
        }
        std::vector<std::span<const double>> around;
        if (s0 - a > p) around.emplace_back(now.data(), s0 - a);
        if (b - s1 > p) around.emplace_back(now.data() + (s1 - a), b - s1);
        if (around.empty()) return false;
        const auto model = ar::burg(around, p);
        if (!model.ok) continue;
        double dot = 0.0, all = 0.0;
        for (std::size_t n = std::max(s0, a + p); n < std::min(b, s1 + p); ++n) {
            double e = 0.0, h = 0.0;
            for (std::size_t j = 0; j <= p; ++j) { e += model.a[j] * now[n - j - a]; h += model.a[j] * change[n - j - a]; }
            dot += e * h;
            all += e * e;
        }
        if (all > 0.0 && dot >= 0.5 * all) return true;
    }
    return false;
}

std::string plainKind(const std::string& kind) { return kind == "pulse" ? "thump" : kind == "noise-floor" ? "hiss" : kind; }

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

std::expected<RealSongReport, std::string> validateRealSong(const AudioBuffer& original, const AudioBuffer& restored, const budget::Basis* basis,
                                                            const dna::Settings& checks) {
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
    // Every number below comes from the two songs alone, so all of them are measured side by side (as many as fit in memory).
    constexpr std::size_t P = std::size(kProbes);
    std::array<Count, 2 * P> counts;
    dna::Judged judged;
    bool haveDna = false;
    budget::Spending spent;
    double loudness[2] = {0.0, 0.0}, truePeak[2] = {0.0, 0.0};
    std::vector<std::function<void()>> work;
    std::vector<double> cost; // seconds on one core for a 102 s song, for the progress count
    const auto add = [&](double c, std::function<void()> f) { cost.push_back(c); work.push_back(std::move(f)); };
    for (std::size_t k = 0; k < 2 * P; ++k)
        add(kProbes[k / 2].cost, [&, k] { counts[k] = countOf(kProbes[k / 2], k % 2 ? restored : original); });
    add(16.0, [&] {
        if (auto d = dna::MusicalDna::analyze(original, checks)) { judged = dna::judge(*d, restored, basis ? basis->onPurpose : AudioBuffer{}); haveDna = true; }
    });
    budget::Basis plain;
    plain.limits = budget::Limits::forLevel(budget::Level::Normal);
    add(basis ? 12.0 : 6.0, [&] { spent = budget::spend(original, restored, basis ? *basis : plain); });
    add(4.0, [&] { r.spectralDistanceDb = logSpectralDistanceDb(original, restored); });
    add(4.0, [&] { r.audible = audibleChange(original, restored); });
    for (std::size_t k = 0; k < 2; ++k)
        add(1.0, [&, k] { loudness[k] = loudnessLufs(k ? restored : original); truePeak[k] = truePeakDbtp(k ? restored : original); });
    par::forEach(cost, [&](std::size_t i) { work[i](); }, par::fitting(6.0 * static_cast<double>(original.frames()) * original.channels() * sizeof(double)));

    for (std::size_t k = 0; k < P; ++k) {
        DetectorDelta d;
        d.engine = kProbes[k].engine;
        d.kind = kProbes[k].kind;
        const Count &b = counts[2 * k], &a = counts[2 * k + 1];
        d.before = b.n;
        d.after = a.n;
        d.meanConfidenceBefore = b.n ? b.confSum / static_cast<double>(b.n) : std::nan("");
        d.meanConfidenceAfter = a.n ? a.confSum / static_cast<double>(a.n) : std::nan("");
        d.lowConfidenceShareBefore = b.n ? static_cast<double>(b.low) / static_cast<double>(b.n) : std::nan("");
        if (shortDefect(kProbes[k])) { // which of the ones after the restoration are new, and did the restoration make them?
            const std::size_t near = static_cast<std::size_t>(0.0005 * r.sampleRate);
            for (const auto& ev : a.places) {
                if (ev.kind != d.kind) continue;
                const bool known = std::any_of(b.places.begin(), b.places.end(), [&](const DetectedEvent& q) {
                    return q.channel == ev.channel && q.kind == ev.kind && q.start < ev.start + ev.length + near && ev.start < q.start + q.length + near;
                });
                if (known) continue;
                ++d.fresh;
                if (!madeByRestoration(original, restored, ev)) continue;
                const double at = static_cast<double>(ev.start) / r.sampleRate;
                if (d.made++ == 0 || at < d.firstMadeSec) d.firstMadeSec = at;
                r.spots.push_back({at, "new " + plainKind(d.kind), ev.channel});
            }
        }
        r.detectors.push_back(d);
    }
    if (haveDna) {
        r.dnaPass = judged.counted.pass;
        r.dnaNote = judged.note;
        for (const auto& c : judged.counted.criteria) {
            if (!c.applicable) continue;
            ++r.dnaApplicable;
            r.dnaPassed += c.pass;
            if (c.id == judged.counted.worstId) r.dnaWorstName = c.name;
        }
        r.dnaWorst = judged.counted.worstId;
    }
    r.budgetPass = spent.counted.pass;
    r.budgetCredited = spent.credited;
    r.budgetNote = spent.note;
    if (const double most = (basis ? basis->limits : plain.limits).longestEventMs; spent.whole.longestMs > most) {
        r.longChange = spent.whole.longestWhat + " at " + clockText(spent.whole.longestSec) + " for " + f(spent.whole.longestMs * 1e-3) + " s";
        r.spots.push_back({spent.whole.longestSec, "long change", -1});
    }
    std::stable_sort(r.spots.begin(), r.spots.end(), [](const Spot& a, const Spot& b) { return a.sec < b.sec; });
    double worst = -1.0;
    for (const auto& it : spent.counted.items) {
        ++r.budgetItems;
        r.budgetOver += !it.pass;
        if (it.spent > worst) { worst = it.spent; r.budgetWorst = it.name + " (" + f(100.0 * it.spent, "%.0f") + "% of its limit)"; }
    }
    r.removedDbReSong = correctionEnergyDb(original, restored);
    r.loudnessChangeLu = loudness[1] - loudness[0];
    r.truePeakChangeDb = truePeak[1] - truePeak[0];

    // findings: only what the numbers say
    std::size_t fewer = 0, more = 0;
    for (const auto& d : r.detectors) {
        if (d.after < d.before) ++fewer;
        const std::string change = std::to_string(d.before) + " -> " + std::to_string(d.after);
        const auto spots = [&](std::size_t n) { return std::to_string(n) + " " + d.kind + (n == 1 ? " spot" : " spots"); };
        if (d.after > d.before) ++more;
        if (d.made > 0)
{
            std::string where;
            std::size_t listed = 0;
            for (const auto& q : r.spots) {
                if (q.what != "new " + plainKind(d.kind)) continue;
                if (++listed > 40) break;
                const int m = static_cast<int>(q.sec / 60.0);
                char t[48];
                std::snprintf(t, sizeof t, "%s%d:%06.3f%s", where.empty() ? "" : ", ", m, q.sec - 60.0 * m, r.channels == 2 ? (q.channel == 0 ? " L" : " R") : "");
                where += t;
            }
            r.findings.push_back("NEW: " + spots(d.made) + " that the restoration itself made (" + d.kind + " " + change + "), at " + where + (listed > 40 ? " and more." : "."));
        }
        else if (d.after > d.before)
            r.findings.push_back("More " + d.kind + " events after restoration (" + change + ")" +
                                 (d.fresh > 0 ? ": all of them were in the song before and only stand out now; the restoration made none of them."
                                              : ": the restoration may have created new " + d.kind + " artefacts, or moved the detector's threshold."));
    }
    if (fewer) r.findings.push_back(std::to_string(fewer) + " detector(s) found fewer defects after restoration.");
    if (!fewer && !more) r.findings.push_back("The detectors found the same number of defects before and after.");
    r.findings.push_back(r.dnaPass ? "Musical DNA: the song's character is kept (" + std::to_string(r.dnaPassed) + " of " + std::to_string(r.dnaApplicable) + " checks pass)."
                                   : "Musical DNA: " + std::to_string(r.dnaApplicable - r.dnaPassed) + " check(s) fail; worst: " + r.dnaWorstName + ".");
    if (!r.dnaNote.empty()) r.findings.push_back(r.dnaNote);
    r.findings.push_back(r.budgetPass ? "Correction budget: within every limit; most spent: " + r.budgetWorst + "."
                                      : "Correction budget: " + std::to_string(r.budgetOver) + " limit(s) exceeded; most spent: " + r.budgetWorst + ".");
    if (!r.budgetNote.empty()) r.findings.push_back(r.budgetNote);
    if (!basis && !(r.budgetPass && r.dnaPass))
        r.findings.push_back("This check saw only the two files, so what a repair did on purpose (an S sound turned down, a click written over) counts here too; the restoration report takes that out first.");
    r.findings.push_back("Removed signal: " + f(r.removedDbReSong, "%.1f") + " dB relative to the song; loudness change " + f(r.loudnessChangeLu, "%+.2f") +
                         " LU; true-peak change " + f(r.truePeakChangeDb, "%+.2f") + " dB.");
    r.findings.push_back(r.audible.seconds > 0.0
                             ? "Would you hear it? " + f(r.audible.seconds, "%.1f") + " s of the song (" + f(100.0 * r.audible.share, "%.1f") + "%) changed by more than " +
                                   f(kAudibleDb, "%.1f") + " dB in some band; the biggest change is " + f(r.audible.strongestDb, "%.1f") + " dB at " +
                                   f(r.audible.strongestAtSec, "%.1f") + " s."
                             : "Would you hear it? No band changed by more than " + f(kAudibleDb, "%.1f") + " dB anywhere, so probably not.");
    r.findings.push_back("No clean reference exists for a real song, so none of this proves the song sounds better: it shows what changed and "
                         "whether the detectors and preservation checks agree. Only listening can confirm improvement.");
    return r;
}

std::string clockText(double sec) {
    const int s = static_cast<int>(std::max(0.0, sec));
    char b[24];
    std::snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}

std::vector<Spot> spotsBySecond(const std::vector<Spot>& spots) {
    std::vector<Spot> out;
    for (const auto& s : spots)
        if (out.empty() || static_cast<int>(s.sec) != static_cast<int>(out.back().sec)) out.push_back(s);
    return out;
}

std::string warningReason(const RealSongReport& r) {
    if (r.nonFinite) return "The app's own check found broken samples in the new song. Do not use it.";
    std::string what, more, standOut, out;
    std::size_t kinds = 0;
    for (const auto& d : r.detectors) {
        const std::string plain = plainKind(d.kind);
        if (d.made > 0) {
            what += (kinds++ ? " and " : "") + std::to_string(d.made) + " new " + plain + (d.made == 1 ? "" : "s");
        } else if (d.after > d.before) {
            auto& list = d.fresh > 0 ? standOut : more;
            list += (list.empty() ? "" : ", ") + plain + (d.fresh > 0 ? "s " : " ") + std::to_string(d.before) + " to " + std::to_string(d.after);
        }
    }
    const auto say = [&](const std::string& t) { out += (out.empty() ? "" : " ") + t; };
    if (!what.empty()) say("The app's own check hears " + what + " there.");
    if (!r.longChange.empty()) say("One change is longer than usual: " + r.longChange + ".");
    if (!r.budgetPass && r.budgetCredited) say("The repair changed more of the music around it than it should (" + r.budgetWorst + ").");
    if (!r.dnaPass && r.budgetCredited) say("The repair changed the character of the song more than it should (" + r.dnaWorstName + ").");
    if (!standOut.empty()) say("The check counts more than before (" + standOut + "), but the repair did not make them: they were in the song and stand out more now.");
    if (!more.empty()) say("The check counts more than before (" + more + ").");
    return out;
}

std::string warningText(const RealSongReport& r) {
    const std::string why = warningReason(r);
    if (why.empty() || r.spots.empty()) return why;
    const auto at = spotsBySecond(r.spots);
    constexpr std::size_t kNamed = 6;
    const std::size_t n = std::min(at.size(), kNamed);
    std::string t = "Listen closely at ";
    for (std::size_t i = 0; i < n; ++i) t += (i == 0 ? "" : i + 1 == at.size() ? " and " : ", ") + clockText(at[i].sec);
    if (at.size() > n) t += " and " + std::to_string(at.size() - n) + " more";
    return t + ". " + why;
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
    for (const auto& d : r.detectors)
        if (d.fresh > 0)
            o << "  " << d.kind << ": " << d.fresh << " of the " << d.after << " after are at new places; made by the restoration: " << d.made << ", in the song before: " << d.fresh - d.made << "\n";
    if (const auto w = warningText(r); !w.empty()) o << "\n  WARNING: " << w << "\n";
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
          << ",\"uncertainShareBefore\":" << num(d.lowConfidenceShareBefore)
          << ",\"newPlaces\":" << d.fresh << ",\"madeByRestoration\":" << d.made << "}";
    }
    o << "],\"dna\":{\"pass\":" << (r.dnaPass ? "true" : "false") << ",\"applicable\":" << r.dnaApplicable << ",\"passed\":" << r.dnaPassed
      << ",\"worst\":\"" << esc(r.dnaWorst) << "\",\"note\":\"" << esc(r.dnaNote) << "\"},\"budget\":{\"pass\":" << (r.budgetPass ? "true" : "false") << ",\"items\":" << r.budgetItems
      << ",\"over\":" << r.budgetOver << ",\"mostSpent\":\"" << esc(r.budgetWorst) << "\",\"note\":\"" << esc(r.budgetNote) << "\"},\"removedDbReSong\":" << num(r.removedDbReSong)
      << ",\"loudnessChangeLu\":" << num(r.loudnessChangeLu) << ",\"truePeakChangeDb\":" << num(r.truePeakChangeDb) << ",\"spectralDistanceDb\":"
      << num(r.spectralDistanceDb) << ",\"audibleChangeSeconds\":" << num(r.audible.seconds) << ",\"audibleChangeShare\":" << num(r.audible.share) << ",\"strongestChangeDb\":" << num(r.audible.strongestDb)
      << ",\"warning\":\"" << esc(warningText(r)) << "\",\"listenAt\":[";
    for (std::size_t i = 0; i < r.spots.size(); ++i)
        o << (i ? "," : "") << "{\"seconds\":" << num(r.spots[i].sec) << ",\"what\":\"" << esc(r.spots[i].what) << "\",\"channel\":" << r.spots[i].channel << "}";
    o << "],\"nonFinite\":" << r.nonFinite << ",\"findings\":[";
    for (std::size_t i = 0; i < r.findings.size(); ++i) o << (i ? "," : "") << "\"" << esc(r.findings[i]) << "\"";
    o << "]}";
    return o.str();
}

} // namespace cw::validation
