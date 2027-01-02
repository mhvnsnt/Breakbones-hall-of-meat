#include "vita/probes.h"
#include "core/engine_clock.h"
#include "vita/memory_probe.h"
#include <cstdlib>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/power.h>
#include <psp2/sysmodule.h>

namespace amr { namespace vita { namespace {
uint64_t now_us() { return amr::engine_clock_us(); }

void memory_line(std::FILE* file, const char* name, char* base) {
    const auto t = memory_probe(base, now_us);
    std::fprintf(file, "memory probe %-14s at %p ns per read: packed %.1f, 4 KiB apart %.1f, 64 KiB apart %.1f, far %.1f\n",
                 name, static_cast<void*>(base), t.packed, t.small, t.large, t.far);
}
}

// The heap of the game is a block without options. The others ask for more alignment.
void probe_memory(std::FILE* file) {
    std::fprintf(file, "memory probe: arm %d MHz bus %d MHz\n", scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency());
    if (auto* heap = static_cast<char*>(std::malloc(kMemoryProbeBytes))) {
        memory_line(file, "heap", heap);
        std::free(heap);
    } else std::fprintf(file, "memory probe: no room in the heap\n");
    struct Try { const char* name; SceUInt32 attr, alignment, unit; };
    constexpr SceUInt32 kAligned = 0x4, kUnit = 0x2000;  // the unit is the last but one word of the option
    for (const Try& t : {Try{"block", 0, 0, 0}, Try{"block a64K", kAligned, 0x10000, 0},
                         Try{"block a1M", kAligned, 0x100000, 0}, Try{"block u64K", kUnit, 0, 0x10000},
                         Try{"block u1M", kUnit, 0, 0x100000}}) {
        SceKernelAllocMemBlockOpt option{};
        option.size = sizeof option;
        option.attr = t.attr;
        option.alignment = t.alignment;
        option.reserved[8] = t.unit;
        const auto block = sceKernelAllocMemBlock("me_memory_probe", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
                                                  kMemoryProbeBytes, t.attr ? &option : nullptr);
        void* base = nullptr;
        if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0)
            std::fprintf(file, "memory probe %s refused rc %x\n", t.name, unsigned(block));
        else memory_line(file, t.name, static_cast<char*>(base));
        if (block >= 0) sceKernelFreeMemBlock(block);
    }
    std::fflush(file);
}

void start_pmu(int set, std::FILE* file) {
    const int rc = sceSysmoduleLoadModule(SCE_SYSMODULE_PERF);
    std::fprintf(file, "pmu library rc %x%s\n", unsigned(rc), rc < 0 ? ", pmu off" : "");
    std::fflush(file);
    if (rc < 0) return;
    // Should a call end the program, the log says which part it was in.
    std::fprintf(file, "pmu start set %d\n", set);
    std::fflush(file);
    const bool on = pmu().start(set, [file](const char* format, auto... values) {
        std::fprintf(file, format, values...);
        std::fputc('\n', file);
    });
    if (on) perf::root_border = [](int phase, bool enter) { pmu().border(phase, enter); };
    std::fflush(file);
}
} }
