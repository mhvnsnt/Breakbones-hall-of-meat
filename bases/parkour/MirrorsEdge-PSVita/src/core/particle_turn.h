// How the PC lays a sprite on an axis, and how it turns a piece along its speed.
#pragma once
#include "detmath.h"
#include "me_parkour.h"
#include "particle_program.h"
#include "pc_matrix.h"

namespace amr::particles {
// Half axes of a sprite on the screen: `right` is where u grows, `up` is against v.
struct SpriteAxes {
    Vec3 right, up;
};

// PC 0x00d8a0b0, ParticleModuleOrientationAxisLock with X, Y, Z, -X, -Y or -Z (1 to 6). `turn` takes an axis of the
// emitter to the world, with its scale: the PC does not make it of length one. The shader of the PC takes the first
// vector for the left and the second for down, so both signs change here.
template<class Turn> SpriteAxes locked_axes(uint8_t axis, const Turn& turn) {
    const Vec3 x = turn(Vec3{1, 0, 0}), y = turn(Vec3{0, 1, 0}), z = turn(Vec3{0, 0, 1});
    const auto back = [](Vec3 v) { return Vec3{-v.x, -v.y, -v.z}; };
    switch (axis) {
    case 1: return {back(z), back(y)};
    case 2: return {back(z), x};
    case 3: return {back(x), y};
    case 4: return {back(z), y};
    case 5: return {back(z), back(x)};
    default: return {back(x), back(y)};
    }
}

// PC 0x0116f460 from the X axis to a speed, then 0x004814e0 and 0x0116f0a0: roll, pitch and yaw in turns.
// Straight ahead, straight back and no speed at all give no turn: the PC tests the length of the product first.
inline Vec3 turn_along(Vec3 speed) {
    const Vec3 to = me_normalized(speed);
    // The X axis times the speed, zeros included: their signs decide between half a turn left and half a turn right.
    const Vec3 across{to.z * 0.f - to.y * 0.f, to.x * 0.f - to.z, to.y - to.x * 0.f};
    const double size = std::sqrt(double(across.z) * across.z + double(across.x) * across.x + double(across.y) * across.y);
    Quat q{0, 0, 0, 1};
    if (size >= .0001) {
        const float length = float(size), inverse = 1.f / length;
        double angle = std::asin(double(std::min(length, 1.f)));
        if (to.x < 0) angle = 3.141592653589793 - angle;
        angle *= .5;
        const float sine = float(std::sin(angle));
        q = {inverse * across.x * sine, inverse * across.y * sine, inverse * across.z * sine, float(std::cos(angle))};
    }
    const float x2 = q.x * 2.f, y2 = q.y * 2.f, z2 = q.z * 2.f;
    const float xx = q.x * x2, xy = q.x * y2, xz = q.x * z2, yy = q.y * y2, yz = q.y * z2, zz = q.z * z2;
    const float wx = q.w * x2, wy = q.w * y2, wz = q.w * z2;
    const PcMatrix rows{{{1.f - (zz + yy), wz + xy, xz - wy, 0}, {xy - wz, 1.f - (zz + xx), wx + yz, 0}, {wy + xz, yz - wx, 1.f - (yy + xx), 0}, {0, 0, 0, 1}}};
    const Rot3 r = pc_rotator(rows);
    constexpr float turns = 1.f / 65536.f;
    return {float(r.roll) * turns, float(r.pitch) * turns, float(r.yaw) * turns};
}
}  // namespace amr::particles
