// Names the longest stretch between two looks at the clock of a work that is
// cut in steps. A slice that goes over its time then says which part did it.
#pragma once
#include "activation_timing.h"
#include "thread_layout.h"
namespace amr {
struct StepWatch {
    const char* longest = "-";
    uint64_t longest_us = 0;
    uint64_t last = 0;
    uint64_t longest_cpu_us = 0, last_cpu = 0;
    void begin() {
        *this = {};
        last_cpu = ThreadMark::now().run_us;
        last = activation_clock();
    }
    // `what` ran since the mark before. Gives back the time of the look.
    uint64_t mark(const char* what) {
        const auto now = activation_clock();
        const auto cpu = last ? ThreadMark::now().run_us : 0;
        if (last && now - last > longest_us) {
            longest_us = now - last;
            longest_cpu_us = cpu >= last_cpu && last_cpu ? cpu - last_cpu : 0;
            longest = what;
        }
        last_cpu = cpu;
        last = now;
        return now;
    }
};
// Game thread only: one work in steps runs at a time.
inline StepWatch step_watch;
}
