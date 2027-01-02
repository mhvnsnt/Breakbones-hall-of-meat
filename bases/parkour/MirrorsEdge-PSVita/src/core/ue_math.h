// Engine math whose exact numeric behaviour the game's script observes.
// Reimplemented from the documented behaviour of UE3's math library:
// rotator units are 65536 per turn; FRotator -> FVector goes through a
// 16384-entry sine table indexed with (angle >> 2); FVector -> FRotator rounds
// atan2 * 65535 / 2pi. appRound's exact rounding on Xenon is not verified
// (see docs/KNOWN_DIVERGENCES.md).
#pragma once

#include <cmath>
#include <cstdint>

#include "detmath.h"

namespace amr {

struct UeMath {
    static constexpr int kAngles = 16384;
    float sin_tab[kAngles];
    UeMath() {
        // PC 0x0116e630: the angle and its sine in 53 bits, then a float.
        for (int i = 0; i < kAngles; ++i)
            sin_tab[i] = float(detmath::sin_double(double(i) * 2. * (3.1415926535897932 / kAngles)));
        // The sine of half a turn is what is left of pi: the processor of the PC keeps fewer digits of it.
        sin_tab[kAngles / 2] = 0x1.1a6p-53f;
    }
    float sin_u(int32_t a) const { return sin_tab[(a >> 2) & (kAngles - 1)]; }
    float cos_u(int32_t a) const { return sin_tab[((a + 16384) >> 2) & (kAngles - 1)]; }
    static const UeMath& get() {
        static UeMath m;
        return m;
    }
};

// Spell out the ARM conversion results outside the C++ cast's domain.
inline int32_t ue_trunc(float f) {
    if (std::isnan(f)) return 0;
    if (f >= 0x1p31f) return INT32_MAX;
    if (f <= -0x1p31f) return INT32_MIN;
    return int32_t(f);
}
inline int32_t ue_round(float f) { return ue_trunc(std::floor(f + 0.5f)); }

// FRotator::Vector(): first axis of the rotation matrix.
inline void rot_to_vector(int32_t pitch, int32_t yaw, float out[3]) {
    const UeMath& m = UeMath::get();
    float cp = m.cos_u(pitch), sp = m.sin_u(pitch), cy = m.cos_u(yaw), sy = m.sin_u(yaw);
    out[0] = cp * cy;
    out[1] = cp * sy;
    out[2] = sp;
}

// FVector::Rotation().
inline void vector_to_rot(const float v[3], int32_t out[3]) {
    const float k = 65535.f / (2.f * 3.1415926535897932f);
    out[0] = ue_round(detmath::atan2(v[2], detmath::sqrt(v[0] * v[0] + v[1] * v[1])) * k);
    out[1] = ue_round(detmath::atan2(v[1], v[0]) * k);
    out[2] = 0;
}

// FRotationMatrix axes (X forward, Y right, Z up) for GetAxes/GetUnAxes and
// vector-by-rotator transforms.
inline void rot_axes(int32_t pitch, int32_t yaw, int32_t roll, float x[3], float y[3], float z[3]) {
    const UeMath& m = UeMath::get();
    float sr = m.sin_u(roll), sp = m.sin_u(pitch), sy = m.sin_u(yaw);
    float cr = m.cos_u(roll), cp = m.cos_u(pitch), cy = m.cos_u(yaw);
    x[0] = cp * cy;             x[1] = cp * sy;             x[2] = sp;
    // The order of the products is the one of 0x004a0d70: it shows in the last bit of a rotation with a roll.
    y[0] = cy * sp * sr - cr * sy; y[1] = sy * sp * sr + cy * cr; y[2] = -(cp * sr);
    z[0] = -(cy * cr * sp + sy * sr); z[1] = cy * sr - cr * sy * sp; z[2] = cp * cr;
}

// The same axes with the products in the order of the PC function 0x004a0d70. With a roll the last bits differ from
// rot_axes. For a caller whose PC function builds this matrix.
inline void matrix_axes(int32_t pitch, int32_t yaw, int32_t roll, float x[3], float y[3], float z[3]) {
    const UeMath& m = UeMath::get();
    const float sr = m.sin_u(roll), sp = m.sin_u(pitch), sy = m.sin_u(yaw);
    const float cr = m.cos_u(roll), cp = m.cos_u(pitch), cy = m.cos_u(yaw);
    x[0] = cy * cp;                 x[1] = cp * sy;                 x[2] = sp;
    y[0] = cy * sp * sr - cr * sy;  y[1] = sy * sp * sr + cy * cr;  y[2] = -(cp * sr);
    z[0] = -(cy * cr * sp + sy * sr); z[1] = cy * sr - cr * sy * sp; z[2] = cp * cr;
}

}  // namespace amr
