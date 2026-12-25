#pragma once
// Gate 7 (damage): every CounterWave repair against light, medium and heavy planted damage, at factory settings with
// the safety checks on. The marks are fixed here, before any run, and are the same for every repair:
//   the defect drops by at least 3 dB, at least 70% of what the engine does alone survives the safety checks, the
//   undamaged original changes by no more than -60 dB, and drum hits, bass, tone and stereo end no further from the
//   original than they were. They are never lowered to make a repair pass. Scores come from the known undamaged
//   original (or, for warble, a lock-in meter on the known notes), never from an engine's own meter.
#include "engines/surgeon/Surgeon.h"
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
    std::vector<::cw::surgeon::Box> boxes{};  // Spectral Surgeon: the box a user would draw around the planted noise. The undamaged
                                              // original has no noise to draw around, so there no box is drawn.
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

} // namespace qa::cw
