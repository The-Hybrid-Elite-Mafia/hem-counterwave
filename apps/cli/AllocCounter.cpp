// Counting global allocator for the command-line program only, so the competition laboratory can
// report real peak heap use per algorithm call (spec Section 34: memory measurements).
// Every block carries a 16-byte header holding its size; current and peak totals are atomics.
// Only the plain and array forms (with and without nothrow / size) are replaced; aligned
// allocations keep the default implementation and are not counted.
#include "apps/cli/AllocCounter.h"

#include <atomic>
#include <cstdlib>
#include <new>

namespace {
std::atomic<std::int64_t> g_current{0};
std::atomic<std::int64_t> g_peak{0};
std::atomic<std::int64_t> g_base{0};
constexpr std::size_t kHeader = 16;

void* countedAlloc(std::size_t n) noexcept {
    void* p = std::malloc(n + kHeader);
    if (!p) return nullptr;
    *static_cast<std::size_t*>(p) = n;
    const std::int64_t now = g_current.fetch_add(static_cast<std::int64_t>(n), std::memory_order_relaxed) + static_cast<std::int64_t>(n);
    std::int64_t pk = g_peak.load(std::memory_order_relaxed);
    while (now > pk && !g_peak.compare_exchange_weak(pk, now, std::memory_order_relaxed)) {
    }
    return static_cast<char*>(p) + kHeader;
}

void countedFree(void* q) noexcept {
    if (!q) return;
    void* p = static_cast<char*>(q) - kHeader;
    g_current.fetch_sub(static_cast<std::int64_t>(*static_cast<std::size_t*>(p)), std::memory_order_relaxed);
    std::free(p);
}
} // namespace

namespace cw::cli {
void allocResetPeak() {
    const std::int64_t now = g_current.load(std::memory_order_relaxed);
    g_base.store(now, std::memory_order_relaxed);
    g_peak.store(now, std::memory_order_relaxed);
}
std::uint64_t allocPeakBytes() {
    const std::int64_t d = g_peak.load(std::memory_order_relaxed) - g_base.load(std::memory_order_relaxed);
    return d > 0 ? static_cast<std::uint64_t>(d) : 0;
}
} // namespace cw::cli

void* operator new(std::size_t n) {
    if (void* p = countedAlloc(n == 0 ? 1 : n)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) {
    if (void* p = countedAlloc(n == 0 ? 1 : n)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return countedAlloc(n == 0 ? 1 : n); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return countedAlloc(n == 0 ? 1 : n); }
void operator delete(void* p) noexcept { countedFree(p); }
void operator delete[](void* p) noexcept { countedFree(p); }
void operator delete(void* p, std::size_t) noexcept { countedFree(p); }
void operator delete[](void* p, std::size_t) noexcept { countedFree(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { countedFree(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { countedFree(p); }
