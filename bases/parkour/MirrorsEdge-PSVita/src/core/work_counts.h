#pragma once
// How much a tick does, in counts that are the same on every machine and in every run. tools/gate_work.py compares
// them between two commits. Built on the host only: nothing of it is in a program of the console.
#ifdef AMR_WORK_COUNTS
#include <cstdint>

#include "perf.h"

namespace amr::work {

struct Counts {
    // A ray, or a box or cylinder, by what it asks for (SweepContact).
    uint64_t rays[3]{}, boxes[3]{};
    uint64_t sights = 0;    // rays that only ask whether something is in the way
    uint64_t overlaps = 0;  // a box that stands still
    uint64_t poses[perf::RootCount + 1]{};  // whole poses, by the phase that asked; the last one: outside all phases
    uint64_t plans = 0;     // walks of an animation tree that leave the bones for later
    uint64_t chains = 0;    // some bones of a plan
    uint64_t bones = 0;     // bones blended for poses and chains
    uint64_t allocations = 0;

    void add_bones(size_t some, size_t all);
};
// Of the tick that runs now, on the game thread. Null: nobody counts.
inline thread_local Counts* counts = nullptr;

// The phase that asks for a pose: the special ones have the higher numbers.
inline int asking_phase() {
    if (!perf::root_tick) return perf::RootCount;
    const unsigned open = perf::root_tick->active & ~(1u << perf::RootPose);
    for (int phase = perf::RootCount - 1; phase >= 0; --phase)
        if (open >> phase & 1) return phase;
    return perf::RootCount;
}

inline void Counts::add_bones(size_t some, size_t all) {
    ++(some == all ? poses[asking_phase()] : chains);
    bones += some;
}

}  // namespace amr::work
#define AMR_COUNT_WORK(what) do { if (auto* n = ::amr::work::counts) { what; } } while (0)
#else
#define AMR_COUNT_WORK(what) do {} while (0)
#endif
