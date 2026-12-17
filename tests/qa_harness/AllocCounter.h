#pragma once
// HEM QA harness: counts heap allocations made on the calling thread while armed. Engine-agnostic.
//
// AllocCounter.cpp replaces the global operator new / new[] (plain, nothrow, and the aligned forms) with malloc-based
// versions that bump a thread_local counter while the probe is armed. Link AllocCounter.cpp into the test program only.
#include <cstddef>

namespace qa::alloc {

void arm() noexcept;
std::size_t disarm() noexcept;  // returns the allocations counted since arm()
bool armed() noexcept;

// RAII probe: counts allocations in its scope.
class Scope {
public:
    Scope() noexcept { arm(); }
    ~Scope() { if (armed()) (void)disarm(); }
    std::size_t stop() noexcept { return disarm(); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

} // namespace qa::alloc
