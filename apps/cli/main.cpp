// counterwave_cli — command-line front end for the Phase F/G/H engine core.
// The ImGui desktop workspaces (spec Section 29) are a later phase; this tool runs the
// real workflow: analyze -> plan -> approve -> restore -> residual -> export.
#include "apps/cli/AllocCounter.h"
#include "core/analysis/SongAnalyzer.h"
#include "core/benchmark/Benchmark.h"
#include "core/competition/Competition.h"
#include "core/residual/CounterWave.h"
#include "core/preservation/MusicalDna.h"
#include "core/audio/WavFile.h"
#include "core/continuum/RestorationPlan.h"
#include "core/continuum/Continuum.h"
#include "core/budget/CorrectionBudget.h"
#include "core/lab/DegradationLab.h"
#include "core/project/Sha256.h"
#include "core/validation/Metrics.h"
#include "core/validation/ValidationSuite.h"
#include "core/validation/RealSong.h"
#include "core/diagnostics/Diagnostics.h"
#include "engines/declick/DeclickEngine.h"
#include "engines/clean/AutoChain.h"
#include "engines/decrackle/Decrackle.h"
#include "engines/air/Air.h"
#include "engines/hum/HumNull.h"
#include "engines/warble/Warble.h"
#include "engines/declip/Declip.h"
#include "engines/stereo/StereoPhase.h"
#include "engines/defizz/Defizz.h"
#include "engines/denoise/Denoise.h"
#include "engines/dereverb/Dereverb.h"
#include "engines/transient/TransientForge.h"
#include "engines/alias/AliasEngine.h"
#include "engines/dropout/DropoutEngine.h"
#include "engines/comb/CombGuard.h"
#include "engines/glue/GlueBus.h"
#include "engines/dethump/Dethump.h"
#include "engines/stems/StemSession.h"
#include "engines/neural/AiRebuild.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace cw;

namespace {

int usage() {
    std::puts(
        "HEM CounterWave — Omega Continuum (core " CW_VERSION ")\n"
        "Usage:\n"
        "  counterwave_cli info    <in.wav>\n"
        "  counterwave_cli analyze <in.wav> [--json report.json]\n"
        "  counterwave_cli restore <in.wav> <out.wav> --approve [--strength 0-100] [--method lsar|compete] [--residual res.wav] [--report r.json]\n"
        "  counterwave_cli bypass-check <in.wav> <out.wav>\n"
        "  counterwave_cli lab <output-folder>\n"
        "  counterwave_cli compete <output-folder> [--quick] [--trials N]   (competitive algorithm laboratory)\n"
        "  counterwave_cli validate <output-folder> [--split dev|held-out] [--criteria c.json [--frozen c.sha256]] [--freeze (only freezes)]\n"
        "                          [--modules id,id] [--quick]   (independent validation: metrics, invariants, acceptance gates)\n"
        "  counterwave_cli validate-real <original.wav> <restored.wav> [--report r.json]   (real song, no clean reference)\n"
        "  counterwave_cli bench <out-folder> [--quick] [--song a.wav --song b.wav ...] [--seconds 180] [--seeds 201,202]\n"
        "                  [--methods gentle,deep,continuum] [--no-lab] [--no-clean-lab]   (full-song benchmark, raw CSV/JSON + report)\n"
        "  counterwave_cli diagnose <song.wav> --say \"the singer sounds underwater\" [--out folder] [--restore] + continuum options\n"
        "  counterwave_cli explain \"the cymbals sound fake\"   (what the assistant would check, without measuring)\n"
        "  counterwave_cli clean <in.wav> <out.wav> [--preset gentle|deep] [--difference removed.wav] [--report r.json]\n"
        "                        [--ledger folder] [--reject 1,3] [--reject-class A-F]   (CounterWave Core: per-stage residuals, rollback)\n"
        "                        [--budget [normal|strict]] [--budget-report audit.json]   (correction budget audit, report only)\n"
        "                        [--dna mix|vocals|drums|bass|guitars|keys|synth|orchestral [--dna-report r.json] + DNA options]\n"
        "  counterwave_cli continuum <in.wav> [--out folder] [--approve all|declick,hum,...] [--strength 0-100] [--deep]\n"
        "                          [--skip id,id] [--generative] [--reverb] [--transients] [--glue [--glue-amount 0.5-8]] [--box 3.10-3.42,2300-3700,down|rebuild (repeat for more)] [--dna mix|vocals|...] [--budget normal|strict|off] + DNA options\n"
        "                          (HEM Continuum full-song plan / restore)\n"
        "  counterwave_cli budget    <original.wav> <candidate.wav> [--level normal|strict] [--report r.json]   (correction budget)\n"
        "  counterwave_cli dna       <in.wav> [--profile mix|vocals|...] [--out folder] + DNA options   (Musical DNA of a recording)\n"
        "  counterwave_cli dna-check <original.wav> <candidate.wav> [more candidates] [--profile p] [--gains g1,g2,...] [--report r.json]\n"
        "  DNA options: --protect 12.5-14[@2000-8000] (repeatable) --allow 30-31 (repeatable) --dna-off id,id --dna-limit id=value,id=value\n"
        "  counterwave_cli clean-stems <out-folder> <stem1.wav> <stem2.wav> ... [--preset gentle|deep]\n"
        "  counterwave_cli stems   <stem-folder> [--preset gentle|deep] [--out folder] [--mix full_mix.wav] [--ram-gb N] [--workers N]\n"
        "                          [--ai-rebuild all|vocals|guitar,bass,... [--ai-pack folder]] [--dna auto|<profile>] [--budget normal|strict] + DNA options\n"
        "  counterwave_cli ai-check [--ai-pack folder]   (is the AI pack there, which stem types can it rebuild)\n"
        "  counterwave_cli ai-rebuild <stem.wav> [<out.wav>] [--type auto|vocals|guitar|bass|keys|synth|orchestral|drums|percussion]\n"
        "                          [--ai-pack folder] [--threads N] [--difference d.wav] [--report r.json]\n"
        "  counterwave_cli decrackle <in.wav> [<out.wav>] [--difference removed.wav] [--sensitivity 3-20]\n"
        "  counterwave_cli dethump   <in.wav> [<out.wav>] [--difference removed.wav] [--sensitivity 4-60]\n"
        "  counterwave_cli denoise   <in.wav> [<out.wav>] [--difference removed.wav] [--set reduction_db=3-30] [--set force=1]\n"
        "  counterwave_cli defizz    <in.wav> [<out.wav>] [--difference removed.wav] [--set threshold_db=1.5-12]\n"
        "  counterwave_cli declip    <in.wav> [<out.wav>] [--difference removed.wav]   (hard clipping, A-SPADE)\n"
        "  counterwave_cli stereo    <in.wav> [<out.wav>]   (polarity, channel delay, out-of-phase bass; width, mono loss)\n"
        "  counterwave_cli air       <in.wav> [<out.wav>] [--difference removed.wav] [--set level_db=-24-0]\n"
        "  counterwave_cli hum       <in.wav> [<out.wav>] [--difference removed.wav]   (mains hum family, steady whines)\n"
        "  counterwave_cli warble    <in.wav> [<out.wav>] [--difference removed.wav] [--set threshold_cents=0.5-20]\n"        "  counterwave_cli dereverb  <in.wav> [<out.wav>] [--difference removed.wav] [--set reduction_db=3-24] [--set t60_ms=100-5000]\n"
        "                          [--set force=1]   (SPACE RECLAIM: diffuse room / reverb reduction, stereo)\n"
        "  counterwave_cli transient <in.wav> [<out.wav>] [--difference removed.wav] [--set min_smear_ms=2-40]\n"
        "                          [--set reduction_db=3-30] [--set enhance_db=0-6]   (TRANSIENT FORGE: smeared attacks)\n"
        "  counterwave_cli dropout   <in.wav> [<out.wav>] [--difference restored.wav]  (short level drop-outs: the whole sound falls and comes back)\n"
        "  counterwave_cli alias     <in.wav> [<out.wav>] [--difference removed.wav]   (mirrored copies left by a bad sample-rate change)\n"
        "  counterwave_cli comb      <in.wav> [<out.wav>] [--difference removed.wav] [--set min_gain=0.05-0.9] [--set force=1]\n"
        "                          (COMB GUARD: a fixed short echo inside a channel, 0.7-12 ms, hollow / phasey sound)\n"
        "  counterwave_cli glue      <in.wav> [<out.wav>] [--difference removed.wav] [--set target_gr_db=0.5-8] [--set ratio=0-10]\n"
        "                          [--set attack=0-10] [--set release=0-10] [--set sc_hpf_hz=0-300] [--set low_thd=1] [--set feedback=1]\n"
        "                          [--set colour=0-9] [--set mode=0-3] [--set lf_on=1 --set lf_amount=-15..15 ...] (all ids: engines/glue/GlueBus.cpp)\n"
        "                          (GLUE BUS: mix-bus compressor + 2-band dynamic EQ, loudness matched; a finish, not a repair)\n"
        "'air' measures a hard treble cutoff (encoder low-pass). With an output it adds a SYNTHESISED high band above\n"
        "the cutoff (copied and tilted from the octave below; not recovered original audio). The difference file then\n"
        "holds minus the added band.\n"
        "'decrackle' / 'dethump' / 'denoise' / 'defizz' without an output only report what they find (crackle: dense\n"
        "tiny clicks; dethump: smooth pops and short thumps the click repair misses; denoise: a steady hiss/static floor,\n"
        "repaired only when it is confirmed stationary and audible between the notes; defizz: frame-to-frame flicker of\n"
        "high-frequency band energy). --set id=value sets any engine parameter.\n"
        "'dereverb' (Space Reclaim) turns down sound that is diffuse (decorrelated between left and right), which is what a\n"
        "room or reverb adds; dry sound placed in the stereo field is kept, attacks and everything below 120 Hz are never\n"
        "cut. It repairs only when the song's tails are clearly more diffuse than its onsets ('excess-reverb'); --set force=1\n"
        "overrides that. It cannot tell reverb from deliberately wide parts (double-tracked guitars). In 'continuum' it\n"
        "only runs with --reverb.\n"
        "'transient' (Transient Forge) finds hits whose attack is smeared: energy that swells in over 5 ms or more before\n"
        "the hit (pre-echo, blur). It turns only that swell down to the level before it; the hit itself and everything after\n"
        "it are never touched, so timing and groove stay. --set enhance_db lifts every attack instead: a subjective\n"
        "enhancement, not a repair, kept under the input's peak. In 'continuum' it only runs with --transients.\n"
        "'hum' finds tones that never stop and never move (mains hum with its harmonics, line whine) and subtracts only\n"
        "the fitted tones. 'warble' finds held notes whose harmonics jitter independently of each other (watery codec\n"
        "smear; vibrato is not counted) and smooths them; it is a partial repair, not a waveform restoration.\n"
        "'stems' loads a whole song as separated stems (12-13 typical, up to 16 WAVs in one folder, Suno names like\n"
        "'Song (Vocals).wav' become the stem labels). The full mix is found automatically ('Song.wav' next to the stems or a\n"
        "file starting with MIX) unless --mix is given. Silent stems pass through unchanged; several stems are cleaned at once\n"
        "within a RAM budget (half the installed RAM unless --ram-gb). Writes each cleaned stem, the REBUILT_MIX (the original\n"
        "mix minus exactly what cleaning took out of the stems; plain stem sum when there is no mix), the\n"
        "REBUILT_MIX_DIFFERENCE (what was removed), STEM_SUM (cleaned stems added up) and a stem session report.\n"
        "'ai-rebuild' (optional, generative, off unless asked for) is the AI Rebuild: AI models re-render ONE separated STEM\n"
        "(de-noise, then that instrument's restoration model; vocals end with de-reverb). Never use it on a full mix: each\n"
        "model keeps only its own instrument. --type auto (default) picks the model from the file name ('Song (Guitar).wav').\n"
        "It needs the AI_PACK folder next to the program (or --ai-pack / CW_AI_PACK). It writes <name>_AI_REBUILD.wav and\n"
        "<name>_AI_REBUILD_DIFFERENCE.wav (everything the AI changed). 'stems --ai-rebuild all' runs it on every stem that has\n"
        "a model (vocals, guitar, bass, keys, synth, strings/brass/woodwinds, drums, percussion) instead of the normal cleaning\n"
        "for that stem; '--ai-rebuild vocals' only on the vocals. It is slow (minutes per stem on a fast CPU).\n"
        "'dna' measures the Musical DNA of a recording (pitch, vibrato, formants, attacks, bass, timing, tempo, harmony,\n"
        "dynamics, stereo, ambience, intentional distortion, timbre, balance) and writes the protected-region mask. 'dna-check'\n"
        "judges candidate corrections against it and picks the best one that damages nothing (or none: keep the original).\n"
        "'clean --dna <profile>' / 'stems --dna auto' guard the cleaning: kept as is if it passes; otherwise protected regions\n"
        "are restored, then the strength is backed off; if nothing passes the original is kept. Off unless asked for.\n"
        "'continuum' scans the whole song with every engine, writes the restoration plan and the corruption, protection and\n"
        "confidence maps, and changes nothing. With --approve it restores: each approved engine re-checks the current audio,\n"
        "corrects only where its defects are (smooth strength curve), and the result is checked against the original's\n"
        "Musical DNA after every stage (protected regions restored or backed off when needed; it stops if a stage still fails).\n"
        "'budget' measures how much of each kind of change a processed song has spent against the untouched original\n"
        "(samples, repairs, bands, phrases, top end, balance, harmonic / non-harmonic energy, new tonal content, transients,\n"
        "stereo, phase, loudness, loudness range, vocal band). 'continuum' keeps the budget on by default (a stage that goes\n"
        "over is backed off or rejected); 'clean --budget' audits Gentle/Deep stage by stage (report only, the output is not\n"
        "changed); 'stems --budget' backs a stem's cleaning off until it is within budget.\n"
        "\n"
        "'validate' runs every module on known-answer lab material with independent metrics, checks the engineering invariants\n"
        "and judges each module against acceptance criteria. '--freeze' writes the criteria's SHA-256 (c.json.sha256); the\n"
        "held-out split only opens with criteria whose hash matches the frozen one. Exit 3 = an invariant failed, 5 = criteria\n"
        "changed after freezing.\n"
        "\n"
        "'diagnose' takes what you hear in your own words, turns it into possible causes, measures each one on the whole song\n"
        "and explains in plain English what it found, what it suspects, what it would repair and preserve, what might be lost\n"
        "or synthesised, how confident it is and whether those repairs passed validation. '--restore' runs exactly the\n"
        "proposed repairs through Continuum (with the Musical DNA and budget guards); if nothing was found, nothing is done.\n"
        "'clean' runs the automatic HEM Continuum chain (presets: Gentle Clean = default, Deep Clean) and writes 32-bit float.\n"
        "Nothing is ever written over the input file. 'restore' refuses to run without --approve.");
    return 2;
}

std::string argValue(int argc, char** argv, const char* key, const std::string& def = "") {
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], key) == 0) return argv[i + 1];
    return def;
}
bool hasFlag(int argc, char** argv, const char* key) {
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], key) == 0) return true;
    return false;
}

bool samePath(const std::string& a, const std::string& b) {
    std::error_code ec;
    if (std::filesystem::exists(b, ec) && std::filesystem::equivalent(a, b, ec)) return true;
    return std::filesystem::weakly_canonical(a, ec) == std::filesystem::weakly_canonical(b, ec);
}

bool writeText(const std::string& path, const std::string& text) {
    std::vector<std::uint8_t> bytes(text.begin(), text.end());
    auto r = writeFileBytes(path, bytes);
    if (!r) std::cerr << "error: " << r.error() << "\n";
    return static_cast<bool>(r);
}

std::vector<std::string> argValues(int argc, char** argv, const char* key) {
    std::vector<std::string> v;
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], key) == 0) v.push_back(argv[i + 1]);
    return v;
}

std::vector<std::string> splitList(const std::string& s) {
    std::vector<std::string> v;
    std::stringstream ss(s);
    for (std::string tok; std::getline(ss, tok, ',');)
        if (!tok.empty()) v.push_back(tok);
    return v;
}

// Musical DNA user overrides from the command line.
std::expected<dna::Overrides, std::string> parseDnaOverrides(int argc, char** argv) {
    dna::Overrides o;
    for (const auto& t : argValues(argc, argv, "--protect")) {
        auto r = dna::parseRegion(t, true);
        if (!r) return std::unexpected(r.error());
        o.regions.push_back(*r);
    }
    for (const auto& t : argValues(argc, argv, "--allow")) {
        auto r = dna::parseRegion(t, false);
        if (!r) return std::unexpected(r.error());
        o.regions.push_back(*r);
    }
    for (const auto& id : splitList(argValue(argc, argv, "--dna-off"))) o.disabled.insert(id);
    for (const auto& kv : splitList(argValue(argc, argv, "--dna-limit"))) {
        const auto eq = kv.find('=');
        if (eq == std::string::npos) return std::unexpected("--dna-limit expects id=value");
        try {
            o.limits[kv.substr(0, eq)] = std::stod(kv.substr(eq + 1));
        } catch (...) { return std::unexpected("--dna-limit: bad number in '" + kv + "'"); }
    }
    return o;
}

int cmdDna(int argc, char** argv) {
    auto w = readWav(argv[2]);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    auto prof = dna::parseProfile(argValue(argc, argv, "--profile", "mix"));
    if (!prof) { std::cerr << "error: " << prof.error() << "\n"; return 2; }
    auto ov = parseDnaOverrides(argc, argv);
    if (!ov) { std::cerr << "error: " << ov.error() << "\n"; return 2; }
    dna::Settings s;
    s.profile = *prof;
    s.overrides = *ov;
    auto d = dna::MusicalDna::analyze(w->audio, s);
    if (!d) { std::cerr << "error: " << d.error() << "\n"; return 1; }
    const std::string txt = dna::toPlainText(d->summary(), *prof);
    std::fputs(txt.c_str(), stdout);
    if (const std::string out = argValue(argc, argv, "--out"); !out.empty()) {
        std::filesystem::create_directories(out);
        writeText(out + "/musical_dna.txt", txt);
        writeText(out + "/musical_dna.json", dna::toJson(d->summary(), *prof));
        writeText(out + "/protection_mask.pgm", dna::maskToPgm(d->mask()));
        std::printf("Musical DNA summary and protection map (protection_mask.pgm: time left to right, low notes at the bottom) written to %s\n", out.c_str());
    }
    return 0;
}

int cmdDnaCheck(int argc, char** argv) {
    std::vector<std::string> cands;
    for (int i = 3; i < argc; ++i) {
        if (std::strncmp(argv[i], "--", 2) == 0) { ++i; continue; }
        cands.push_back(argv[i]);
    }
    if (cands.empty()) return usage();
    auto w = readWav(argv[2]);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    auto prof = dna::parseProfile(argValue(argc, argv, "--profile", "mix"));
    if (!prof) { std::cerr << "error: " << prof.error() << "\n"; return 2; }
    auto ov = parseDnaOverrides(argc, argv);
    if (!ov) { std::cerr << "error: " << ov.error() << "\n"; return 2; }
    std::vector<double> gains;
    for (const auto& g : splitList(argValue(argc, argv, "--gains"))) {
        try { gains.push_back(std::stod(g)); } catch (...) { std::cerr << "error: bad --gains value '" << g << "'\n"; return 2; }
    }
    if (!gains.empty() && gains.size() != cands.size()) { std::cerr << "error: --gains needs one value per candidate\n"; return 2; }
    dna::Settings s;
    s.profile = *prof;
    s.overrides = *ov;
    auto d = dna::MusicalDna::analyze(w->audio, s);
    if (!d) { std::cerr << "error: " << d.error() << "\n"; return 1; }
    std::vector<AudioBuffer> audio;
    std::vector<std::string> labels;
    for (const auto& c : cands) {
        auto cw = readWav(c);
        if (!cw) { std::cerr << "error reading " << c << ": " << cw.error() << "\n"; return 1; }
        audio.push_back(std::move(cw->audio));
        labels.push_back(std::filesystem::path(c).filename().string());
    }
    auto choice = dna::chooseCandidate(*d, audio, labels, gains);
    if (!choice) { std::cerr << "error: " << choice.error() << "\n"; return 1; }
    for (std::size_t i = 0; i < audio.size(); ++i) std::printf("== %s\n%s", labels[i].c_str(), dna::toPlainText(choice->verdicts[i]).c_str());
    std::fputs(choice->text.c_str(), stdout);
    if (const std::string rp = argValue(argc, argv, "--report"); !rp.empty()) {
        std::string j = "{\"chosen\":" + std::to_string(choice->chosen) + ",\"candidates\":[";
        for (std::size_t i = 0; i < audio.size(); ++i) j += (i ? "," : "") + std::string("{\"file\":\"") + labels[i] + "\",\"verdict\":" + dna::toJson(choice->verdicts[i]) + "}";
        writeText(rp, j + "]}");
    }
    return choice->chosen >= 0 ? 0 : 4;
}

// Continuum options shared by 'continuum' and 'diagnose': --strength --deep --generative --skip --dna (+ overrides) --budget.
std::expected<continuum::Settings, std::string> parseContinuumSettings(int argc, char** argv) {
    continuum::Settings s;
    if (const auto v = argValue(argc, argv, "--strength"); !v.empty()) {
        try { s.strength = std::stod(v) / 100.0; } catch (...) { return std::unexpected(std::string("bad --strength")); }
    }
    s.deepSpectral = hasFlag(argc, argv, "--deep");
    s.allowGenerative = hasFlag(argc, argv, "--generative");
    s.allowReverbReduction = hasFlag(argc, argv, "--reverb");
    s.allowTransientRepair = hasFlag(argc, argv, "--transients");
    s.allowGlue = hasFlag(argc, argv, "--glue");
    if (const std::string ga = argValue(argc, argv, "--glue-amount"); !ga.empty()) {
        try { s.glueAmountDb = std::stod(ga); } catch (...) { return std::unexpected("--glue-amount expects dB (0.5-8)"); }
        if (!(s.glueAmountDb >= 0.5 && s.glueAmountDb <= 8.0)) return std::unexpected("--glue-amount expects dB (0.5-8)");
    }
    for (int i = 1; i + 1 < argc; ++i) { // --box may be given more than once
        if (std::strcmp(argv[i], "--box") != 0) continue;
        auto b = surgeon::parseBox(argv[i + 1]);
        if (!b) return std::unexpected(b.error());
        s.boxes.push_back(*b);
    }
    for (const auto& id : splitList(argValue(argc, argv, "--skip"))) s.skip.insert(id);
    auto prof = dna::parseProfile(argValue(argc, argv, "--dna", "mix"));
    if (!prof) return std::unexpected(prof.error());
    auto ov = parseDnaOverrides(argc, argv);
    if (!ov) return std::unexpected(ov.error());
    s.dna.profile = *prof;
    s.dna.overrides = *ov;
    auto lvl = budget::parseLevel(argValue(argc, argv, "--budget", "normal"));
    if (!lvl) return std::unexpected(lvl.error());
    s.budget = *lvl;
    return s;
}

// Runs the approved plan and writes the restored song, the removed difference, each stage's residual and the reports.
// Shared by 'continuum --approve' and 'diagnose --restore'.
int continuumRestoreAndWrite(const std::string& in, const AudioBuffer& audio, const continuum::Plan& plan, const continuum::Settings& s,
                             const std::string& out) {
    std::printf("Restoring the approved actions...\n");
    std::fflush(stdout);
    auto res = continuum::execute(audio, plan, s);
    if (!res) { std::cerr << "error: " << res.error() << "\n"; return 1; }
    std::fputs(continuum::toPlainText(*res).c_str(), stdout);
    if (out.empty()) { std::printf("(no --out folder given: nothing written)\n"); return 0; }
    EncodeOptions eo; eo.format = SampleFormat::Float32;
    const std::string restoredPath = out + "/CONTINUUM_RESTORED.wav";
    if (samePath(in, restoredPath)) { std::cerr << "refused: would overwrite the original\n"; return 3; }
    if (auto r = writeWav(restoredPath, res->restored, eo); !r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
    (void)writeWav(out + "/CONTINUUM_REMOVED_DIFFERENCE.wav", res->ledger->removedDifference(), eo);
    for (const auto& st : res->ledger->stages()) {
        char nm[128];
        std::snprintf(nm, sizeof nm, "/stage_%d_%s_RESIDUAL.wav", st.index, st.id.c_str());
        (void)writeWav(out + nm, res->ledger->stageResidual(st.index), eo);
    }
    writeText(out + "/continuum_result.txt", continuum::toPlainText(*res) + residual::toPlainText(*res->ledger));
    writeText(out + "/continuum_result.json", continuum::toJson(*res));
    writeText(out + "/counterwave_ledger.json", residual::toJson(*res->ledger));
    std::printf("Restored song, what was removed, every stage's residual and the reports written to %s\n", out.c_str());
    return 0;
}

int cmdContinuum(int argc, char** argv) {
    const std::string in = argv[2];
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    auto parsed = parseContinuumSettings(argc, argv);
    if (!parsed) { std::cerr << "error: " << parsed.error() << "\n"; return 2; }
    const continuum::Settings s = *parsed;
    std::printf("HEM Continuum: scanning the whole song with every engine (nothing is changed)...\n");
    std::fflush(stdout);
    auto plan = continuum::analyze(w->audio, s);
    if (!plan) { std::cerr << "error: " << plan.error() << "\n"; return 1; }
    const std::string approveArg = argValue(argc, argv, "--approve");
    if (!approveArg.empty())
        if (auto a = continuum::approve(*plan, approveArg); !a) { std::cerr << "error: " << a.error() << "\n"; return 2; }
    std::fputs(continuum::toPlainText(*plan).c_str(), stdout);
    const std::string out = argValue(argc, argv, "--out");
    if (!out.empty()) {
        std::filesystem::create_directories(out);
        writeText(out + "/continuum_plan.txt", continuum::toPlainText(*plan));
        writeText(out + "/continuum_plan.json", continuum::toJson(*plan));
        writeText(out + "/map_corruption.pgm", dna::maskToPgm(plan->corruption));
        writeText(out + "/map_protection.pgm", dna::maskToPgm(plan->protection));
        writeText(out + "/map_confidence.pgm", dna::maskToPgm(plan->confidence));
        std::printf("Plan and full-song maps (time left to right, low notes at the bottom) written to %s\n", out.c_str());
    }
    if (approveArg.empty()) return 0;
    return continuumRestoreAndWrite(in, w->audio, *plan, s, out);
}

int cmdBudget(int argc, char** argv) {
    auto a = readWav(argv[2]);
    if (!a) { std::cerr << "error: " << a.error() << "\n"; return 1; }
    auto b = readWav(argv[3]);
    if (!b) { std::cerr << "error: " << b.error() << "\n"; return 1; }
    auto lvl = budget::parseLevel(argValue(argc, argv, "--level", "normal"));
    if (!lvl) { std::cerr << "error: " << lvl.error() << "\n"; return 2; }
    if (*lvl == budget::Level::Off) { std::cerr << "error: --level off measures nothing\n"; return 2; }
    if (!a->audio.sameShape(b->audio)) { std::cerr << "error: the two files differ in length, channels or sample rate\n"; return 1; }
    budget::CorrectionBudget bud(a->audio, budget::Limits::forLevel(*lvl));
    const auto r = bud.measure(b->audio);
    std::printf("HEM CORRECTION BUDGET (%s limits), candidate against the untouched original\n", budget::toString(*lvl));
    std::fputs(budget::toPlainText(r).c_str(), stdout);
    if (const auto rp = argValue(argc, argv, "--report"); !rp.empty()) writeText(rp, budget::toJson(r));
    return r.pass ? 0 : 4;
}

int cmdInfo(const std::string& in) {
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    std::printf("file:        %s\nformat:      %s%s\nchannels:    %d\nsample rate: %u Hz\nframes:      %llu (%.3f s)\nsha256(data): %s\n",
                in.c_str(), toString(w->info.format), w->info.extensible ? " (extensible)" : "", w->info.channels,
                w->info.sampleRate, static_cast<unsigned long long>(w->info.frames), w->audio.durationSeconds(),
                Sha256::hex(w->rawSampleBytes).c_str());
    if (w->nonFiniteSamples) std::printf("WARNING: %llu NaN/Inf samples\n", static_cast<unsigned long long>(w->nonFiniteSamples));
    return 0;
}

int cmdAnalyze(const std::string& in, const std::string& jsonOut) {
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    const std::string sha = Sha256::hex(w->rawSampleBytes);
    auto rep = analyzeSong(w->audio, sha);
    std::puts("WHAT THE SOFTWARE MEASURED (no audio was changed):");
    for (const auto& s : rep.plainEnglish) std::printf("  - %s\n", s.c_str());
    std::puts("");
    std::fputs(toPlainText(buildPlan(rep)).c_str(), stdout);
    if (!jsonOut.empty() && writeText(jsonOut, toJson(rep))) std::printf("\nreport written: %s\n", jsonOut.c_str());
    return 0;
}

int cmdRestore(int argc, char** argv, const std::string& in, const std::string& out) {
    if (!hasFlag(argc, argv, "--approve")) {
        std::cerr << "refused: restoration needs explicit approval. Run 'analyze' first, review the plan, then add --approve.\n";
        return 3;
    }
    if (samePath(in, out)) { std::cerr << "refused: output path is the original file. Originals are never overwritten.\n"; return 3; }
    double strength = 100.0;
    try { strength = std::stod(argValue(argc, argv, "--strength", "100")); } catch (...) { std::cerr << "bad --strength\n"; return 2; }
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    const std::string sha = Sha256::hex(w->rawSampleBytes);
    auto report = analyzeSong(w->audio, sha);
    auto plan = buildPlan(report);
    if (plan.actions.empty()) { std::puts("No repairs proposed for this file. Nothing was written."); return 0; }
    for (auto& a : plan.actions) a.approved = true;
    std::fputs(toPlainText(plan).c_str(), stdout);
    const std::string methodName = argValue(argc, argv, "--method", "lsar");
    if (methodName != "lsar" && methodName != "compete") { std::cerr << "bad --method (lsar or compete)\n"; return 2; }
    auto res = executePlan(w->audio, sha, plan, strength, methodName == "compete" ? 2.0 : 0.0);
    if (!res) { std::cerr << "error: " << res.error() << "\n"; return 1; }

    EncodeOptions eo;
    eo.format = w->info.format; // same format as source: no silent bit-depth change, no dither, no normalisation
    auto wr = writeWav(out, res->restored, eo);
    if (!wr) { std::cerr << "error: " << wr.error() << "\n"; return 1; }
    std::printf("\nrestored: %s\n  events repaired: %llu, skipped (engine abstained): %llu\n  samples estimated: %llu, samples changed: %llu\n",
                out.c_str(), static_cast<unsigned long long>(res->report.eventsRepaired),
                static_cast<unsigned long long>(res->report.eventsSkipped),
                static_cast<unsigned long long>(res->report.samplesEstimated),
                static_cast<unsigned long long>(res->report.samplesModified));
    for (const auto& [m, n] : res->report.methodWins)
        std::printf("  referee picked %s for %llu events\n", m.c_str(), static_cast<unsigned long long>(n));
    if (wr->clippedSamples) std::printf("  WARNING: %llu samples exceeded full scale and were clamped on export.\n", static_cast<unsigned long long>(wr->clippedSamples));
    const std::string resPath = argValue(argc, argv, "--residual");
    if (!resPath.empty()) {
        EncodeOptions ro; ro.format = SampleFormat::Float32;
        if (auto r = writeWav(resPath, res->residual, ro); r) std::printf("  residual (what was changed) written: %s\n", resPath.c_str());
    }
    const std::string repPath = argValue(argc, argv, "--report");
    if (!repPath.empty()) writeText(repPath, toJson(report));
    return 0;
}

int cmdBypassCheck(const std::string& in, const std::string& out) {
    if (samePath(in, out)) { std::cerr << "refused: output path is the original file.\n"; return 3; }
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    declick::DeclickEngine eng; // zero-state: bypassed, strength 0
    (void)eng.configure(w->audio.sampleRate(), w->audio.channels());
    AudioBuffer y;
    auto rep = eng.process(w->audio, eng.detect(w->audio), y);
    EncodeOptions eo; eo.format = w->info.format;
    EncodeReport er;
    auto bytes = encodeSamples(y, eo, er);
    const bool same = bytes == w->rawSampleBytes;
    if (auto r = writeWav(out, y, eo); !r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
    std::printf("bypass round trip: %s (%zu sample bytes compared)\n", same ? "BIT-IDENTICAL" : "DIFFERENT", bytes.size());
    return same ? 0 : 4;
}

int cmdLab(const std::string& dir) {
    std::filesystem::create_directories(dir);
    std::ofstream csv(dir + "/lab_detection_repair.csv");
    csv << "sample_rate_hz,material,injected,detected,fully_covered,false_alarm_events,worsened,total_error_reduction_db,"
           "median_reduction_detected_db,samples_changed_outside_defects,change_outside_defects_db\n";
    std::ofstream per(dir + "/lab_per_defect.csv");
    per << "sample_rate_hz,material,channel,start,length,shape,peak_amplitude,detected,fully_covered,error_before,error_after\n";
    std::ofstream adv(dir + "/lab_clean_material_abstention.csv");
    adv << "sample_rate_hz,material,events_reported,samples_changed,snr_restored_vs_clean_db\n";
    std::ofstream comp(dir + "/lab_method_competition.csv");
    comp << "sample_rate_hz,material,gap_length,method,median_gap_snr_db,mean_gap_snr_db,trials\n";

    for (double fs : {44100.0, 48000.0, 96000.0}) {
        for (auto m : {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats, lab::Material::Mix}) {
            auto clean = lab::makeCleanStereo(m, fs, 10.0, 2026);
            // ---- 1. detection + repair on injected clicks
            auto dirty = clean;
            auto truth = lab::injectClicks(dirty, lab::ClickSpec{}, 77);
            declick::DeclickEngine eng;
            (void)eng.configure(fs, 2);
            auto det = eng.detect(dirty);
            (void)eng.setParameter("strength", 100.0);
            eng.setBypassed(false);
            AudioBuffer out;
            (void)eng.process(dirty, det, out);
            std::vector<std::pair<int, std::pair<std::size_t, std::size_t>>> evs;
            for (const auto& e : det.events)
                if (isRepairable(e)) evs.push_back({e.channel, {e.start, e.length}});
            auto s = lab::scoreRestoration(lab::toString(m), clean, dirty, out, truth, evs);
            csv << fs << ',' << s.material << ',' << s.injected << ',' << s.detected << ',' << s.fullyCovered << ',' << s.falseAlarmEvents
                << ',' << s.worsened << ',' << s.totalErrorReductionDb << ',' << s.medianDetectedReductionDb << ','
                << s.samplesChangedOutsideDefects << ',' << s.changeOutsideDefectsDb << '\n';
            for (const auto& o : s.outcomes)
                per << fs << ',' << s.material << ',' << o.defect.channel << ',' << o.defect.start << ',' << o.defect.length << ','
                    << o.defect.shape << ',' << o.peakAmplitude << ',' << o.detected << ',' << o.fullyCovered << ',' << o.errorBefore << ','
                    << o.errorAfter << '\n';
            std::printf("%6.0f Hz %-15s found %2zu/%2zu  false alarms %3zu  worsened %zu  error reduction: all %5.1f dB, found ones (median) %5.1f dB\n",
                        fs, s.material.c_str(), s.detected, s.injected, s.falseAlarmEvents, s.worsened, s.totalErrorReductionDb,
                        s.medianDetectedReductionDb);

            // ---- 2. abstention on CLEAN material (adversarial: no defects present at all)
            auto cdet = eng.detect(clean);
            AudioBuffer cout;
            (void)eng.process(clean, cdet, cout);
            const std::size_t changed = metrics::differingSamples(clean, cout);
            std::vector<double> cAll, oAll;
            for (int c = 0; c < 2; ++c) {
                cAll.insert(cAll.end(), clean.channel(c).begin(), clean.channel(c).end());
                oAll.insert(oAll.end(), cout.channel(c).begin(), cout.channel(c).end());
            }
            const double snr = metrics::snrDb(cAll, oAll);
            adv << fs << ',' << lab::toString(m) << ',' << cdet.events.size() << ',' << changed << ',' << snr << '\n';

            // ---- 3. method competition on oracle gaps (exact defect positions known)
            const std::size_t gapLens[] = {4, 16, 48};
            for (std::size_t L : gapLens) {
                for (auto method : {declick::Method::Lsar, declick::Method::ForwardBackwardAr, declick::Method::LinearBaseline}) {
                    std::vector<double> snrs;
                    lab::Rng rng(500 + L);
                    const auto& x = clean.channel(0);
                    for (int t = 0; t < 60; ++t) {
                        const std::size_t st = 2000 + rng.next() % (x.size() - 4000);
                        declick::GapRequest req{st, L, 32, static_cast<std::size_t>(0.012 * fs)};
                        auto g = declick::reconstructGap(x, {}, req, method);
                        if (!g.ok) continue;
                        std::vector<double> ref(x.begin() + static_cast<std::ptrdiff_t>(st), x.begin() + static_cast<std::ptrdiff_t>(st + L));
                        snrs.push_back(metrics::snrDb(ref, g.estimate));
                    }
                    std::sort(snrs.begin(), snrs.end());
                    double mean = 0.0;
                    for (double v : snrs) mean += v / static_cast<double>(snrs.size());
                    comp << fs << ',' << lab::toString(m) << ',' << L << ',' << declick::toString(method) << ','
                         << snrs[snrs.size() / 2] << ',' << mean << ',' << snrs.size() << '\n';
                }
            }
            if (fs == 44100.0) {
                EncodeOptions eo; eo.format = SampleFormat::Float32;
                const std::string base = dir + "/" + lab::toString(m);
                (void)writeWav(base + "_clean.wav", clean, eo);
                (void)writeWav(base + "_corrupted.wav", dirty, eo);
                (void)writeWav(base + "_restored.wav", out, eo);
            }
        }
    }
    std::printf("raw results written to %s (lab_*.csv) plus 44.1 kHz example WAVs\n", dir.c_str());
    return 0;
}

int cmdCompete(int argc, char** argv, const std::string& dir) {
    std::string command = "counterwave_cli";
    for (int i = 1; i < argc; ++i) command += std::string(" ") + argv[i];
    compete::LabConfig cfg = hasFlag(argc, argv, "--quick") ? compete::quickConfig() : compete::LabConfig{};
    const std::string trials = argValue(argc, argv, "--trials");
    if (!trials.empty()) {
        try { cfg.trialsPerCell = std::max(1, std::stoi(trials)); } catch (...) { std::cerr << "bad --trials\n"; return 2; }
    }
    cfg.memory.resetPeak = [] { cli::allocResetPeak(); };
    cfg.memory.peakBytes = [] { return cli::allocPeakBytes(); };
    cfg.progress = [](const std::string& m) { std::printf("  %s\n", m.c_str()); std::fflush(stdout); };
    std::filesystem::create_directories(dir);
    const auto info = compete::collectRunInfo(command);
    std::printf("HEM CounterWave competition laboratory\n");
    const auto gap = compete::runGapContest(cfg);
    const auto det = compete::runDetectContest(cfg);
    bool ok = writeText(dir + "/competition_gap_trials.csv", compete::gapTrialsCsv(gap));
    ok = writeText(dir + "/competition_gap_cases.csv", compete::gapCellsCsv(gap)) && ok;
    ok = writeText(dir + "/competition_detection.csv", compete::detectCsv(det)) && ok;
    ok = writeText(dir + "/competition_results.json", compete::toJson(info, cfg, gap, det)) && ok;
    ok = writeText(dir + "/COMPETITION_REPORT.md", compete::toMarkdown(info, cfg, gap, det)) && ok;
    if (!ok) { std::cerr << "error: could not write the results to " << dir << "\n"; return 1; }
    std::printf("\nGap repair: %s\nClick detection: %s\nResults: %s/COMPETITION_REPORT.md\n", gap.verdict.text.c_str(),
                det.verdict.text.c_str(), dir.c_str());
    return 0;
}

std::string readTextFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int cmdValidate(int argc, char** argv, const std::string& dir) {
    namespace va = validation;
    std::string command = "counterwave_cli";
    for (int i = 1; i < argc; ++i) command += std::string(" ") + argv[i];
    va::SuiteConfig cfg;
    cfg.split = argValue(argc, argv, "--split", "dev");
    if (cfg.split != "dev" && cfg.split != "held-out") { std::cerr << "bad --split (dev or held-out)\n"; return 2; }
    cfg.quick = hasFlag(argc, argv, "--quick");
    const std::string mods = argValue(argc, argv, "--modules");
    for (std::size_t p = 0; !mods.empty() && p <= mods.size();) {
        const std::size_t q = std::min(mods.find(',', p), mods.size());
        const std::string m = mods.substr(p, q - p);
        if (std::find_if(std::begin(va::kModules), std::end(va::kModules), [&](const char* k) { return m == k; }) == std::end(va::kModules)) {
            std::cerr << "unknown module '" << m << "'\n";
            return 2;
        }
        cfg.modules.push_back(m);
        p = q + 1;
    }
    va::CriteriaSet criteria;
    const std::string critPath = argValue(argc, argv, "--criteria");
    if (!critPath.empty()) {
        const std::string text = readTextFile(critPath);
        auto c = va::parseCriteria(text);
        if (!c) { std::cerr << "error: " << critPath << ": " << c.error() << "\n"; return 2; }
        criteria = std::move(*c);
    }
    const std::string hashPath = argValue(argc, argv, "--frozen", critPath.empty() ? std::string() : critPath + ".sha256");
    if (hasFlag(argc, argv, "--freeze")) {
        if (critPath.empty()) { std::cerr << "--freeze needs --criteria\n"; return 2; }
        const std::string old = readTextFile(hashPath);
        const std::string h = va::criteriaHash(criteria);
        if (!old.empty() && !va::checkFrozen(criteria, old)) {
            std::cerr << "error: " << hashPath << " already freezes different criteria. Frozen criteria are never re-frozen: "
                         "write a new criteria version instead.\n";
            return 5;
        }
        if (!writeText(hashPath, h + "  " + std::filesystem::path(critPath).filename().string() + "\n")) { std::cerr << "cannot write " << hashPath << "\n"; return 1; }
        std::printf("criteria %s frozen: SHA-256 %s -> %s\n", criteria.version.c_str(), h.c_str(), hashPath.c_str());
        return 0;
    }
    bool frozen = false;
    if (!critPath.empty()) {
        const std::string frozenText = readTextFile(hashPath);
        if (!frozenText.empty()) {
            auto ok = va::checkFrozen(criteria, frozenText);
            if (!ok) { std::cerr << "error: " << ok.error() << "\n"; return 5; }
            frozen = true;
        }
    }
    if (cfg.split == "held-out" && !frozen) {
        std::cerr << "error: the held-out set only opens with frozen criteria (--criteria c.json, frozen with --freeze first)\n";
        return 5;
    }
    cfg.memory.resetPeak = [] { cli::allocResetPeak(); };
    cfg.memory.peakBytes = [] { return cli::allocPeakBytes(); };
    std::filesystem::create_directories(dir);
    va::SuiteResult r;
    r.info = compete::collectRunInfo(command);
    r.config = cfg;
    r.criteriaVersion = critPath.empty() ? "none" : criteria.version;
    r.criteriaHash = critPath.empty() ? std::string(64, '0') : va::criteriaHash(criteria);
    r.criteriaFrozen = frozen;
    const auto t0 = std::chrono::steady_clock::now();
    std::printf("HEM CounterWave validation (%s set%s)\n", cfg.split.c_str(), cfg.quick ? ", quick" : "");
    std::printf("engineering invariants...\n");
    std::fflush(stdout);
    r.invariants = va::runInvariants((std::filesystem::path(dir) / "invariant_scratch").string());
    r.trials = va::runTrials(cfg, [](const std::string& m) { std::printf("  %s\n", m.c_str()); std::fflush(stdout); });
    for (const char* mod : va::kModules) {
        std::vector<double> before, after;
        for (const auto& t : r.trials) {
            if (t.module != mod || t.kind != "defect") continue;
            const double b = t.m.at("sdr_before"), a = t.m.at("sdr_after");
            if (std::isfinite(b) && std::isfinite(a)) { before.push_back(std::min(b, 200.0)); after.push_back(std::min(a, 200.0)); }
        }
        if (!before.empty()) r.pairedSdr[mod] = va::pairedCompare(before, after);
    }
    r.verdicts = va::judge(criteria, r.trials, r.invariants, cfg.split);
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(dir) / "invariant_scratch", ec);
    bool ok = writeText(dir + "/validation_trials.csv", va::trialsCsv(r.trials));
    ok = writeText(dir + "/validation_results.json", va::toJson(r)) && ok;
    ok = writeText(dir + "/VALIDATION_REPORT.md", va::toMarkdown(r)) && ok;
    if (!ok) { std::cerr << "error: could not write the results to " << dir << "\n"; return 1; }
    std::size_t bad = 0;
    for (const auto& c : r.invariants) bad += !c.pass;
    std::printf("\ninvariants: %zu of %zu pass\n", r.invariants.size() - bad, r.invariants.size());
    for (const auto& v : r.verdicts) std::printf("  %-10s %s\n", v.module.c_str(), v.status.c_str());
    std::printf("Results: %s/VALIDATION_REPORT.md (raw: validation_results.json, validation_trials.csv)\n", dir.c_str());
    return bad ? 3 : 0;
}

int cmdBench(int argc, char** argv, const std::string& dir) {
    std::string command = "counterwave_cli";
    for (int i = 1; i < argc; ++i) command += std::string(" ") + argv[i];
    bench::Config cfg = hasFlag(argc, argv, "--quick") ? bench::Config::quick() : bench::Config{};
    auto list = [](const std::string& v) {
        std::vector<std::string> out;
        std::stringstream ss(v);
        for (std::string t; std::getline(ss, t, ',');)
            if (!t.empty()) out.push_back(t);
        return out;
    };
    try {
        if (const auto v = argValue(argc, argv, "--seconds"); !v.empty()) cfg.labSeconds = std::stod(v);
        if (const auto v = argValue(argc, argv, "--seeds"); !v.empty()) {
            cfg.labSeeds.clear();
            for (const auto& t : list(v)) cfg.labSeeds.push_back(std::stoull(t));
        }
    } catch (...) {
        std::cerr << "error: bad --seconds or --seeds\n";
        return 2;
    }
    if (!(cfg.labSeconds >= 1.0 && cfg.labSeconds <= 1200.0)) { std::cerr << "error: --seconds must be 1-1200\n"; return 2; }
    if (const auto v = argValue(argc, argv, "--methods"); !v.empty()) {
        cfg.methods = list(v);
        for (const auto& m : cfg.methods)
            if (std::find_if(std::begin(bench::kMethods), std::end(bench::kMethods), [&](const char* k) { return m == k; }) == std::end(bench::kMethods)) {
                std::cerr << "error: unknown method '" << m << "' (gentle, deep, continuum)\n";
                return 2;
            }
    }
    if (hasFlag(argc, argv, "--no-lab")) cfg.labSeeds.clear();
    if (hasFlag(argc, argv, "--no-clean-lab")) cfg.labClean = false;
    for (int i = 3; i + 1 < argc; ++i) {
        if (std::string(argv[i]) != "--song") continue;
        const std::string path = argv[++i];
        auto w = readWav(path);
        if (!w) { std::cerr << "error: " << path << ": " << w.error() << "\n"; return 1; }
        cfg.realSongs.push_back({std::filesystem::path(path).stem().string(), path, std::move(w->audio)});
    }
    cfg.memory.resetPeak = [] { cli::allocResetPeak(); };
    cfg.memory.peakBytes = [] { return cli::allocPeakBytes(); };
    cfg.progress = [](const std::string& m) { std::printf("  %s\n", m.c_str()); std::fflush(stdout); };
    std::filesystem::create_directories(dir);
    std::printf("HEM CounterWave full-song benchmark\n");
    const auto res = bench::run(cfg, compete::collectRunInfo(command));
    bool ok = writeText(dir + "/benchmark_rows.csv", bench::rowsCsv(res.rows));
    ok = writeText(dir + "/benchmark_results.json", bench::toJson(res)) && ok;
    ok = writeText(dir + "/BENCHMARK_REPORT.md", bench::toMarkdown(res)) && ok;
    if (!ok) { std::cerr << "error: could not write the results to " << dir << "\n"; return 1; }
    std::size_t failed = 0;
    for (const auto& r : res.rows) failed += !r.ok;
    std::printf("\n%zu runs (%zu failed) in %.1f min. Report: %s/BENCHMARK_REPORT.md\n", res.rows.size(), failed, res.seconds / 60.0, dir.c_str());
    return failed ? 1 : 0;
}

int cmdValidateReal(int argc, char** argv) {
    auto a = readWav(argv[2]);
    if (!a) { std::cerr << "error: " << a.error() << "\n"; return 1; }
    auto b = readWav(argv[3]);
    if (!b) { std::cerr << "error: " << b.error() << "\n"; return 1; }
    auto r = validation::validateRealSong(a->audio, b->audio);
    if (!r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
    std::fputs(validation::toPlainText(*r).c_str(), stdout);
    if (const auto rp = argValue(argc, argv, "--report"); !rp.empty() && !writeText(rp, validation::toJson(*r))) { std::cerr << "cannot write " << rp << "\n"; return 1; }
    return r->nonFinite ? 3 : 0;
}

int cmdExplain(int argc, char** argv) {
    std::string text;
    for (int i = 2; i < argc; ++i) text += (i > 2 ? " " : "") + std::string(argv[i]);
    namespace dg = diagnostics;
    std::printf("You said: \"%s\"\n", text.c_str());
    for (const auto& m : dg::interpret(text)) {
        std::printf("\nI hear %s (words: %s). Possible causes I would measure:\n", dg::plainName(m.symptom), m.matchedWords.c_str());
        for (const auto& h : dg::hypothesesFor(m.symptom)) {
            const auto v = dg::validationOf(h.slot);
            std::printf("  - %s [%s%s]\n    %s\n", h.cause.c_str(), h.slot.empty() ? "no engine yet" : h.slot.c_str(),
                        h.slot.empty() ? "" : (", " + v.status).c_str(), h.why.c_str());
        }
    }
    std::printf("\nNothing is measured until you run: counterwave_cli diagnose <song.wav> --say \"...\"\n");
    return 0;
}

int cmdDiagnose(int argc, char** argv) {
    const std::string in = argv[2];
    const std::string say = argValue(argc, argv, "--say");
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    auto parsed = parseContinuumSettings(argc, argv);
    if (!parsed) { std::cerr << "error: " << parsed.error() << "\n"; return 2; }
    const continuum::Settings s = *parsed;
    std::printf("Measuring the whole song with every engine (nothing is changed)...\n");
    std::fflush(stdout);
    auto plan = continuum::analyze(w->audio, s);
    if (!plan) { std::cerr << "error: " << plan.error() << "\n"; return 1; }
    const auto d = diagnostics::diagnose(say, *plan, s);
    std::fputs(diagnostics::toPlainText(d).c_str(), stdout);
    const std::string out = argValue(argc, argv, "--out");
    if (!out.empty()) {
        std::filesystem::create_directories(out);
        writeText(out + "/diagnosis.txt", diagnostics::toPlainText(d));
        writeText(out + "/diagnosis.json", diagnostics::toJson(d));
        writeText(out + "/continuum_plan.txt", continuum::toPlainText(*plan));
        writeText(out + "/continuum_plan.json", continuum::toJson(*plan));
        std::printf("Diagnosis and the full plan written to %s\n", out.c_str());
    }
    if (!hasFlag(argc, argv, "--restore")) return 0;
    // --restore is the user's approval of exactly the proposed repairs (nothing more)
    if (d.doNothing) { std::printf("Nothing to repair: the song was left alone.\n"); return 0; }
    if (out.empty()) { std::cerr << "error: --restore needs --out <folder>\n"; return 2; }
    if (auto a = continuum::approve(*plan, d.approveArgument); !a) { std::cerr << "error: " << a.error() << "\n"; return 2; }
    return continuumRestoreAndWrite(in, w->audio, *plan, s, out);
}

int cmdClean(int argc, char** argv, const std::string& in, const std::string& out) {
    if (samePath(in, out)) { std::cerr << "refused: output path is the original file. Originals are never overwritten.\n"; return 3; }
    auto preset = clean::parsePreset(argValue(argc, argv, "--preset", "gentle"));
    if (!preset) { std::cerr << "error: " << preset.error() << "\n"; return 2; }
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    auto settings = clean::presetSettings(*preset);
    AudioBuffer cleaned;
    const std::string ledgerDir = argValue(argc, argv, "--ledger");
    const std::string rejectStages = argValue(argc, argv, "--reject");
    const std::string rejectClasses = argValue(argc, argv, "--reject-class");
    const std::string budgetArg = argValue(argc, argv, "--budget");
    std::optional<budget::Level> budgetLevel;
    if (hasFlag(argc, argv, "--budget")) {
        auto l = budget::parseLevel(budgetArg.empty() || budgetArg.rfind("--", 0) == 0 ? "normal" : budgetArg);
        if (!l) { std::cerr << "error: " << l.error() << "\n"; return 2; }
        if (*l != budget::Level::Off) budgetLevel = *l;
    }
    const bool wantLedger = !ledgerDir.empty() || !rejectStages.empty() || !rejectClasses.empty() || budgetLevel.has_value();
    std::optional<residual::CorrectionLedger> ledger;
    if (wantLedger) ledger.emplace(w->audio);
    // Musical DNA guard settings are checked before the (long) cleaning run.
    const std::string dnaProfile = argValue(argc, argv, "--dna");
    dna::Settings dnaSettings;
    if (!dnaProfile.empty()) {
        auto prof = dna::parseProfile(dnaProfile);
        if (!prof) { std::cerr << "error: " << prof.error() << "\n"; return 2; }
        auto ov = parseDnaOverrides(argc, argv);
        if (!ov) { std::cerr << "error: " << ov.error() << "\n"; return 2; }
        dnaSettings.profile = *prof;
        dnaSettings.overrides = *ov;
    }
    auto rep = clean::runAutoChain(w->audio, settings, cleaned, ledger ? &*ledger : nullptr);
    if (!rep) { std::cerr << "error: " << rep.error() << "\n"; return 1; }
    std::fputs(clean::toPlainText(*rep).c_str(), stdout);
    bool rolledBack = false;
    if (ledger) {
        std::set<int> rejS;
        std::set<char> rejC;
        std::stringstream ss(rejectStages);
        for (std::string tok; std::getline(ss, tok, ',');) {
            if (tok.empty()) continue;
            try {
                const int k = std::stoi(tok);
                if (k < 1 || k > static_cast<int>(ledger->stages().size())) throw std::out_of_range("stage");
                rejS.insert(k);
            } catch (...) { std::cerr << "bad --reject (use ledger stage numbers 1-" << ledger->stages().size() << ")\n"; return 2; }
        }
        for (char c : rejectClasses) {
            if (c == ',' || c == ' ') continue;
            auto pc = residual::parseProvenance(c);
            if (!pc) { std::cerr << "bad --reject-class: " << pc.error() << "\n"; return 2; }
            rejC.insert(residual::toLetter(*pc));
        }
        if (!rejS.empty() || !rejC.empty()) {
            auto rb = ledger->rollback(rejS, rejC);
            std::printf("Rollback: %s\n", rb.text.c_str());
            cleaned = std::move(rb.audio);
            rolledBack = true;
        }
    }
    if (!dnaProfile.empty()) {
        std::printf("Musical DNA guard (%s profile): measuring the original...\n", dna::toString(dnaSettings.profile));
        auto d = dna::MusicalDna::analyze(w->audio, dnaSettings);
        if (!d) { std::cerr << "error: " << d.error() << "\n"; return 1; }
        std::fputs(dna::toPlainText(d->summary(), dnaSettings.profile).c_str(), stdout);
        auto g = dna::guard(*d, cleaned);
        if (!g) { std::cerr << "error: " << g.error() << "\n"; return 1; }
        std::fputs(dna::toPlainText(*g).c_str(), stdout);
        if (const std::string rp = argValue(argc, argv, "--dna-report"); !rp.empty()) writeText(rp, dna::toJson(*g));
        if (g->changed) {
            if (ledger && !rolledBack) {
                const double w8 = g->chosenTry >= 0 ? g->tries[static_cast<std::size_t>(g->chosenTry)].weight : 0.0;
                auto added = ledger->addStage("dna_guard", "Musical DNA guard (protected regions restored / strength backed off)", "cw.dna", "1.0",
                                              residual::Provenance::Deterministic,
                                              {{"chosen_try", static_cast<double>(g->chosenTry + 1)}, {"weight", w8}}, cleaned, g->out);
                if (!added) std::printf("note: the DNA guard step was not added to the ledger (%s)\n", added.error().c_str());
            } else if (ledger) {
                std::printf("note: after a rollback the DNA guard step is not added to the ledger\n");
            }
            cleaned = std::move(g->out);
        }
    }
    if (ledger && budgetLevel) {
        std::printf("Correction budget audit (%s limits; report only, the cleaned file is not changed by it)...\n", budget::toString(*budgetLevel));
        std::fflush(stdout);
        auto audit = budget::auditLedger(*ledger, budget::Limits::forLevel(*budgetLevel));
        if (!audit) { std::cerr << "error: " << audit.error() << "\n"; return 1; }
        std::fputs(budget::toPlainText(*audit).c_str(), stdout);
        if (const auto bp = argValue(argc, argv, "--budget-report"); !bp.empty()) writeText(bp, budget::toJson(*audit));
    }
    if (ledger) {
        std::fputs(residual::toPlainText(*ledger).c_str(), stdout);
        if (!ledgerDir.empty()) {
            std::filesystem::create_directories(ledgerDir);
            EncodeOptions fo; fo.format = SampleFormat::Float32;
            for (const auto& st : ledger->stages()) {
                char nm[128];
                std::snprintf(nm, sizeof nm, "/stage_%d_%s_RESIDUAL.wav", st.index, st.id.c_str());
                (void)writeWav(ledgerDir + nm, ledger->stageResidual(st.index), fo);
            }
            (void)writeWav(ledgerDir + "/ADDED_CORRECTION.wav", ledger->addedCorrection(), fo);
            (void)writeWav(ledgerDir + "/REMOVED_DIFFERENCE.wav", ledger->removedDifference(), fo);
            writeText(ledgerDir + "/counterwave_ledger.json", residual::toJson(*ledger));
            writeText(ledgerDir + "/counterwave_ledger.txt", residual::toPlainText(*ledger));
            std::printf("CounterWave ledger (every stage's residual, check, overlaps) written to %s\n", ledgerDir.c_str());
        }
    }
    EncodeOptions eo; eo.format = SampleFormat::Float32; // keeps any restored peak above 0 dBFS; no normalisation, no dither
    if (auto r = writeWav(out, cleaned, eo); !r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
    std::printf("cleaned: %s\n", out.c_str());
    const std::string diffPath = argValue(argc, argv, "--difference");
    if (!diffPath.empty()) {
        AudioBuffer d(w->audio.channels(), w->audio.frames(), w->audio.sampleRate());
        for (int c = 0; c < d.channels(); ++c)
            for (std::size_t i = 0; i < d.frames(); ++i) d.channel(c)[i] = w->audio.channel(c)[i] - cleaned.channel(c)[i];
        if (auto r = writeWav(diffPath, d, eo); r) std::printf("DIFFERENCE (removed) written: %s\n", diffPath.c_str());
    }
    const std::string repPath = argValue(argc, argv, "--report");
    if (!repPath.empty()) writeText(repPath, clean::toJson(*rep));
    return 0;
}

int cmdCleanStems(int argc, char** argv) {
    const std::string dir = argv[2];
    std::vector<std::string> paths;
    for (int i = 3; i < argc; ++i) {
        if (std::strncmp(argv[i], "--", 2) == 0) { ++i; continue; }
        paths.push_back(argv[i]);
    }
    if (paths.empty()) return usage();
    auto preset = clean::parsePreset(argValue(argc, argv, "--preset", "gentle"));
    if (!preset) { std::cerr << "error: " << preset.error() << "\n"; return 2; }
    std::vector<AudioBuffer> stems;
    for (const auto& p : paths) {
        auto w = readWav(p);
        if (!w) { std::cerr << "error reading " << p << ": " << w.error() << "\n"; return 1; }
        stems.push_back(w->audio);
    }
    std::filesystem::create_directories(dir);
    std::vector<AudioBuffer> outs;
    auto reps = clean::runAutoChainStems(stems, clean::presetSettings(*preset), outs);
    if (!reps) { std::cerr << "error: " << reps.error() << "\n"; return 1; }
    EncodeOptions eo; eo.format = SampleFormat::Float32;
    for (std::size_t i = 0; i < outs.size(); ++i) {
        const std::string name = std::filesystem::path(paths[i]).stem().string();
        const std::string o = (std::filesystem::path(dir) / (name + "_clean.wav")).string();
        if (samePath(paths[i], o)) { std::cerr << "refused: would overwrite " << o << "\n"; return 3; }
        if (auto r = writeWav(o, outs[i], eo); !r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
        std::printf("== %s -> %s\n", paths[i].c_str(), o.c_str());
        std::fputs(clean::toPlainText((*reps)[i]).c_str(), stdout);
        writeText((std::filesystem::path(dir) / (name + "_clean_report.json")).string(), clean::toJson((*reps)[i]));
    }
    return 0;
}

neural::RebuildProgress cliProgress() {
    auto last = std::make_shared<std::string>();
    return [last](double f, const std::string& text) {
        if (text == *last) return;
        *last = text;
        std::printf("  [%3.0f%%] %s\n", f * 100.0, text.c_str());
        std::fflush(stdout);
    };
}

std::expected<neural::ModelLoader, std::string> openAiPack(int argc, char** argv) {
    const auto dir = neural::findPackDir(std::filesystem::path(argValue(argc, argv, "--ai-pack")));
    int threads = 0;
    if (const auto t = argValue(argc, argv, "--threads"); !t.empty()) threads = std::max(1, std::stoi(t));
    auto pack = neural::openPack(dir, threads);
    if (pack) std::printf("AI pack: %s\n", dir.string().c_str());
    return pack;
}

int cmdAiCheck(int argc, char** argv) {
    const auto dir = neural::findPackDir(std::filesystem::path(argValue(argc, argv, "--ai-pack")));
    std::printf("AI pack folder: %s\n", dir.string().c_str());
    auto pack = neural::openPack(dir);
    if (!pack) { std::printf("ONNX Runtime: NOT READY - %s\n", pack.error().c_str()); return 1; }
    std::printf("ONNX Runtime: loaded\n");
    const auto avail = neural::availableRecipes(dir);
    for (const auto& r : neural::recipes()) {
        const bool ok = std::find(avail.begin(), avail.end(), &r) != avail.end();
        std::printf("  %-11s %s\n", r.name.c_str(), ok ? "ready" : neural::packProblem(dir, &r).c_str());
    }
    return 0;
}

int cmdAiRebuild(int argc, char** argv, const std::string& forcedType) {
    namespace fs = std::filesystem;
    const std::string in = argv[2];
    std::string out = (argc >= 4 && argv[3][0] != '-') ? argv[3] : "";
    const fs::path ip(in);
    const std::string type = forcedType.empty() ? argValue(argc, argv, "--type", "auto") : forcedType;
    const neural::Recipe* recipe = type == "auto" ? neural::recipeForLabel(stems::labelFromFilename(in)) : neural::recipeById(type);
    if (!recipe) {
        std::cerr << "error: " << (type == "auto" ? "cannot tell the instrument from the file name '" + ip.filename().string() + "'; give --type"
                                                  : "unknown --type " + type)
                  << " (vocals, guitar, bass, keys, synth, orchestral, drums, percussion)\n";
        return 2;
    }
    if (out.empty()) out = (ip.parent_path() / (ip.stem().string() + "_AI_REBUILD.wav")).string();
    std::string diffPath = argValue(argc, argv, "--difference");
    if (diffPath.empty()) diffPath = (fs::path(out).parent_path() / (fs::path(out).stem().string() + "_DIFFERENCE.wav")).string();
    if (samePath(in, out) || samePath(in, diffPath)) { std::cerr << "refused: output path is the original file. Originals are never overwritten.\n"; return 3; }
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    auto pack = openAiPack(argc, argv);
    if (!pack) { std::cerr << "error: " << pack.error() << "\n"; return 1; }
    std::printf("HEM AI Rebuild - %s (generative, optional): %s (%.1f s)\n", recipe->name.c_str(), in.c_str(), w->audio.durationSeconds());
    AudioBuffer rebuilt;
    auto rep = neural::rebuildStem(w->audio, *recipe, *pack, rebuilt, cliProgress());
    if (!rep) { std::cerr << "error: " << rep.error() << "\n"; return 1; }
    std::fputs(neural::toPlainText(*rep).c_str(), stdout);
    const std::string repPath0 = argValue(argc, argv, "--report");
    if (rep->rejected) {
        writeText(repPath0.empty() ? (fs::path(out).parent_path() / (fs::path(out).stem().string() + "_report.json")).string() : repPath0, neural::toJson(*rep));
        std::fprintf(stderr, "AI Rebuild rejected for this stem: no audio written (use the normal cleaning instead).\n");
        return 4;
    }
    EncodeOptions eo; eo.format = SampleFormat::Float32;
    if (auto r = writeWav(out, rebuilt, eo); !r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
    std::printf("AI rebuilt stem: %s\n", out.c_str());
    AudioBuffer d(w->audio.channels(), w->audio.frames(), w->audio.sampleRate());
    for (int c = 0; c < d.channels(); ++c)
        for (std::size_t i = 0; i < d.frames(); ++i) d.channel(c)[i] = w->audio.channel(c)[i] - rebuilt.channel(c)[i];
    if (auto r = writeWav(diffPath, d, eo); r) std::printf("DIFFERENCE (everything the AI changed) written: %s\n", diffPath.c_str());
    const std::string repPath = argValue(argc, argv, "--report");
    writeText(repPath.empty() ? (fs::path(out).parent_path() / (fs::path(out).stem().string() + "_report.json")).string() : repPath, neural::toJson(*rep));
    return 0;
}

int cmdStems(int argc, char** argv) {
    namespace fs = std::filesystem;
    const fs::path folder = argv[2];
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) { std::cerr << "error: " << folder.string() << " is not a folder\n"; return 1; }
    auto preset = clean::parsePreset(argValue(argc, argv, "--preset", "gentle"));
    if (!preset) { std::cerr << "error: " << preset.error() << "\n"; return 2; }
    const auto settings = clean::presetSettings(*preset);
    const std::string tag = *preset == clean::Preset::DeepClean ? "DEEP_CLEAN" : "GENTLE_CLEAN";
    const fs::path outDir = argValue(argc, argv, "--out").empty() ? folder / ("HEM_" + tag + "_STEMS") : fs::path(argValue(argc, argv, "--out"));

    auto scanned = stems::scanStemFolder(folder, fs::path(argValue(argc, argv, "--mix")));
    if (!scanned) { std::cerr << "error: " << scanned.error() << "\n"; return 1; }
    const std::vector<fs::path>& stemPaths = scanned->stems;
    const fs::path mixPath = scanned->mix;
    std::vector<stems::StemInput> in;
    std::printf("HEM CounterWave stem session (%s): %zu stems in %s\n", settings.presetName.c_str(), stemPaths.size(), folder.string().c_str());
    for (const auto& p : stemPaths) {
        auto w = readWav(p.string());
        if (!w) { std::cerr << "error reading " << p.string() << ": " << w.error() << "\n"; return 1; }
        in.push_back({stems::labelFromFilename(p.string()), std::move(w->audio)});
        std::printf("  stem %2zu: %-16s  %s\n", in.size(), in.back().label.c_str(), p.filename().string().c_str());
    }
    AudioBuffer mix;
    bool haveMix = false;
    if (!mixPath.empty()) {
        auto w = readWav(mixPath.string());
        if (!w) { std::cerr << "error reading mix " << mixPath.string() << ": " << w.error() << "\n"; return 1; }
        mix = std::move(w->audio);
        haveMix = true;
        std::printf("  full mix: %s\n", mixPath.filename().string().c_str());
    } else {
        std::printf("  full mix: none found (the recombine check compares against the stem sum only)\n");
    }
    fs::create_directories(outDir, ec);
    stems::SessionOptions o;
    if (const auto r = argValue(argc, argv, "--ram-gb"); !r.empty()) o.ramBytesOverride = static_cast<std::uint64_t>(std::stod(r) * 1024.0 * 1024.0 * 1024.0);
    if (const auto r = argValue(argc, argv, "--workers"); !r.empty()) o.maxWorkers = std::max(1, std::stoi(r));
    std::vector<neural::RebuildReport> aiReports;
    if (const std::string sel = argValue(argc, argv, "--ai-rebuild"); !sel.empty()) {
        // which recipes: "all" or a comma list of recipe ids
        std::vector<std::string> allowed;
        if (sel != "all") {
            std::size_t p0 = 0;
            while (p0 <= sel.size()) {
                const std::size_t p1 = std::min(sel.find(',', p0), sel.size());
                const std::string id = sel.substr(p0, p1 - p0);
                if (!neural::recipeById(id)) { std::cerr << "error: unknown --ai-rebuild type '" << id << "'\n"; return 2; }
                allowed.push_back(id);
                p0 = p1 + 1;
            }
        }
        auto pick = [allowed](const std::string& label) -> const neural::Recipe* {
            const auto* r = neural::recipeForLabel(label);
            if (!r) return nullptr;
            if (!allowed.empty() && std::find(allowed.begin(), allowed.end(), r->id) == allowed.end()) return nullptr;
            return r;
        };
        bool any = false;
        for (const auto& st : in) any = any || pick(st.label) != nullptr;
        if (!any) { std::cerr << "error: --ai-rebuild " << sel << ": no stem in this folder has a matching AI model\n"; return 1; }
        auto pack = openAiPack(argc, argv);
        if (!pack) { std::cerr << "error: " << pack.error() << "\n"; return 1; }
        o.aiRebuild = [loader = *pack, pick, &aiReports](std::size_t i, const std::string& label,
                                                         const AudioBuffer& stem) -> std::expected<std::optional<AudioBuffer>, std::string> {
            const auto* r = pick(label);
            if (!r) return std::optional<AudioBuffer>{};
            std::printf("  AI Rebuild (%s) on stem %zu (%s), generative\n", r->name.c_str(), i + 1, label.c_str());
            AudioBuffer out;
            auto rep = neural::rebuildStem(stem, *r, loader, out, cliProgress());
            if (!rep) return std::unexpected(rep.error());
            aiReports.push_back(*rep);
            if (rep->rejected) {
                std::printf("  AI Rebuild REJECTED for %s (the model removed it); normal cleaning used\n", label.c_str());
                return std::optional<AudioBuffer>{};
            }
            return std::optional<AudioBuffer>(std::move(out));
        };
    }
    std::vector<std::string> dnaTexts(in.size()), budgetTexts(in.size());
    if (const std::string dsel = argValue(argc, argv, "--dna"); !dsel.empty()) {
        std::optional<dna::Profile> forced;
        if (dsel != "auto") {
            auto p = dna::parseProfile(dsel);
            if (!p) { std::cerr << "error: " << p.error() << "\n"; return 2; }
            forced = *p;
        }
        auto ov = parseDnaOverrides(argc, argv);
        if (!ov) { std::cerr << "error: " << ov.error() << "\n"; return 2; }
        o.guard = [forced, ovr = *ov, &dnaTexts](std::size_t i, const std::string& label, const AudioBuffer& stemIn, AudioBuffer cleaned,
                                                  clean::ChainReport& report) -> std::expected<AudioBuffer, std::string> {
            dna::Settings ds;
            ds.profile = forced ? *forced : dna::profileForLabel(label);
            ds.overrides = ovr;
            ds.threads = 2; // several stems run side by side
            auto d = dna::MusicalDna::analyze(stemIn, ds);
            if (!d) return std::unexpected(d.error());
            auto g = dna::guard(*d, cleaned);
            if (!g) return std::unexpected(g.error());
            report.notes.push_back("Musical DNA guard (" + std::string(dna::toString(ds.profile)) + " profile): " + g->action);
            dnaTexts[i] = "== stem " + std::to_string(i + 1) + " (" + label + ")\n" + dna::toPlainText(*g);
            return g->changed ? std::move(g->out) : std::move(cleaned);
        };
    }
    if (const std::string bsel = argValue(argc, argv, "--budget"); !bsel.empty()) {
        auto lvl = budget::parseLevel(bsel);
        if (!lvl) { std::cerr << "error: " << lvl.error() << "\n"; return 2; }
        if (*lvl != budget::Level::Off) {
            const budget::Limits lim = budget::Limits::forLevel(*lvl);
            auto inner = o.guard; // the Musical DNA guard (if any) runs first, the budget judges what it kept
            o.guard = [inner, lim, &budgetTexts](std::size_t i, const std::string& label, const AudioBuffer& stemIn, AudioBuffer cleaned,
                                                  clean::ChainReport& report) -> std::expected<AudioBuffer, std::string> {
                if (inner) {
                    auto r = inner(i, label, stemIn, std::move(cleaned), report);
                    if (!r) return r;
                    cleaned = std::move(*r);
                }
                auto g = budget::guard(stemIn, cleaned, lim);
                char b[160];
                std::snprintf(b, sizeof b, "Correction budget: %.0f%% of the cleaning kept", 100.0 * g.scale);
                report.notes.push_back(b);
                budgetTexts[i] = "== stem " + std::to_string(i + 1) + " (" + label + ") correction budget\n" + g.text;
                return std::move(g.audio);
            };
        }
    }
    EncodeOptions eo;
    eo.format = SampleFormat::Float32;
    std::string writeError;
    std::vector<std::string> outNames(in.size());
    auto sink = [&](std::size_t i, const AudioBuffer& out, const clean::ChainReport& rep) {
        std::string safe = in[i].label;
        for (char& c : safe)
            if (c == ' ' || c == '/' || c == '\\' || c == ':') c = '_';
        const fs::path op = outDir / (std::to_string(i + 1) + "_" + safe + "_" + tag + ".wav");
        outNames[i] = op.filename().string();
        if (samePath(stemPaths[i].string(), op.string())) { writeError = "refused: would overwrite " + op.string(); return; }
        if (auto r = writeWav(op.string(), out, eo); !r && writeError.empty()) writeError = r.error();
        writeText((outDir / (std::to_string(i + 1) + "_" + safe + "_" + tag + "_report.json")).string(), clean::toJson(rep));
        std::printf("  done: %s\n", op.filename().string().c_str());
        std::fflush(stdout);
    };
    AudioBuffer rebuilt, stemSum;
    auto res = stems::runStemSession(in, haveMix ? &mix : nullptr, settings, o, sink, &rebuilt, haveMix ? &stemSum : nullptr);
    if (!res) { std::cerr << "error: " << res.error() << "\n"; return 1; }
    if (!writeError.empty()) { std::cerr << "error writing: " << writeError << "\n"; return 1; }
    const fs::path rp = outDir / ("REBUILT_MIX_" + tag + ".wav");
    if (auto r = writeWav(rp.string(), rebuilt, eo); !r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
    if (haveMix) {
        AudioBuffer d(mix.channels(), mix.frames(), mix.sampleRate());
        for (int c = 0; c < d.channels(); ++c)
            for (std::size_t k = 0; k < d.frames(); ++k) d.channel(c)[k] = mix.channel(c)[k] - rebuilt.channel(c)[k];
        (void)writeWav((outDir / ("REBUILT_MIX_" + tag + "_DIFFERENCE.wav")).string(), d, eo);
        (void)writeWav((outDir / ("STEM_SUM_" + tag + ".wav")).string(), stemSum, eo);
    }
    std::string txt = stems::toPlainText(*res);
    for (const auto& r : aiReports) txt += neural::toPlainText(r);
    for (const auto& t : dnaTexts) txt += t;
    for (const auto& t : budgetTexts) txt += t;
    for (std::size_t k = 0; k < aiReports.size(); ++k)
        writeText((outDir / ("ai_rebuild_report_" + std::to_string(k + 1) + ".json")).string(), neural::toJson(aiReports[k]));
    writeText((outDir / "stem_session_report.txt").string(), txt);
    writeText((outDir / "stem_session_report.json").string(), stems::toJson(*res));
    std::fputs(txt.c_str(), stdout);
    std::printf("Written to %s\n", outDir.string().c_str());
    return 0;
}

// Shared runner for the crackle and pulse engines: report always; repair only when an output path is given.
int cmdImpulseEngine(int argc, char** argv, IEngine& eng, const char* what, const char* sensMin) {
    const std::string in = argv[2];
    const std::string out = (argc >= 4 && argv[3][0] != '-') ? argv[3] : "";
    if (!out.empty() && samePath(in, out)) { std::cerr << "refused: output path is the original file. Originals are never overwritten.\n"; return 3; }
    auto w = readWav(in);
    if (!w) { std::cerr << "error: " << w.error() << "\n"; return 1; }
    if (auto r = eng.configure(w->audio.sampleRate(), w->audio.channels()); !r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
    const std::string sens = argValue(argc, argv, "--sensitivity");
    if (!sens.empty() && sensMin == nullptr) { std::cerr << "error: --sensitivity is not a parameter of this engine\n"; return 2; }
    for (int i = 3; i + 1 < argc; ++i) { // --set id=value (any declared engine parameter, range-checked by the engine)
        if (std::string(argv[i]) != "--set") continue;
        const std::string kv = argv[i + 1];
        const auto eq = kv.find('=');
        if (eq == std::string::npos) { std::cerr << "error: --set expects id=value\n"; return 2; }
        if (auto r = eng.setParameter(kv.substr(0, eq), std::atof(kv.c_str() + eq + 1)); !r) { std::cerr << "error: " << r.error() << "\n"; return 2; }
    }
    if (!sens.empty()) {
        if (auto r = eng.setParameter("sensitivity_k", std::atof(sens.c_str())); !r) { std::cerr << "error: " << r.error() << " (allowed from " << sensMin << ")\n"; return 2; }
    }
    const auto det = eng.detect(w->audio);
    const double secs = w->audio.durationSeconds();
    std::printf("%s: %zu events in %.1f s (%.2f per second)\n", what, det.events.size(), secs, secs > 0 ? static_cast<double>(det.events.size()) / secs : 0.0);
    for (const auto& [k, v] : det.diagnostics) std::printf("  %s = %g\n", k.c_str(), v);
    std::size_t shown = 0;
    for (const auto& e : det.events) {
        if (++shown > 40) { std::printf("  ... (%zu more)\n", det.events.size() - 40); break; }
        std::printf("  ch %d  %.4f s  %zu samples  score %.1f  %s\n", e.channel, static_cast<double>(e.start) / w->audio.sampleRate(), e.length, e.peakScore, e.kind.c_str());
    }
    if (out.empty()) return 0;
    (void)eng.setParameter("strength", 100.0);
    eng.setBypassed(false);
    AudioBuffer repaired;
    auto rep = eng.process(w->audio, det, repaired);
    if (!rep) { std::cerr << "error: " << rep.error() << "\n"; return 1; }
    EncodeOptions eo; eo.format = SampleFormat::Float32;
    if (auto r = writeWav(out, repaired, eo); !r) { std::cerr << "error: " << r.error() << "\n"; return 1; }
    std::printf("repaired %llu events (%llu samples changed, %llu skipped): %s\n", static_cast<unsigned long long>(rep->eventsRepaired),
                static_cast<unsigned long long>(rep->samplesModified), static_cast<unsigned long long>(rep->eventsSkipped), out.c_str());
    for (const auto& n : rep->notes) std::printf("  %s\n", n.c_str());
    const std::string diffPath = argValue(argc, argv, "--difference");
    if (!diffPath.empty()) {
        AudioBuffer d(w->audio.channels(), w->audio.frames(), w->audio.sampleRate());
        for (int c = 0; c < d.channels(); ++c)
            for (std::size_t i = 0; i < d.frames(); ++i) d.channel(c)[i] = w->audio.channel(c)[i] - repaired.channel(c)[i];
        if (auto r = writeWav(diffPath, d, eo); r) std::printf("DIFFERENCE (removed) written: %s\n", diffPath.c_str());
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    if (cmd == "info" && argc >= 3) return cmdInfo(argv[2]);
    if (cmd == "analyze" && argc >= 3) return cmdAnalyze(argv[2], argValue(argc, argv, "--json"));
    if (cmd == "restore" && argc >= 4) return cmdRestore(argc, argv, argv[2], argv[3]);
    if (cmd == "bypass-check" && argc >= 4) return cmdBypassCheck(argv[2], argv[3]);
    if (cmd == "lab" && argc >= 3) return cmdLab(argv[2]);
    if (cmd == "compete" && argc >= 3) return cmdCompete(argc, argv, argv[2]);
    if (cmd == "validate" && argc >= 3) return cmdValidate(argc, argv, argv[2]);
    if (cmd == "validate-real" && argc >= 4) return cmdValidateReal(argc, argv);
    if (cmd == "bench" && argc >= 3) return cmdBench(argc, argv, argv[2]);
    if (cmd == "diagnose" && argc >= 3) return cmdDiagnose(argc, argv);
    if (cmd == "explain" && argc >= 3) return cmdExplain(argc, argv);
    if (cmd == "clean" && argc >= 4) return cmdClean(argc, argv, argv[2], argv[3]);
    if (cmd == "dna" && argc >= 3) return cmdDna(argc, argv);
    if (cmd == "continuum" && argc >= 3) return cmdContinuum(argc, argv);
    if (cmd == "budget" && argc >= 4) return cmdBudget(argc, argv);
    if (cmd == "dna-check" && argc >= 4) return cmdDnaCheck(argc, argv);
    if (cmd == "clean-stems" && argc >= 4) return cmdCleanStems(argc, argv);
    if (cmd == "stems" && argc >= 3) return cmdStems(argc, argv);
    if (cmd == "ai-check") return cmdAiCheck(argc, argv);
    if (cmd == "ai-rebuild" && argc >= 3) return cmdAiRebuild(argc, argv, "");
    if (cmd == "ai-vocal" && argc >= 3) return cmdAiRebuild(argc, argv, "vocals");
    if (cmd == "decrackle" && argc >= 3) { decrackle::DecrackleEngine e; return cmdImpulseEngine(argc, argv, e, "crackle", "3"); }
    if (cmd == "dethump" && argc >= 3) { dethump::DethumpEngine e; return cmdImpulseEngine(argc, argv, e, "pulses/thumps", "4"); }
    if (cmd == "denoise" && argc >= 3) { denoise::DenoiseEngine e; return cmdImpulseEngine(argc, argv, e, "noise floor", nullptr); }
    if (cmd == "dereverb" && argc >= 3) { dereverb::DereverbEngine e; return cmdImpulseEngine(argc, argv, e, "room / reverb", nullptr); }
    if (cmd == "transient" && argc >= 3) { transient::TransientEngine e; return cmdImpulseEngine(argc, argv, e, "smeared attacks", nullptr); }
    if (cmd == "dropout" && argc >= 3) { dropout::DropoutEngine e; return cmdImpulseEngine(argc, argv, e, "level drop-outs", nullptr); }
    if (cmd == "alias" && argc >= 3) { alias::AliasEngine e; return cmdImpulseEngine(argc, argv, e, "mirrored copies", nullptr); }
    if (cmd == "comb" && argc >= 3) { comb::CombEngine e; return cmdImpulseEngine(argc, argv, e, "comb filtering", nullptr); }
    if (cmd == "glue" && argc >= 3) { glue::GlueEngine e; return cmdImpulseEngine(argc, argv, e, "glue bus", nullptr); }
    if (cmd == "defizz" && argc >= 3) { defizz::DefizzEngine e; return cmdImpulseEngine(argc, argv, e, "fizz", nullptr); }
    if (cmd == "declip" && argc >= 3) { declip::DeclipEngine e; return cmdImpulseEngine(argc, argv, e, "hard clipping", nullptr); }
    if (cmd == "stereo" && argc >= 3) { stereo::StereoEngine e; (void)e.setParameter("apply_fixes", 1.0); return cmdImpulseEngine(argc, argv, e, "stereo/phase defects", nullptr); }
    if (cmd == "air" && argc >= 3) { air::AirEngine e; return cmdImpulseEngine(argc, argv, e, "band limit (lost air)", nullptr); }
    if (cmd == "hum" && argc >= 3) { hum::HumEngine e; return cmdImpulseEngine(argc, argv, e, "steady tones (hum/whine)", nullptr); }
    if (cmd == "warble" && argc >= 3) { warble::WarbleEngine e; return cmdImpulseEngine(argc, argv, e, "warble (harmonic integrity)", nullptr); }
    return usage();
}
