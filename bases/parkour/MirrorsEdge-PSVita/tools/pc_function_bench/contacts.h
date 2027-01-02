#pragma once
#include <cstring>

#include "core/collision.h"

namespace pcbench {
// A made-up contact is one of a mesh when the lowest bit of its time is set (contacts.py). Our side gets it bare, with the
// shape that the question chose, and must step back itself.
inline void bare_contact(amr::SweepHit& hit, const amr::Vec3& extent, const amr::LineTraceQuery* query) {
    uint32_t time;
    std::memcpy(&time, &hit.time, sizeof time);
    if (!(time & 1)) return;
    const bool ray = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
    const bool simple = query && (ray ? query->simple_line : query->simple_box);
    hit.source = simple ? amr::CollisionSource::Convex : amr::CollisionSource::StaticMesh;
}
}  // namespace pcbench
