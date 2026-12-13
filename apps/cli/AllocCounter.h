#pragma once
// Peak heap measurement for the command-line program (see AllocCounter.cpp).
#include <cstdint>

namespace cw::cli {
void allocResetPeak();
std::uint64_t allocPeakBytes(); // peak extra heap bytes since the last reset
} // namespace cw::cli
