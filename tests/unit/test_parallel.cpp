// HEM CounterWave - (c) Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
//
// Using every CPU core must give the same result as using one, to the last bit (1.3.3).
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/ImpulseLab.h"
#include "core/lab/SpectralDefects.h"
#include "core/numerics/Parallel.h"
#include "core/validation/RealSong.h"
#include "tests/TestHarness.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

using namespace cw;

namespace {
struct Cores { // puts the setting back
    explicit Cores(unsigned n) { par::setCores(n); }
    ~Cores() { par::setCores(0); }
};
std::uint64_t bits(const AudioBuffer& x) { // FNV-1a over every bit of every sample
    std::uint64_t h = 1469598103934665603ull;
    for (int c = 0; c < x.channels(); ++c)
        for (const double v : x.channel(c)) {
            std::uint64_t u;
            std::memcpy(&u, &v, sizeof u);
            for (int k = 0; k < 8; ++k) { h ^= (u >> (8 * k)) & 0xFF; h *= 1099511628211ull; }
        }
    return h;
}
} // namespace

TEST(parallel_loops_do_every_call_once_also_inside_each_other) {
    for (const unsigned n : {1u, 2u, 4u, 9u}) {
        const Cores c(n);
        std::vector<int> seen(200 * 50, 0);
        par::forEach(200, [&](std::size_t i) { par::forEach(50, [&](std::size_t k) { ++seen[i * 50 + k]; }); });
        int wrong = 0;
        for (const int s : seen) wrong += s != 1;
        CHECK(wrong == 0);
        double sum = 0.0;
        par::inOrder<double>(1000, [](std::size_t i, double& own) { own = 1.0 / (1.0 + static_cast<double>(i)); }, [&](std::size_t, double& own) { sum += own; });
        double one = 0.0;
        for (std::size_t i = 0; i < 1000; ++i) one += 1.0 / (1.0 + static_cast<double>(i));
        CHECK(sum == one); // added in order: the same rounding
    }
}

TEST(parallel_loops_hand_on_the_first_error) {
    const Cores c(4);
    std::string what;
    try {
        par::forEach(64, [](std::size_t i) { if (i == 7 || i == 40) throw std::runtime_error(std::to_string(i)); });
    } catch (const std::exception& e) { what = e.what(); }
    CHECK(what == "7");
}

TEST(parallel_progress_only_grows_and_ends_at_one) {
    const Cores c(4);
    par::Meter m;
    std::atomic<int> back{0};
    {
        const par::Watch w(&m);
        double last = 0.0;
        for (int part = 0; part < 2; ++part) {
            const par::Share s(0.5);
            par::forEach(30, [&](std::size_t) { par::forEach(10, [](std::size_t) {}); });
            if (m.share() < last) ++back;
            last = m.share();
        }
    }
    INFO("progress at the end %.12f", m.share());
    CHECK(back == 0);
    CHECK(std::fabs(m.share() - 1.0) < 1e-9);
}

TEST(parallel_restoration_is_the_same_to_the_bit_on_one_core_and_on_many) {
    // The whole job as AUTO RESTORE does it - scan, repair, check - on a damaged song: once on one core, then on 2, 4 and 7.
    auto x = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 8.0, 5);
    lab::addInto(x, lab::makeSibilance(x, -14.0, 9, nullptr));
    lab::CrackleSpec cr;
    cr.perSecond = 30.0;
    (void)lab::injectCrackle(x, cr, 6);
    for (std::size_t i = 0; i < x.frames(); ++i) { // hum
        const double v = 0.01 * std::sin(2.0 * 3.14159265358979 * 60.0 * static_cast<double>(i) / 48000.0);
        for (int c = 0; c < 2; ++c) x.channel(c)[i] += v;
    }
    struct Out { std::uint64_t audio = 0; std::string plan, result, check; };
    const auto run = [&](unsigned cores) {
        const Cores c(cores);
        Out o;
        continuum::Settings s;
        auto plan = continuum::analyze(x, s);
        if (!plan) return o;
        o.plan = continuum::toJson(*plan);
        std::string approve;
        for (const auto& a : plan->actions)
            if (a.proposed && !a.generative) approve += (approve.empty() ? "" : ",") + a.id;
        if (approve.empty() || !continuum::approve(*plan, approve)) return o;
        const auto r = continuum::execute(x, *plan, s);
        if (!r) return o;
        o.audio = bits(r->restored);
        o.result = continuum::toPlainText(*r);
        const auto v = validation::validateRealSong(x, r->restored, &r->budgetBasis);
        if (v) o.check = validation::toJson(*v);
        return o;
    };
    const Out one = run(1);
    CHECK(!one.plan.empty() && !one.result.empty() && !one.check.empty() && one.audio != bits(x));
    for (const unsigned n : {2u, 4u, 7u}) {
        const Out many = run(n);
        INFO("%u cores against one: sound %s, plan %s, restoration report %s, validation report %s", n, many.audio == one.audio ? "same" : "DIFFERENT", many.plan == one.plan ? "same" : "DIFFERENT",
             many.result == one.result ? "same" : "DIFFERENT", many.check == one.check ? "same" : "DIFFERENT");
        CHECK(many.audio == one.audio);
        CHECK(many.plan == one.plan);
        CHECK(many.result == one.result);
        CHECK(many.check == one.check);
    }
}
