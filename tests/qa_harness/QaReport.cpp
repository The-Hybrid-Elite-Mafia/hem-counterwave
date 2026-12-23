#include "tests/qa_harness/QaReport.h"

#include <cstdio>
#include <fstream>
#include <sstream>

namespace qa {

std::string jsonEscape(const std::string& s) {
    std::string o;
    for (char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (ch) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", c);
                o += b;
            } else {
                o += ch;
            }
        }
    }
    return o;
}

std::string fmtNum(double v, int decimals) {
    if (std::isnan(v)) return "n/a";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    return b;
}

namespace {
std::string jnum(double v) {
    if (!std::isfinite(v)) return "null";
    char b[64];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}
const char* jbool(bool b) { return b ? "true" : "false"; }
} // namespace

void Report::add(Check c) {
    std::lock_guard<std::mutex> l(m_);
    std::printf("%s %-4s %-14s %s%s%s%s\n", c.notBuilt ? "NOT BUILT" : c.informational ? "INFO" : (c.pass ? "PASS" : "FAIL"), c.gate.c_str(), c.subject.c_str(), c.name.c_str(),
                std::isnan(c.value) ? "" : (": " + fmtNum(c.value, 3) + (c.unit.empty() ? "" : " " + c.unit)).c_str(),
                std::isnan(c.limit) ? "" : (" (limit " + fmtNum(c.limit, 3) + ")").c_str(), c.note.empty() ? "" : ("  [" + c.note + "]").c_str());
    std::fflush(stdout);
    checks_.push_back(std::move(c));
}

EngineRow& Report::row(const std::string& id) {
    std::lock_guard<std::mutex> l(m_);
    auto it = rows_.find(id);
    if (it == rows_.end()) {
        order_.push_back(id);
        it = rows_.emplace(id, EngineRow{}).first;
        it->second.id = id;
    }
    return it->second;
}

std::vector<Check> Report::checks() const {
    std::lock_guard<std::mutex> l(m_);
    return checks_;
}

std::vector<EngineRow> Report::rows() const {
    std::lock_guard<std::mutex> l(m_);
    std::vector<EngineRow> r;
    for (const auto& id : order_) r.push_back(rows_.at(id));
    return r;
}

int Report::failures() const {
    std::lock_guard<std::mutex> l(m_);
    int n = 0;
    for (const auto& c : checks_) n += (!c.informational && !c.notBuilt && !c.pass) ? 1 : 0;
    return n;
}

int Report::notBuilt() const {
    std::lock_guard<std::mutex> l(m_);
    int n = 0;
    for (const auto& c : checks_) n += c.notBuilt ? 1 : 0;
    return n;
}

void Report::setMeta(const std::string& k, const std::string& v) {
    std::lock_guard<std::mutex> l(m_);
    meta_.emplace_back(k, v);
}

bool Report::writeJson(const std::filesystem::path& file) const {
    const auto cs = checks();
    const auto rs = rows();
    std::ostringstream o;
    o << "{\n  \"meta\": {";
    {
        std::lock_guard<std::mutex> l(m_);
        for (std::size_t i = 0; i < meta_.size(); ++i) o << (i ? ", " : "") << "\"" << jsonEscape(meta_[i].first) << "\": \"" << jsonEscape(meta_[i].second) << "\"";
    }
    o << "},\n  \"failures\": " << failures() << ",\n  \"not_built\": " << notBuilt() << ",\n  \"checks_total\": " << cs.size() << ",\n  \"engines\": [\n";
    for (std::size_t i = 0; i < rs.size(); ++i) {
        const auto& r = rs[i];
        o << "    {\"id\": \"" << jsonEscape(r.id) << "\", \"description\": \"" << jsonEscape(r.description) << "\", \"model\": \"" << r.model
          << "\", \"pipeline_note\": \"" << jsonEscape(r.pipelineNote) << "\", \"artifact_delta_db\": " << jnum(r.artifactDeltaDb) << ", \"defect_unit\": \""
          << jsonEscape(r.defectUnit) << "\", \"clean_null_db\": " << jnum(r.cleanNullDb) << ", \"clean_bark_db\": " << jnum(r.cleanBarkDb)
          << ", \"max_true_peak_dbtp\": " << jnum(r.maxTruePeakDbtp) << ", \"input_true_peak_dbtp\": " << jnum(r.inputTruePeakDbtp)
          << ", \"allocations\": " << jnum(r.allocations) << ", \"rate_invariant\": " << jbool(r.rateInvariant) << ", \"block_invariant\": " << jbool(r.blockInvariant)
          << ", \"deterministic\": " << jbool(r.deterministic) << ", \"faults_clean\": " << jbool(r.faultsClean) << ", \"monotonic\": " << jbool(r.monotonic)
          << ", \"bypass_exact\": " << jbool(r.bypassExact) << ", \"denormal_ratio\": " << jnum(r.denormalRatio) << ", \"sweep_mag_dev_db\": " << jnum(r.sweepMagDevDb)
          << ", \"sweep_latency_samples\": " << jnum(r.sweepLatency) << ", \"thdn_delta_db\": " << jnum(r.thdnDeltaDb) << ", \"imd_delta_db\": " << jnum(r.imdDeltaDb) << ", \"thdn_out_db\": " << jnum(r.thdnOutDb) << ", \"imd_out_db\": " << jnum(r.imdOutDb)
          << ", \"seconds\": " << jnum(r.seconds) << "}" << (i + 1 < rs.size() ? "," : "") << "\n";
    }
    o << "  ],\n  \"checks\": [\n";
    for (std::size_t i = 0; i < cs.size(); ++i) {
        const auto& c = cs[i];
        o << "    {\"gate\": \"" << c.gate << "\", \"subject\": \"" << jsonEscape(c.subject) << "\", \"name\": \"" << jsonEscape(c.name) << "\", \"pass\": " << jbool(c.pass && !c.notBuilt) << ", \"not_built\": " << jbool(c.notBuilt)
          << ", \"informational\": " << jbool(c.informational) << ", \"value\": " << jnum(c.value) << ", \"limit\": " << jnum(c.limit) << ", \"unit\": \""
          << jsonEscape(c.unit) << "\", \"note\": \"" << jsonEscape(c.note) << "\"}" << (i + 1 < cs.size() ? "," : "") << "\n";
    }
    o << "  ]\n}\n";
    std::ofstream f(file, std::ios::binary);
    f << o.str();
    return static_cast<bool>(f);
}

bool Report::writeMarkdown(const std::filesystem::path& file) const {
    const auto cs = checks();
    const auto rs = rows();
    std::ostringstream o;
    o << "# QA harness report\n\n";
    {
        std::lock_guard<std::mutex> l(m_);
        for (const auto& [k, v] : meta_) o << "- **" << k << ":** " << v << "\n";
    }
    int gated = 0, failed = 0, missing = 0;
    for (const auto& c : cs) {
        gated += (c.informational || c.notBuilt) ? 0 : 1;
        missing += c.notBuilt ? 1 : 0;
        failed += (!c.informational && !c.notBuilt && !c.pass) ? 1 : 0;
    }
    o << "\n**Result: " << (failed ? "FAIL" : "PASS") << "** (" << gated - failed << " of " << gated << " gated checks passed, " << missing << " NOT BUILT, " << cs.size() - static_cast<std::size_t>(gated + missing)
      << " measurements reported)\n\n";
    o << "## Per-engine metrics\n\n";
    o << "| Engine | Model | Artifact delta (loudness-matched) | Clean null | Clean Bark max | True peak in -> out | Allocations | Rates / blocks / determinism | Bypass + 0% exact | Monotonic | Faults (NaN/Inf/+100 dB) | Denormal ratio |\n";
    o << "|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& r : rs) {
        auto yn = [](bool b) { return b ? "yes" : "**NO**"; };
        o << "| " << r.id << " | " << r.model << " | " << (std::isnan(r.artifactDeltaDb) ? "n/a" : (r.artifactDeltaDb > 300.0 ? std::string("restored exactly") : fmtNum(r.artifactDeltaDb) + " dB")) << (r.defectUnit.empty() ? "" : " (" + r.defectUnit + ")")
          << " | " << (std::isnan(r.cleanNullDb) ? "n/a" : (r.cleanNullDb <= -399.0 ? std::string("untouched") : fmtNum(r.cleanNullDb, 1) + " dB")) << " | "
          << (std::isnan(r.cleanBarkDb) ? "n/a" : fmtNum(r.cleanBarkDb, 2) + " dB") << " | " << fmtNum(r.inputTruePeakDbtp) << " -> " << fmtNum(r.maxTruePeakDbtp) << " dBTP | "
          << (std::isnan(r.allocations) ? "n/a" : fmtNum(r.allocations, 0)) << (r.model == "offline" ? " (offline, not a real-time path)" : " in the audio callback") << " | "
          << yn(r.rateInvariant) << " / " << yn(r.blockInvariant) << " / " << yn(r.deterministic) << " | " << yn(r.bypassExact) << " | " << yn(r.monotonic) << " | "
          << (r.faultsClean ? "clean" : "**NaN/Inf out**") << " | " << fmtNum(r.denormalRatio) << " |\n";
    }
    o << "\n## Measurement signals through each engine (100 %, reported, not gated)\n\n| Engine | Sweep magnitude deviation | Sweep latency (samples) | THD+N out (change), 997 Hz | IMD out (change), 19+20 kHz | Harness time |\n|---|---|---|---|---|---|\n";
    for (const auto& r : rs)
        o << "| " << r.id << " | " << fmtNum(r.sweepMagDevDb) << " dB | " << fmtNum(r.sweepLatency, 0) << " | " << fmtNum(r.thdnOutDb) << " dB (" << fmtNum(r.thdnDeltaDb) << ") | " << fmtNum(r.imdOutDb) << " dB (" << fmtNum(r.imdDeltaDb) << ") | "
          << fmtNum(r.seconds, 1) << " s |\n";
    bool notes = false;
    for (const auto& r : rs)
        if (!r.pipelineNote.empty()) {
            if (!notes) o << "\n## What an adapter cannot test\n\n";
            notes = true;
            o << "- **" << r.id << ":** " << r.pipelineNote << "\n";
        }
    o << "\n## NOT BUILT\n\n";
    if (!missing) o << "None.\n";
    // Three different things sit behind an empty rack slot, and none of them is a failed repair on a single mix:
    // planned and not written yet, working on stems only (Stem View), or built into another module.
    const char* const kinds[] = {"Planned, not built yet", "Works on stems only (Stem View), not on a single mix", "Built into another module"};
    auto kindOf = [](const std::string& note) { return note.find("Stem View") != std::string::npos ? 1 : note.find("Built into") != std::string::npos ? 2 : 0; };
    for (int k = 0; k < 3; ++k) {
        bool any = false;
        for (const auto& c : cs)
            if (c.notBuilt && kindOf(c.note) == k) {
                if (!any) o << "**" << kinds[k] << "**\n\n";
                any = true;
                o << "- " << c.subject << ": NOT BUILT" << (c.note.empty() ? "" : " - " + c.note) << "\n";
            }
        if (any) o << "\n";
    }
    o << "\n## Failed checks\n\n";
    if (!failed) o << "None.\n";
    for (const auto& c : cs)
        if (!c.informational && !c.notBuilt && !c.pass)
            o << "- " << c.gate << " " << c.subject << ": " << c.name << " = " << fmtNum(c.value, 3) << " " << c.unit << " (limit " << fmtNum(c.limit, 3) << ")" << (c.note.empty() ? "" : " - " + c.note) << "\n";
    o << "\n## Every check\n\n| Gate | Subject | Check | Result | Value | Limit | Note |\n|---|---|---|---|---|---|---|\n";
    for (const auto& c : cs)
        o << "| " << c.gate << " | " << c.subject << " | " << c.name << " | " << (c.notBuilt ? "**NOT BUILT**" : c.informational ? "info" : (c.pass ? "pass" : "**FAIL**")) << " | " << fmtNum(c.value, 3) << " " << c.unit
          << " | " << fmtNum(c.limit, 3) << " | " << c.note << " |\n";
    std::ofstream f(file, std::ios::binary);
    f << o.str();
    return static_cast<bool>(f);
}

} // namespace qa
