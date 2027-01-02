#pragma once
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>

namespace amr { class World; }

// ME_ROUTE_WORK=1 writes TABLE.work.tsv: how much each tick did (core/work_counts.h), and how many of the living
// policemen had someone to fight. The same commit, route and seed give the same file on every machine. Read it with
// tools/gate_work.py.
class RouteWork {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    explicit RouteWork(const std::string& table);
    ~RouteWork();
    bool enabled() const { return impl != nullptr; }
    void begin(amr::World& world);
    // `draws`: draws of the scenery in the frame before, -1 when this run has no display.
    void end(amr::World& world, int frame, const std::string& checkpoint, long draws);
};
