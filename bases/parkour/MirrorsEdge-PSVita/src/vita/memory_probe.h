// How long one read of memory takes, by how far apart the reads are.
//
// 256 lines are followed as a chain, in an order the processor cannot guess.
// They always fit the first cache, so a chain that is slower than the packed
// one waits on the translation of its addresses. The data side of a Cortex-A9
// keeps 32 translations close and 128 behind them: 256 lines 4 KiB apart need
// 256 small pages but 16 of 64 KiB, and 256 lines 64 KiB apart need 256 of
// these but 16 of 1 MiB. The two times name the page size, without a counter.
// The far chain misses every cache: 65,536 lines 256 bytes apart.
#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>

namespace amr { namespace vita {
struct MemoryTimes { double packed, small, large, far; };  // ns per read

constexpr size_t kMemoryProbeBytes = 16 * 1024 * 1024;

// Where line i of a chain lives. The low part spreads the lines over the sets of the first cache.
inline size_t memory_probe_place(size_t i, size_t stride) { return i * stride + (stride >= 4096 ? i % 128 * 32 : 0); }

// The count is a power of two: the order then visits every line once and comes back.
inline void* memory_probe_chain(char* base, size_t count, size_t stride) {
    size_t at = 0;
    void* first = base + memory_probe_place(0, stride);
    void* line = first;
    for (size_t n = 1; n <= count; ++n) {
        at = (at * 5 + 77) & (count - 1);
        void* next = base + memory_probe_place(at, stride);
        *static_cast<void**>(line) = next;
        line = next;
    }
    return first;
}

template<class Now> double memory_probe_time(char* base, size_t count, size_t stride, size_t reads, Now now) {
    void* p = memory_probe_chain(base, count, stride);
    for (size_t i = 0; i < count * 2; ++i) p = *static_cast<void* volatile*>(p);
    const uint64_t from = now();
    for (size_t i = 0; i < reads; ++i) p = *static_cast<void* volatile*>(p);
    const uint64_t took = now() - from;
    volatile uintptr_t keep = uintptr_t(p);
    (void)keep;
    return took * 1000. / reads;
}

// `base`: kMemoryProbeBytes, written over. `now`: microseconds.
template<class Now> MemoryTimes memory_probe(char* base, Now now) {
    MemoryTimes t{};
    t.packed = memory_probe_time(base, 256, 32, 400000, now);
    t.small = memory_probe_time(base, 256, 4096, 400000, now);
    t.large = memory_probe_time(base, 256, 65536, 400000, now);
    t.far = memory_probe_time(base, 65536, 256, 200000, now);
    return t;
}
} }
