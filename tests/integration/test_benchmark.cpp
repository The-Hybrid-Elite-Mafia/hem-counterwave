// Phase V: full-song benchmark runner. Checks that every number in the report comes from a real measurement.
#include "core/benchmark/Benchmark.h"
#include "core/continuum/Continuum.h"
#include "core/validation/Validation.h"
#include "tests/TestHarness.h"

#include <cmath>

using namespace cw;

TEST(benchmark_lab_song_is_deterministic_and_really_damaged) {
    const auto a = bench::makeLabSong(4.0, 48000.0, 201);
    const auto b = bench::makeLabSong(4.0, 48000.0, 201);
    const auto c = bench::makeLabSong(4.0, 48000.0, 202);
    CHECK(continuum::sampleFingerprint(a.damaged) == continuum::sampleFingerprint(b.damaged));
    CHECK(continuum::sampleFingerprint(a.damaged) != continuum::sampleFingerprint(c.damaged));
    CHECK(a.clean.sameShape(a.damaged));
    CHECK(a.clicks.size() >= 3u); // 1.5 clicks per second
    const double sdr = validation::sdrDb(a.clean, a.damaged);
    if (!(sdr > 15.0 && sdr < 35.0)) INFO("damaged SDR %.2f dB", sdr);
    CHECK(sdr > 15.0 && sdr < 35.0); // audible but not destroyed
}

TEST(benchmark_rows_csv_json_and_report_come_from_measurements) {
    bench::Config cfg;
    cfg.labSeconds = 3.0;
    cfg.labSeeds = {201};
    cfg.methods = {"gentle"};
    const auto lab = bench::makeLabSong(3.0, 48000.0, 7);
    cfg.realSongs.push_back({"song_a", "memory", lab.damaged});
    compete::RunInfo info;
    info.gitCommit = "test";
    const auto r = bench::run(cfg, info);
    CHECK(r.fixtures.size() == 3u); // damaged + clean lab song, one real song
    CHECK(r.rows.size() == 3u);
    for (const auto& row : r.rows) {
        CHECK(row.ok);
        CHECK(row.processSeconds > 0.0 && row.realtimeFactor > 0.0);
        CHECK(row.peakHeapMb < 0.0); // no probe installed: reported as not measured, never guessed
        CHECK(row.m.count("dna_pass") == 1 && row.m.count("events_before") == 1);
    }
    const auto& dmg = r.rows[0];
    CHECK(dmg.fixture == "lab_damaged_201" && dmg.m.count("sdr_gain_db") == 1);
    CHECK_NEAR(dmg.m.at("sdr_gain_db"), dmg.m.at("sdr_after_db") - dmg.m.at("sdr_before_db"), 1e-12);
    const auto& cln = r.rows[1];
    CHECK(cln.fixture == "lab_clean_201" && cln.m.count("false_change_db_re_song") == 1 && cln.m.count("sdr_gain_db") == 0);
    CHECK(r.rows[2].set == "real" && r.rows[2].m.count("sdr_gain_db") == 0);
    const auto csv = bench::rowsCsv(r.rows);
    CHECK(csv.rfind("set,fixture,method,ok,", 0) == 0);
    std::size_t lines = 0;
    for (char ch : csv) lines += ch == '\n';
    CHECK(lines == 4u);
    const auto json = bench::toJson(r);
    CHECK(json.find("\"gitCommit\":\"test\"") != std::string::npos && json.find("\"sha256\":\"") != std::string::npos);
    const auto md = bench::toMarkdown(r);
    CHECK(md.find("lab_damaged_201 | gentle") != std::string::npos && md.find("song_a | gentle") != std::string::npos);
    CHECK(md.find("not measured") != std::string::npos);
}
