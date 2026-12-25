// counterwave_qa_harness: mastering-grade QA and DSP verification of every CounterWave engine.
//
//   counterwave_qa_harness [--report-dir DIR] [--dump DIR] [--gates 0,1,2,3,4,5,6,7,8] [--only id,id] [--no-timing]
//                          [--source-root DIR] [--damage-seed N] [--workers N]
//
// Writes qa_report.json and qa_report.md to the report folder. Exit code 0 only when every gated check passes.
// --dump writes the signals and the C++ measurements for reference_python/verify_reference.py (Gate 6 cross-check).
#include "core/continuum/Continuum.h"
#include "tests/qa_harness/CounterWaveAdapters.h"
#include "tests/qa_harness/CounterWaveGates.h"
#include "tests/qa_harness/DamageCases.h"
#include "tests/qa_harness/QaGates.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <set>
#include <sstream>
#include <string>
#include <thread>

#ifndef CW_QA_SOURCE_ROOT
#define CW_QA_SOURCE_ROOT "."
#endif
#ifndef CW_VERSION
#define CW_VERSION "unknown"
#endif

namespace {
std::set<std::string> splitCsv(const std::string& s) {
    std::set<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ','))
        if (!item.empty()) out.insert(item);
    return out;
}

const char* buildKind() {
#if defined(QA_TSAN_BUILD)
    return "ThreadSanitizer";
#elif defined(QA_SANITIZER_BUILD)
    return "AddressSanitizer + UndefinedBehaviorSanitizer";
#elif defined(NDEBUG)
    return "Release";
#else
    return "Debug";
#endif
}

const char* compilerName() {
#if defined(_MSC_VER)
    return "MSVC";
#elif defined(__clang__)
    return "Clang";
#elif defined(__GNUC__)
    return "GCC";
#else
    return "unknown";
#endif
}
} // namespace

int main(int argc, char** argv) {
    std::filesystem::path reportDir = ".", sourceRoot = CW_QA_SOURCE_ROOT, dumpDir;
    std::set<std::string> gates{"0", "1", "2", "3", "4", "5", "6", "7", "8"}, only;
    qa::GateOptions opt;
    std::uint64_t damageSeed = qa::cw::kDamageSeed;
    int workers = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
#if defined(QA_SANITIZER_BUILD) || defined(QA_TSAN_BUILD)
    opt.timingGates = false;
#endif
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--report-dir") reportDir = next();
        else if (a == "--dump") dumpDir = next();
        else if (a == "--gates") gates = splitCsv(next());
        else if (a == "--only") only = splitCsv(next());
        else if (a == "--no-timing") opt.timingGates = false;
        else if (a == "--source-root") sourceRoot = next();
        else if (a == "--damage-seed") damageSeed = std::stoull(next());
        else if (a == "--workers") workers = std::stoi(next());
        else {
            std::fprintf(stderr, "unknown argument %s\n", a.c_str());
            return 2;
        }
    }
    std::filesystem::create_directories(reportDir);
    if (!dumpDir.empty()) {
        qa::setCrossCheckDir(dumpDir);
        opt.dumpDir = dumpDir;
    }
    qa::Report report;
    const auto t0 = std::chrono::steady_clock::now();
    {
        const std::time_t now = std::time(nullptr);
        char stamp[64];
        std::tm utc{};
#ifdef _WIN32
        gmtime_s(&utc, &now);
#else
        gmtime_r(&now, &utc);
#endif
        std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S UTC", &utc);
        report.setMeta("program", "counterwave_qa_harness (HEM CounterWave " CW_VERSION ")");
        report.setMeta("build", std::string(buildKind()) + ", " + compilerName());
        report.setMeta("run at", stamp);
        report.setMeta("signals", "32-bit float PCM, double-precision measurements; 44.1 / 48 / 88.2 / 96 kHz");
    }
    std::string gateList;
    for (const auto& g : gates) gateList += (gateList.empty() ? "" : ",") + g;
    report.setMeta("gates", gateList);

    const auto& all = qa::cw::adapters();
    auto wanted = [&](const std::string& id) { return only.empty() || only.count(id) > 0; };
    if (gates.count("0")) qa::gate0MeterSelfCheck(report);
    if (gates.count("1")) qa::cw::gate1Wiring(report, sourceRoot);
    for (const auto& a : all) {
        if (!wanted(a.id)) continue;
        if (const auto* off = cw::continuum::offModule(a.id)) { // switched off by the owner: one row a gate, nothing run, nothing counted
            for (const char* g : {"2", "3", "4", "6"})
                if (gates.count(g))
                    report.add(qa::offRow(std::string("G") + g, a.id, std::string(off->name) + " is off in this version: this gate is not run and not counted", off->why));
            continue;
        }
        std::printf("---- %s\n", a.id.c_str());
        std::fflush(stdout);
        if (gates.count("2")) qa::gate2RealWork(a.make, report, opt);
        if (gates.count("3")) qa::gate3Invariance(a.make, report, opt);
        if (gates.count("4")) qa::gate4RealtimeSafety(a.make, report, opt);
        if (gates.count("6")) qa::gate6Threads(a.make, report, opt);
    }
    if (gates.count("5")) qa::cw::gate5ContinuumGuards(report, reportDir / "qa_work");
    if (gates.count("8")) qa::cw::gate8Labels(report, reportDir / "qa_work");
    if (gates.count("7")) qa::cw::gate7Damage(report, reportDir, {only.begin(), only.end()}, damageSeed, workers);
    if (!dumpDir.empty()) qa::crossCheck().finish();

    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    report.setMeta("run time", qa::fmtNum(secs, 1) + " s");
    const bool okJ = report.writeJson(reportDir / "qa_report.json");
    const bool okM = report.writeMarkdown(reportDir / "qa_report.md");
    const int fails = report.failures();
    std::printf("\nqa_report: %s, %s\n%d gated check(s) failed, %d NOT BUILT, %d OFF, %.1f s\n", (reportDir / "qa_report.json").string().c_str(), (reportDir / "qa_report.md").string().c_str(), fails, report.notBuilt(), report.off(),
                secs);
    return (fails == 0 && okJ && okM) ? 0 : 1;
}
