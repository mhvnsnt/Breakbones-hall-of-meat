// Hardware counters of the game thread, per phase of the tick.
//
// Off unless a pmuN.flag asks for one of the sets. Six counters at a time, read
// only where the tick goes from one group of phases to another. One tick in two
// is read at its two ends only: the same launch tells what the reads cost.
#pragma once
#include "core/perf.h"
#include <algorithm>
#include <cstdint>

namespace amr { namespace vita {
struct PmuEvent { uint8_t code; const char* name; };
constexpr int kPmuCounters = 6, kPmuSets = 3;
// Cortex-A9 event numbers, ScePerfArmPmonEventCode.
constexpr PmuEvent kPmuEvents[kPmuSets][kPmuCounters] = {
    {{0x11, "cycles"}, {0x03, "dcache_miss"}, {0x61, "dcache_stall"}, {0x68, "renamed"},
     {0x10, "mispredict"}, {0x60, "icache_stall"}},
    {{0x11, "cycles"}, {0x83, "data_tlb_stall"}, {0x85, "data_utlb_stall"}, {0x82, "inst_tlb_stall"},
     {0x05, "data_tlb_miss"}, {0x81, "write_stall"}},
    {{0x11, "cycles"}, {0x50, "linefill_miss"}, {0x51, "linefill_hit"}, {0x67, "issue_empty"},
     {0x66, "no_dispatch"}, {0x04, "data_access"}},
};

template<class Backend> class PhasePmu {
public:
    enum Group : uint8_t { Other, Script, Collision, Anim, Kismet, GroupCount };
    static constexpr const char* kGroups[GroupCount] = {"unnamed", "script", "collision", "anim", "kismet"};
    struct Part { uint64_t value[kPmuCounters]{}; uint64_t reads = 0; };

    static Group group(int phase) {
        switch (phase) {
        case perf::RootScript: return Script;
        case perf::RootCollision: return Collision;
        case perf::RootAnimTree: case perf::RootPose: return Anim;
        case perf::RootKismet: return Kismet;
        default: return Other;
        }
    }

    // On the thread to count. A refused event is left out, anything else refused stops the probe.
    template<class Log> bool start(int set, Log log) {
        set_ = std::clamp(set, 1, kPmuSets) - 1;
        int rc = Backend::reset();
        if (rc < 0) { log("pmu off: reset rc %x", unsigned(rc)); return false; }
        for (int i = 0; i < kPmuCounters; ++i) {
            rc = Backend::select(i, kPmuEvents[set_][i].code);
            has_[i] = rc >= 0;
            if (rc < 0) log("pmu %s event %x refused rc %x", kPmuEvents[set_][i].name,
                            unsigned(kPmuEvents[set_][i].code), unsigned(rc));
        }
        rc = Backend::start();
        if (rc < 0) { log("pmu off: start rc %x", unsigned(rc)); return false; }
        on_ = true;
        // What a read counts itself: the smallest of many with nothing between.
        for (auto& cost : cost_) cost = ~0u;
        uint32_t a[kPmuCounters], b[kPmuCounters];
        read(a);
        for (int n = 0; n < 256 && on_; ++n) {
            read(b);
            for (int i = 0; i < kPmuCounters; ++i) { cost_[i] = std::min(cost_[i], b[i] - a[i]); a[i] = b[i]; }
        }
        if (!on_) { log("pmu off: read rc %x", unsigned(read_rc_)); return false; }
        log("pmu on: set %d, one read counts %u cycles", set_ + 1, has_[0] ? cost_[0] : 0u);
        return true;
    }
    bool on() const { return on_; }

    void begin_tick(uint32_t frame) {
        if (!on_) return;
        // Neither every other tick nor any other rhythm the game may have.
        detailed_ = (frame * 2654435761u) >> 31;
        depth_ = 0;
        current_ = Other;
        inside_ = true;
        started_ = Backend::now();
        read(last_);
    }
    void border(int phase, bool enter) {
        if (!inside_ || !detailed_) return;
        if (enter) {
            if (depth_ == kDepth) return;  // one zone per phase can be open
            stack_[depth_++] = current_;
            go(group(phase));
        } else if (depth_) go(Group(stack_[--depth_]));
    }
    void end_tick() {
        if (!inside_) return;
        charge(detailed_ ? parts_[current_] : quiet_);
        (detailed_ ? detailed_us_ : quiet_us_) += Backend::now() - started_;
        ++(detailed_ ? detailed_ticks_ : quiet_ticks_);
        inside_ = false;
    }

    const Part& part(Group g) const { return parts_[g]; }
    const Part& quiet() const { return quiet_; }
    uint32_t read_cost(int i) const { return cost_[i]; }
    uint64_t ticks(bool detailed) const { return detailed ? detailed_ticks_ : quiet_ticks_; }

    // Mean per tick, without what the reads count themselves.
    template<class Log> void report(Log log) {
        if (!on_ && !detailed_ticks_ && !quiet_ticks_) return;
        if (!on_) log("pmu stopped early: read rc %x", unsigned(read_rc_));
        log("pmu ticks: %u at the borders %.3f ms, %u at the ends only %.3f ms", unsigned(detailed_ticks_),
            detailed_ticks_ ? detailed_us_ / 1000. / detailed_ticks_ : 0., unsigned(quiet_ticks_),
            quiet_ticks_ ? quiet_us_ / 1000. / quiet_ticks_ : 0.);
        Part whole;
        for (int g = 0; g < GroupCount; ++g) {
            line(log, kGroups[g], parts_[g], detailed_ticks_);
            whole.reads += parts_[g].reads;
            for (int i = 0; i < kPmuCounters; ++i) whole.value[i] += parts_[g].value[i];
        }
        line(log, "tick_borders", whole, detailed_ticks_);
        line(log, "tick_ends", quiet_, quiet_ticks_);
        if (on_) { Backend::stop(); on_ = false; }
    }

private:
    static constexpr int kDepth = perf::RootCount;
    void go(Group next) {
        if (next == current_) return;
        charge(parts_[current_]);
        current_ = next;
    }
    void charge(Part& part) {
        uint32_t now[kPmuCounters];
        read(now);
        for (int i = 0; i < kPmuCounters; ++i) { part.value[i] += uint32_t(now[i] - last_[i]); last_[i] = now[i]; }
        ++part.reads;
    }
    void read(uint32_t* out) {
        for (int i = 0; i < kPmuCounters; ++i) {
            out[i] = 0;
            if (!has_[i] || !on_) continue;
            const int rc = Backend::read(i, &out[i]);
            if (rc < 0) { read_rc_ = rc; on_ = inside_ = false; }
        }
    }
    template<class Log> void line(Log log, const char* name, const Part& p, uint64_t ticks) {
        if (!ticks) return;
        double v[kPmuCounters];
        for (int i = 0; i < kPmuCounters; ++i) {
            const uint64_t own = p.reads * cost_[i];
            v[i] = has_[i] ? double(p.value[i] > own ? p.value[i] - own : 0) / ticks : -1;
        }
        const auto& e = kPmuEvents[set_];
        log("pmu %-12s reads %.1f %s %.0f %s %.0f %s %.0f %s %.0f %s %.0f %s %.0f", name, double(p.reads) / ticks,
            e[0].name, v[0], e[1].name, v[1], e[2].name, v[2], e[3].name, v[3], e[4].name, v[4], e[5].name, v[5]);
    }

    int set_ = 0, read_rc_ = 0;
    bool on_ = false, inside_ = false, detailed_ = false, has_[kPmuCounters]{};
    uint32_t cost_[kPmuCounters]{}, last_[kPmuCounters]{};
    int depth_ = 0;
    Group current_ = Other;
    uint8_t stack_[kDepth]{};
    Part parts_[GroupCount], quiet_;
    uint64_t detailed_ticks_ = 0, quiet_ticks_ = 0, detailed_us_ = 0, quiet_us_ = 0, started_ = 0;
};
} }
