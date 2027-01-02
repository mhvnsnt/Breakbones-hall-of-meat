#include "component_time.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "host_checks.h"

namespace amr {

#if ME_HOST_CHECKS
bool check_parts_slow = std::getenv("ME_CHECK_PARTS_SLOW") != nullptr;
#else
bool check_parts_slow = false;
#endif

ComponentTimes::ComponentTimes(const Vec3& d, bool ray) {
    using X = double;
    const X x = d.x, y = d.y, z = d.z;
    // 0x00dbb00e, 0x00f0dc28 and 0x00f0c8e4: the smaller of one unit and a tenth of the way.
    const auto flat = [](X square) {
        const float inv = 1.f / float(std::sqrt(square));
        const float low = inv * .1f;
        const float value = .1f >= low ? .1f : low;
        return inv >= value ? value : inv;
    };
    body = flat((x * x + z * z) + y * y);
    const X square = (z * z + y * y) + x * x, distance = std::sqrt(square);
    brush = flat(square);
    bsp = ray ? float(.5 / distance) : brush;
    // 0x00dbb52b..0x00dbb5fc, the triangles of a mesh: up to four units.
    const X low = .1f / distance;
    const float high = float(4.f / distance), value = .1f >= low ? .1f : float(low);
    mesh = high >= value ? value : high;
    most = std::max({body, brush, bsp, mesh});
}

void me_trace::component_contact(CollisionHit& hit, Vec3 start, Vec3 end, Vec3 extent) {
    if (hit.component_time) return;
    const Vec3 delta{end.x - start.x, end.y - start.y, end.z - start.z};
    if (delta.x == 0.f && delta.y == 0.f && delta.z == 0.f) return;
    switch (hit.source) {
        case CollisionSource::Convex: case CollisionSource::Box: case CollisionSource::Sphere: case CollisionSource::Brush:
        case CollisionSource::Bsp: case CollisionSource::StaticMesh: break;
        default: return;
    }
    const bool ray = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
    const float t = ComponentTimes(delta, ray).of(hit.time, hit.source);
    hit.time = t;  // UModel::LineCheck stores the raw time of a ray at 0x00f0c58f, and this one over it at 0x00f0c610
    hit.location = {start.x + delta.x * t, start.y + delta.y * t, start.z + delta.z * t};
}

float rest_of_line(const Vec3& start, const CollisionHit& bsp) {
    const float x = bsp.location.x - start.x;
    const double y = double(bsp.location.y) - start.y, z = double(bsp.location.z) - start.z;
    const float d = float(std::sqrt(z * z + y * y + double(x) * x));
    const float part = (d + 5.f) * bsp.time / (d + .0001f);
    return part >= 1.f ? 1.f : part;
}

}  // namespace amr
