#pragma once

#include <cstdlib>

#include "vm.h"  // Vec3, Rot3

namespace amr {

class World;
struct Object;

// No sparks before the eye when she is hit, as before: ME_NO_HIT_SPARKS=1, no_hit_sparks.flag.
inline bool no_hit_sparks = std::getenv("ME_NO_HIT_SPARKS") != nullptr;

// Where the sparks stand, from the camera. `side` is where the hit came from, a full turn is 1. 0x01262180.
Vec3 me_spark_place(const Vec3& origin, const Rot3& camera, float side);
// UTdHudEffectManager 0x01262550: the next of the four emitters shows the particles of this effect.
void me_hit_sparks(World& w, Object* manager, Object* effect, float side);
// 0x01262260, each tick: the four stay before the camera. They hang on her, so the place is one of her space.
void me_step_hit_sparks(World& w, Object* manager);

}  // namespace amr
