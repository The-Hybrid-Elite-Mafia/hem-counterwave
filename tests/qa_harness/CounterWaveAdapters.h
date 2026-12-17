#pragma once
// HEM QA harness: CounterWave's adapters (the only harness files that know CounterWave).
//
// One adapter per folder under engines/ (the zero-unsupported policy checks that), plus the studio's real-time
// playback path (apps/studio/PlaybackEngine, the only code CounterWave runs inside an audio callback).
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

} // namespace qa::cw
