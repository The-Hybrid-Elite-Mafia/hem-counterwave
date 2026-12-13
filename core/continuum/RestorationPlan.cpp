#include "core/continuum/RestorationPlan.h"

#include "engines/declick/DeclickEngine.h"

#include <cstdio>
#include <sstream>

namespace cw {

RestorationPlan buildPlan(const AnalysisReport& r) {
    RestorationPlan p;
    p.sourceSha256 = r.sourceSha256;
    std::size_t clicks = 0, samples = 0;
    DetectionResult onlyClicks;
    onlyClicks.engineId = r.clicks.engineId;
    onlyClicks.diagnostics = r.clicks.diagnostics;
    for (const auto& e : r.clicks.events)
        if (isRepairable(e)) { ++clicks; samples += e.length; onlyClicks.events.push_back(e); }
    if (clicks > 0) {
        PlannedAction a;
        a.engineId = "cw.declick";
        char buf[512];
        std::snprintf(buf, sizeof buf, "%zu suspected clicks/pops/ticks across the song.", clicks);
        a.whatWasDetected = buf;
        std::snprintf(buf, sizeof buf, "%zu samples (%.2f ms) inside the detected clicks/ticks will be replaced.", samples,
                      1000.0 * static_cast<double>(samples) / r.sampleRate);
        a.whatWillChange = buf;
        a.whatIsPreserved = "Every other sample of the song is left bit-for-bit identical.";
        a.whatIsEstimated = "Replaced samples are statistical estimates (least-squares autoregressive interpolation) "
                            "computed from the clean audio on both sides. They are not recovered original audio.";
        a.events = onlyClicks;
        p.actions.push_back(a);
    }
    for (std::size_t c = 0; c < r.channelStats.size(); ++c)
        if (r.channelStats[c].fullScaleRuns > 0)
            p.reportedButNotRepaired.push_back("Possible hard clipping on channel " + std::to_string(c + 1) +
                                               " (declipping engine not built yet).");
    return p;
}

std::string toPlainText(const RestorationPlan& p) {
    std::ostringstream o;
    o << "RESTORATION PLAN for source " << p.sourceSha256.substr(0, 16) << "...\n";
    if (p.actions.empty()) o << "  No repairs proposed. Doing nothing is the recommended action.\n";
    for (std::size_t i = 0; i < p.actions.size(); ++i) {
        const auto& a = p.actions[i];
        o << "  [" << (i + 1) << "] " << a.engineId << (a.approved ? "  (APPROVED)" : "  (awaiting approval)") << "\n"
          << "      Detected:   " << a.whatWasDetected << "\n"
          << "      Will change: " << a.whatWillChange << "\n"
          << "      Preserved:  " << a.whatIsPreserved << "\n"
          << "      Estimated:  " << a.whatIsEstimated << "\n";
    }
    for (const auto& s : p.reportedButNotRepaired) o << "  Reported only: " << s << "\n";
    return o.str();
}

std::expected<RestoreOutcome, std::string> executePlan(const AudioBuffer& original, const std::string& sha,
                                                       const RestorationPlan& plan, double strengthPercent, double declickMethod) {
    if (sha != plan.sourceSha256) return std::unexpected("plan was made for a different source file (hash mismatch)");
    bool any = false;
    for (const auto& a : plan.actions) any = any || a.approved;
    if (!any) return std::unexpected("nothing approved: restoration refused");

    RestoreOutcome out;
    out.restored = original;
    for (const auto& a : plan.actions) {
        if (!a.approved) continue;
        if (a.engineId != "cw.declick") return std::unexpected("unknown engine in plan: " + a.engineId);
        declick::DeclickEngine eng;
        if (auto c = eng.configure(original.sampleRate(), original.channels()); !c) return std::unexpected(c.error());
        if (auto s = eng.setParameter("strength", strengthPercent); !s) return std::unexpected(s.error());
        if (auto s = eng.setParameter("method", declickMethod); !s) return std::unexpected(s.error());
        eng.setBypassed(false);
        AudioBuffer next;
        auto rep = eng.process(out.restored, a.events, next);
        if (!rep) return std::unexpected(rep.error());
        out.restored = std::move(next);
        out.report.samplesModified += rep->samplesModified;
        out.report.samplesEstimated += rep->samplesEstimated;
        out.report.eventsRepaired += rep->eventsRepaired;
        out.report.eventsSkipped += rep->eventsSkipped;
        for (const auto& [m, n] : rep->methodWins) out.report.methodWins[m] += n;
        out.report.notes.insert(out.report.notes.end(), rep->notes.begin(), rep->notes.end());
    }
    out.residual = AudioBuffer(original.channels(), original.frames(), original.sampleRate());
    for (int c = 0; c < original.channels(); ++c)
        for (std::size_t i = 0; i < original.frames(); ++i)
            out.residual.channel(c)[i] = out.restored.channel(c)[i] - original.channel(c)[i];
    return out;
}

} // namespace cw
