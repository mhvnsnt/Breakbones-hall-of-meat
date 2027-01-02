// Owner-only activation diagnostics. Never used to choose logical scheduling.
#pragma once
#include <chrono>
#include <cstdint>
#include "engine_clock.h"
namespace amr {
inline uint64_t activation_clock() {
    return engine_clock_us();
}
// Scoped to a single startup retention pass. Mesh retention uses the same
// encoder but never goes through the animation-tail operation.
struct AnimationRetentionTiming {
    uint64_t read_us = 0, compress_us = 0;
    uint64_t reads = 0, compressions = 0;
};
inline thread_local AnimationRetentionTiming* animation_retention = nullptr;
class AnimationRetentionScope {
    AnimationRetentionTiming* previous_ = animation_retention;
public:
    explicit AnimationRetentionScope(AnimationRetentionTiming& times) { animation_retention = &times; }
    ~AnimationRetentionScope() { animation_retention = previous_; }
    AnimationRetentionScope(const AnimationRetentionScope&) = delete;
    AnimationRetentionScope& operator=(const AnimationRetentionScope&) = delete;
};
struct ActivationTiming {
    uint64_t default_resets = 0;
    uint64_t defaults = 0, callbacks = 0, collision_wait = 0, collision_adopt = 0;
};
inline ActivationTiming* activation_timing = nullptr;
struct ActivationScope {
    ActivationTiming value;
    ActivationTiming* previous = activation_timing;
    ActivationScope() { activation_timing = &value; }
    ~ActivationScope() { activation_timing = previous; }
};
struct ActivationCounter {
    uint64_t* total;
    uint64_t begin;
    explicit ActivationCounter(uint64_t* p) : total(p), begin(p ? activation_clock() : 0) {}
    ~ActivationCounter() { if (total) *total += activation_clock() - begin; }
};
}
