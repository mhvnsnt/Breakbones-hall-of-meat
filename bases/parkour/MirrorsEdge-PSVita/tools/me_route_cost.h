#pragma once
#include "core/perf.h"
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace amr { class World; }

// Host QA only. ME_ROUTE_COST=1 counts the instructions that the game thread
// retires in each tick, whole and per phase, and writes TABLE.cost.tsv with a
// hash of every actor's place after the tick. The touch index runs as on the
// console, without the full scan that the host compares it with.
//   ME_ROUTE_COST_STACKS=FROM:TO  also TABLE.stacks, the instructions of the
//     outermost collision queries of these frames per call stack
//   ME_ROUTE_COST_SAMPLES=FROM:TO  also TABLE.samples, one call stack of the
//     game thread every 50 us, inside the ticks only
//   ME_ROUTE_COST_SNAPSHOT=1  also TABLE.snapshot.tsv, each part of the picture
//     capture after the tick, with its cache lines in the frames of ME_ROUTE_COST_CACHE
//   ME_ROUTE_COST_PART=N  the samples are those of part N of the capture, not of the tick
// Read both with tools/route_cost.py. Apple Silicon only.
class RouteCost {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    explicit RouteCost(const std::string& table);
    ~RouteCost();
    bool enabled() const { return impl != nullptr; }
    void prepare(amr::World& world);
    void begin(int frame);
    void end(amr::World& world, int frame, int zone, const std::string& checkpoint);
    // `run` gets a function that opens a part of cache_model::kParts, or none with -1.
    void capture(const std::function<void(const std::function<void(int)>&)>& run, int frame, const std::string& checkpoint);
};
