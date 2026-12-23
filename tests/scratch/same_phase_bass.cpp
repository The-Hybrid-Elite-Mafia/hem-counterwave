// Bass notes that restart on the grid, so every note lands on the same phase. No hum at all:
// Hum Null must leave them alone. Bass at -20 dBFS, 20 s, no other music. Prints what is taken out.
#include "engines/hum/SteadyHum.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>
int main() {
    const double fs = 48000, len = 20;
    const double T[][2] = {{8, .1}, {8, .15}, {8, .2}, {8, .3}, {4, .1}, {4, .2}, {2, .05}, {2, .1}, {1, .05}, {1, .1}};
    std::puts("every  gap    60 Hz            100 Hz           120 Hz");
    for (auto& t : T) {
        std::printf("%3.0f s  %.2f s", t[0], t[1]);
        for (double f : {60., 100., 120.}) {
            std::vector<double> x(std::size_t(fs * len));
            for (std::size_t i = 0; i < x.size(); ++i) {
                const double s = double(i) / fs, v = std::fmod(s, t[0]), left = t[0] - t[1] - v;
                const double e = left <= 0 ? 0 : std::min({1., v / .005, left / .005});
                x[i] = .1 * e * std::sin(2 * M_PI * f * s);
            }
            const auto r = cw::hum::findSteadyHum(x, fs, f == 100 ? 50 : 60);
            std::printf("  %-15s", r.isHum() ? "TAKEN AS HUM" : r.isSteady() ? "held note" : "left alone");
        }
        std::puts("");
    }
}
