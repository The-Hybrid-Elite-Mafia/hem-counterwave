#include "core/competition/Competition.h"

#include "core/project/Sha256.h"
#include "engines/declick/ArInterpolators.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/declick/GapArbiter.h"
#include "engines/declick/OutlierDetectors.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <map>
#include <tuple>
#include <sstream>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#else
#include <sys/utsname.h>
#include <unistd.h>
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif
#endif

#ifndef CW_GIT_COMMIT
#define CW_GIT_COMMIT "unknown"
#endif
#ifndef CW_BUILD_TYPE
#define CW_BUILD_TYPE "unknown"
#endif

namespace cw::compete {

// ================================================================ run info
namespace {

std::string cpuBrand() {
#if defined(_WIN32) && (defined(_M_X64) || defined(_M_IX86))
    int r[4] = {0, 0, 0, 0};
    __cpuid(r, static_cast<int>(0x80000000));
    if (static_cast<unsigned>(r[0]) < 0x80000004u) return "unknown x86";
    char brand[49] = {};
    for (int i = 0; i < 3; ++i) {
        __cpuid(r, static_cast<int>(0x80000002 + i));
        std::memcpy(brand + 16 * i, r, 16);
    }
    return std::string(brand);
#elif defined(__x86_64__) || defined(__i386__)
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid_max(0x80000000u, nullptr) < 0x80000004u) return "unknown x86";
    char brand[49] = {};
    for (unsigned i = 0; i < 3; ++i) {
        __get_cpuid(0x80000002u + i, &a, &b, &c, &d);
        unsigned v[4] = {a, b, c, d};
        std::memcpy(brand + 16 * i, v, 16);
    }
    return std::string(brand);
#else
    return "unknown (non-x86)";
#endif
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}

} // namespace

RunInfo collectRunInfo(const std::string& command) {
    RunInfo r;
    r.gitCommit = CW_GIT_COMMIT;
    r.buildType = CW_BUILD_TYPE;
#if defined(__clang__)
    r.compiler = std::string("Clang ") + __clang_version__;
#elif defined(__GNUC__)
    r.compiler = std::string("GCC ") + __VERSION__;
#elif defined(_MSC_VER)
    r.compiler = "MSVC " + std::to_string(_MSC_FULL_VER);
#else
    r.compiler = "unknown";
#endif
#if defined(__AVX2__)
    r.simd = "AVX2 enabled at compile time";
#else
    r.simd = "no AVX2 at compile time (scalar / SSE2)";
#endif
#if defined(_WIN32)
    r.os = "Windows";
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) r.ramBytes = ms.ullTotalPhys;
#else
    utsname u{};
    if (uname(&u) == 0) r.os = std::string(u.sysname) + " " + u.release + " " + u.machine;
    const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && page > 0) r.ramBytes = static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(page);
#endif
    r.cpu = trim(cpuBrand());
    r.hardwareThreads = std::thread::hardware_concurrency();
    r.command = command;
    const std::time_t t = std::time(nullptr);
    char buf[32] = {};
    std::tm tmv{};
#if defined(_WIN32)
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);
    r.startedUtc = buf;
    return r;
}

LabConfig quickConfig() {
    LabConfig c;
    c.sampleRates = {48000.0};
    c.materials = {lab::Material::HarmonicVoice, lab::Material::HiHats};
    c.gapMs = {0.1, 1.0};
    c.trialsPerCell = 8;
    c.secondsPerMaterial = 2.0;
    return c;
}

// ================================================================ helpers
namespace {

double toDb(double num, double den) {
    if (num <= 0.0) return -400.0;
    if (den <= 0.0) return 400.0;
    return std::clamp(10.0 * std::log10(num / den), -400.0, 400.0);
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double pos = q * static_cast<double>(v.size() - 1);
    const std::size_t i = static_cast<std::size_t>(std::floor(pos));
    const double f = pos - static_cast<double>(i);
    return i + 1 < v.size() ? v[i] * (1.0 - f) + v[i + 1] * f : v[i];
}

std::string hashSignal(const std::vector<double>& x) {
    Sha256 h;
    h.update(reinterpret_cast<const std::uint8_t*>(x.data()), x.size() * sizeof(double));
    const auto d = h.finish();
    return Sha256::hex(std::vector<std::uint8_t>(d.begin(), d.end()));
}

enum class Kind { Nothing, Method, Referee };
struct GapContender {
    std::string id, name;
    Kind kind;
    declick::Method method = declick::Method::Lsar;
    int simplicity = 0;
    bool eligible = true;
    std::string note;
};

std::vector<GapContender> gapContenders() {
    using declick::Method;
    std::vector<GapContender> c;
    c.push_back({"do-nothing", "Leave the samples as they are", Kind::Nothing, Method::Lsar, 0, true,
                 "Reference point: what the listener hears without repair."});
    auto add = [&](Method m, std::string name, bool eligible, std::string note) {
        c.push_back({declick::toString(m), std::move(name), Kind::Method, m, declick::simplicityRank(m), eligible, std::move(note)});
    };
    add(Method::LinearBaseline, "Straight line across the gap", false, "Naive baseline; never offered as a restoration engine.");
    add(Method::CubicHermite, "Cubic Hermite interpolation", true, "");
    add(Method::ForwardBackwardAr, "Forward/backward AR extrapolation, crossfaded", true,
        "Patent caution (US 5,673,210, Etter): needs a patent check before commercial use.");
    add(Method::Lsar, "LSAR, Burg AR model from clean context (current default)", true, "");
    add(Method::JanssenIterative, "Janssen iterative AR interpolation", true, "");
    add(Method::SparseDct, "Sparse DCT reconstruction (OMP)", true, "");
    c.push_back({"referee", "Per-gap holdout referee (picks among Hermite, LSAR, Janssen, sparse DCT; may abstain)", Kind::Referee,
                 Method::Lsar, 7, true, "Runs four methods several times per gap, so it is the most expensive contender."});
    return c;
}

template <class F>
double timeMicros(F&& f) {
    const auto t0 = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
}

} // namespace

// ================================================================ contest 1: gap reconstruction
GapContestResult runGapContest(const LabConfig& cfg) {
    GapContestResult out;
    const auto contenders = gapContenders();
    int matIndex = 0;
    for (double fs : cfg.sampleRates) {
        for (auto mat : cfg.materials) {
            ++matIndex;
            const auto x = lab::makeClean(mat, fs, cfg.secondsPerMaterial, cfg.seed + static_cast<std::uint64_t>(mat));
            const std::size_t N = x.size();
            auto y = x; // corrupted copy; each trial adds a click and removes it again afterwards
            const std::size_t ctx = static_cast<std::size_t>(std::llround(cfg.contextMs * fs / 1000.0));
            for (double gms : cfg.gapMs) {
                const std::size_t L = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(gms * fs / 1000.0)));
                const std::size_t margin = ctx + 4096 + 4 * L;
                if (N < 2 * margin + L + 1) continue;
                if (cfg.progress) {
                    char msg[160];
                    std::snprintf(msg, sizeof msg, "gap contest: %.0f Hz %s, %zu-sample gaps", fs, lab::toString(mat), L);
                    cfg.progress(msg);
                }
                lab::Rng rng(cfg.seed * 1000003ull + static_cast<std::uint64_t>(fs) * 31ull + static_cast<std::uint64_t>(mat) * 7ull + L);
                for (int t = 0; t < cfg.trialsPerCell; ++t) {
                    const std::size_t st = margin + static_cast<std::size_t>(rng.next() % (N - 2 * margin - L));
                    const double amp = rng.uniform(0.05, 0.6) * (rng.uniform() < 0.5 ? -1.0 : 1.0);
                    const double rate = rng.uniform(1.5, 2.8);
                    for (std::size_t i = 0; i < L; ++i)
                        y[st + i] = x[st + i] + amp * std::exp(-3.0 * static_cast<double>(i) / static_cast<double>(L)) *
                                                    std::cos(rate * static_cast<double>(i));
                    double sig = 0.0, errBefore = 0.0;
                    for (std::size_t i = 0; i < L; ++i) {
                        sig += x[st + i] * x[st + i];
                        errBefore += (y[st + i] - x[st + i]) * (y[st + i] - x[st + i]);
                    }
                    declick::GapRequest req{st, L, cfg.arOrder, ctx};
                    for (const auto& c : contenders) {
                        GapTrial tr;
                        tr.sampleRate = fs;
                        tr.material = lab::toString(mat);
                        tr.gapSamples = L;
                        tr.gapMs = 1000.0 * static_cast<double>(L) / fs;
                        tr.trial = t;
                        tr.start = st;
                        tr.contender = c.id;
                        std::vector<double> est;
                        bool cleanTouched = true;
                        std::vector<double> cleanEst;
                        if (cfg.memory.active()) cfg.memory.resetPeak();
                        if (c.kind == Kind::Nothing) {
                            tr.micros = timeMicros([&] { est.assign(y.begin() + static_cast<std::ptrdiff_t>(st), y.begin() + static_cast<std::ptrdiff_t>(st + L)); });
                            tr.ok = true;
                            cleanTouched = false;
                        } else if (c.kind == Kind::Method) {
                            declick::GapResult g;
                            tr.micros = timeMicros([&] { g = declick::reconstructGap(y, {}, req, c.method); });
                            tr.ok = g.ok;
                            if (g.ok) { est = g.estimate; cleanEst = g.estimate; } // the estimate never reads the gap samples
                        } else {
                            declick::ArbiterResult a;
                            tr.micros = timeMicros([&] { a = declick::arbitrateGap(y, {}, req); });
                            tr.ok = a.ok;
                            if (a.ok) {
                                tr.abstainedOnClick = a.abstained;
                                tr.chosen = a.abstained ? "abstained" : declick::toString(a.method);
                                if (a.abstained) est.assign(y.begin() + static_cast<std::ptrdiff_t>(st), y.begin() + static_cast<std::ptrdiff_t>(st + L));
                                else est = a.chosen.estimate;
                                auto ac = declick::arbitrateGap(x, {}, req); // same gap, but nothing was wrong there
                                if (ac.ok && !ac.abstained) cleanEst = ac.chosen.estimate;
                                else { cleanTouched = false; tr.abstainedOnClean = ac.ok && ac.abstained; }
                            }
                        }
                        if (cfg.memory.active()) tr.peakBytes = cfg.memory.peakBytes();
                        if (tr.ok) {
                            double err = 0.0;
                            for (std::size_t i = 0; i < L; ++i) {
                                if (!std::isfinite(est[i])) tr.finite = false;
                                err += (est[i] - x[st + i]) * (est[i] - x[st + i]);
                            }
                            if (!tr.finite) {
                                tr.ok = false;
                            } else {
                                tr.cleanEnergy = sig;
                                tr.errorEnergy = err;
                                tr.errorBeforeEnergy = errBefore;
                                tr.snrDb = toDb(sig, err);
                                tr.improvementDb = toDb(errBefore, err);
                                if (!cleanTouched) {
                                    tr.falseAlarmDamageDb = -400.0;
                                } else {
                                    double dmg = 0.0;
                                    for (std::size_t i = 0; i < L; ++i) dmg += (cleanEst[i] - x[st + i]) * (cleanEst[i] - x[st + i]);
                                    tr.falseAlarmDamageDb = toDb(dmg, sig);
                                }
                            }
                        }
                        out.trials.push_back(std::move(tr));
                    }
                    for (std::size_t i = 0; i < L; ++i) y[st + i] = x[st + i];
                }
            }
        }
    }
    (void)matIndex;

    // ---- per-contender summaries
    for (const auto& c : contenders) {
        ContenderSummary s;
        s.id = c.id;
        s.name = c.name;
        s.simplicity = c.simplicity;
        s.eligible = c.eligible;
        s.note = c.note;
        std::vector<double> snr, imp, dmg;
        double sigSum = 0.0, errSum = 0.0, beforeSum = 0.0, micSum = 0.0;
        std::size_t abstClick = 0, abstClean = 0;
        s.worstImprovementDb = 400.0;
        for (const auto& t : out.trials) {
            if (t.contender != c.id) continue;
            ++s.trials;
            if (!t.finite) ++s.nonFinite;
            micSum += t.micros;
            s.maxMicros = std::max(s.maxMicros, t.micros);
            s.peakBytes = std::max(s.peakBytes, t.peakBytes);
            if (!t.ok) { ++s.failures; continue; }
            snr.push_back(t.snrDb);
            imp.push_back(t.improvementDb);
            dmg.push_back(t.falseAlarmDamageDb);
            if (t.improvementDb < 0.0) ++s.worseThanLeaving;
            s.worstImprovementDb = std::min(s.worstImprovementDb, t.improvementDb);
            sigSum += t.cleanEnergy;
            errSum += t.errorEnergy;
            beforeSum += t.errorBeforeEnergy;
            if (t.abstainedOnClick) ++abstClick;
            if (t.abstainedOnClean) ++abstClean;
        }
        const double okN = static_cast<double>(snr.size());
        s.medianSnrDb = percentile(snr, 0.5);
        s.p5SnrDb = percentile(snr, 0.05);
        s.pooledSnrDb = toDb(sigSum, errSum);
        s.medianImprovementDb = percentile(imp, 0.5);
        s.pooledImprovementDb = toDb(beforeSum, errSum);
        s.medianFalseAlarmDamageDb = percentile(dmg, 0.5);
        s.p95FalseAlarmDamageDb = percentile(dmg, 0.95);
        if (snr.empty()) s.worstImprovementDb = 0.0;
        s.abstainOnClickRate = okN > 0 ? static_cast<double>(abstClick) / okN : 0.0;
        s.abstainOnCleanRate = okN > 0 ? static_cast<double>(abstClean) / okN : 0.0;
        s.meanMicros = s.trials ? micSum / static_cast<double>(s.trials) : 0.0;
        s.memoryMeasured = cfg.memory.active();
        out.contenders.push_back(std::move(s));
    }

    // ---- per-cell winners (pooled SNR inside each sample rate / material / gap length)
    std::map<std::tuple<double, std::string, std::size_t>, std::map<std::string, std::pair<double, double>>> cellAcc;
    for (const auto& t : out.trials) {
        if (!t.ok) continue;
        auto& acc = cellAcc[{t.sampleRate, t.material, t.gapSamples}][t.contender];
        acc.first += t.cleanEnergy;
        acc.second += t.errorEnergy;
    }
    for (const auto& [key, per] : cellAcc) {
        CellWinner w;
        w.sampleRate = std::get<0>(key);
        w.material = std::get<1>(key);
        w.gapSamples = std::get<2>(key);
        w.gapMs = 1000.0 * static_cast<double>(w.gapSamples) / w.sampleRate;
        double best = -1e9;
        for (const auto& c : contenders) {
            if (!c.eligible) continue;
            auto it = per.find(c.id);
            if (it == per.end()) continue;
            const double v = toDb(it->second.first, it->second.second);
            if (v > best) { best = v; w.bestId = c.id; }
        }
        w.bestPooledSnrDb = best;
        int simp = 1000;
        for (const auto& c : contenders) {
            if (!c.eligible) continue;
            auto it = per.find(c.id);
            if (it == per.end()) continue;
            const double v = toDb(it->second.first, it->second.second);
            if (v >= best - 1.0 && c.simplicity < simp) { simp = c.simplicity; w.simplestId = c.id; w.simplestPooledSnrDb = v; }
        }
        out.cells.push_back(w);
    }

    // ---- verdict
    Verdict& v = out.verdict;
    v.objectives = {
        "O1 reliability: the method fails on at most 1% of gaps",
        "O2 numerical stability: no non-finite output",
        "O3 failure severity: the repair is worse than leaving the click on at most 2% of gaps",
        "O4 restoration: overall error at least 6 dB lower than leaving the click (pooled)",
        "O5 accuracy: overall SNR within 1 dB of the best eligible contender (pooled)",
    };
    double bestPooled = -1e9;
    for (const auto& s : out.contenders)
        if (s.eligible && s.trials > 0) bestPooled = std::max(bestPooled, s.pooledSnrDb);
    for (auto& s : out.contenders) {
        if (!s.eligible) { s.failedObjectives.push_back("baseline only (never adopted)"); continue; }
        const double n = static_cast<double>(std::max<std::size_t>(1, s.trials));
        if (static_cast<double>(s.failures) > 0.01 * n) s.failedObjectives.push_back("O1");
        if (s.nonFinite > 0) s.failedObjectives.push_back("O2");
        if (static_cast<double>(s.worseThanLeaving) > 0.02 * n) s.failedObjectives.push_back("O3");
        if (s.pooledImprovementDb < 6.0) s.failedObjectives.push_back("O4");
        if (s.pooledSnrDb < bestPooled - 1.0) s.failedObjectives.push_back("O5");
        s.qualified = s.failedObjectives.empty() && s.trials > 0;
    }
    const ContenderSummary* win = nullptr;
    for (const auto& s : out.contenders)
        if (s.qualified && (!win || s.simplicity < win->simplicity)) win = &s;
    if (win) {
        v.winnerId = win->id;
        v.text = "Winner: " + win->name + " (" + win->id + "), the simplest contender that met every objective.";
    } else {
        v.text = "No contender met every objective, so the laboratory abstains and the current default (LSAR) stays.";
    }
    return out;
}

// ================================================================ contest 2: click detection
DetectContestResult runDetectContest(const LabConfig& cfg) {
    DetectContestResult out;
    struct DetC { std::string id, name; int simplicity; };
    const std::vector<DetC> dets = {
        {"hampel", "Hampel outlier filter on the first difference", 1},
        {"derivative-mad", "Robust second-derivative (MAD) detector", 2},
        {"ar-residual", "AR prediction-error detector with transient protection (current default)", 3},
    };
    std::uint64_t seedOff = 0;
    for (double fs : cfg.sampleRates) {
        for (auto mat : cfg.materials) {
            ++seedOff;
            if (cfg.progress) {
                char msg[160];
                std::snprintf(msg, sizeof msg, "detection contest: %.0f Hz %s", fs, lab::toString(mat));
                cfg.progress(msg);
            }
            const auto clean = lab::makeCleanStereo(mat, fs, cfg.secondsPerMaterial, cfg.seed + static_cast<std::uint64_t>(mat));
            auto dirty = clean;
            const auto truth = lab::injectClicks(dirty, lab::ClickSpec{}, cfg.seed + 77 + seedOff);
            for (const auto& d : dets) {
                auto run = [&](const AudioBuffer& a) {
                    std::vector<DetectedEvent> evs;
                    if (d.id == "ar-residual") {
                        declick::DeclickEngine eng;
                        (void)eng.configure(fs, a.channels());
                        evs = eng.detect(a).events;
                    } else {
                        declick::OutlierConfig oc;
                        oc.maxClickSamples = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(2.0 * fs / 1000.0)));
                        for (int c = 0; c < a.channels(); ++c) {
                            auto e = d.id == "hampel" ? declick::detectHampel(a.channel(c), c, oc) : declick::detectDerivativeMad(a.channel(c), c, oc);
                            evs.insert(evs.end(), e.begin(), e.end());
                        }
                    }
                    std::vector<DetectedEvent> clicks;
                    for (auto& e : evs)
                        if (isRepairable(e)) clicks.push_back(e);
                    return clicks;
                };
                DetectRow row;
                row.sampleRate = fs;
                row.material = lab::toString(mat);
                row.contender = d.id;
                row.seconds = static_cast<double>(clean.frames()) / fs * static_cast<double>(clean.channels());
                std::vector<DetectedEvent> onDirty;
                if (cfg.memory.active()) cfg.memory.resetPeak();
                const double us = timeMicros([&] { onDirty = run(dirty); });
                if (cfg.memory.active()) row.peakBytes = cfg.memory.peakBytes();
                row.millisPerAudioSecond = us / 1000.0 / (static_cast<double>(clean.frames()) / fs);
                const auto onClean = run(clean);
                row.injected = truth.size();
                for (const auto& t : truth) {
                    bool hit = false, cover = false;
                    for (const auto& e : onDirty) {
                        if (e.channel != t.channel) continue;
                        if (e.start < t.start + t.length && t.start < e.start + e.length) hit = true;
                        if (e.start <= t.start && e.start + e.length >= t.start + t.length) cover = true;
                    }
                    row.detected += hit;
                    row.fullyCovered += cover;
                }
                for (const auto& e : onDirty) {
                    bool closeToDefect = false;
                    for (const auto& t : truth)
                        if (t.channel == e.channel && e.start < t.start + t.length + 2 && t.start < e.start + e.length + 2) closeToDefect = true;
                    row.falseAlarmsOnCorrupted += !closeToDefect;
                }
                row.falseAlarmsOnClean = onClean.size();
                out.rows.push_back(row);
            }
        }
    }
    double bestRecall = 0.0;
    for (const auto& d : dets) {
        DetectSummary s;
        s.id = d.id;
        s.name = d.name;
        s.simplicity = d.simplicity;
        double secs = 0.0, ms = 0.0, audioSecs = 0.0;
        for (const auto& r : out.rows) {
            if (r.contender != d.id) continue;
            s.injected += r.injected;
            s.detected += r.detected;
            s.fullyCovered += r.fullyCovered;
            s.falseAlarmsOnCorrupted += r.falseAlarmsOnCorrupted;
            s.falseAlarmsOnClean += r.falseAlarmsOnClean;
            secs += r.seconds;
            const double a = r.seconds / 2.0;
            ms += r.millisPerAudioSecond * a;
            audioSecs += a;
            s.peakBytes = std::max(s.peakBytes, r.peakBytes);
        }
        s.recall = s.injected ? static_cast<double>(s.detected) / static_cast<double>(s.injected) : 0.0;
        s.coverage = s.injected ? static_cast<double>(s.fullyCovered) / static_cast<double>(s.injected) : 0.0;
        const double minutes = secs / 60.0;
        s.falseAlarmsPerMinuteClean = minutes > 0 ? static_cast<double>(s.falseAlarmsOnClean) / minutes : 0.0;
        s.falseAlarmsPerMinuteCorrupted = minutes > 0 ? static_cast<double>(s.falseAlarmsOnCorrupted) / minutes : 0.0;
        s.millisPerAudioSecond = audioSecs > 0 ? ms / audioSecs : 0.0;
        s.memoryMeasured = cfg.memory.active();
        bestRecall = std::max(bestRecall, s.recall);
        out.contenders.push_back(s);
    }
    Verdict& v = out.verdict;
    v.objectives = {
        "D1 detection: finds at least 50% of the injected clicks and is within 5 points of the best detector",
        "D2 musical preservation: at most 1 false alarm per minute of audio (per channel) on CLEAN lab music "
        "(voice, plucked strings, hi-hats, mix: all full of legitimate transients)",
    };
    for (auto& s : out.contenders) {
        if (s.recall < 0.5 || s.recall < bestRecall - 0.05) s.failedObjectives.push_back("D1");
        if (s.falseAlarmsPerMinuteClean > 1.0) s.failedObjectives.push_back("D2");
        s.qualified = s.failedObjectives.empty() && s.injected > 0;
    }
    const DetectSummary* win = nullptr;
    for (const auto& s : out.contenders)
        if (s.qualified && (!win || s.simplicity < win->simplicity)) win = &s;
    if (win) {
        v.winnerId = win->id;
        v.text = "Winner: " + win->name + " (" + win->id + "), the simplest detector that met every objective.";
    } else {
        v.text = "No detector met every objective, so the laboratory abstains and the current default (AR residual) stays.";
    }
    return out;
}

// ================================================================ writers
namespace {

std::string num(double v, int prec = 3) {
    if (!std::isfinite(v)) return "null";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}

std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += c;
    }
    return o + "\"";
}

std::string memText(bool measured, std::uint64_t bytes) {
    if (!measured) return "not measured";
    char b[32];
    std::snprintf(b, sizeof b, "%.1f KB", static_cast<double>(bytes) / 1024.0);
    return b;
}

const GapContender* findGap(const std::vector<GapContender>& v, const std::string& id) {
    for (const auto& c : v)
        if (c.id == id) return &c;
    return nullptr;
}

} // namespace

std::string gapTrialsCsv(const GapContestResult& r) {
    std::ostringstream o;
    o << "sample_rate_hz,material,gap_samples,gap_ms,trial,start,contender,ok,finite,snr_db,improvement_db,false_alarm_damage_db,"
         "abstained_on_click,abstained_on_clean,chosen,micros,peak_bytes\n";
    for (const auto& t : r.trials)
        o << num(t.sampleRate, 0) << ',' << t.material << ',' << t.gapSamples << ',' << num(t.gapMs, 4) << ',' << t.trial << ','
          << t.start << ',' << t.contender << ',' << t.ok << ',' << t.finite << ',' << num(t.snrDb) << ',' << num(t.improvementDb) << ','
          << num(t.falseAlarmDamageDb) << ',' << t.abstainedOnClick << ',' << t.abstainedOnClean << ',' << t.chosen << ','
          << num(t.micros, 1) << ',' << t.peakBytes << '\n';
    return o.str();
}

std::string gapCellsCsv(const GapContestResult& r) {
    std::ostringstream o;
    o << "sample_rate_hz,material,gap_samples,gap_ms,best,best_pooled_snr_db,simplest_within_1db,simplest_pooled_snr_db\n";
    for (const auto& c : r.cells)
        o << num(c.sampleRate, 0) << ',' << c.material << ',' << c.gapSamples << ',' << num(c.gapMs, 4) << ',' << c.bestId << ','
          << num(c.bestPooledSnrDb) << ',' << c.simplestId << ',' << num(c.simplestPooledSnrDb) << '\n';
    return o.str();
}

std::string detectCsv(const DetectContestResult& r) {
    std::ostringstream o;
    o << "sample_rate_hz,material,contender,injected,detected,fully_covered,false_alarms_on_corrupted,false_alarms_on_clean,"
         "channel_seconds,millis_per_audio_second,peak_bytes\n";
    for (const auto& x : r.rows)
        o << num(x.sampleRate, 0) << ',' << x.material << ',' << x.contender << ',' << x.injected << ',' << x.detected << ','
          << x.fullyCovered << ',' << x.falseAlarmsOnCorrupted << ',' << x.falseAlarmsOnClean << ',' << num(x.seconds, 2) << ','
          << num(x.millisPerAudioSecond, 3) << ',' << x.peakBytes << '\n';
    return o.str();
}

std::string toJson(const RunInfo& info, const LabConfig& cfg, const GapContestResult& gap, const DetectContestResult& det) {
    std::ostringstream o;
    o << "{\n  \"run_info\": {\"git_commit\": " << jstr(info.gitCommit) << ", \"build_type\": " << jstr(info.buildType)
      << ", \"compiler\": " << jstr(info.compiler) << ", \"simd\": " << jstr(info.simd) << ", \"os\": " << jstr(info.os)
      << ", \"cpu\": " << jstr(info.cpu) << ", \"hardware_threads\": " << info.hardwareThreads << ", \"ram_bytes\": " << info.ramBytes
      << ", \"gpu\": \"not used (CPU-only laboratory)\", \"third_party_libraries\": \"none used by the laboratory\""
      << ", \"command\": " << jstr(info.command) << ", \"started_utc\": " << jstr(info.startedUtc) << "},\n";
    o << "  \"config\": {\"sample_rates_hz\": [";
    for (std::size_t i = 0; i < cfg.sampleRates.size(); ++i) o << (i ? ", " : "") << num(cfg.sampleRates[i], 0);
    o << "], \"materials\": [";
    for (std::size_t i = 0; i < cfg.materials.size(); ++i) o << (i ? ", " : "") << jstr(lab::toString(cfg.materials[i]));
    o << "], \"gap_ms\": [";
    for (std::size_t i = 0; i < cfg.gapMs.size(); ++i) o << (i ? ", " : "") << num(cfg.gapMs[i], 3);
    o << "], \"trials_per_cell\": " << cfg.trialsPerCell << ", \"seconds_per_material\": " << num(cfg.secondsPerMaterial, 2)
      << ", \"seed\": " << cfg.seed << ", \"context_ms\": " << num(cfg.contextMs, 2) << ", \"ar_order\": " << cfg.arOrder
      << ", \"memory_measured\": " << (cfg.memory.active() ? "true" : "false") << "},\n";
    o << "  \"fixtures\": [";
    bool first = true;
    for (double fs : cfg.sampleRates)
        for (auto m : cfg.materials) {
            const auto x = lab::makeClean(m, fs, cfg.secondsPerMaterial, cfg.seed + static_cast<std::uint64_t>(m));
            o << (first ? "" : ", ") << "{\"sample_rate_hz\": " << num(fs, 0) << ", \"material\": " << jstr(lab::toString(m))
              << ", \"sha256_float64\": " << jstr(hashSignal(x)) << "}";
            first = false;
        }
    o << "],\n  \"gap_contest\": {\"objectives\": [";
    for (std::size_t i = 0; i < gap.verdict.objectives.size(); ++i) o << (i ? ", " : "") << jstr(gap.verdict.objectives[i]);
    o << "], \"winner\": " << jstr(gap.verdict.winnerId) << ", \"verdict\": " << jstr(gap.verdict.text) << ", \"contenders\": [\n";
    for (std::size_t i = 0; i < gap.contenders.size(); ++i) {
        const auto& s = gap.contenders[i];
        o << "    {\"id\": " << jstr(s.id) << ", \"name\": " << jstr(s.name) << ", \"simplicity\": " << s.simplicity
          << ", \"eligible\": " << (s.eligible ? "true" : "false") << ", \"trials\": " << s.trials << ", \"failures\": " << s.failures
          << ", \"non_finite\": " << s.nonFinite << ", \"worse_than_leaving\": " << s.worseThanLeaving
          << ", \"median_snr_db\": " << num(s.medianSnrDb) << ", \"pooled_snr_db\": " << num(s.pooledSnrDb)
          << ", \"p5_snr_db\": " << num(s.p5SnrDb) << ", \"median_improvement_db\": " << num(s.medianImprovementDb)
          << ", \"pooled_improvement_db\": " << num(s.pooledImprovementDb) << ", \"worst_improvement_db\": " << num(s.worstImprovementDb)
          << ", \"median_false_alarm_damage_db\": " << num(s.medianFalseAlarmDamageDb)
          << ", \"p95_false_alarm_damage_db\": " << num(s.p95FalseAlarmDamageDb)
          << ", \"abstain_on_click_rate\": " << num(s.abstainOnClickRate, 4) << ", \"abstain_on_clean_rate\": " << num(s.abstainOnCleanRate, 4)
          << ", \"mean_micros\": " << num(s.meanMicros, 1) << ", \"max_micros\": " << num(s.maxMicros, 1)
          << ", \"peak_bytes\": " << (s.memoryMeasured ? std::to_string(s.peakBytes) : "null")
          << ", \"qualified\": " << (s.qualified ? "true" : "false") << ", \"failed_objectives\": [";
        for (std::size_t k = 0; k < s.failedObjectives.size(); ++k) o << (k ? ", " : "") << jstr(s.failedObjectives[k]);
        o << "]}" << (i + 1 < gap.contenders.size() ? ",\n" : "\n");
    }
    o << "  ]},\n  \"detect_contest\": {\"objectives\": [";
    for (std::size_t i = 0; i < det.verdict.objectives.size(); ++i) o << (i ? ", " : "") << jstr(det.verdict.objectives[i]);
    o << "], \"winner\": " << jstr(det.verdict.winnerId) << ", \"verdict\": " << jstr(det.verdict.text) << ", \"contenders\": [\n";
    for (std::size_t i = 0; i < det.contenders.size(); ++i) {
        const auto& s = det.contenders[i];
        o << "    {\"id\": " << jstr(s.id) << ", \"name\": " << jstr(s.name) << ", \"simplicity\": " << s.simplicity
          << ", \"injected\": " << s.injected << ", \"detected\": " << s.detected << ", \"fully_covered\": " << s.fullyCovered
          << ", \"recall\": " << num(s.recall, 4) << ", \"coverage\": " << num(s.coverage, 4)
          << ", \"false_alarms_on_clean\": " << s.falseAlarmsOnClean << ", \"false_alarms_per_minute_clean\": " << num(s.falseAlarmsPerMinuteClean)
          << ", \"false_alarms_on_corrupted\": " << s.falseAlarmsOnCorrupted
          << ", \"false_alarms_per_minute_corrupted\": " << num(s.falseAlarmsPerMinuteCorrupted)
          << ", \"millis_per_audio_second\": " << num(s.millisPerAudioSecond)
          << ", \"peak_bytes\": " << (s.memoryMeasured ? std::to_string(s.peakBytes) : "null")
          << ", \"qualified\": " << (s.qualified ? "true" : "false") << ", \"failed_objectives\": [";
        for (std::size_t k = 0; k < s.failedObjectives.size(); ++k) o << (k ? ", " : "") << jstr(s.failedObjectives[k]);
        o << "]}" << (i + 1 < det.contenders.size() ? ",\n" : "\n");
    }
    o << "  ]}\n}\n";
    return o.str();
}

std::string toMarkdown(const RunInfo& info, const LabConfig& cfg, const GapContestResult& gap, const DetectContestResult& det) {
    std::ostringstream o;
    const auto gc = gapContenders();
    o << "# HEM CounterWave competition laboratory results\n\n";
    o << "Generated by `counterwave_cli compete` from the raw results in this folder. Nothing here was typed in by hand.\n\n";
    o << "## Run\n\n";
    o << "| Item | Value |\n|---|---|\n";
    o << "| Commit | " << info.gitCommit << " |\n| Build | " << info.buildType << " |\n| Compiler | " << info.compiler << " |\n";
    o << "| SIMD | " << info.simd << " |\n| OS | " << info.os << " |\n| CPU | " << info.cpu << " (" << info.hardwareThreads << " threads) |\n";
    o << "| RAM | " << num(static_cast<double>(info.ramBytes) / (1024.0 * 1024.0 * 1024.0), 1) << " GB |\n";
    o << "| GPU | not used (CPU-only laboratory) |\n| Started (UTC) | " << info.startedUtc << " |\n| Command | `" << info.command << "` |\n";
    o << "| Material | synthetic lab music (core/lab), seed " << cfg.seed << ", " << num(cfg.secondsPerMaterial, 1)
      << " s per material; SHA-256 of every fixture in competition_results.json |\n";
    o << "| Memory | " << (cfg.memory.active() ? "peak heap bytes per call, counting allocator" : "not measured in this run") << " |\n\n";

    o << "## Contest 1: rebuilding a click-damaged gap\n\n";
    o << "Each trial hides a decaying click of random level (-24 to -4 dBFS peak) in clean lab music at a known place and asks "
         "every contender to rebuild those samples. The same gap is also offered with NOTHING wrong in it, as if the "
         "detector had raised a false alarm, to measure how much a method damages good audio.\n\n";
    o << "Gap lengths: ";
    for (std::size_t i = 0; i < cfg.gapMs.size(); ++i) o << (i ? ", " : "") << num(cfg.gapMs[i], 2) << " ms";
    o << ". Sample rates: ";
    for (std::size_t i = 0; i < cfg.sampleRates.size(); ++i) o << (i ? ", " : "") << num(cfg.sampleRates[i], 0) << " Hz";
    o << ". " << cfg.trialsPerCell << " trials per material, rate and length.\n\n";
    o << "| Contender | Simplicity | Median SNR | Pooled SNR | Worst 5% SNR | Pooled gain vs leaving click | Worse than leaving it | "
         "Worst case | False-alarm damage (median) | Failures | Mean time | Peak memory | Qualified |\n";
    o << "|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& s : gap.contenders) {
        std::string q = s.qualified ? "YES" : "no";
        if (!s.failedObjectives.empty()) {
            q += " (";
            for (std::size_t k = 0; k < s.failedObjectives.size(); ++k) q += (k ? ", " : "") + s.failedObjectives[k];
            q += ")";
        }
        o << "| " << s.name << " | " << s.simplicity << " | " << num(s.medianSnrDb, 1) << " dB | " << num(s.pooledSnrDb, 1) << " dB | "
          << num(s.p5SnrDb, 1) << " dB | " << num(s.pooledImprovementDb, 1) << " dB | " << s.worseThanLeaving << " of " << s.trials << " | "
          << num(s.worstImprovementDb, 1) << " dB | "
          << (s.medianFalseAlarmDamageDb <= -399.0 ? std::string("untouched") : num(s.medianFalseAlarmDamageDb, 1) + " dB") << " | "
          << s.failures << " | " << num(s.meanMicros, 0) << " us | " << memText(s.memoryMeasured, s.peakBytes) << " | " << q << " |\n";
    }
    o << "\nSNR = clean gap energy over the remaining error (higher is better). Pooled = all trials together. "
         "False-alarm damage = how loud the change is relative to the good audio it replaced (lower is better).\n\n";
    for (const auto& s : gap.contenders)
        if (s.id == "referee")
            o << "The referee abstained (kept the click) on " << num(100.0 * s.abstainOnClickRate, 1) << "% of damaged gaps and left "
              << num(100.0 * s.abstainOnCleanRate, 1) << "% of false-alarm gaps untouched.\n\n";
    o << "Objectives:\n\n";
    for (const auto& ob : gap.verdict.objectives) o << "- " << ob << "\n";
    o << "\n**Verdict:** " << gap.verdict.text << "\n\n";
    for (const auto& c : gc)
        if (!c.note.empty()) o << "- " << c.name << ": " << c.note << "\n";

    o << "\n### Which method is enough, case by case\n\n";
    o << "Simplest eligible method whose pooled SNR is within 1 dB of the best in that case.\n\n";
    o << "| Rate | Material | Gap | Best | Simplest within 1 dB |\n|---|---|---|---|---|\n";
    for (const auto& c : gap.cells) {
        const auto* b = findGap(gc, c.bestId);
        const auto* s = findGap(gc, c.simplestId);
        o << "| " << num(c.sampleRate, 0) << " | " << c.material << " | " << c.gapSamples << " samples (" << num(c.gapMs, 2) << " ms) | "
          << (b ? b->id : "?") << " (" << num(c.bestPooledSnrDb, 1) << " dB) | " << (s ? s->id : "?") << " ("
          << num(c.simplestPooledSnrDb, 1) << " dB) |\n";
    }

    o << "\n## Contest 2: finding clicks without flagging music\n\n";
    o << "Clicks of 1-24 samples (-26 to -4 dBFS) are injected into stereo lab music at about 4 per second; the same music is "
         "also scanned clean. Only events a detector marks as repairable clicks count.\n\n";
    o << "| Detector | Simplicity | Found | Fully covered | False alarms per minute (clean music) | False alarms per minute "
         "(damaged music) | Time per audio second | Peak memory | Qualified |\n";
    o << "|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& s : det.contenders) {
        std::string q = s.qualified ? "YES" : "no";
        if (!s.failedObjectives.empty()) {
            q += " (";
            for (std::size_t k = 0; k < s.failedObjectives.size(); ++k) q += (k ? ", " : "") + s.failedObjectives[k];
            q += ")";
        }
        o << "| " << s.name << " | " << s.simplicity << " | " << s.detected << " of " << s.injected << " (" << num(100.0 * s.recall, 1)
          << "%) | " << num(100.0 * s.coverage, 1) << "% | " << num(s.falseAlarmsPerMinuteClean, 1) << " | "
          << num(s.falseAlarmsPerMinuteCorrupted, 1) << " | " << num(s.millisPerAudioSecond, 2) << " ms | "
          << memText(s.memoryMeasured, s.peakBytes) << " | " << q << " |\n";
    }
    o << "\nObjectives:\n\n";
    for (const auto& ob : det.verdict.objectives) o << "- " << ob << "\n";
    o << "\n**Verdict:** " << det.verdict.text << "\n\n";
    o << "## Not measured here\n\n";
    o << "- Subjective quality: needs blinded listening (Phase W). Numbers above are against the known clean signal only.\n";
    o << "- Real Suno songs: no clean reference exists, so they cannot be scored this way.\n";
    return o.str();
}

} // namespace cw::compete
