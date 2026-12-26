// © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
#include "core/numerics/Parallel.h"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>

namespace cw::par {
namespace {

std::atomic<unsigned> g_cores{0}; // 0 = all
thread_local Span t_span;

// One forEach that is running. Threads take the next call until none is left.
struct Loop {
    std::size_t n = 0;
    const std::function<void(std::size_t)>* f = nullptr;
    const std::vector<double>* weight = nullptr;
    double weightSum = 0.0;
    Meter* meter = nullptr;
    double size = 0.0; // what the whole loop is worth
    std::atomic<std::size_t> next{0};
    std::size_t atMost = 0;   // calls at the same time, 0 = no limit
    std::size_t helpers = 0;  // pool threads inside a call of this loop (under Pool::m_)
    std::size_t finished = 0; // under Pool::m_
    std::condition_variable done;
    std::mutex errorLock;
    std::size_t errorAt = 0;
    std::exception_ptr error;

    void call(std::size_t i) {
        const Span outer = t_span;
        const double part = !weight ? 1.0 / static_cast<double>(n) : weightSum > 0.0 ? (*weight)[i] / weightSum : 0.0;
        t_span = {meter, size * part, 0.0};
        try {
            (*f)(i);
        } catch (...) {
            const std::lock_guard<std::mutex> g(errorLock);
            if (!error || i < errorAt) { error = std::current_exception(); errorAt = i; }
        }
        t_span.finish();
        t_span = outer;
    }
};

thread_local bool t_working = false; // this thread is counted as one that uses a core

class Pool {
public:
    void run(Loop& loop) {
        std::unique_lock<std::mutex> g(m_);
        const bool outside = !t_working; // a thread of the program itself, not one of the pool's
        if (outside) { t_working = true; ++active_; }
        // Made once, when first needed; they sleep in between and end with the program. Twice the cores, because a thread that waits for the
        // last calls of its loop uses none.
        for (const std::size_t want = 2 * static_cast<std::size_t>(cores()); threads_ < want; ++threads_) std::thread([this] { work(); }).detach();
        open_.push_back(&loop);
        wake_.notify_all();
        g.unlock();
        std::size_t mine = 0;
        for (std::size_t i; (i = loop.next.fetch_add(1)) < loop.n; ++mine) loop.call(i);
        g.lock();
        close(&loop);
        loop.finished += mine;
        if (loop.finished != loop.n) {
            --active_;
            wake_.notify_one();
            loop.done.wait(g, [&] { return loop.finished == loop.n; });
            ++active_;
        }
        if (outside) { t_working = false; --active_; }
    }

private:
    void close(Loop* l) {
        const auto it = std::find(open_.begin(), open_.end(), l);
        if (it != open_.end()) open_.erase(it);
    }

    void work() {
        t_working = true;
        std::unique_lock<std::mutex> g(m_);
        for (;;) {
            // the innermost loop first: it is what the others wait for
            const auto it = active_ >= cores() ? open_.rend() : std::find_if(open_.rbegin(), open_.rend(), [](const Loop* o) { return o->atMost == 0 || o->helpers + 1 < o->atMost; });
            if (it == open_.rend()) { wake_.wait(g); continue; }
            Loop* l = *it;
            const std::size_t i = l->next.fetch_add(1);
            if (i >= l->n) { close(l); continue; }
            ++active_;
            ++l->helpers;
            g.unlock();
            l->call(i);
            g.lock();
            --active_;
            --l->helpers;
            if (++l->finished == l->n) l->done.notify_all();
        }
    }

    std::mutex m_;
    std::condition_variable wake_;
    std::vector<Loop*> open_;
    std::size_t threads_ = 0;
    std::size_t active_ = 0; // threads inside a call that are not waiting for others
};

Pool& pool() {
    static Pool* p = new Pool; // never destroyed: its threads may still sleep in it when the program ends
    return *p;
}

void start(std::size_t n, const std::vector<double>* weight, const std::function<void(std::size_t)>& f, std::size_t atMost = 0) {
    if (n == 0) return;
    Loop loop;
    loop.n = n;
    loop.f = &f;
    loop.weight = weight;
    loop.atMost = atMost;
    if (weight)
        for (double w : *weight) loop.weightSum += w;
    loop.meter = t_span.meter;
    loop.size = std::max(0.0, t_span.size - t_span.used);
    t_span.used = t_span.size; // handed out to the calls
    if (n == 1 || atMost == 1 || cores() <= 1) {
        for (std::size_t i = 0; i < n; ++i) loop.call(i);
    } else {
        pool().run(loop);
    }
    if (loop.error) std::rethrow_exception(loop.error);
}

} // namespace

unsigned cores() noexcept {
    const unsigned set = g_cores.load(std::memory_order_relaxed);
    return set ? set : std::max(1u, std::thread::hardware_concurrency());
}

void setCores(unsigned n) noexcept { g_cores.store(n, std::memory_order_relaxed); }

void forEach(std::size_t n, const std::function<void(std::size_t)>& f) { start(n, nullptr, f); }
void forEach(const std::vector<double>& weight, const std::function<void(std::size_t)>& f, std::size_t atMost) { start(weight.size(), &weight, f, atMost); }
std::size_t fitting(double bytes) noexcept { return static_cast<std::size_t>(std::clamp(4.0e9 / std::max(1.0, bytes), 2.0, 64.0)); }
void together(const std::vector<std::function<void()>>& f) { start(f.size(), nullptr, [&](std::size_t i) { f[i](); }); }

void Span::finish() noexcept {
    if (meter && size > used) meter->add(size - used);
    used = size;
}

Watch::Watch(Meter* m) noexcept : saved_(t_span) { t_span = {m, 1.0, 0.0}; }
Watch::~Watch() {
    t_span.finish();
    t_span = saved_;
}

Share::Share(double part) noexcept : saved_(t_span) {
    const double size = std::max(0.0, std::min(part * saved_.size, saved_.size - saved_.used));
    saved_.used += size;
    t_span = {saved_.meter, size, 0.0};
}
Share::~Share() {
    t_span.finish();
    t_span = saved_;
}

} // namespace cw::par
