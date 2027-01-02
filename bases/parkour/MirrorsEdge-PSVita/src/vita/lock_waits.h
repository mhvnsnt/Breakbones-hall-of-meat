// How long the game thread waited for a lock of the C library: the heap, the open files. All threads share
// them, and they have no priority of their own: a reader that holds one can be off its core meanwhile.
// me_vita links with --wrap=sceKernelLockLwMutex. A lock that is free costs what it did, with no clock read.
#pragma once
#include <cstdint>

namespace amr::vita {

struct LockWaits {
    uint64_t us = 0, heap_us = 0, longest_us = 0;
    unsigned count = 0;   // of those that slept
    unsigned caught = 0;  // taken by lock_retry instead, their time is in `us` and `heap_us`
    bool longest_heap = false;
    const char* holder = nullptr;  // of the longest wait, when its number stands in the lock
};

// For a trial: when another thread holds the heap, the counted thread tries again for a moment before it
// sleeps. The holder needs a few microseconds, a sleep and its end cost more. lock_retry.flag.
inline bool lock_retry = false;
constexpr unsigned kLockRetryUs = 50;

// True as soon as attempt() is. Gives up after `limit_us` and never sleeps.
template<class Attempt, class Clock, class Pause>
bool try_for(unsigned limit_us, Attempt&& attempt, Clock&& clock_us, Pause&& pause) {
    const auto start = clock_us();
    do {
        pause();
        if (attempt()) return true;
    } while (clock_us() - start < limit_us);
    return false;
}

// Call it on the game thread, whose waits it counts from then on.
void count_lock_waits();
// The waits since the last call.
LockWaits take_lock_waits();

}  // namespace amr::vita
