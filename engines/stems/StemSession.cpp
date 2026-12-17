#include "engines/stems/StemSession.h"


#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <new>
#include <optional>
#include <sstream>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace cw::stems {

namespace {

double toDb(double ratio) { return ratio > 0.0 ? 10.0 * std::log10(ratio) : -400.0; } // energy ratio -> dB

double energy(const AudioBuffer& a) {
    double e = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (double v : a.channel(c)) e += v * v;
    return e;
}

double diffEnergy(const AudioBuffer& a, const AudioBuffer& b) {
    double e = 0.0;
    for (int c = 0; c < a.channels(); ++c) {
        const auto& x = a.channel(c);
        const auto& y = b.channel(c);
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double d = x[i] - y[i];
            e += d * d;
        }
    }
    return e;
}

double peakOf(const AudioBuffer& a) {
    double p = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (double v : a.channel(c)) p = std::max(p, std::fabs(v));
    return p;
}

double rmsDbfs(const AudioBuffer& a) {
    const double n = static_cast<double>(a.frames()) * static_cast<double>(std::max(1, a.channels()));
    return n > 0.0 ? toDb(energy(a) / n) : -400.0;
}

void addInto(AudioBuffer& acc, const AudioBuffer& x) {
    for (int c = 0; c < acc.channels(); ++c) {
        auto& d = acc.channel(c);
        const auto& s = x.channel(c);
        for (std::size_t i = 0; i < d.size(); ++i) d[i] += s[i];
    }
}

std::string esc(const std::string& t) {
    std::string u;
    for (char ch : t) {
        if (ch == '"' || ch == '\\') u.push_back('\\');
        if (static_cast<unsigned char>(ch) < 0x20) continue;
        u.push_back(ch);
    }
    return u;
}

double gib(std::uint64_t b) { return static_cast<double>(b) / (1024.0 * 1024.0 * 1024.0); }

} // namespace

std::string labelFromFilename(const std::string& path) {
    std::string stem = std::filesystem::path(path).stem().string();
    const auto open = stem.rfind('(');
    const auto close = stem.rfind(')');
    if (open != std::string::npos && close != std::string::npos && close > open + 1 && close == stem.size() - 1)
        return stem.substr(open + 1, close - open - 1);
    std::replace(stem.begin(), stem.end(), '_', ' ');
    return stem;
}

std::expected<StemFolder, std::string> scanStemFolder(const std::filesystem::path& folder, const std::filesystem::path& mixOverride) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return std::unexpected("not a folder: " + folder.string());
    std::vector<fs::path> wavs;
    for (const auto& e : fs::directory_iterator(folder, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string ext = e.path().extension().string();
        for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (ext == ".wav") wavs.push_back(e.path());
    }
    if (ec) return std::unexpected("could not read the folder: " + ec.message());
    std::sort(wavs.begin(), wavs.end());
    StemFolder sf;
    sf.mix = mixOverride;
    if (sf.mix.empty()) {
        for (const auto& w : wavs) {
            std::string st = w.stem().string();
            for (char& ch : st) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            if (st.rfind("MIX", 0) == 0) { sf.mix = w; break; }
        }
    }
    if (sf.mix.empty()) {
        for (const auto& w : wavs) {
            const std::string st = w.stem().string();
            if (st.find('(') != std::string::npos) continue;
            int matches = 0;
            for (const auto& o : wavs)
                if (o.stem().string().rfind(st + " (", 0) == 0) ++matches;
            if (matches >= 2) { sf.mix = w; break; }
        }
    }
    for (const auto& w : wavs) {
        if (!sf.mix.empty() && fs::equivalent(w, sf.mix, ec)) continue;
        sf.stems.push_back(w);
    }
    if (sf.stems.size() < 2)
        return std::unexpected("found " + std::to_string(sf.stems.size()) + " stem WAV file(s) in " + folder.string() + "; need at least 2");
    if (sf.stems.size() > kMaxStems)
        return std::unexpected(std::to_string(sf.stems.size()) + " stems found; the limit is " + std::to_string(kMaxStems));
    return sf;
}

std::uint64_t physicalMemoryBytes() {
#ifdef _WIN32
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) return static_cast<std::uint64_t>(ms.ullTotalPhys);
    return 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long size = sysconf(_SC_PAGE_SIZE);
    if (pages <= 0 || size <= 0) return 0;
    return static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(size);
#endif
}

MemoryPlan planMemory(std::size_t stems, std::size_t activeStems, std::size_t frames, int channels, double sampleRate, bool mixGiven,
                      std::uint64_t physicalBytes, double budgetFraction, int maxWorkers) {
    MemoryPlan m;
    const double F = static_cast<double>(frames);
    const double C = static_cast<double>(std::max(1, channels));
    m.physicalBytes = physicalBytes;
    m.inputBytes = static_cast<std::uint64_t>(static_cast<double>(stems) * F * C * 8.0);
    m.sumsBytes = static_cast<std::uint64_t>((mixGiven ? 3.0 : 2.0) * F * C * 8.0);
    // Stage 1, one channel: a float magnitude store per active stem (STFT hop N/4 -> about 2 values per sample),
    // one complex spectrogram, gain + leak fields, percentile scratch and the resynthesised channel: (8a + 80) bytes per frame.
    (void)sampleRate;
    // Plus a float copy of every active stem (all channels) kept to measure what stage 1 took out.
    m.bleedBytes = activeStems >= 2 ? static_cast<std::uint64_t>((8.0 * static_cast<double>(activeStems) + 80.0) * F +
                                                                 4.0 * static_cast<double>(activeStems) * F * C)
                                    : 0;
    m.perWorkerBytes = static_cast<std::uint64_t>(kCleanupBytesPerChannelSample * F * C);
    const std::uint64_t fixed = m.inputBytes + m.sumsBytes;
    const double frac = std::clamp(budgetFraction, 0.05, 0.95);
    m.budgetBytes = physicalBytes > 0 ? static_cast<std::uint64_t>(frac * static_cast<double>(physicalBytes)) : 0;
    int hw = static_cast<int>(std::thread::hardware_concurrency());
    if (hw <= 0) hw = 2;
    const int cap = std::max(1, maxWorkers > 0 ? maxWorkers : hw / 2);
    int w = 1;
    if (m.budgetBytes > fixed && m.perWorkerBytes > 0)
        w = static_cast<int>((m.budgetBytes - fixed) / m.perWorkerBytes);
    w = std::clamp(w, 1, cap);
    w = std::min<int>(w, static_cast<int>(std::max<std::size_t>(1, activeStems)));
    m.workers = w;
    const std::uint64_t cleanupPeak = fixed + static_cast<std::uint64_t>(w) * m.perWorkerBytes;
    m.peakBytes = std::max(fixed + m.bleedBytes, cleanupPeak);
    const std::uint64_t oneWorker = std::max(fixed + m.bleedBytes, fixed + m.perWorkerBytes);
    m.fits = physicalBytes == 0 || static_cast<double>(oneWorker) <= 0.8 * static_cast<double>(physicalBytes);
    char b[256];
    std::snprintf(b, sizeof b, "%zu stems (%zu active), est. peak %.1f GB with %d stem%s at a time, budget %.1f of %.1f GB installed%s", stems,
                  activeStems, gib(m.peakBytes), w, w == 1 ? "" : "s", gib(m.budgetBytes), gib(physicalBytes),
                  m.fits ? "" : " - NOT ENOUGH RAM even one stem at a time");
    m.note = b;
    return m;
}

std::expected<SessionResult, std::string> runStemSession(std::vector<StemInput>& stems, const AudioBuffer* mix, const clean::ChainSettings& s,
                                                         const SessionOptions& o, const StemSink& sink, AudioBuffer* rebuiltMix,
                                                         AudioBuffer* stemSum) {
    const auto t0 = std::chrono::steady_clock::now();
    if (stems.empty()) return std::unexpected("no stems");
    if (stems.size() > kMaxStems) return std::unexpected("too many stems (" + std::to_string(stems.size()) + "); the limit is " + std::to_string(kMaxStems));
    const AudioBuffer& ref = stems[0].audio;
    if (ref.frames() == 0 || ref.channels() == 0) return std::unexpected("stem 1 (" + stems[0].label + ") is empty");
    for (std::size_t i = 0; i < stems.size(); ++i) {
        const auto& a = stems[i].audio;
        if (a.sampleRate() != ref.sampleRate())
            return std::unexpected("stem " + std::to_string(i + 1) + " (" + stems[i].label + ") has a different sample rate");
        if (a.channels() != ref.channels())
            return std::unexpected("stem " + std::to_string(i + 1) + " (" + stems[i].label + ") has a different channel count");
        if (a.frames() != ref.frames())
            return std::unexpected("stem " + std::to_string(i + 1) + " (" + stems[i].label + ") has a different length; stems of one song must line up");
    }
    if (mix && (mix->sampleRate() != ref.sampleRate() || mix->channels() != ref.channels() || mix->frames() != ref.frames()))
        return std::unexpected("the full mix must have the same sample rate, channel count and length as the stems");

    const std::size_t S = stems.size();
    SessionResult res;
    res.stems.resize(S);
    res.reports.resize(S);
    std::vector<bool> use(S, false);
    const double silentLin = std::pow(10.0, o.silentPeakDbfs / 20.0);
    std::size_t active = 0;
    for (std::size_t i = 0; i < S; ++i) {
        auto& st = res.stems[i];
        st.label = stems[i].label;
        const double pk = peakOf(stems[i].audio);
        st.peakDbfs = pk > 0.0 ? 20.0 * std::log10(pk) : -400.0;
        st.rmsDbfs = rmsDbfs(stems[i].audio);
        st.silent = pk < silentLin;
        use[i] = !st.silent;
        active += use[i] ? 1 : 0;
    }

    const std::uint64_t ram = o.ramBytesOverride ? o.ramBytesOverride : physicalMemoryBytes();
    res.memory = planMemory(S, active, ref.frames(), ref.channels(), ref.sampleRate(), mix != nullptr, ram, o.budgetFraction, o.maxWorkers);
    if (!res.memory.fits) return std::unexpected("not enough memory: " + res.memory.note);

    // Original stem sum (for the recombine check), then stage 1 in place.
    AudioBuffer origSum(ref.channels(), ref.frames(), ref.sampleRate());
    for (const auto& st : stems) addInto(origSum, st.audio);
    std::vector<double> stemEnergy(S);
    for (std::size_t i = 0; i < S; ++i) stemEnergy[i] = energy(stems[i].audio);

    // Optional AI Rebuild on the original stems, before stage 1 touches them.
    std::vector<std::optional<AudioBuffer>> aiOut(S);
    if (o.aiRebuild) {
        for (std::size_t i = 0; i < S; ++i) {
            if (!use[i]) continue;
            auto r = o.aiRebuild(i, stems[i].label, stems[i].audio);
            if (!r) return std::unexpected("AI Rebuild on stem " + std::to_string(i + 1) + " (" + stems[i].label + "): " + r.error());
            if (!*r) continue;
            if (!(*r)->sameShape(stems[i].audio)) return std::unexpected("AI Rebuild returned a stem of the wrong shape");
            res.stems[i].aiRebuilt = true;
            res.stems[i].aiChangedReStemDb = stemEnergy[i] > 0.0 ? toDb(diffEnergy(stems[i].audio, **r) / stemEnergy[i]) : -400.0;
            aiOut[i] = std::move(**r);
        }
    }

    std::vector<std::vector<double>> bleedDb(S);
    if (active >= 2 && s.enableStage[1] && s.strength > 0.0) {
        // Stage 1 needs the pre-bleed stem to measure what it took out; keep only a per-stem energy figure, computed
        // channel by channel against a copy of that one stem.
        std::vector<AudioBuffer> buf;
        buf.reserve(S);
        for (auto& st : stems) buf.push_back(std::move(st.audio));
        // Energy difference needs the originals; origSum alone cannot give it per stem. Hold a float copy instead of a
        // double one: 4 bytes per sample per active stem.
        std::vector<std::vector<std::vector<float>>> keep(S);
        for (std::size_t i = 0; i < S; ++i) {
            if (!use[i]) continue;
            keep[i].resize(static_cast<std::size_t>(buf[i].channels()));
            for (int c = 0; c < buf[i].channels(); ++c)
                keep[i][static_cast<std::size_t>(c)].assign(buf[i].channel(c).begin(), buf[i].channel(c).end());
        }
        auto r = clean::applyStemBleed(buf, use, s);
        for (std::size_t i = 0; i < S; ++i) stems[i].audio = std::move(buf[i]);
        if (!r) return std::unexpected(r.error());
        bleedDb = std::move(*r);
        for (std::size_t i = 0; i < S; ++i) {
            if (!use[i]) continue;
            double e = 0.0;
            for (int c = 0; c < stems[i].audio.channels(); ++c) {
                const auto& y = stems[i].audio.channel(c);
                const auto& x = keep[i][static_cast<std::size_t>(c)];
                for (std::size_t k = 0; k < y.size(); ++k) {
                    const double d = static_cast<double>(x[k]) - y[k];
                    e += d * d;
                }
            }
            keep[i].clear();
            keep[i].shrink_to_fit();
            res.stems[i].bleedRemovedReStemDb = stemEnergy[i] > 0.0 ? toDb(e / stemEnergy[i]) : -400.0;
            for (std::size_t j = 0; j < bleedDb[i].size(); ++j)
                if (j != i && use[j]) res.stems[i].bleedFromDb.push_back({stems[j].label, bleedDb[i][j]});
        }
    }

    // Stages 2-5, `workers` stems side by side. Silent stems go straight to the sink.
    AudioBuffer cleanedSum(ref.channels(), ref.frames(), ref.sampleRate());
    std::mutex sinkMutex;
    std::atomic<std::size_t> next{0};
    std::string firstError;
    auto deliver = [&](std::size_t i, const AudioBuffer& out, clean::ChainReport rep) {
        std::lock_guard lock(sinkMutex);
        addInto(cleanedSum, out);
        if (sink) sink(i, out, rep);
        res.reports[i] = std::move(rep);
    };
    auto work = [&]() {
        for (;;) {
            const std::size_t i = next.fetch_add(1);
            if (i >= S) return;
            {
                std::lock_guard lock(sinkMutex);
                if (!firstError.empty()) return;
            }
            try {
                if (!use[i]) {
                    clean::ChainReport rep;
                    rep.preset = s.presetName;
                    rep.requestedStrength = s.strength;
                    rep.masteringBypassed = true;
                    rep.outputPeakDbfs = res.stems[i].peakDbfs;
                    rep.notes.push_back("Silent stem (peak below the silence threshold): passed through unchanged.");
                    deliver(i, stems[i].audio, std::move(rep));
                    continue;
                }
                if (aiOut[i]) {
                    clean::ChainReport rep;
                    rep.preset = s.presetName;
                    rep.requestedStrength = s.strength;
                    rep.masteringBypassed = true;
                    const double pk = peakOf(*aiOut[i]);
                    rep.outputPeakDbfs = pk > 0.0 ? 20.0 * std::log10(pk) : -400.0;
                    char b[200];
                    std::snprintf(b, sizeof b, "AI Rebuild (generative) replaced this stem; it changed %.1f dB re the stem. The DSP chain was not run on it.",
                                  res.stems[i].aiChangedReStemDb);
                    rep.notes.push_back(b);
                    deliver(i, *aiOut[i], std::move(rep));
                    aiOut[i].reset();
                    stems[i].audio = AudioBuffer();
                    continue;
                }
                if (s.strength <= 0.0) {
                    // v1.3.1: strength 0 is an exact bypass, as in the single-file chain (the cleanup stages used to
                    // run at strength 0 and still change the stem by float rounding)
                    clean::ChainReport rep;
                    rep.preset = s.presetName;
                    rep.requestedStrength = s.strength;
                    rep.masteringBypassed = true;
                    rep.outputPeakDbfs = res.stems[i].peakDbfs;
                    rep.notes.push_back("Strength 0: output is bit-identical to the stem.");
                    deliver(i, stems[i].audio, std::move(rep));
                    continue;
                }
                AudioBuffer out;
                auto rep = clean::runCleanupStages(stems[i].audio, s, out, true);
                if (o.guard) {
                    auto g = o.guard(i, stems[i].label, stems[i].audio, std::move(out), rep);
                    if (!g) throw std::runtime_error(g.error());
                    out = std::move(*g);
                }
                if (!rep.stages.empty()) {
                    if (bleedDb[i].empty()) rep.stages[0].status = active < 2 ? "skipped: fewer than two non-silent stems" : rep.stages[0].status;
                    else rep.stages[0].status = "applied (see stem session report)";
                }
                const double e = diffEnergy(stems[i].audio, out);
                res.stems[i].cleanupRemovedReStemDb = stemEnergy[i] > 0.0 ? toDb(e / stemEnergy[i]) : -400.0;
                deliver(i, out, std::move(rep));
                // This stem's input is no longer needed: free it so the next worker has room.
                stems[i].audio = AudioBuffer();
            } catch (const std::bad_alloc&) {
                std::lock_guard lock(sinkMutex);
                if (firstError.empty()) firstError = "out of memory while cleaning stem " + std::to_string(i + 1) + " (" + stems[i].label + ")";
                return;
            } catch (const std::exception& ex) {
                std::lock_guard lock(sinkMutex);
                if (firstError.empty()) firstError = "stem " + std::to_string(i + 1) + " (" + stems[i].label + "): " + ex.what();
                return;
            }
        }
    };
    {
        std::vector<std::jthread> pool;
        for (int w = 1; w < res.memory.workers; ++w) pool.emplace_back(work);
        work();
    }
    if (!firstError.empty()) return std::unexpected(firstError);
    res.workersUsed = res.memory.workers;

    // Recombine check.
    auto& rc = res.recombine;
    rc.mixGiven = mix != nullptr;
    rc.stemSumRmsDbfs = rmsDbfs(origSum);
    const double eSum = energy(origSum);
    rc.cleanedVsSumDb = eSum > 0.0 ? toDb(diffEnergy(cleanedSum, origSum) / eSum) : -400.0;
    double g = 1.0;
    if (mix) {
        rc.mixRmsDbfs = rmsDbfs(*mix);
        double xy = 0.0;
        for (int c = 0; c < mix->channels(); ++c) {
            const auto& a = origSum.channel(c);
            const auto& b = mix->channel(c);
            for (std::size_t k = 0; k < a.size(); ++k) xy += a[k] * b[k];
        }
        if (eSum > 0.0 && xy > 0.0) g = xy / eSum;
        rc.fittedGainDb = 20.0 * std::log10(g);
        double er = 0.0;
        for (int c = 0; c < mix->channels(); ++c) {
            const auto& a = origSum.channel(c);
            const auto& b = mix->channel(c);
            for (std::size_t k = 0; k < a.size(); ++k) {
                const double d = b[k] - g * a[k];
                er += d * d;
            }
        }
        const double eMix = energy(*mix);
        rc.sumVsMixResidualDb = eMix > 0.0 ? toDb(er / eMix) : -400.0;
    }
    // Rebuilt mix. With a full mix: mix - gain * (original stem sum - cleaned stem sum), so the song keeps everything the
    // separation did not capture and loses exactly what cleaning took out of the stems. Without one: the cleaned stem sum.
    AudioBuffer rebuilt;
    if (mix) {
        rebuilt = *mix;
        for (int c = 0; c < rebuilt.channels(); ++c) {
            auto& y = rebuilt.channel(c);
            const auto& a = origSum.channel(c);
            const auto& b = cleanedSum.channel(c);
            for (std::size_t k = 0; k < y.size(); ++k) y[k] -= g * (a[k] - b[k]);
        }
    }
    if (g != 1.0)
        for (int c = 0; c < cleanedSum.channels(); ++c)
            for (double& v : cleanedSum.channel(c)) v *= g;
    if (!mix) rebuilt = cleanedSum;
    const double pk = peakOf(rebuilt);
    rc.rebuiltPeakDbfs = pk > 0.0 ? 20.0 * std::log10(pk) : -400.0;
    rc.rebuiltAboveFullScale = pk > 1.0;
    if (rebuiltMix) *rebuiltMix = std::move(rebuilt);
    if (stemSum) *stemSum = std::move(cleanedSum);
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return res;
}

std::string toPlainText(const SessionResult& r) {
    std::ostringstream o;
    char b[512];
    o << "HEM CONTINUUM STEM SESSION\n";
    o << "  Memory: " << r.memory.note << "\n";
    std::snprintf(b, sizeof b, "  Time: %.1f s, %d stem%s cleaned at a time\n", r.seconds, r.workersUsed, r.workersUsed == 1 ? "" : "s");
    o << b;
    for (std::size_t i = 0; i < r.stems.size(); ++i) {
        const auto& s = r.stems[i];
        if (s.silent) {
            std::snprintf(b, sizeof b, "  %2zu %-16s peak %7.1f dBFS  SILENT: passed through unchanged\n", i + 1, s.label.c_str(), s.peakDbfs);
        } else {
            char bl[32], cu[32];
            auto fmt = [](char* d, std::size_t n, double v) {
                if (v < -150.0) std::snprintf(d, n, "%9s", "none");
                else std::snprintf(d, n, "%6.1f dB", v);
            };
            fmt(bl, sizeof bl, s.bleedRemovedReStemDb);
            fmt(cu, sizeof cu, s.cleanupRemovedReStemDb);
            if (s.aiRebuilt)
                std::snprintf(b, sizeof b, "  %2zu %-16s peak %7.1f dBFS  rms %7.1f dBFS  AI REBUILD: changed %6.1f dB (re stem; generative)\n", i + 1,
                              s.label.c_str(), s.peakDbfs, s.rmsDbfs, s.aiChangedReStemDb);
            else
                std::snprintf(b, sizeof b, "  %2zu %-16s peak %7.1f dBFS  rms %7.1f dBFS  bleed removed %s  cleanup removed %s (re stem)\n", i + 1,
                              s.label.c_str(), s.peakDbfs, s.rmsDbfs, bl, cu);
        }
        o << b;
    }
    const auto& c = r.recombine;
    std::snprintf(b, sizeof b, "  Recombine: cleaning changed the stem sum by %.1f dB (re sum); rebuilt mix peak %.2f dBFS%s\n", c.cleanedVsSumDb,
                  c.rebuiltPeakDbfs, c.rebuiltAboveFullScale ? " (ABOVE FULL SCALE: kept as 32-bit float, no limiter applied)" : "");
    o << b;
    if (c.mixGiven) {
        std::snprintf(b, sizeof b, "  Full mix: stem sum %.1f dBFS, mix %.1f dBFS, fitted gain %+.2f dB, mix minus stems %.1f dB (re mix)\n", c.stemSumRmsDbfs,
                      c.mixRmsDbfs, c.fittedGainDb, c.sumVsMixResidualDb);
        o << b;
        o << "  Rebuilt mix is mix-preserving: the original mix minus what cleaning took out of the stems.\n";
        if (c.sumVsMixResidualDb > -30.0)
            o << "  Note: these stems do not add back up to the mix (separation leftovers); a plain stem sum would change the song.\n";
    }
    o << "  Mastering: bypassed (no limiter, EQ or loudness change).\n";
    return o.str();
}

std::string toJson(const SessionResult& r) {
    std::ostringstream o;
    o.precision(8);
    o << "{\n  \"memory\": {\"installed_bytes\": " << r.memory.physicalBytes << ", \"budget_bytes\": " << r.memory.budgetBytes
      << ", \"estimated_peak_bytes\": " << r.memory.peakBytes << ", \"workers\": " << r.memory.workers << ", \"note\": \"" << esc(r.memory.note)
      << "\"},\n  \"seconds\": " << r.seconds << ",\n  \"stems\": [";
    for (std::size_t i = 0; i < r.stems.size(); ++i) {
        const auto& s = r.stems[i];
        o << (i ? ",\n    " : "\n    ") << "{\"index\": " << i + 1 << ", \"label\": \"" << esc(s.label) << "\", \"peak_dbfs\": " << s.peakDbfs
          << ", \"rms_dbfs\": " << s.rmsDbfs << ", \"silent\": " << (s.silent ? "true" : "false") << ", \"bleed_removed_re_stem_db\": "
          << s.bleedRemovedReStemDb << ", \"cleanup_removed_re_stem_db\": " << s.cleanupRemovedReStemDb << ", \"ai_rebuild\": " << (s.aiRebuilt ? "true" : "false")
          << ", \"ai_changed_re_stem_db\": " << s.aiChangedReStemDb << ", \"bleed_from_db\": {";
        for (std::size_t j = 0; j < s.bleedFromDb.size(); ++j)
            o << (j ? ", " : "") << "\"" << esc(s.bleedFromDb[j].first) << "\": " << s.bleedFromDb[j].second;
        o << "}}";
    }
    const auto& c = r.recombine;
    o << "\n  ],\n  \"recombine\": {\"mix_given\": " << (c.mixGiven ? "true" : "false") << ", \"stem_sum_rms_dbfs\": " << c.stemSumRmsDbfs
      << ", \"mix_rms_dbfs\": " << c.mixRmsDbfs << ", \"fitted_gain_db\": " << c.fittedGainDb << ", \"mix_minus_stems_db\": " << c.sumVsMixResidualDb
      << ", \"cleaned_vs_original_sum_db\": " << c.cleanedVsSumDb << ", \"rebuilt_peak_dbfs\": " << c.rebuiltPeakDbfs
      << ", \"rebuilt_above_full_scale\": " << (c.rebuiltAboveFullScale ? "true" : "false") << "},\n  \"mastering_bypassed\": true\n}\n";
    return o.str();
}

} // namespace cw::stems
