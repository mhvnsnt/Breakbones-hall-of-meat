#include "me_zipline.h"

#include "me_parkour.h"

#include <algorithm>
#include <cmath>

#include "detmath.h"

namespace amr {
namespace {
Vec3 difference(Vec3 a, Vec3 b) {
    return {a.x-b.x, a.y-b.y, a.z-b.z};
}
Vec3 scale(Vec3 a, float s) {
    return {a.x*s, a.y*s, a.z*s};
}
}  // namespace

// The arithmetic of UTdMove_ZipLine::TickMove (0x01209400): gravity first, then the point of the cable
// at the distance of this step. A chord can span several segments, as the short ones near a curved end.
MeZiplineStep me_zipline_step(const Vec3* points, int count, float param, Vec3 hands,
                              Vec3 v, float dt, double gravity, float min_speed, float min_accel) {
    const float lean = me_normal(v, (v.x*v.x + v.y*v.y) + v.z*v.z).z;
    v.z = float(gravity * std::fabs(lean) * dt + v.z);
    MeZiplineStep off{v, {}, {}, false};
    if (!points || !(param >= 0.f)) return off;
    const auto length = [](double x, double y, double z) { return std::sqrt((x*x + z*z) + y*y); };
    const float speed = float(std::sqrt((double(v.x)*v.x + double(v.y)*v.y) + double(v.z)*v.z));
    const float radius = (speed >= min_speed ? speed : min_speed) * dt;
    int i = int(param);
    do {
        if (++i >= count) return off;
    } while (radius > length(double(points[i].x) - hands.x, double(points[i].y) - hands.y, double(points[i].z) - hands.z));
    const auto s = difference(points[i], points[i-1]), t = difference(points[i], hands);
    const float square = (s.x*s.x + s.z*s.z) + s.y*s.y;
    const float k = ((t.x*s.x + t.z*s.z) + t.y*s.y) / square;
    const Vec3 side{t.x - s.x*k, t.y - s.y*k, t.z - s.z*k};
    const float rest = radius*radius - ((side.x*side.x + side.z*side.z) + side.y*side.y);
    const float along = float(std::sqrt(double(rest >= 0.f ? rest : 0.f)));
    const auto d = me_normal(s, square);
    v = scale({d.x*along + side.x, d.y*along + side.y, d.z*along + side.z}, 1.f / dt);
    if (min_speed > std::sqrt((double(v.x)*v.x + double(v.y)*v.y) + double(v.z)*v.z))
        v = scale(me_normal(v, (v.x*v.x + v.y*v.y) + v.z*v.z), min_speed);
    const auto direction = me_normal(v, (v.z*v.z + v.x*v.x) + v.y*v.y);
    const float pull = float(std::fabs(gravity * direction.z));
    return {v, scale(direction, min_accel >= pull ? min_accel : pull), direction, true};
}

}  // namespace amr
