#pragma once
// Minimal self-contained test harness (no external dependency for this phase).
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace cwtest {
struct Case { const char* name; std::function<void()> fn; };
inline std::vector<Case>& registry() { static std::vector<Case> r; return r; }
inline int& failures() { static int f = 0; return f; }
inline int& checks() { static int c = 0; return c; }
struct Reg { Reg(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); } };
} // namespace cwtest

#define CW_CAT2(a, b) a##b
#define CW_CAT(a, b) CW_CAT2(a, b)
#define TEST(name) \
    static void CW_CAT(test_, name)(); \
    static cwtest::Reg CW_CAT(reg_, name)(#name, CW_CAT(test_, name)); \
    static void CW_CAT(test_, name)()
#define CHECK(cond) do { ++cwtest::checks(); if (!(cond)) { ++cwtest::failures(); \
    std::printf("    FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_NEAR(a, b, tol) do { ++cwtest::checks(); const double _a = (a), _b = (b); \
    if (!(std::fabs(_a - _b) <= (tol))) { ++cwtest::failures(); \
    std::printf("    FAIL %s:%d: %s=%.12g vs %s=%.12g (tol %g)\n", __FILE__, __LINE__, #a, _a, #b, _b, (double)(tol)); } } while (0)
#define INFO(...) do { std::printf("    "); std::printf(__VA_ARGS__); std::printf("\n"); } while (0)
