#pragma once
#include <chrono>

namespace swap_timing {
// Only the simulation thread opts in. A null pointer also disables preview timing.
struct Stats {
    long long field_ns=0, wait_ns=0, pibt_ns=0, bfs_ns=0;
};
inline thread_local Stats* active=nullptr;

// Scopes in the private router sources are disjoint. A search with multiple
// early returns uses the destructor; adjacent operations can stop explicitly.
class Timer {
    using Clock=std::chrono::steady_clock;
    long long* total;
    Clock::time_point start;
public:
    explicit Timer(long long Stats::*counter)
        : total(active ? &(active->*counter) : nullptr) {
        if (total) start=Clock::now();
    }
    Timer(const Timer&)=delete;
    Timer& operator=(const Timer&)=delete;
    ~Timer() {stop();}

    void stop() {
        if (!total) return;
        *total+=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
        total=nullptr;
    }
};
} // namespace swap_timing
