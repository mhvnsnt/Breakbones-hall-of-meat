#pragma once
#include <cstdint>
#include <cstring>

#include "ppc_inline.h"

// Guest address space: a 4 GiB host reservation indexed by guest virtual
// address with bit 30 cleared (see GUEST_OFS).
//   0x80000000  MEM1 (24 MiB)
//   0x90000000  MEM2 (64 MiB)
//   0xA0000000  locked L1 cache (16 KiB, guest 0xE0000000)
namespace mem {

constexpr uint32_t kMem1Size = 24 * 1024 * 1024;
constexpr uint32_t kMem2Size = 64 * 1024 * 1024;
constexpr uint32_t kLockedCacheSize = 16 * 1024;

extern uint8_t* base;

bool init();

// Physical (as seen by DMA / GPU / IOS) -> host pointer.
inline uint8_t* phys(uint32_t pa) { return base + ((pa & 0x1FFFFFFFu) | 0x80000000u); }
inline uint8_t* virt(uint32_t va) { return base + GUEST_OFS(va); }
inline bool valid_phys(uint32_t pa, uint32_t len = 1) {
    pa &= 0x3FFFFFFFu;
    if (pa < kMem1Size) return pa + len <= kMem1Size;
    if (pa >= 0x10000000u && pa < 0x10000000u + kMem2Size) return pa + len <= 0x10000000u + kMem2Size;
    return false;
}

inline uint8_t r8(uint32_t va) { return mem_r8u(base, va); }
inline uint16_t r16(uint32_t va) { return mem_r16u(base, va); }
inline uint32_t r32(uint32_t va) { return mem_r32u(base, va); }
inline void w8(uint32_t va, uint32_t v) { mem_w8u(base, va, v); }
inline void w16(uint32_t va, uint32_t v) { mem_w16u(base, va, v); }
inline void w32(uint32_t va, uint32_t v) { mem_w32u(base, va, v); }

inline uint32_t pr32(uint32_t pa) { uint32_t v; memcpy(&v, phys(pa), 4); return bswap32(v); }
inline void pw32(uint32_t pa, uint32_t v) { v = bswap32(v); memcpy(phys(pa), &v, 4); }

}  // namespace mem
