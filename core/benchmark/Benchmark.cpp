#include "core/benchmark/Benchmark.h"

#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/validation/RealSong.h"
#include "core/validation/Validation.h"
#include "engines/clean/AutoChain.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <sstream>

namespace cw::bench {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

std::string num(double v, int prec = 3) {
    if (!std::isfinite(v)) return "null";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}

std::string csvField(const std::string& s) {
    if (s.find_first_of(",\"\n") == std::string::npos) return s;
    std::string o = "\"";
    for (char c : s) o += c == '"' ? std::string("\"\"") : std::string(1, c);
    return o + "\"";
}

double since(std::chrono::steady_clock::time_point t0) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }

// Restores x with one method. Returns false (with a note) when the method could not run; "nothing to do" is success
// with the input returned unchanged.
bool restoreWith(const std::string& method, const AudioBuffer& x, AudioBuffer& out, std::string& note) {
    if (method == "gentle" || method == "deep") {
        const auto s = clean::presetSettings(method == "gentle" ? clean::Preset::GentleClean : clean::Preset::DeepClean);
        auto r = clean::runAutoChain(x, s, out);
        if (!r) { note = r.error(); return false; }
        note = "back-off steps " + std::to_string(r->backoffSteps);
        return true;
    }
    if (method == "continuum") {
        continuum::Settings s;
        auto plan = continuum::analyze(x, s);
        if (!plan) { note = plan.error(); return false; }
        std::string approved;
        for (auto& a : plan->actions) {
            a.approved = a.proposed;
            if (a.proposed) approved += (approved.empty() ? "" : "+") + a.id;
        }
        if (approved.empty()) {
            out = x;
            note = "nothing proposed: song left unchanged";
            return true;
        }
        auto r = continuum::execute(x, *plan, s);
        if (!r) { note = r.error(); return false; }
        out = std::move(r->restored);
        std::string kept;
        for (const auto& st : r->stages) kept += (kept.empty() ? "" : " ") + st.id + "=" + st.status;
        note = "approved " + approved + "; " + kept + (r->rejected.empty() ? std::string() : "; " + std::to_string(r->rejected.size()) + " rejected and skipped");
        return true;
    }
    note = "unknown method";
    return false;
}

void addRealSongMetrics(Row& row, const AudioBuffer& original, const AudioBuffer& restored) {
    auto rs = validation::validateRealSong(original, restored);
    if (!rs) {
        row.note += (row.note.empty() ? "" : "; ") + std::string("real-song validation failed: ") + rs.error();
        return;
    }
    row.m["removed_db_re_song"] = rs->removedDbReSong;
    row.m["loudness_change_lu"] = rs->loudnessChangeLu;
    row.m["true_peak_change_db"] = rs->truePeakChangeDb;
    row.m["spectral_distance_db"] = rs->spectralDistanceDb;
    row.m["dna_pass"] = rs->dnaPass ? 1.0 : 0.0;
    row.m["dna_passed"] = static_cast<double>(rs->dnaPassed);
    row.m["dna_applicable"] = static_cast<double>(rs->dnaApplicable);
    row.m["budget_pass"] = rs->budgetPass ? 1.0 : 0.0;
    row.m["non_finite"] = static_cast<double>(rs->nonFinite);
    double before = 0.0, after = 0.0;
    for (const auto& d : rs->detectors) {
        before += static_cast<double>(d.before);
        after += static_cast<double>(d.after);
        row.m["events_" + d.engine + "_before"] = static_cast<double>(d.before);
        row.m["events_" + d.engine + "_after"] = static_cast<double>(d.after);
    }
    row.m["events_before"] = before;
    row.m["events_after"] = after;
}

} // namespace

const std::vector<std::string> kRowMetrics = {
    "sdr_before_db", "sdr_after_db", "sdr_gain_db", "click_region_sdr_before_db", "click_region_sdr_after_db", "change_outside_clicks_share",
    "false_change_db_re_song", "removed_db_re_song", "loudness_change_lu", "true_peak_change_db", "spectral_distance_db", "dna_pass",
    "dna_passed", "dna_applicable", "budget_pass", "events_before", "events_after", "non_finite"};

Config Config::quick() {
    Config c;
    c.labSeconds = 8.0;
    c.labSeeds = {201};
    return c;
}

LabSong makeLabSong(double seconds, double sampleRate, std::uint64_t seed) {
    LabSong s;
    s.clean = lab::makeCleanStereo(lab::Material::Mix, sampleRate, seconds, seed);
    s.damaged = s.clean;
    lab::ClickSpec cs;
    cs.clicksPerSecond = 1.5;
    s.clicks = lab::injectClicks(s.damaged, cs, seed + 1);
    const double r = lab::rmsOf(s.clean);
    const double hum = r * std::pow(10.0, -35.0 / 20.0);
    for (int ch = 0; ch < s.damaged.channels(); ++ch) {
        auto& v = s.damaged.channel(ch);
        for (std::size_t i = 0; i < v.size(); ++i) {
            const double t = static_cast<double>(i) / sampleRate;
            v[i] += hum * (std::sin(2 * std::numbers::pi * 50 * t) + 0.5 * std::sin(2 * std::numbers::pi * 100 * t + 0.3) +
                           0.3 * std::sin(2 * std::numbers::pi * 150 * t + 1.0));
        }
    }
    lab::addInto(s.damaged, lab::makeHiss(s.clean, -38.0, false, 0.0, seed + 2));
    auto haze = lab::makeHaze(s.clean, -30.0, seed + 3);
    const std::size_t a = haze.frames() / 3, b = 2 * haze.frames() / 3;
    for (int ch = 0; ch < haze.channels(); ++ch)
        for (std::size_t i = 0; i < haze.frames(); ++i)
            if (i < a || i >= b) haze.channel(ch)[i] = 0.0;
    lab::addInto(s.damaged, haze);
    return s;
}

Result run(const Config& cfg, const compete::RunInfo& info) {
    Result res;
    res.info = info;
    res.config = cfg;
    const auto t0 = std::chrono::steady_clock::now();
    auto say = [&](const std::string& m) { if (cfg.progress) cfg.progress(m); };
    auto timed = [&](Row& row, const std::string& method, const AudioBuffer& x, AudioBuffer& out) {
        if (cfg.memory.active()) cfg.memory.resetPeak();
        const auto ts = std::chrono::steady_clock::now();
        row.ok = restoreWith(method, x, out, row.note);
        row.processSeconds = since(ts);
        row.audioSeconds = x.durationSeconds();
        row.realtimeFactor = row.processSeconds > 0.0 ? row.audioSeconds / row.processSeconds : 0.0;
        if (cfg.memory.active()) row.peakHeapMb = static_cast<double>(cfg.memory.peakBytes()) / (1024.0 * 1024.0);
    };

    for (std::uint64_t seed : cfg.labSeeds) {
        say("lab song seed " + std::to_string(seed) + " (" + num(cfg.labSeconds, 0) + " s)");
        const LabSong song = makeLabSong(cfg.labSeconds, cfg.labSampleRate, seed);
        std::vector<validation::Region> clicks;
        for (const auto& d : song.clicks) clicks.push_back({d.channel, d.start, d.length});
        for (int variant = 0; variant < (cfg.labClean ? 2 : 1); ++variant) {
            const bool damaged = variant == 0;
            const AudioBuffer& x = damaged ? song.damaged : song.clean;
            const std::string name = std::string(damaged ? "lab_damaged_" : "lab_clean_") + std::to_string(seed);
            Fixture fx;
            fx.set = "lab";
            fx.name = name;
            fx.sha256 = continuum::sampleFingerprint(x);
            fx.seconds = x.durationSeconds();
            fx.sampleRate = x.sampleRate();
            fx.channels = x.channels();
            fx.seed = seed;
            fx.source = damaged ? "lab Mix + clicks 1.5/s + 50 Hz hum family -35 dB + white hiss -38 dB + haze -30 dB (middle third)"
                                : "lab Mix, nothing injected (every change is a false repair)";
            res.fixtures.push_back(fx);
            for (const auto& method : cfg.methods) {
                say("  " + name + " / " + method);
                Row row;
                row.set = "lab";
                row.fixture = name;
                row.method = method;
                AudioBuffer out;
                timed(row, method, x, out);
                if (row.ok) {
                    if (damaged) {
                        row.m["sdr_before_db"] = validation::sdrDb(song.clean, song.damaged);
                        row.m["sdr_after_db"] = validation::sdrDb(song.clean, out);
                        row.m["sdr_gain_db"] = row.m["sdr_after_db"] - row.m["sdr_before_db"];
                        row.m["click_region_sdr_before_db"] = validation::regionSdrDb(song.clean, song.damaged, clicks);
                        row.m["click_region_sdr_after_db"] = validation::regionSdrDb(song.clean, out, clicks);
                    } else {
                        row.m["false_change_db_re_song"] = validation::correctionEnergyDb(x, out);
                    }
                    addRealSongMetrics(row, x, out);
                    if (damaged) row.m["change_outside_clicks_share"] = validation::changesOutside(song.clean, song.damaged, out, clicks, 64).sampleShare;
                }
                res.rows.push_back(std::move(row));
            }
        }
    }
    for (const auto& song : cfg.realSongs) {
        say("real song " + song.name + " (" + num(song.audio.durationSeconds(), 1) + " s)");
        Fixture fx;
        fx.set = "real";
        fx.name = song.name;
        fx.sha256 = continuum::sampleFingerprint(song.audio);
        fx.seconds = song.audio.durationSeconds();
        fx.sampleRate = song.audio.sampleRate();
        fx.channels = song.audio.channels();
        fx.source = song.path;
        res.fixtures.push_back(fx);
        for (const auto& method : cfg.methods) {
            say("  " + song.name + " / " + method);
            Row row;
            row.set = "real";
            row.fixture = song.name;
            row.method = method;
            AudioBuffer out;
            timed(row, method, song.audio, out);
            if (row.ok) addRealSongMetrics(row, song.audio, out);
            res.rows.push_back(std::move(row));
        }
    }
    res.seconds = since(t0);
    return res;
}

std::string rowsCsv(const std::vector<Row>& rows) {
    std::ostringstream o;
    o << "set,fixture,method,ok,audio_seconds,process_seconds,realtime_factor,peak_heap_mb";
    for (const auto& k : kRowMetrics) o << "," << k;
    o << ",note\n";
    for (const auto& r : rows) {
        o << r.set << "," << csvField(r.fixture) << "," << r.method << "," << (r.ok ? 1 : 0) << "," << num(r.audioSeconds) << "," << num(r.processSeconds) << ","
          << num(r.realtimeFactor) << "," << (r.peakHeapMb >= 0.0 ? num(r.peakHeapMb, 1) : std::string());
        for (const auto& k : kRowMetrics) {
            const auto it = r.m.find(k);
            o << "," << (it != r.m.end() && std::isfinite(it->second) ? num(it->second, 4) : std::string());
        }
        o << "," << csvField(r.note) << "\n";
    }
    return o.str();
}

std::string toJson(const Result& r) {
    std::ostringstream o;
    const auto& i = r.info;
    o << "{\"run\":{\"gitCommit\":\"" << esc(i.gitCommit) << "\",\"buildType\":\"" << esc(i.buildType) << "\",\"compiler\":\"" << esc(i.compiler)
      << "\",\"os\":\"" << esc(i.os) << "\",\"cpu\":\"" << esc(i.cpu) << "\",\"simd\":\"" << esc(i.simd) << "\",\"ramBytes\":" << i.ramBytes
      << ",\"hardwareThreads\":" << i.hardwareThreads << ",\"command\":\"" << esc(i.command) << "\",\"startedUtc\":\"" << esc(i.startedUtc)
      << "\",\"seconds\":" << num(r.seconds, 1) << "},\"config\":{\"labSeconds\":" << num(r.config.labSeconds, 1) << ",\"labSampleRate\":"
      << num(r.config.labSampleRate, 0) << ",\"labSeeds\":[";
    for (std::size_t k = 0; k < r.config.labSeeds.size(); ++k) o << (k ? "," : "") << r.config.labSeeds[k];
    o << "],\"methods\":[";
    for (std::size_t k = 0; k < r.config.methods.size(); ++k) o << (k ? "," : "") << "\"" << esc(r.config.methods[k]) << "\"";
    o << "]},\"fixtures\":[";
    for (std::size_t k = 0; k < r.fixtures.size(); ++k) {
        const auto& f = r.fixtures[k];
        o << (k ? "," : "") << "{\"set\":\"" << f.set << "\",\"name\":\"" << esc(f.name) << "\",\"sha256\":\"" << f.sha256 << "\",\"seconds\":" << num(f.seconds)
          << ",\"sampleRate\":" << num(f.sampleRate, 0) << ",\"channels\":" << f.channels << ",\"seed\":" << f.seed << ",\"source\":\"" << esc(f.source) << "\"}";
    }
    o << "],\"rows\":[";
    for (std::size_t k = 0; k < r.rows.size(); ++k) {
        const auto& w = r.rows[k];
        o << (k ? "," : "") << "{\"set\":\"" << w.set << "\",\"fixture\":\"" << esc(w.fixture) << "\",\"method\":\"" << w.method << "\",\"ok\":" << (w.ok ? "true" : "false")
          << ",\"audioSeconds\":" << num(w.audioSeconds) << ",\"processSeconds\":" << num(w.processSeconds) << ",\"realtimeFactor\":" << num(w.realtimeFactor)
          << ",\"peakHeapMb\":" << (w.peakHeapMb >= 0.0 ? num(w.peakHeapMb, 1) : std::string("null")) << ",\"metrics\":{";
        bool first = true;
        for (const auto& [key, v] : w.m) {
            o << (first ? "" : ",") << "\"" << esc(key) << "\":" << num(v, 4);
            first = false;
        }
        o << "},\"note\":\"" << esc(w.note) << "\"}";
    }
    o << "]}\n";
    return o.str();
}

std::string toMarkdown(const Result& r) {
    std::ostringstream o;
    const auto& i = r.info;
    auto get = [](const Row& w, const char* k) {
        const auto it = w.m.find(k);
        return it == w.m.end() ? kNaN : it->second;
    };
    auto cell = [](double v, int prec = 1) { return std::isfinite(v) ? num(v, prec) : std::string("-"); };
    o << "# HEM CounterWave full-song benchmark\n\nGenerated from the raw rows in `benchmark_rows.csv` / `benchmark_results.json` "
         "(nothing typed by hand).\n\n## Run facts\n\n| | |\n|---|---|\n| Commit | "
      << i.gitCommit << " |\n| Build | " << i.buildType << " |\n| Compiler | " << i.compiler << " |\n| OS | " << i.os << " |\n| CPU | " << i.cpu << " (" << i.hardwareThreads
      << " threads, " << i.simd << ") |\n| RAM | " << num(static_cast<double>(i.ramBytes) / 1073741824.0, 1) << " GB |\n| Command | `" << i.command << "` |\n| Started (UTC) | "
      << i.startedUtc << " |\n| Total time | " << num(r.seconds / 60.0, 1) << " min |\n\n## Fixtures\n\n| Set | Name | Length | Rate | SHA-256 (samples) | Made from |\n|---|---|---|---|---|---|\n";
    for (const auto& f : r.fixtures)
        o << "| " << f.set << " | " << f.name << " | " << num(f.seconds, 1) << " s | " << num(f.sampleRate, 0) << " | `" << f.sha256.substr(0, 16) << "...` | " << f.source << " |\n";

    o << "\n## Lab songs with a known clean original\n\nSDR = signal-to-distortion ratio against the clean original (higher is better). "
         "Click-region SDR = only the samples of the injected clicks. Outside share = share of samples away from clicks that changed "
         "(the broadband hum / hiss / haze make that large on purpose). On the clean song every change is a false repair.\n\n"
         "| Song | Method | SDR before | SDR after | Gain | Click SDR before -> after | False change re song | DNA | Budget | Time | x real time | Peak heap |\n"
         "|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& w : r.rows) {
        if (w.set != "lab") continue;
        o << "| " << w.fixture << " | " << w.method << " | ";
        if (!w.ok) { o << "FAILED: " << w.note << " |||||||||||\n"; continue; }
        o << cell(get(w, "sdr_before_db")) << " | " << cell(get(w, "sdr_after_db")) << " | " << cell(get(w, "sdr_gain_db"), 2) << " | "
          << (std::isfinite(get(w, "click_region_sdr_before_db")) ? cell(get(w, "click_region_sdr_before_db")) + " -> " + cell(get(w, "click_region_sdr_after_db")) : std::string("-"))
          << " | " << (std::isfinite(get(w, "false_change_db_re_song")) ? cell(get(w, "false_change_db_re_song")) + " dB" : std::string("-")) << " | "
          << (get(w, "dna_pass") == 1.0 ? "pass" : "FAIL") << " " << cell(get(w, "dna_passed"), 0) << "/" << cell(get(w, "dna_applicable"), 0) << " | "
          << (get(w, "budget_pass") == 1.0 ? "pass" : "over") << " | " << num(w.processSeconds, 1) << " s | " << num(w.realtimeFactor, 2) << " | "
          << (w.peakHeapMb >= 0.0 ? num(w.peakHeapMb, 0) + " MB" : std::string("not measured")) << " |\n";
    }
    o << "\n## Real songs (no clean original)\n\nEvents = repairable defects all detectors find in the file (before -> after). "
         "Removed = energy of (original - restored) re the song. Loudness / true peak change should stay near 0.\n\n"
         "| Song | Method | Events before -> after | Removed | Loudness change | True-peak change | Spectral distance | DNA | Budget | Time | x real time | Peak heap |\n"
         "|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& w : r.rows) {
        if (w.set != "real") continue;
        o << "| " << w.fixture << " | " << w.method << " | ";
        if (!w.ok) { o << "FAILED: " << w.note << " |||||||||||\n"; continue; }
        o << cell(get(w, "events_before"), 0) << " -> " << cell(get(w, "events_after"), 0) << " | " << cell(get(w, "removed_db_re_song")) << " dB | "
          << cell(get(w, "loudness_change_lu"), 2) << " LU | " << cell(get(w, "true_peak_change_db"), 2) << " dB | " << cell(get(w, "spectral_distance_db"), 2) << " dB | "
          << (get(w, "dna_pass") == 1.0 ? "pass" : "FAIL") << " " << cell(get(w, "dna_passed"), 0) << "/" << cell(get(w, "dna_applicable"), 0) << " | "
          << (get(w, "budget_pass") == 1.0 ? "pass" : "over") << " | " << num(w.processSeconds, 1) << " s | " << num(w.realtimeFactor, 2) << " | "
          << (w.peakHeapMb >= 0.0 ? num(w.peakHeapMb, 0) + " MB" : std::string("not measured")) << " |\n";
    }
    o << "\n## Notes per run\n\n";
    for (const auto& w : r.rows) o << "- " << w.fixture << " / " << w.method << ": " << (w.note.empty() ? std::string("-") : w.note) << "\n";
    return o.str();
}

} // namespace cw::bench
