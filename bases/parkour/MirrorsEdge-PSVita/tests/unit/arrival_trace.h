// Optional observations only. Never change replay inputs or wait for time.
#pragma once
#include "core/me_sp01.h"
#include <cstdio>
#include <cstdlib>

namespace amrtest {
inline void trace_arrivals(const amr::sp01::Session& story) {
    if (!std::getenv("AMR_TRACE_ARRIVALS")) return;
    for (const auto& event : story.changes) {
        if (event.frame && (event.visible || !event.loaded))
            std::printf("membership f%d %c%s\n", event.frame, event.visible ? '+' : '-', event.package.c_str());
    }
    for (const auto& line : story.streaming->activation_report())
        if (!line.compare(0, 14, "arrival owner ") || !line.compare(0, 13, "stream visit ") ||
            !line.compare(0, 13, "stream slice ") || !line.compare(0, 14, "stream worker "))
            std::puts(line.c_str());
}

inline void trace_action(amr::World& world, amr::Object* node, int pin) {
    if (node->package == world.world_info()->package && std::getenv("AMR_TRACE_ARRIVALS"))
        std::printf("action f%d #%d pin=%d\n", world.frame(), node->export_index + 1, pin);
}
}  // namespace amrtest
