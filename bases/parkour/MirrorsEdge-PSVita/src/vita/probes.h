// The console side of the hardware counters and of the memory probe.
#pragma once
#include "vita/phase_pmu.h"
#include <cstdio>
#include <psp2/kernel/threadmgr.h>
#include <psp2/perf.h>

namespace amr { namespace vita {
// Always the real identifier of the thread, never SCE_PERF_ARM_PMON_THREAD_ID_SELF:
// with that one the library touches the counters itself, and a retail kernel
// answers with an exception, not with an error.
struct ScePmu {
    inline static SceUID thread = -1;
    static int reset() { thread = sceKernelGetThreadId(); return scePerfArmPmonReset(thread); }
    static int select(int n, uint8_t event) { return scePerfArmPmonSelectEvent(thread, n, event); }
    static int start() { return scePerfArmPmonStart(thread); }
    static int stop() { return scePerfArmPmonStop(thread); }
    static int read(int n, uint32_t* value) { return scePerfArmPmonGetCounterValue(thread, n, value); }
    static uint64_t now() { return perf::bench_now() / 1000; }
};
inline PhasePmu<ScePmu>& pmu() { static PhasePmu<ScePmu> probe; return probe; }

// Both at boot, on the game thread. They write what they find.
void probe_memory(std::FILE* file);
void start_pmu(int set, std::FILE* file);
} }
