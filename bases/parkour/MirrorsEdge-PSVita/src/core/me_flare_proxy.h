#pragma once
#include <array>
#include <cstdint>

namespace amr::flare {
struct Template {
    uint8_t reflections_dpg;
    std::array<float, 4> cone;
};
struct Component {
    uint8_t depth_group, detail;
    uint32_t flags;
    std::array<float, 4> cone;
};

// MirrorsEdge.exe RVA 0x009a1690 (VA 0x00da1690). Before either display guard.
// With no template even AutoActivate must leave the component alone.
inline void attach(Component& c, const Template* t) {
    if (!t) return;
    c.depth_group = t->reflections_dpg;
    c.cone = t->cone;
    if (c.flags & 1u) c.flags |= 2u;
}

// MirrorsEdge.exe RVA 0x009a1690 (VA 0x00da1690). Show and signed detail guards.
inline bool shown(uint8_t detail, int enabled, int limit) {
    return enabled && int(detail) <= limit;
}

// MirrorsEdge.exe RVA 0x009a1690 (VA 0x00da1690). The allocator and native
// constructor are external calls. The portable renderer owns its own storage.
template<class Heap>
uint32_t create(Component& c, const Template* t, int enabled, int limit, Heap& heap) {
    attach(c, t);
    if (!shown(c.detail, enabled, limit)) return 0;
    if (!heap.ready()) heap.init();
    const auto address = heap.allocate(0x170, 8);
    return address ? heap.construct(address, c) : 0;
}
}  // namespace amr::flare
