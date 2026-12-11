#include "tests/TestHarness.h"

int main() {
    int failedCases = 0;
    for (auto& c : cwtest::registry()) {
        const int before = cwtest::failures();
        std::printf("[ RUN  ] %s\n", c.name);
        c.fn();
        const bool ok = cwtest::failures() == before;
        if (!ok) ++failedCases;
        std::printf("[ %s ] %s\n", ok ? " OK " : "FAIL", c.name);
    }
    std::printf("\n%zu test cases, %d checks, %d failed checks, %d failed cases\n", cwtest::registry().size(),
                cwtest::checks(), cwtest::failures(), failedCases);
    return failedCases == 0 ? 0 : 1;
}
