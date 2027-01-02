#include "bsp_check.h"
#include "detmath.h"

#include <algorithm>
#include <cmath>

namespace amr {
namespace {

using Extended = double;  // where the PC keeps a term on the x87 stack

Vec3 cross(const Vec3& a, const Vec3& b) {
    return {b.z * a.y - b.y * a.z, b.x * a.z - a.x * b.z, a.x * b.y - b.x * a.y};
}
float dot(const Vec3& a, const Vec3& b) { return (a.z * b.z + a.y * b.y) + a.x * b.x; }

Vec3 unit(const Vec3& v) {
    const float q = (v.y * v.y + v.z * v.z) + v.x * v.x, by = detmath::refined_inverse_sqrt(q);
    return {v.x * by, v.y * by, v.z * by};
}

// 0x00f09990: the line where two planes meet.
bool meet(const BspPlane& a, const BspPlane& b, Vec3* point, Vec3* along) {
    const Vec3 d = cross(a.normal, b.normal);
    const float q = (d.x * d.x + d.y * d.y) + d.z * d.z;
    if (1e-6f > q) return false;
    const Vec3 u = cross(b.normal, d), v = cross(d, a.normal);
    const float by = 1.f / q;
    *point = {(u.x * a.w + v.x * b.w) * by, (u.y * a.w + v.y * b.w) * by, (u.z * a.w + v.z * b.w) * by};
    *along = unit(d);
    return true;
}

}  // namespace

bool BspClip::plane(const BspPlane& p) {
    const Vec3& n = p.normal;
    const float from = ((n.y * start.y + n.z * start.z) + n.x * start.x) - p.w;
    const float to = ((n.y * end.y + n.z * end.z) + n.x * end.x) - p.w;
    const float reach = float((std::fabs(Extended(half.y) * n.y) + std::fabs(Extended(half.z) * n.z)) +
                              std::fabs(Extended(half.x) * n.x));
    float gap = from - reach;
    if (from > to && gap >= -reach && gap < 0.f) gap = 0.f;
    const float speed = from - to;
    if (speed < -1e-5f) leave = std::min(leave, gap / speed);
    else if (speed > 1e-5f) {
        if (gap / speed > enter) {
            enter = gap / speed;
            normal = n;
        }
    } else if (from > reach && to > reach) return false;
    return leave > enter;
}

bool BspPlace::plane(const BspPlane& p) {
    const Vec3& n = p.normal;
    const float from = ((n.y * at.y + n.z * at.z) + n.x * at.x) - p.w;
    const float reach = float((std::fabs(Extended(half.y) * n.y) + std::fabs(Extended(half.z) * n.z)) +
                              std::fabs(Extended(half.x) * n.x));
    if (from > 0.f && closest > from && reach > from) {
        closest = from;
        const float by = reach - from;
        aside = {at.x + n.x * 1.02f * by, at.y + n.y * 1.02f * by, at.z + n.z * 1.02f * by};
        normal = n;
    }
    return reach > from;
}

namespace {

// Every plane that a solid is tested with: its own, those of its bounds, and one across the edge of each two that look to
// opposite sides of an axis (0x00f0bb25..0x00f0c33f, 0x00f0a4f9..0x00f0ad0b). false: `take` found one that parts them.
template<class Take>
bool each_plane(const BspHullView& hull, Take&& take) {
    for (uint32_t i = 0; i < hull.plane_count; ++i)
        if (!take(hull.planes[i])) return false;
    const auto grown = [](float v) { return float(Extended(v) + .1); };
    const Vec3 &low = hull.low, &high = hull.high;
    // The upper sides in x and y are .1 inside the bounds, the other four .1 outside: 0x00f0b758..0x00f0b8d3.
    const BspPlane box[] = {{{0, 0, -1}, grown(-low.z)}, {{0, 0, 1}, grown(high.z)},
                            {{-1, 0, 0}, grown(-low.x)}, {{1, 0, 0}, -grown(-high.x)},
                            {{0, -1, 0}, grown(-low.y)}, {{0, 1, 0}, -grown(-high.y)}};
    for (const auto& p : box)
        if (!take(p)) return false;
    const Vec3 axes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (uint32_t i = 1; i < hull.plane_count; ++i)
        for (uint32_t j = 0; j < i; ++j)
            for (int k = 0; k < 3; ++k) {
                const BspPlane &a = hull.planes[i], &b = hull.planes[j];
                const float x = a.normal.component(k), y = b.normal.component(k);
                if (!((x < 0.f && y > 0.f) || (x > 0.f && y < 0.f))) continue;
                if (!(dot(cross(axes[k], a.normal), cross(axes[k], b.normal)) > .001f)) continue;
                Vec3 at, along;
                if (!meet(a, b, &at, &along)) continue;
                Vec3 n = unit(cross(axes[k], along));
                if (dot(a.normal, n) < 0.f) n = {-n.x, -n.y, -n.z};
                if (!take({n, dot(at, n)})) return false;
            }
    return true;
}

}  // namespace

BspAnswer box_bsp_check(const BspHullView& hull, const Vec3& start, const Vec3& end, const Vec3& half, float limit) {
    BspClip clip{start, end, half};
    clip.leave = limit;
    if (!each_plane(hull, [&](const BspPlane& p) { return clip.plane(p); }) || !clip.hit()) return {};
    return {BspAnswer::Entry, clip.enter, clip.normal};
}

bool box_bsp_place(const BspHullView& hull, BspPlace* place) {
    return each_plane(hull, [&](const BspPlane& p) { return place->plane(p); });
}

float box_bsp_time(float time, float length) {
    const float inverse = 1.f / length;
    const float back = std::min(std::max(inverse * .1f, .1f), inverse);  // .1 of the move, but .1 to 1 unit
    return std::clamp(time - back, 0.f, 1.f);
}

}  // namespace amr
