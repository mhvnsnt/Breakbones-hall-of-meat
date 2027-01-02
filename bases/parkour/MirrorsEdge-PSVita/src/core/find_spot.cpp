#include "find_spot.h"

#include "me_trace.h"
#include "movement.h"

namespace amr {

bool find_spot(CollisionWorld& world, const Vec3& extent, bool complex, const CollisionActorFilter* filter, bool pulled_back, Vec3* place) {
    Vec3& at = *place;
    const auto blocked = [&](const Vec3& where, const Vec3& size) { return world.point_check(where, size, nullptr, complex, filter); };
    if (!blocked(at, extent)) return true;
    if (extent.x == 0.f && extent.y == 0.f && extent.z == 0.f) return false;

    // UWorld::SingleLineCheck 0x00c14910 with the flags 0x2086, whatever the caller asks of the point checks.
    LineTraceQuery query;
    query.complex = complex && !pulled_back;
    query.filter = filter;
    query.simple_line = query.simple_box = pulled_back;
    query.past_end = pulled_back;
    SweepHit hit;
    const auto trace = [&](const Vec3& from, const Vec3& to, const Vec3& size) {
        hit = {};
        if (!world.line_trace(from, to, size, &hit, nullptr, -2.f, false, SweepContact::Any, &query)) return false;
        if (pulled_back) me_trace::component_contact(hit, from, to, size);
        return true;
    };
    const Vec3 slice{extent.x, extent.y, 1.f};
    // 0x00c14a90, for a slice of the box that is free: up from the floor below, or down.
    const auto fit = [&](bool* free) {
        *free = !blocked(at, slice);
        if (!*free) return false;
        const bool floor = trace(at, {at.x, at.y, at.z - extent.z * 2.f}, slice);
        const Vec3 normal = floor ? hit.normal : Vec3{0, 0, 0};
        const bool up = floor && hit.time <= .5f;
        at.z = !floor ? at.z - extent.z : up ? at.z + extent.z * ((.5f - hit.time) * 2.f) + 1.f : at.z - extent.z * (hit.time * 2.f - 1.f) + 1.f;
        if (!blocked(at, extent)) {
            if (!up && trace(at, {at.x, at.y, at.z + extent.z}, extent)) at = hit.location;
            return true;
        }
        at = {at.x + normal.x * extent.x, at.y + normal.y * extent.x, at.z};
        return !blocked(at, extent);
    };
    const Vec3 origin = at;
    bool free;
    if (fit(&free)) return true;
    if (free) return false;

    // Four quarters, and away towards one or two of them that are free.
    const Vec3 quarter{extent.x * .5f, extent.y * .5f, 1.f};
    int found = 0;
    for (int x = -1; x < 2; x += 2)
        for (int y = -1; y < 2 && found < 2; y += 2) {
            const float dx = float(x) * extent.x * .55f, dy = float(y) * extent.y * .55f;
            if (blocked({origin.x + dx, origin.y + dy, origin.z}, quarter)) continue;
            ++found;
            at.x += dx * 1.1f;
            at.y += dy * 1.1f;
        }
    if (!found) return false;
    if (found == 1) at = {at.x * 2.f - origin.x, at.y * 2.f - origin.y, at.z * 2.f - origin.z};
    if (trace(origin, at, {0, 0, 0})) return false;
    if (blocked(at, extent) && !fit(&free)) return false;
    // Back to where it began, as far as it goes and a fifth beyond.
    if (trace(at, {(origin.x - at.x) * .2f + origin.x, (origin.y - at.y) * .2f + origin.y, (origin.z - at.z) * .2f + origin.z}, extent)) at = hit.location;
    return true;
}

}  // namespace amr
