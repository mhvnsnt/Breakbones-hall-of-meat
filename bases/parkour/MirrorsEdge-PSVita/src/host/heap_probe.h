// Optional serialized allocation diagnostic for amr_world on macOS.
// AMR_HEAP_PROBE=1 samples the allocator after every C++ allocation. Large
// live blocks at the highest sampled large-allocation peak retain call stacks.
#pragma once
#ifdef __APPLE__
#include <execinfo.h>
#include <mutex>
#include <new>
#include <dlfcn.h>
namespace heap_probe {
struct Block { void* p; size_t bytes; void* stack[10]; int depth; };
static Block live[1024]{}, saved[1024]{};
static bool enabled = std::getenv("AMR_HEAP_PROBE") != nullptr;
static bool busy = false;
// The process-wide new/delete hooks can run after ordinary static destructors.
// Keep the allocation-free diagnostic lock alive through allocator shutdown.
static std::recursive_mutex& probe_mutex() {
    static auto* lock = ::new (std::malloc(sizeof(std::recursive_mutex))) std::recursive_mutex;
    return *lock;
}
static unsigned long long peak = 0, snapshot = 0;
static unsigned overflow = 0;
static void sample(void* p, size_t n) {
    if (!enabled) return;
    std::lock_guard<std::recursive_mutex> lock(probe_mutex());
    if (busy) return;
    busy = true;
    if (n >= 65536) {
        size_t i = 0;
        for (; i < 1024 && live[i].p; ++i) {}
        if (i == 1024) ++overflow;
        else { live[i].p = p; live[i].bytes = malloc_size(p);
               live[i].depth = backtrace(live[i].stack, 10); }
    }
    malloc_statistics_t s{};
    malloc_zone_statistics(nullptr, &s);
    if (s.size_in_use > peak) {
        peak = s.size_in_use;
        if (n >= 65536 || peak > snapshot + 1048576) {
            snapshot = peak;
            std::memcpy(saved, live, sizeof saved);
        }
    }
    busy = false;
}
static void forget(void* p) {
    if (!enabled || !p) return;
    std::lock_guard<std::recursive_mutex> lock(probe_mutex());
    if (busy || malloc_size(p) < 65536) return;
    for (auto& b : live) if (b.p == p) { b.p = nullptr; break; }
}
struct Report { ~Report() {
    if (!enabled) return;
    std::lock_guard<std::recursive_mutex> lock(probe_mutex());
    busy = true;
    std::fflush(stdout);
    std::fprintf(stderr, "allocation peak %llu snapshot %llu large-block overflow %u\n", peak, snapshot, overflow);
    for (int rank = 0; rank < 24; ++rank) {
        Block* best = nullptr;
        for (auto& b : saved) if (b.p && (!best || b.bytes > best->bytes)) best = &b;
        if (!best) break;
        std::fprintf(stderr, "live large block %llu B\n", (unsigned long long)best->bytes);
        for (int j = 0; j < best->depth; ++j) {
            Dl_info info{}; dladdr(best->stack[j], &info);
            std::fprintf(stderr, "  %p base %p %s\n", best->stack[j], info.dli_fbase,
                         info.dli_sname ? info.dli_sname : "?");
        }
        best->p = nullptr;
    }
} };
static Report report;
}
void* operator new(std::size_t n) {
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    heap_probe::sample(p, n); return p;
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { heap_probe::forget(p); std::free(p); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }
#endif
