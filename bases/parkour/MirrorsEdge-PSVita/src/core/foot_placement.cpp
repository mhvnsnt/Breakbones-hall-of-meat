#include "foot_placement.h"

#include <algorithm>
#include <cmath>

#include "animtree.h"
#include "detmath.h"

namespace amr {
namespace {
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 sum(Vec3 a, Vec3 b, float s = 1.f) { return {a.x + b.x * s, a.y + b.y * s, a.z + b.z * s}; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 unit(Vec3 v) {
    const float square = dot(v, v);
    if (square == 1.f) return v;
    return square < 1e-8f ? Vec3{} : sum({}, v, 1.f / std::sqrt(square));
}
Vec3 axis_of(uint8_t axis, bool flipped) {
    const float s = flipped ? -1.f : 1.f;
    return axis == 1 ? Vec3{s, 0, 0} : axis == 2 ? Vec3{0, s, 0} : Vec3{0, 0, s};
}
int32_t wrapped(int32_t a) { return int32_t(int16_t(a)); }

// 0x01171a70.
float eased(float from, float to, float dt, float speed) {
    if (dt == 0.f || from == to) return from;
    const double left = double(to) - double(from);
    return left * left < .0001 ? to : float(left * std::clamp(dt * speed, 0.f, 1.f) + from);
}
// 0x01171940.
Rot3 eased(const Rot3& from, const Rot3& to, float dt, float speed) {
    if (dt == 0.f || (from.pitch == to.pitch && from.yaw == to.yaw && from.roll == to.roll)) return from;
    const float share = std::clamp(dt * speed, 0.f, 1.f);
    const auto step = [&](int32_t a, int32_t b) { return wrapped(a + int32_t(float(wrapped(b - a)) * share)); };
    return {step(from.pitch, to.pitch), step(from.yaw, to.yaw), step(from.roll, to.roll)};
}
}  // namespace

Vec3 BoneSpace::out_way(Vec3 d) const { return sum(sum(sum({}, axis[0], d.x), axis[1], d.y), axis[2], d.z); }
Vec3 BoneSpace::out(Vec3 p) const { return sum(origin, out_way(p)); }
Vec3 BoneSpace::in_way(Vec3 d) const {
    const auto along = [&](const Vec3& a) { return dot(d, a) / dot(a, a); };
    return {along(axis[0]), along(axis[1]), along(axis[2])};
}
Vec3 BoneSpace::in(Vec3 p) const { return in_way(sum(p, origin, -1.f)); }

FootRay foot_ray(const FootControl& c, const BoneSpace& space, const BoneXform& hip, const BoneXform& foot, bool td_pawn) {
    FootRay ray{space.out(hip.pos), space.out(foot.pos), {}, {}};
    ray.way = unit(sum(ray.foot, ray.hip, -1.f));
    ray.end = ray.foot;
    if (td_pawn) {  // along the floor only: the PC leaves the height of this lean out
        const auto lean = space.out_way(quat_rotate(foot.rot, axis_of(c.bone_axis, c.bone_flipped)));
        ray.end.x += 10.f * lean.x, ray.end.y += 10.f * lean.y;
    }
    ray.end = sum(ray.end, ray.way, c.offset + c.most_down + 10.f);
    return ray;
}

Vec3 foot_goal(FootControl& c, const FootRay& ray, Ground& ground, bool slope, bool settled, float dt) {
    c.turned = false, c.placed = true;
    if (ground.normal.z < .5f) c.placed = ground.hit = false;  // too steep
    float down = c.most_down;
    if (ground.hit) {
        down = std::min(std::max(dot(sum(ground.place, ray.foot, -1.f), ray.way) - c.offset, -c.most_up), c.most_down);
        if (c.only_up && down >= 0.f) c.placed = false;
    } else if (c.only_up) {
        c.placed = false;
    }
    auto goal = sum(ray.foot, ray.way, down);
    if (c.fresh) c.height = goal.z;
    c.height = eased(c.height, goal.z, dt, c.place_speed);
    if (std::abs(goal.z - c.height) > .05f) c.placed = true;
    if (c.eases_place) goal.z = c.height;
    if (settled && !slope) c.placed = false;
    if (!c.aligns) c.placed = false;
    return goal;
}

bool foot_turn(FootControl& c, const BoneSpace& space, const BoneXform& foot, Vec3 goal, const Ground& ground, bool slope,
               float dt, Quat* out) {
    auto turn = foot.rot;
    const auto off = sum(space.out(foot.pos), goal, -1.f);
    if (c.turns && slope && ground.hit && std::sqrt(dot(off, off)) < 1.f && dot(ground.normal, ground.normal) != 0.f) {
        c.turned = true;
        const auto up = unit(quat_rotate(quat_mul(foot.rot, quat_from_rot(c.up_turn)), axis_of(c.up_axis, c.up_flipped)));
        const auto normal = space.in_way(ground.normal);
        const auto around = cross(up, normal);
        const float size = std::sqrt(dot(around, around));
        if (size > 1e-4f) {
            const float most = c.most_turn * .0174532924f;
            const float half = .5f * std::clamp(detmath::atan2(size, dot(up, normal)), -most, most);
            const auto q = sum({}, around, detmath::sin(half) / size);
            turn = quat_normalize(quat_mul({q.x, q.y, q.z, detmath::cos(half)}, foot.rot));
        }
    }
    const auto now = rot_from_quat(turn);
    if (c.fresh) c.rotation = now;
    c.fresh = false;
    c.rotation = eased(c.rotation, now, dt, c.turn_speed);
    c.rotation.yaw = now.yaw;
    if (!c.turned) return false;
    *out = c.eases_turn ? quat_from_rot(c.rotation) : turn;
    return true;
}

}  // namespace amr
