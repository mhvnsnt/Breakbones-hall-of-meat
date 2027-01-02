#pragma once

#include "collision.h"

namespace amr {

// A/B control: the BSP part of a check visits every level, and one that takes the first found has no window of near things.
extern bool check_parts_slow;

// A component of the PC reports a time that is already pulled back from the surface, by an amount that depends on its kind.
// The world compares those times.
struct ComponentTimes {
    float body, brush, bsp, mesh, most;

    explicit ComponentTimes(const Vec3& delta, bool ray);
    float back(CollisionSource source) const {
        switch (source) {
            case CollisionSource::Convex: case CollisionSource::Box: case CollisionSource::Sphere: return body;
            case CollisionSource::Brush: return brush;
            case CollisionSource::Bsp: return bsp;
            case CollisionSource::StaticMesh: return mesh;
            default: return 0.f;
        }
    }
    float of(float raw, CollisionSource source) const {
        const float t = raw - back(source);
        return t >= 0.f ? (1.f >= t ? t : 1.f) : 0.f;
    }
};

namespace me_trace {

// Gives a contact of the cooked geometry the time and the place that the component of the PC reports. Apply it before the
// contact is compared with actors, never to an actor's own contact. A contact of LevelCollisionWorld may have them already.
void component_contact(CollisionHit& hit, Vec3 start, Vec3 end, Vec3 extent);

}  // namespace me_trace

// 0x00c11218..0x00c112e8: how much of the line is left for the other things once the level BSP was hit.
float rest_of_line(const Vec3& start, const CollisionHit& bsp);

}  // namespace amr
