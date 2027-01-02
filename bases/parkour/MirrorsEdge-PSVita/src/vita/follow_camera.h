// W1 replay camera. Use the level triangles for line of sight. A convex
// movement hull can enclose a large empty space behind the pawn.
#pragma once

#include <algorithm>
#include <cmath>

#include "core/movement.h"
#include "vita/camera.h"

namespace amr { namespace vita {
struct FollowView {
    Vec3 position;
    float pitch;
    float fraction;
    bool hide_player;
};

template<class Trace>
FollowView follow_view(const Vec3& pivot, float yaw, float pitch, float back,
                       float right, float up, Trace trace) {
    FollowView best{pivot, pitch, 0.f, true};
    auto try_offset = [&](float side, float angle) {
        const auto desired = camera_offset_position(pivot, yaw, angle, back, side, up);
        const float fraction = trace(pivot, desired);
        const float t = fraction >= 1.f ? 1.f : std::max(0.f, fraction - .03f);
        if (t <= best.fraction) return;
        best.position = {pivot.x + (desired.x - pivot.x)*t,
                         pivot.y + (desired.y - pivot.y)*t,
                         pivot.z + (desired.z - pivot.z)*t};
        best.pitch = angle;
        best.fraction = t;
        // Don't extend the boom through a wall just to clear Alice's head.
        best.hide_player = t*back < 52.f;
    };
    try_offset(right, pitch);
    // Keep the normal shoulder unless the camera is inside a tight corner.
    // Aim and movement use the same yaw for all alternatives.
    if (best.fraction < .5f) try_offset(0.f, pitch);
    if (best.fraction < .5f) try_offset(-right, pitch);
    if (best.hide_player) try_offset(0.f, pitch - .5f);
    return best;
}

inline FollowView w1_follow_view(CollisionWorld& collision, const Vec3& pivot,
                                 float yaw, float pitch, float back, float right, float up) {
    LineTraceQuery query;
    query.complex = true;
    return follow_view(pivot, yaw, pitch, back, right, up, [&](Vec3 from, Vec3 to) {
        SweepHit hit;
        return collision.line_trace(from, to, {}, &hit, nullptr, -2.f, false,
                                    SweepContact::Any, &query) ? hit.time : 1.f;
    });
}
}} // namespace amr::vita
