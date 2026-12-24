#pragma once
#include <array>
#include <chrono>
#include <cstddef>

namespace wave_profile {
using Clock = std::chrono::steady_clock;
enum Part { other, dispatch, obstacles, crossing, components, plan, candidates,
            field, wait, assignment, feedback, count };
inline constexpr std::array<const char*, count> names{
    "other", "dispatch", "obstacles", "crossing", "components", "plan",
    "candidates", "field", "wait", "assignment", "feedback"
};

struct Record {
    std::array<long long, count> ns{};
    std::array<int, count> calls{};
    int newFields = 0;
    Part current = other;
    Clock::time_point mark;

    // Charge only the innermost span, then resume its parent.
    void enter(Part next) {
        const auto now = Clock::now();
        ns[current] += std::chrono::duration_cast<std::chrono::nanoseconds>(now-mark).count();
        mark = now;
        current = next;
    }
};

inline thread_local Record* requested = nullptr;
inline thread_local Record* active = nullptr;

struct Request {
    Record* saved = requested;
    explicit Request(Record* r) { requested = r; }
    ~Request() { requested = saved; }
};

struct Step {
    explicit Step(int tick) {
        if (tick == 3 && requested) {
            active = requested;
            active->mark = Clock::now();
        }
    }
    ~Step() {
        if (active) active->enter(other);
        active = nullptr;
    }
};

class Span {
    Part parent = other;
    Record* row = active;
public:
    explicit Span(Part part) {
        if (!row) return;
        parent = row->current;
        row->enter(part);
        ++row->calls[part];
    }
    void stop() {
        if (!row) return;
        row->enter(parent);
        row = nullptr;
    }
    ~Span() { stop(); }
    Span(const Span&) = delete;
    Span& operator=(const Span&) = delete;
};
} // namespace wave_profile
