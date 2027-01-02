#include "cylinder_check.h"
#include "detmath.h"

#include <algorithm>
#include <cmath>

namespace amr {
namespace {

// FVector::SafeNormal in line.
Vec3 unit(const Vec3& v) {
    const float q = (v.z * v.z + v.y * v.y) + v.x * v.x;
    if (q == 1.f) return v;
    if (1.e-8f > q) return {0, 0, 0};
    const float by = detmath::refined_inverse_sqrt(q);
    return {v.x * by, v.y * by, v.z * by};
}

}  // namespace

bool cylinder_line_check(const UprightCylinder& c, const Vec3& start, const Vec3& end, const Vec3& extent, CylinderAnswer* out) {
    const float rx = extent.x + c.radius, ry = extent.y + c.radius, rz = extent.z + c.half_height;
    const auto beyond = [](float a, float b, float centre, float reach) {
        return (a > centre + reach && b > centre + reach) || (centre - reach > a && centre - reach > b);
    };
    if (beyond(start.x, end.x, c.center.x, rx) || beyond(start.y, end.y, c.center.y, ry) || beyond(start.z, end.z, c.center.z, rz)) return false;
    const float top = c.center.z + rz, bottom = c.center.z - rz;
    const Vec3 move{end.x - start.x, end.y - start.y, end.z - start.z};
    float enter = 0.f, leave = 1.f;
    out->normal = {0, 0, 1};
    // A cap counts only between two ends on its two sides.
    if (start.z > top && top > end.z) enter = std::max(0.f, (top - start.z) / move.z);
    else if (top > start.z && end.z > top) leave = std::min(1.f, (top - start.z) / move.z);
    if (bottom > start.z && end.z > bottom) {
        const float at = (bottom - start.z) / move.z;
        if (at > enter) {
            enter = at;
            out->normal = {0, 0, -1};
        }
    } else if (start.z > bottom && bottom > end.z) {
        leave = std::min(leave, (bottom - start.z) / move.z);
    }
    if (enter >= leave) return false;

    const float x = start.x - c.center.x, y = start.y - c.center.y;
    const float a = move.y * move.y + move.x * move.x;
    const float b = (move.y * y + move.x * x) * 2.f;
    const float outside = (y * y + x * x) - rx * rx;
    if (1.f > outside && start.z > bottom && top > start.z) {
        // It starts inside. Only a move further in is stopped.
        if (!(-.1f > (move.z * 0.f * (start.z - c.center.z) + move.y * y) + move.x * x)) return false;
        out->time = 0.f;
        out->location = start;
        out->normal = unit({x, y, (start.z - c.center.z) * 0.f});  // -0 below the middle
        return true;
    }
    const float root = b * b - (outside * a) * 4.f;
    if (0.f > root) return false;
    if (1.e-8f > a) {
        if (outside > 0.f) return false;
    } else {
        const float r = std::sqrt(root), by = .5f / a;
        leave = std::min(leave, (r - b) * by);
        const float at = -((r + b) * by);
        if (at > enter) {
            enter = at;
            out->normal = unit({(start.x + move.x * at) - c.center.x, (start.y + move.y * at) - c.center.y, 0.f});
        }
        if (enter >= leave) return false;
    }
    out->time = std::min(std::max(enter - .001f, 0.f), 1.f);
    out->location = {start.x + move.x * out->time, start.y + move.y * out->time, start.z + move.z * out->time};
    return true;
}

bool cylinder_point_check(const UprightCylinder& c, const Vec3& place, const Vec3& extent, CylinderAnswer* out) {
    const float high = c.half_height + extent.z, wide = c.radius + extent.x;
    const float dx = c.center.x - place.x, dy = c.center.y - place.y, dz = c.center.z - place.z;
    if (!(high * high > dz * dz) || !(wide * wide > dy * dy + dx * dx)) return false;
    const Vec3 n = unit({place.x - c.center.x, place.y - c.center.y, place.z - c.center.z});
    out->normal = n;
    if (-.5f > n.z || n.z > .5f) {
        out->location = {place.x, place.y, c.center.z - extent.z};  // below it, also when it came from above
    } else {
        const Vec3 side = unit({n.x, n.y, n.z * 0.f});
        out->location = {c.center.x - side.x * extent.x, c.center.y - side.y * extent.x, (c.center.z - side.z * extent.x) + place.z};
    }
    return true;
}

}  // namespace amr
