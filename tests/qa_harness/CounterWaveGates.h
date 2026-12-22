#pragma once
// HEM QA harness: the two CounterWave-specific gates.
//
//   G1  rack, UI and diagnostics wiring: all 27 rack modules (apps/studio/RestorationModel kRackTable). Every Engine
//       module maps to a Continuum slot, takes power / strength, reaches the Continuum settings, and drives a LIVE
//       stage that changes the audio on its planted defect; it is in diagnostics::validationTable() (so the COMPETITION
//       LAB tab lists it) with the right badge tier. NotBuilt / Service modules refuse activation. Zero-unsupported
//       policy: every folder under engines/ has an adapter. Engines declare their capabilities honestly. Source wiring
//       of the COMPETITION LAB tab and a real Competition Lab run. NotBuilt modules: no hidden half-built code.
//   G5  Continuum, AUTO RESTORE and the guards: a chained multi-defect 48 kHz float song through Continuum and through
//       the studio's one-press AUTO RESTORE; every slot alone through Continuum with Musical DNA + the Normal correction
//       budget (the guards must not neuter a legitimate repair); the guards must catch real over-processing; output
//       length and time alignment kept.
#include "tests/qa_harness/QaGates.h"

#include <filesystem>

namespace qa::cw {

void gate1Wiring(Report& r, const std::filesystem::path& sourceRoot);
void gate5ContinuumGuards(Report& r, const std::filesystem::path& workDir);

// Gate 8: the app's own words. "Restored" may only be shown, and a file only named _RESTORED, when
// something was really repaired. Checked in the real app model on every repair of the damage table.
void gate8Labels(Report& r, const std::filesystem::path& work, const std::vector<std::string>& only, std::uint64_t seed, int workers);

} // namespace qa::cw
