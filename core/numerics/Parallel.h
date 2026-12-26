#pragma once
// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
// HEM CounterWave - using every CPU core with exactly the same result.
//
// forEach(n, f) runs f(0) ... f(n-1), some of them at the same time. The rule that keeps the result the same to the last bit: every f(i)
// works only on its own things and writes only to its own place, and whatever has to be added up or decided in order is done afterwards,
// in order, by the caller. With one core (setCores(1)) the calls simply run one after another; the tests compare the two.
//
// A loop may be started inside another one. The threads are shared by the whole program: when a loop has no calls left to hand out, its
// threads go and help another one, so one long job at the end does not leave the other cores idle.
//
// How far a job is comes from the same place: a Meter counts the finished calls, each worth its share of the whole (Share and forEach
// split a share up further). Nothing is estimated here: a share is counted when its work is done.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <functional>
#include <vector>

namespace cw::par {

// ---- how far a job is
class Meter {
public:
    double share() const noexcept { return share_.load(std::memory_order_relaxed); } // 0 .. 1, only ever grows
private:
    friend class Share;
    friend class Watch;
    friend struct Span;
    void add(double v) noexcept { share_.fetch_add(v, std::memory_order_relaxed); }
    std::atomic<double> share_{0.0};
};

// What this thread's current work is worth. Used by the classes below.
struct Span {
    Meter* meter = nullptr;
    double size = 0.0; // of the whole
    double used = 0.0; // counted or handed out so far
    void finish() noexcept; // counts what is left
};

// While this lives, the work of this thread (and of the loops it starts) is counted on the meter.
class Watch {
public:
    explicit Watch(Meter* m) noexcept;
    ~Watch();
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;
private:
    Span saved_;
};

// While this lives, the work done is worth 'part' (0..1) of what the enclosing work is worth. Counted in full when it ends.
class Share {
public:
    explicit Share(double part) noexcept;
    ~Share();
    Share(const Share&) = delete;
    Share& operator=(const Share&) = delete;
private:
    Span saved_;
};

// ---- the loops
unsigned cores() noexcept;            // how many calls may run at the same time (all hardware threads unless set)
void setCores(unsigned n) noexcept;   // 0 = all hardware threads. For tests and measurements.

// Runs f(i) for i = 0 .. n-1 and returns when all are done. If calls throw, the exception of the lowest i is thrown again.
void forEach(std::size_t n, const std::function<void(std::size_t)>& f);
// The same, where call i is worth weight[i] of the work (only for the progress count) and at most atMost calls run at the same time
// (0 = as many as there are cores): for calls that each hold several copies of the song. The loops inside them still use every core.
void forEach(const std::vector<double>& weight, const std::function<void(std::size_t)>& f, std::size_t atMost = 0);
// How many calls that each need 'bytes' of memory should run at once, so that together they stay within about 4 GB. At least 2.
std::size_t fitting(double bytes) noexcept;
// For work whose results have to be added up in order: work(i, own) runs side by side for a batch of i, each with a place of its own, then
// add(i, own) runs for the same batch, one after another, lowest i first. Own: what one i needs to hand over (reused, never cleared here).
template <class Own, class Work, class Add>
void inOrder(std::size_t n, Work&& work, Add&& add, std::size_t batch = 0) {
    if (batch == 0) batch = cores() <= 1 ? 1 : 4 * static_cast<std::size_t>(cores());
    std::vector<Own> own(std::min(n, batch));
    for (std::size_t a = 0; a < n; a += batch) {
        const std::size_t count = std::min(batch, n - a);
        const Share part(static_cast<double>(count) / static_cast<double>(n));
        forEach(count, [&](std::size_t i) { work(a + i, own[i]); });
        for (std::size_t i = 0; i < count; ++i) add(a + i, own[i]);
    }
}
// Two or more different things at the same time.
void together(const std::vector<std::function<void()>>& f);

} // namespace cw::par
