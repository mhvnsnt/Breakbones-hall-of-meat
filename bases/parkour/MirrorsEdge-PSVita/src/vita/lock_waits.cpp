#include "vita/lock_waits.h"
#include "core/engine_clock.h"
#include "core/thread_layout.h"
#include <atomic>
#include <cstdlib>
#include <psp2/kernel/threadmgr.h>
#include <utility>

extern "C" {
int __real_sceKernelLockLwMutex(SceKernelLwMutexWork* work, int count, unsigned int* timeout);
int __wrap_sceKernelLockLwMutex(SceKernelLwMutexWork* work, int count, unsigned int* timeout);
}

namespace amr::vita {
namespace {
std::atomic<int> counted{0};  // the game thread, 0 before count_lock_waits
const void* heap = nullptr;   // the lock of malloc
bool learning = false;
LockWaits waits;  // of the counted thread alone

// The kernel does not tell a program who holds the lock. Its number stands somewhere in the work area.
const char* holder_of(const SceKernelLwMutexWork* work) {
    const auto* words = reinterpret_cast<const volatile int*>(work);
    for (size_t i = 0; i < sizeof *work / sizeof(int); ++i)
        if (const char* name = thread_name(words[i])) return name;
    return nullptr;
}
}  // namespace

void count_lock_waits() {
    if (counted.load(std::memory_order_relaxed)) return;
    counted.store(sceKernelGetThreadId(), std::memory_order_relaxed);
    learning = true;
    void* volatile block = std::malloc(16);
    learning = false;
    std::free(block);
}

LockWaits take_lock_waits() { return std::exchange(waits, {}); }

int lock(SceKernelLwMutexWork* work, int count, unsigned int* timeout) {
    const int thread = counted.load(std::memory_order_relaxed);
    if (!thread) return __real_sceKernelLockLwMutex(work, count, timeout);
    if (sceKernelTryLockLwMutex(work, count) >= 0) {
        if (learning && !heap && sceKernelGetThreadId() == thread) heap = work;
        return 0;
    }
    // Held by another thread, or an error that the real call will give again.
    if (sceKernelGetThreadId() != thread) return __real_sceKernelLockLwMutex(work, count, timeout);
    const char* holder = holder_of(work);
    const auto start = engine_clock_us();
    // Reads of the lock word in a tight loop would slow the holder that has to write it.
    const auto pause = [] { for (int i = 0; i < 64; ++i) __asm__ volatile("yield"); };
    if (lock_retry && work == heap &&
        try_for(kLockRetryUs, [&] { return sceKernelTryLockLwMutex(work, count) >= 0; }, engine_clock_us, pause)) {
        const auto us = engine_clock_us() - start;
        ++waits.caught;
        waits.us += us;
        waits.heap_us += us;
        return 0;
    }
    const int rc = __real_sceKernelLockLwMutex(work, count, timeout);
    const auto us = engine_clock_us() - start;
    ++waits.count;
    waits.us += us;
    if (work == heap) waits.heap_us += us;
    if (us >= waits.longest_us) {
        waits.longest_us = us;
        waits.longest_heap = work == heap;
        waits.holder = holder;
    }
    return rc;
}

}  // namespace amr::vita

extern "C" int __wrap_sceKernelLockLwMutex(SceKernelLwMutexWork* work, int count, unsigned int* timeout) {
    return amr::vita::lock(work, count, timeout);
}
