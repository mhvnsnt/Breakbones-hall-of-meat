// The heap lines of the log during play. mallinfo visits every free block of the heap, 6 to 17 ms on the console after a
// few levels came and went, so play only asks for it when heap_log.flag is there.
#pragma once
#include <cstdint>
#ifdef __vita__
#include <malloc.h>
#endif

namespace amr { namespace vita {

inline bool heap_log = false;

struct HeapUse { unsigned used = 0, arena = 0; };

// The two of `info`, or zeros when no heap lines are wanted. Then `info` is not asked.
template<class Info> HeapUse logged_heap(Info info) {
    if (!heap_log) return {};
    const auto heap = info();
    return {unsigned(heap.uordblks), unsigned(heap.arena)};
}
#ifdef __vita__
inline HeapUse logged_heap() { return logged_heap([] { return mallinfo(); }); }
#endif

}}  // namespace amr::vita
