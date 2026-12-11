#include "tests/TestHarness.h"

#include <cstdlib>
#include <cstring>

// Optional filter: counterwave_tests <substring> runs only the cases whose name contains it.
int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int failedCases = 0;
    std::size_t ran = 0;
    for (auto& c : cwtest::registry()) {
        if (filter && !std::strstr(c.name, filter)) continue;
        ++ran;
        const int before = cwtest::failures();
        std::printf("[ RUN  ] %s\n", c.name);
        c.fn();
        const bool ok = cwtest::failures() == before;
        if (!ok) ++failedCases;
        std::printf("[ %s ] %s\n", ok ? " OK " : "FAIL", c.name);
    }
    std::printf("\n%zu test cases, %d checks, %d failed checks, %d failed cases\n", ran, cwtest::checks(), cwtest::failures(), failedCases);
    return failedCases == 0 ? 0 : 1;
}
