#pragma once
// HEM QA harness: CounterWave's adapters (the only harness files that know CounterWave).
//
// One adapter per folder under engines/ (the zero-unsupported policy checks that), plus the studio's real-time
// playback path (apps/studio/PlaybackEngine, the only code CounterWave runs inside an audio callback).
#include "engines/surgeon/Surgeon.h"
#include "tests/qa_harness/QaGates.h"

#include <string>
#include <vector>

namespace qa::cw {

struct Registered {
    std::string id;
    std::string sourceDir; // relative to the repository root
    AdapterFactory make;
};

// Every CounterWave adapter, in rack order where it has one.
const std::vector<Registered>& adapters();

// Continuum slot -> adapter id that plants that slot's defect (Gate 1 uses the adapters' cases to prove each rack
// module drives a live Continuum stage).
std::string adapterForSlot(const std::string& slot);

// Spectral Surgeon works only where the user draws a box. Its planted noise is always at the same place, so this is the box a
// user would draw around it. It belongs to that song: on any other song nothing is drawn, as in the app.
std::vector<::cw::surgeon::Box> plantedNoiseBoxes();

} // namespace qa::cw
