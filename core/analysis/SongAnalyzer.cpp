#include "core/analysis/SongAnalyzer.h"

#include "core/engine/Units.h"
#include "core/numerics/Fft.h"
#include "engines/declick/DeclickEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace cw {

namespace {
ChannelStats channelStats(const std::vector<double>& x) {
    ChannelStats s;
    double peak = 0.0, sq = 0.0, sum = 0.0;
    for (double v : x) { peak = std::max(peak, std::fabs(v)); sq += v * v; sum += v; }
    const double n = static_cast<double>(std::max<std::size_t>(1, x.size()));
    s.peakDbfs = gainToDb(peak);
    s.rmsDbfs = gainToDb(std::sqrt(sq / n));
    s.dcOffset = sum / n;
    std::size_t i = 0;
    while (i < x.size()) {
        if (std::fabs(x[i]) >= 0.999) {
            std::size_t j = i + 1;
            while (j < x.size() && x[j] == x[i]) ++j;
            if (j - i >= 3) { ++s.fullScaleRuns; s.fullScaleSamples += j - i; }
            i = j;
        } else {
            ++i;
        }
    }
    return s;
}

SpectrumSummary spectrumSummary(const AudioBuffer& a) {
    SpectrumSummary s;
    const std::size_t nfft = 4096, hop = 2048;
    const double fs = a.sampleRate();
    if (a.frames() < nfft || fs <= 0) return s;
    const auto win = fft::hann(nfft);
    std::vector<double> acc(nfft / 2 + 1, 0.0), ps, frame(nfft);
    for (int c = 0; c < a.channels(); ++c) {
        const auto& x = a.channel(c);
        for (std::size_t st = 0; st + nfft <= x.size(); st += hop) {
            std::copy(x.begin() + static_cast<std::ptrdiff_t>(st), x.begin() + static_cast<std::ptrdiff_t>(st + nfft), frame.begin());
            fft::powerSpectrum(frame, win, ps);
            for (std::size_t k = 0; k < ps.size(); ++k) acc[k] += ps[k];
        }
    }
    double total = 0.0, above = 0.0, peak = 0.0;
    const double binHz = fs / static_cast<double>(nfft);
    for (std::size_t k = 1; k < acc.size(); ++k) {
        total += acc[k];
        if (static_cast<double>(k) * binHz >= 16000.0) above += acc[k];
    }
    // Smooth over ~1/6 octave before finding the bandwidth edge so single bins don't dominate.
    std::vector<double> sm(acc.size(), 0.0);
    for (std::size_t k = 1; k < acc.size(); ++k) {
        const std::size_t w = std::max<std::size_t>(1, k / 12);
        double v = 0.0; std::size_t cnt = 0;
        for (std::size_t j = (k > w ? k - w : 1); j <= std::min(acc.size() - 1, k + w); ++j) { v += acc[j]; ++cnt; }
        sm[k] = v / static_cast<double>(cnt);
        peak = std::max(peak, sm[k]);
    }
    if (total <= 0.0) return s;
    for (std::size_t k = acc.size() - 1; k >= 1; --k)
        if (sm[k] >= peak * 1e-6) { s.bandwidthHz = static_cast<double>(k) * binHz; break; }
    s.energyAbove16kHzDb = above > 0.0 ? 10.0 * std::log10(above / total) : -400.0;
    for (double fc = 31.25; fc <= 16000.0 * 1.01; fc *= 2.0) {
        double e = 0.0;
        for (std::size_t k = 1; k < acc.size(); ++k) {
            const double f = static_cast<double>(k) * binHz;
            if (f >= fc / std::sqrt(2.0) && f < fc * std::sqrt(2.0)) e += acc[k];
        }
        s.octaveBandDb.push_back(e > 0.0 ? 10.0 * std::log10(e / total) : -400.0);
    }
    return s;
}

std::string fmt(const char* f, double a) { char b[256]; std::snprintf(b, sizeof b, f, a); return b; }
std::string fmt2(const char* f, double a, double c) { char b[256]; std::snprintf(b, sizeof b, f, a, c); return b; }
} // namespace

AnalysisReport analyzeSong(const AudioBuffer& audio, const std::string& sha) {
    AnalysisReport r;
    r.sourceSha256 = sha;
    r.sampleRate = audio.sampleRate();
    r.channels = audio.channels();
    r.durationSeconds = audio.durationSeconds();
    for (int c = 0; c < audio.channels(); ++c) r.channelStats.push_back(channelStats(audio.channel(c)));
    r.spectrum = spectrumSummary(audio);

    declick::DeclickEngine eng;
    (void)eng.configure(audio.sampleRate(), audio.channels());
    r.clicks = eng.detect(audio);
    const std::size_t bins = static_cast<std::size_t>(std::ceil(r.durationSeconds));
    r.clicksPerSecondTimeline.assign(bins, 0.0);
    std::size_t clickCount = 0;
    double estimatedMs = 0.0;
    for (const auto& e : r.clicks.events) {
        if (!isRepairable(e)) continue;
        ++clickCount;
        estimatedMs += 1000.0 * static_cast<double>(e.length) / audio.sampleRate();
        const std::size_t b = static_cast<std::size_t>(static_cast<double>(e.start) / audio.sampleRate());
        if (b < bins) r.clicksPerSecondTimeline[b] += 1.0;
    }

    // ---- Plain-English findings (each sentence quotes the measurement it is based on).
    auto& pe = r.plainEnglish;
    for (int c = 0; c < r.channels; ++c) {
        const auto& s = r.channelStats[static_cast<std::size_t>(c)];
        const std::string name = r.channels == 2 ? (c == 0 ? "Left" : "Right") : "Channel " + std::to_string(c + 1);
        pe.push_back(name + fmt2(" channel peaks at %.2f dBFS with an average (RMS) level of %.2f dBFS.", s.peakDbfs, s.rmsDbfs));
        if (s.fullScaleRuns > 0)
            pe.push_back(name + " channel has " + std::to_string(s.fullScaleRuns) +
                         " places where the waveform sits flat at full scale for 3+ samples. That is a sign of hard "
                         "clipping. No clipping-repair engine is built yet, so this is reported only.");
        if (std::fabs(s.dcOffset) > 0.001)
            pe.push_back(name + fmt(" channel has a DC offset of %.4f (the waveform is shifted off centre).", s.dcOffset));
    }
    if (clickCount == 0) {
        pe.push_back("No clicks or pops were found at the default sensitivity. Doing nothing is the recommended action for clicks.");
    } else {
        pe.push_back("Found " + std::to_string(clickCount) + " suspected clicks/pops" +
                     fmt(" (%.1f per minute).", 60.0 * static_cast<double>(clickCount) / std::max(1e-9, r.durationSeconds)) +
                     fmt(" Repairing them would replace %.2f ms of audio in total with estimates built from the surrounding sound.", estimatedMs));
    }
    auto diag = [&](const char* k) { return r.clicks.diagnostics.count(k) ? r.clicks.diagnostics.at(k) : 0.0; };
    if (diag("zc_tick_regions") > 0) {
        std::string where;
        for (int c = 0; c < r.channels; ++c)
            for (int k = 0;; ++k) {
                const std::string key = "zc_region_ch" + std::to_string(c) + "_" + std::to_string(k);
                if (!r.clicks.diagnostics.count(key + "_start_s")) break;
                where += (where.empty() ? "" : "; ") + std::string(c == 0 ? "L " : "R ") +
                         fmt2("%.1f-%.1f s", r.clicks.diagnostics.at(key + "_start_s"), r.clicks.diagnostics.at(key + "_end_s")) +
                         fmt(" (bass %.0f Hz)", r.clicks.diagnostics.at(key + "_f0_hz"));
            }
        pe.push_back(fmt("Zero-crossing tick buzz (Artifact Genome HEM-AG-0001) found: %.0f ticks firing at both zero crossings of a sustained bass note, ",
                         diag("zc_ticks")) + "at " + where + ". This pattern is unconfirmed (the original was later judged fine by ear), so it is reported only and not repaired.");
    }
    if (diag("protected_events") > 0)
        pe.push_back(fmt("%.0f fast sharp hits", diag("protected_events")) +
                     fmt(" in %.0f dense burst(s) look like a musical roll, not a known defect, so they are protected and will not be repaired. ", diag("protected_bursts")) +
                     "They are listed as \"protected-transient\" in the report so you can check them by ear.");
    const double ignored = r.clicks.diagnostics.count("long_transients_ignored") ? r.clicks.diagnostics.at("long_transients_ignored") : 0.0;
    if (ignored > 0)
        pe.push_back(fmt("%.0f longer sudden sounds were found and left alone because they look like real musical hits (drums, plucks, consonants), not defects.", ignored));
    if (r.spectrum.bandwidthHz > 0.0)
        pe.push_back(fmt("The music has measurable content up to about %.0f Hz", r.spectrum.bandwidthHz) +
                     fmt(" (energy above 16 kHz is %.1f dB relative to the whole song).", r.spectrum.energyAbove16kHzDb));
    return r;
}

std::string toJson(const AnalysisReport& r) {
    std::ostringstream o;
    o.precision(10);
    auto esc = [](const std::string& s) {
        std::string t;
        for (char ch : s) { if (ch == '"' || ch == '\\') t.push_back('\\'); t.push_back(ch); }
        return t;
    };
    o << "{\n  \"tool\": \"HEM CounterWave\",\n  \"version\": \"" << CW_VERSION << "\",\n";
    o << "  \"source_sha256\": \"" << r.sourceSha256 << "\",\n";
    o << "  \"sample_rate_hz\": " << r.sampleRate << ",\n  \"channels\": " << r.channels
      << ",\n  \"duration_s\": " << r.durationSeconds << ",\n  \"channel_stats\": [";
    for (std::size_t i = 0; i < r.channelStats.size(); ++i) {
        const auto& s = r.channelStats[i];
        o << (i ? ", " : "") << "{\"peak_dbfs\": " << s.peakDbfs << ", \"rms_dbfs\": " << s.rmsDbfs << ", \"dc_offset\": " << s.dcOffset
          << ", \"full_scale_runs\": " << s.fullScaleRuns << ", \"full_scale_samples\": " << s.fullScaleSamples << "}";
    }
    o << "],\n  \"spectrum\": {\"bandwidth_hz\": " << r.spectrum.bandwidthHz << ", \"energy_above_16k_db\": " << r.spectrum.energyAbove16kHzDb
      << ", \"octave_band_db\": [";
    for (std::size_t i = 0; i < r.spectrum.octaveBandDb.size(); ++i) o << (i ? ", " : "") << r.spectrum.octaveBandDb[i];
    o << "]},\n  \"click_detection\": {\"engine\": \"" << r.clicks.engineId << "\", \"diagnostics\": {";
    bool first = true;
    for (auto& [k, v] : r.clicks.diagnostics) { o << (first ? "" : ", ") << "\"" << k << "\": " << v; first = false; }
    o << "}, \"events\": [";
    for (std::size_t i = 0; i < r.clicks.events.size(); ++i) {
        const auto& e = r.clicks.events[i];
        o << (i ? ",\n    " : "\n    ") << "{\"channel\": " << e.channel << ", \"start\": " << e.start << ", \"length\": " << e.length
          << ", \"kind\": \"" << e.kind << "\""
          << (e.genomeId.empty() ? std::string() : ", \"genome\": \"" + e.genomeId + "\"") << ", \"peak_score\": " << e.peakScore << ", \"confidence_heuristic\": " << e.confidence << "}";
    }
    o << "]},\n  \"clicks_per_second_timeline\": [";
    for (std::size_t i = 0; i < r.clicksPerSecondTimeline.size(); ++i) o << (i ? ", " : "") << r.clicksPerSecondTimeline[i];
    o << "],\n  \"plain_english\": [";
    for (std::size_t i = 0; i < r.plainEnglish.size(); ++i) o << (i ? ",\n    " : "\n    ") << "\"" << esc(r.plainEnglish[i]) << "\"";
    o << "\n  ]\n}\n";
    return o.str();
}

} // namespace cw
