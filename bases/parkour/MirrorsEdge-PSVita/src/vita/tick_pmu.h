// Opt-in, main-thread world-tick PMU probe through user ScePerf exports.
// No direct CP15 access. API acceptance and event semantics need hardware proof.
#pragma once
#include <cstdint>

namespace amr { namespace vita {
template<class Backend> struct TickPmu {
    static constexpr int kCount = 6;
    const uint8_t events[kCount] = {
        0x11, 0x01, 0x03, 0x61, 0x10, 0x68 // ScePerfArmPmonEventCode
    };
    const char* const labels[kCount] = {
        "cycles", "icache_miss", "dcache_miss", "dcache_stall",
        "branch_mispredict", "instructions_renamed"
    };
    bool attempted = false, active = false;
    uint32_t before[kCount]{};
    uint64_t totals[kCount]{};
    uint64_t frames = 0;

    template<class Log> void disable(Log log, const char* step, int counter, int rc) {
        log("pmu disabled: %s counter %d rc %d", step, counter, rc);
        if (active) log("pmu stop rc %d", Backend::stop());
        active = false;
    }
    template<class Log> void begin(Log log) {
        if (!attempted) {
            attempted = true;
            int rc = Backend::reset();
            if (rc < 0) { disable(log, "reset", -1, rc); return; }
            for (int i = 0; i < kCount; ++i) {
                rc = Backend::select(i, events[i]);
                if (rc < 0) { disable(log, "select", i, rc); return; }
            }
            rc = Backend::start();
            if (rc < 0) { disable(log, "start", -1, rc); return; }
            active = true;
            log("pmu started: main-thread deltas around world tick; six 32-bit counters");
        }
        if (!active) return;
        for (int i = 0; i < kCount; ++i) {
            const int rc = Backend::read(i, &before[i]);
            if (rc < 0) { disable(log, "read begin", i, rc); return; }
        }
    }
    template<class Log> void end(Log log) {
        if (!active) return;
        uint32_t after[kCount];
        for (int i = 0; i < kCount; ++i) {
            const int rc = Backend::read(i, &after[i]);
            if (rc < 0) { disable(log, "read end", i, rc); return; }
        }
        for (int i = 0; i < kCount; ++i) totals[i] += uint32_t(after[i] - before[i]);
        ++frames;
    }
    template<class Log> void report(Log log) {
        if (!attempted) return;
        if (active) {
            log("pmu stop rc %d", Backend::stop());
            active = false;
        }
        log("pmu completed world ticks %llu (instrumented; not whole-frame cycles)",
            static_cast<unsigned long long>(frames));
        for (int i = 0; i < kCount; ++i)
            log("pmu %s event %u total %llu", labels[i], unsigned(events[i]),
                static_cast<unsigned long long>(totals[i]));
    }
};
} } // namespace amr::vita
