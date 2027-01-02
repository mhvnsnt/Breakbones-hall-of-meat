#include "memory.h"

#include "log.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace mem {

uint8_t* base = nullptr;

static bool commit(uint32_t ofs, uint32_t size) {
#ifdef _WIN32
    return VirtualAlloc(base + ofs, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
    return mprotect(base + ofs, size, PROT_READ | PROT_WRITE) == 0;
#endif
}

bool init() {
    const uint64_t kSpace = 0x100000000ull;
#ifdef _WIN32
    base = (uint8_t*)VirtualAlloc(nullptr, kSpace, MEM_RESERVE, PAGE_NOACCESS);
#else
    void* p = mmap(nullptr, kSpace, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    base = p == MAP_FAILED ? nullptr : (uint8_t*)p;
#endif
    if (!base) {
        LOG_ERR("failed to reserve guest address space");
        return false;
    }
    if (!commit(0x80000000u, kMem1Size) || !commit(0x90000000u, kMem2Size) ||
        !commit(0xA0000000u, kLockedCacheSize)) {
        LOG_ERR("failed to commit guest memory");
        return false;
    }
    LOG_INFO("guest memory at %p", (void*)base);
    return true;
}

}  // namespace mem
