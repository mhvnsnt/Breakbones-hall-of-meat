#pragma once

#include <cstdint>

#include "vm.h"

namespace amr { class World; }

// UParticleModuleCollision of the PC: one ray for each particle, the bounce, and what happens once a particle has used its
// collisions. The caller asks the ray and plays the sound.
namespace amr::particles {

// Bits of a particle, as the PC keeps them at +0x5c.
constexpr uint32_t kParticleFrozen = 1, kParticleIgnoresCollision = 2, kParticleKeepsPlace = 4, kParticleKeepsRotation = 8,
                   kParticleCollisionWaits = 0x10;

struct CollisionRules {
    uint8_t when_used_up = 0;       // CollisionCompletionOption
    bool pawns_are_free = false;    // bPawnsDoNotDecrementCount
    bool only_vertical = false;     // bOnlyVerticalNormalsDecrementCount
    float dir_scalar = 0, vertical_fudge = 0;
};

struct CollidingParticle {
    Vec3 old{}, location{}, base_velocity{}, velocity{}, size{}, mesh_rate{};
    float relative = 0, rotation_rate = 0;
    uint32_t flags = 0;
    Vec3 damping{}, damping_rotation{};  // drawn at birth, like the two below
    int32_t left = 0;
    float delay = 0;
};

// The place of the component. The matrices are row by row, a point is a row vector, and they are read for a local emitter only.
struct CollisionSpace {
    bool local = false;
    float world[4][4], inverse[4][4];
    Vec3 scale{1, 1, 1};
};

struct CollisionRay {
    Vec3 from{}, to{}, direction{}, end{};  // `to` is where the particle goes in this tick, `end` lies ahead by its size
};

struct CollisionContact {
    Vec3 normal{};
    float time = 1;
    bool pawn = false;
};

struct CollisionResult {
    bool bounced = false, killed = false;
    Vec3 push{};  // to multiply by the mass of the particle, for the thing it hit
};

// False: the particle asks nothing in this tick.
bool collision_ray(CollidingParticle& p, const CollisionRules& rules, const CollisionSpace& space, float dt, CollisionRay* ray);
CollisionResult collide(CollidingParticle& p, const CollisionRules& rules, const CollisionSpace& space, const CollisionRay& ray,
                        const CollisionContact& contact);
// The cue of what a particle met: the material, then its parents, then the one that the module names.
Object* landing_sound(World& world, Object* material, Object* fallback, uint8_t kind);

}  // namespace amr::particles
