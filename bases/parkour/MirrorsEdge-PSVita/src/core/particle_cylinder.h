#pragma once

#include <cmath>

#include "me_parkour.h"

// UParticleModuleLocationPrimitiveCylinder::Spawn of the PC (0x00d72370): where a particle is born in the cylinder, and its
// speed before VelocityScale. The caller draws the direction and turns `offset` to the world for an emitter in world space.
namespace amr::particles {

// UParticleModuleLocationPrimitiveBase::DetermineUnitDirection of the PC (0x00d6b830), for a sphere and a cylinder: one number
// per axis, drawn for an axis that is not used too. Nothing is drawn again when the direction is longer than one: the caller
// brings it back to the rim. `axes`: two bits per axis, positive then negative.
template <class Random> Vec3 primitive_direction(unsigned axes, Random& rng) {
    float v[3];
    for (unsigned i = 0; i < 3; ++i) {
        const unsigned way = axes >> (i * 2) & 3;
        const float u = rng.draw();
        v[i] = way == 3 ? u * 2.f - 1.f : way == 1 ? u : way == 2 ? -u : 0.f;
    }
    return {v[0], v[1], v[2]};
}

struct CylinderRules {
    unsigned axis = 2;  // HeightAxis
    bool surface_only = false, radial = false;
};

inline Vec3 cylinder_offset(Vec3 direction, Vec3 centre, float radius, float height, const CylinderRules& rules) {
    const unsigned h = rules.axis, a = h == 0 ? 1 : 0, b = h == 2 ? 1 : 2;
    const float unit[3] = {direction.x, direction.y, direction.z};
    const Vec3 flat = me_normal({unit[a], unit[b], 0}, unit[a] * unit[a] + unit[b] * unit[b]);
    const double half = double(height) * .5;  // the test of the cap is in double, as on the PC
    const float half_height = float(half);
    float out[3], most[3];
    out[h] = unit[h] * half_height;
    // On a cap the whole disc is surface.
    const bool rim = rules.surface_only && std::fabs(double(out[h])) != half;
    out[a] = (rim ? flat.x : unit[a]) * radius;
    out[b] = (rim ? flat.y : unit[b]) * radius;
    most[a] = std::fabs(flat.x) * radius, most[b] = std::fabs(flat.y) * radius, most[h] = half_height;
    for (int i = 0; i < 3; ++i) {
        if (!(out[i] >= -most[i])) out[i] = -most[i];
        if (!(most[i] >= out[i])) out[i] = most[i];
    }
    return {out[0] + centre.x, out[1] + centre.y, out[2] + centre.z};
}

// `offset` is what was added to the place of the particle. The PC takes the axis of the cylinder away after it has turned the
// offset to the world, in every space.
inline Vec3 cylinder_speed(Vec3 offset, Vec3 centre, const CylinderRules& rules) {
    float v[3] = {offset.x - centre.x, offset.y - centre.y, offset.z - centre.z};
    if (rules.radial) v[rules.axis] = 0;
    return {v[0], v[1], v[2]};
}

}  // namespace amr::particles
