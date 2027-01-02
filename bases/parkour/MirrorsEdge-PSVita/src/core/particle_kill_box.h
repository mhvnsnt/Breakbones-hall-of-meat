// UParticleModuleKillBox::Update, PC 0x00d6fb60: which particles a box takes away.
#pragma once
#include "particle_program.h"

namespace amr::particles {
// Not absolute: the box moves with the component, and never turns. The place of a particle in local space is turned and
// scaled, but the PC does not add the place of the component to it.
inline bool box_kills(Vec3 at, Vec3 low, Vec3 high, bool inside) {
    return inside == (at.x > low.x && high.x > at.x && at.y > low.y && high.y > at.y && at.z > low.z && high.z > at.z);
}
}  // namespace amr::particles
