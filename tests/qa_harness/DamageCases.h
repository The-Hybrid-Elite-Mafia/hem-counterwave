#pragma once
// Gate 7 (damage): every CounterWave repair against light, medium and heavy planted damage, at factory settings with
// the safety checks on. The marks are fixed here, before any run, and are the same for every repair:
//   the defect drops by at least 3 dB, at least 70% of what the engine does alone survives the safety checks, the
//   undamaged original changes by no more than -60 dB, and drum hits, bass, tone and stereo end no further from the
//   original than they were. They are never lowered to make a repair pass. Scores come from the known undamaged
//   original (or, for warble, a lock-in meter on the known notes), never from an engine's own meter.
#include "tests/qa_harness/IEngineTestAdapter.h"

#include <filesystem>
#include <string>
#include <vector>

namespace qa {
class Report;
}

namespace qa::cw {

inline constexpr double kMinDropDb = 3.0;
inline constexpr double kMinShare = 0.70;
inline constexpr double kCleanMaxDb = -60.0;

struct DamageCase {
    std::string module;   // "08 Sibilance Zero"
    std::string slot;     // Continuum slot
    std::string material; // "vocal stem", "full mix", ...
    std::string level;    // "light" / "medium" / "heavy"
    ArtifactCase c;
    std::vector<std::size_t> hits; // drum hits in the material (empty = none)
    std::function<Signal(const Signal&)> run; // set = not a Continuum slot: how the app runs this repair
};

// Every case for one seed. The seed used while tuning is kDamageSeed; any other seed is unseen material.
inline constexpr std::uint64_t kDamageSeed = 31;
struct DamageSpec {
    std::string module, slot, material, level;
    std::function<DamageCase()> make;
};
std::vector<DamageSpec> damageSpecs(double fs, std::uint64_t seed);

// Runs the gate. `only`: module-number or slot filter (empty = all). Writes damage_table.csv / .md next to the report.
void gate7Damage(Report& r, const std::filesystem::path& outDir, const std::vector<std::string>& only, std::uint64_t seed, int workers);

// How the app runs one slot by itself at factory settings (Musical DNA + the Normal budget), and the engine with neither.
struct Guarded {
    Signal out; // the input itself when nothing ran
    std::string status;
};
Guarded runGuarded(const std::string& slot, const Signal& x);
Signal runAlone(const std::string& slot, const Signal& x);

// Gate 9 (keep): real music that looks like a defect must survive the repair at 100%. Marks, fixed before the first run:
//   every kept part ends within 1 dB of its own level (measured against the known part, never by the engine), and a song
//   with nothing wrong changes by no more than -60 dB. Bass notes held at exactly 60, 100 and 120 Hz against Hum Null;
//   quiet breaths, soft cymbals, reverb tails and air against Noise Phantom, without and with real hiss under them.
inline constexpr double kKeepMaxDb = 1.0;
void gate9Keep(Report& r, const std::vector<std::string>& only, std::uint64_t seed, int workers);

} // namespace qa::cw
