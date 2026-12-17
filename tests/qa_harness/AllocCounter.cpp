#include "tests/qa_harness/AllocCounter.h"

#include <cstdlib>
#include <new>

#if defined(_MSC_VER)
#include <malloc.h>
#endif

namespace {
thread_local bool g_armed = false;
thread_local std::size_t g_count = 0;

void* plainAlloc(std::size_t n) {
    if (g_armed) ++g_count;
    return std::malloc(n == 0 ? 1 : n);
}
void* alignedAlloc(std::size_t n, std::size_t al) {
    if (g_armed) ++g_count;
    if (n == 0) n = 1;
#if defined(_MSC_VER)
    return _aligned_malloc(n, al);
#else
    if (al < sizeof(void*)) al = sizeof(void*);
    void* p = nullptr;
    return posix_memalign(&p, al, n) == 0 ? p : nullptr;
#endif
}
void alignedFree(void* p) noexcept {
#if defined(_MSC_VER)
    _aligned_free(p);
#else
    std::free(p);
#endif
}
} // namespace

namespace qa::alloc {
void arm() noexcept {
    g_count = 0;
    g_armed = true;
}
std::size_t disarm() noexcept {
    g_armed = false;
    return g_count;
}
bool armed() noexcept { return g_armed; }
} // namespace qa::alloc

void* operator new(std::size_t n) {
    if (void* p = plainAlloc(n)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) {
    if (void* p = plainAlloc(n)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return plainAlloc(n); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return plainAlloc(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }

void* operator new(std::size_t n, std::align_val_t al) {
    if (void* p = alignedAlloc(n, static_cast<std::size_t>(al))) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n, std::align_val_t al) {
    if (void* p = alignedAlloc(n, static_cast<std::size_t>(al))) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t n, std::align_val_t al, const std::nothrow_t&) noexcept { return alignedAlloc(n, static_cast<std::size_t>(al)); }
void* operator new[](std::size_t n, std::align_val_t al, const std::nothrow_t&) noexcept { return alignedAlloc(n, static_cast<std::size_t>(al)); }
void operator delete(void* p, std::align_val_t) noexcept { alignedFree(p); }
void operator delete[](void* p, std::align_val_t) noexcept { alignedFree(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { alignedFree(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { alignedFree(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { alignedFree(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { alignedFree(p); }
