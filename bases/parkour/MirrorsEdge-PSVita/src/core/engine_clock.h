// The one clock of the engine: microseconds since the program started on the
// Vita, the steady clock elsewhere. Every moment kept as a plain number comes
// from here, so any two of them can be compared. On the Vita steady_clock is the
// date: a deadline made with one and tested with the other had always passed.
#pragma once
#include <cstdint>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <chrono>
#endif
namespace amr {
// start_counter() starts the random numbers, other at each start: the clock itself always begins at zero. Never a moment.
#ifdef __vita__
inline uint64_t engine_clock_us() { return sceKernelGetProcessTimeWide(); }
inline uint32_t start_counter() { return uint32_t(sceKernelGetSystemTimeWide()); }
#else
inline uint64_t engine_clock_us() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline uint32_t start_counter() { return uint32_t(engine_clock_us()); }
#endif
}
