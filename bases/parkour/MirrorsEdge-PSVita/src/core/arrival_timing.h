// Exclusive wall time on the owner thread. Worker CPU time never enters this sum.
#pragma once

#include "activation_timing.h"
#include <array>
#include <string>
#include <cstddef>

namespace amr {
enum class ArrivalPhase : size_t {
    Read, Decompress, Link, Instantiate, Collision, BeginPlay, Kismet, Unload, Detach, GC, Other,
    // Parts of Other that the log of a respawn names.
    Select, Discard, Dead, Count
};

struct ArrivalTiming {
    using Phase = ArrivalPhase;
    std::array<uint64_t, size_t(Phase::Count)> us{};
    Phase phase = Phase::Other;
    uint64_t start, last;
    uint64_t card_bytes = 0, card_reads = 0;
    explicit ArrivalTiming(uint64_t now) : start(now), last(now) {}

    uint64_t operator[](Phase p) const { return us[size_t(p)]; }
    Phase enter(Phase next, uint64_t now) {
        const auto previous = phase;
        us[size_t(previous)] += now - last;
        last = now;
        phase = next;
        return previous;
    }
    uint64_t total() const { return last - start; }
    uint64_t other() const {
        uint64_t sum = 0;
        for (size_t i = size_t(Phase::Other); i < us.size(); ++i) sum += us[i];
        return sum;
    }
};

// Every phase in microseconds, for the log (streaming.cpp).
std::string describe(const ArrivalTiming& timing);

inline thread_local ArrivalTiming* arrival_timing = nullptr;

inline void arrival_read(size_t bytes) {
    if (arrival_timing) {
        arrival_timing->card_bytes += bytes;
        ++arrival_timing->card_reads;
    }
}

// Sum only the owner blocks of one level, excluding the ticks in between.
// Nested read/decompression timers continue to feed the enclosing frame.
struct ArrivalProfile {
    ArrivalTiming sum{0};
    uint64_t longest = 0;
    const char* label = "none";
    void add(const char* name, const ArrivalTiming& before, const ArrivalTiming& after) {
        const auto elapsed = after.last - before.last;
        sum.last += elapsed;
        for (size_t i = 0; i < sum.us.size(); ++i) sum.us[i] += after.us[i] - before.us[i];
        sum.card_bytes += after.card_bytes - before.card_bytes;
        sum.card_reads += after.card_reads - before.card_reads;
        if (elapsed > longest) { longest = elapsed; label = name; }
    }
};

class ArrivalBlock {
    ArrivalProfile& profile_;
    const char* name_;
    ArrivalTiming fallback_{activation_clock()};
    ArrivalTiming& active_ = arrival_timing ? *arrival_timing : fallback_;
    ArrivalTiming before_;
public:
    ArrivalBlock(ArrivalProfile& profile, const char* name, ArrivalPhase phase)
        : profile_(profile), name_(name), before_(0) {
        if (!arrival_timing) arrival_timing = &fallback_;
        const auto prior = active_.enter(phase, fallback_.start);
        before_ = active_;
        before_.phase = prior;
    }
    ~ArrivalBlock() {
        active_.enter(before_.phase, activation_clock());
        profile_.add(name_, before_, active_);
        if (arrival_timing == &fallback_) arrival_timing = nullptr;
    }
    ArrivalBlock(const ArrivalBlock&) = delete;
    ArrivalBlock& operator=(const ArrivalBlock&) = delete;
};

class ArrivalTick {
    ArrivalTiming* previous_ = arrival_timing;
public:
    ArrivalTiming timing{activation_clock()};
    ArrivalTick() { arrival_timing = &timing; }
    ~ArrivalTick() { arrival_timing = previous_; }
    ArrivalTick(const ArrivalTick&) = delete;
    ArrivalTick& operator=(const ArrivalTick&) = delete;

    ArrivalTiming finish() {
        timing.enter(ArrivalPhase::Other, activation_clock());
        return timing;
    }
};

class ArrivalZone {
    ArrivalTiming* timing_ = arrival_timing;
    ArrivalPhase previous_ = ArrivalPhase::Other;
public:
    explicit ArrivalZone(ArrivalPhase phase) {
        if (timing_) previous_ = timing_->enter(phase, activation_clock());
    }
    ~ArrivalZone() {
        if (timing_) timing_->enter(previous_, activation_clock());
    }
    ArrivalZone(const ArrivalZone&) = delete;
    ArrivalZone& operator=(const ArrivalZone&) = delete;
};
}  // namespace amr
