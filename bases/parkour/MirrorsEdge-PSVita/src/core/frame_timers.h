#pragma once
#include "perf.h"

namespace amr::perf {

// Inclusive microseconds. The worker receives its own counter explicitly.
struct FrameTimers {
    uint32_t path, walk, destination, factory, mesh, music;
    uint32_t view, bound, full, lane_wait;
};

inline thread_local FrameTimers* tick_timers = nullptr;

struct TickTimers {
    explicit TickTimers(FrameTimers* timers) : previous(tick_timers) { tick_timers = timers; }
    ~TickTimers() { tick_timers = previous; }
    TickTimers(const TickTimers&) = delete;
    TickTimers& operator=(const TickTimers&) = delete;
private:
    FrameTimers* previous;
};

class FrameTimer {
public:
    explicit FrameTimer(uint32_t* sum) : sum_(sum), start_(sum ? bench_now() : 0) {}
    explicit FrameTimer(uint32_t FrameTimers::*field)
        : FrameTimer(tick_timers ? &(tick_timers->*field) : nullptr) {}
    ~FrameTimer() {
        if (sum_) *sum_ += uint32_t((bench_now() - start_) / 1000);
    }
    FrameTimer(const FrameTimer&) = delete;
    FrameTimer& operator=(const FrameTimer&) = delete;
private:
    uint32_t* sum_;
    uint64_t start_;
};

} // namespace amr::perf
