// The matrices that the PC builds for the place of an actor on its base, with its order of products and sums.
// Rows are the axes and the place, as in the PC. Compared with the executable by the bench case `set_base`.
#pragma once
#include <cmath>
#include "core/detmath.h"
#include "core/vm.h"
#include "core/ue_math.h"

namespace amr {

struct PcMatrix {
    float m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
};

// 0x004465b0
inline PcMatrix operator*(const PcMatrix& a, const PcMatrix& b) {
    PcMatrix out;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            out.m[r][c] = ((a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c]) + a.m[r][2] * b.m[2][c]) + a.m[r][3] * b.m[3][c];
    return out;
}

// 0x004a0d70, and 0x004fce80 with a place
inline PcMatrix pc_matrix(const Rot3& r, const Vec3& at = {}) {
    PcMatrix out;
    matrix_axes(r.pitch, r.yaw, r.roll, out.m[0], out.m[1], out.m[2]);
    out.m[3][0] = at.x, out.m[3][1] = at.y, out.m[3][2] = at.z;
    return out;
}

inline PcMatrix transposed(const PcMatrix& a) {
    PcMatrix out;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out.m[r][c] = a.m[c][r];
    return out;
}

// 0x00583920: the three angles taken back one after the other. Its sines are those of the negative angles, and the
// table has no entry between two steps, so this is not the transposed matrix.
inline PcMatrix pc_inverse_rotation(const Rot3& r) {
    const auto& u = UeMath::get();
    const auto back = [](int32_t a) { return int32_t(0u - uint32_t(a)); };
    const float sy = u.sin_u(back(r.yaw)), cy = u.cos_u(back(r.yaw)), sp = u.sin_u(back(r.pitch)), cp = u.cos_u(back(r.pitch));
    const float sr = u.sin_u(back(r.roll)), cr = u.cos_u(back(r.roll));
    PcMatrix yaw, pitch, roll;
    yaw.m[0][0] = cy, yaw.m[0][1] = sy, yaw.m[1][0] = -sy, yaw.m[1][1] = cy;
    pitch.m[0][0] = cp, pitch.m[0][2] = sp, pitch.m[2][0] = -sp, pitch.m[2][2] = cp;
    roll.m[1][1] = cr, roll.m[1][2] = -sr, roll.m[2][1] = sr, roll.m[2][2] = cr;
    return yaw * pitch * roll;
}

// The pose of an actor with its scale and its pivot.
struct PcPose {
    Vec3 location;
    Rot3 rotation;
    Vec3 scale{1, 1, 1};  // DrawScale3D times DrawScale
    Vec3 pivot;
};

// AActor::LocalToWorld (0x00b5f1f0): the products written out, not made of matrices.
inline PcMatrix pc_local_to_world(const PcPose& p) {
    const auto& u = UeMath::get();
    const float sp = u.sin_u(p.rotation.pitch), cp = u.cos_u(p.rotation.pitch), sy = u.sin_u(p.rotation.yaw), cy = u.cos_u(p.rotation.yaw);
    const float sr = u.sin_u(p.rotation.roll), cr = u.cos_u(p.rotation.roll);
    const Vec3 &s = p.scale;
    PcMatrix out;
    out.m[0][0] = s.x * cy * cp, out.m[0][1] = s.x * cp * sy, out.m[0][2] = s.x * sp;
    out.m[1][0] = (cy * sp * sr - cr * sy) * s.y, out.m[1][1] = (sy * sp * sr + cy * cr) * s.y, out.m[1][2] = -(s.y * cp * sr);
    out.m[2][0] = -((cy * cr * sp + sy * sr) * s.z), out.m[2][1] = (cy * sr - cr * sy * sp) * s.z, out.m[2][2] = s.z * cp * cr;
    const float a = s.x * p.pivot.x, b = s.y * p.pivot.y, c = s.z * p.pivot.z, side = b * cr + c * sr;
    out.m[3][0] = (((p.location.x - a * cy * cp) + c * cy * cr * sp) - b * cy * sp * sr) + side * sy;
    out.m[3][1] = p.location.y - (((a * cp * sy + side * cy) - c * cr * sy * sp) + b * sy * sp * sr);
    out.m[3][2] = p.location.z - ((c * cp * cr + a * sp) - b * cp * sr);
    return out;
}

// AActor::WorldToLocal (0x00b5f870)
inline PcMatrix pc_world_to_local(const PcPose& p, float draw_scale, const Vec3& draw_scale3d) {
    PcMatrix move, scale, pivot;
    move.m[3][0] = -p.location.x, move.m[3][1] = -p.location.y, move.m[3][2] = -p.location.z;
    const float whole = 1.f / draw_scale;
    scale.m[0][0] = whole * (1.f / draw_scale3d.x), scale.m[1][1] = 1.f / draw_scale3d.y * whole, scale.m[2][2] = 1.f / draw_scale3d.z * whole;
    pivot.m[3][0] = p.pivot.x, pivot.m[3][1] = p.pivot.y, pivot.m[3][2] = p.pivot.z;
    return move * pc_inverse_rotation(p.rotation) * scale * pivot;
}

// 0x0116f0a0
inline Rot3 pc_rotator(const PcMatrix& a) {
    const auto units = [](double y, double x) {
        double angle = detmath::atan2(y, x);
        if (y == 0. && x < 0. && std::signbit(y)) angle = -angle;  // half a turn back, detmath does not look at the sign
        return int32_t(std::nearbyint(float(angle * 32768. * 0.3183098861837907)));
    };
    const float *x = a.m[0], *y = a.m[1], *z = a.m[2];
    Rot3 out{units(x[2], detmath::sqrt(double(x[0]) * x[0] + double(x[1]) * x[1])),
             units(x[1], x[0]), 0};
    const PcMatrix flat = pc_matrix(out);
    const float* side = flat.m[1];
    const auto along = [&](const float* v) { return double(v[2]) * side[2] + double(v[1]) * side[1] + double(v[0]) * side[0]; };
    out.roll = units(along(z), along(y));
    return out;
}

}  // namespace amr
