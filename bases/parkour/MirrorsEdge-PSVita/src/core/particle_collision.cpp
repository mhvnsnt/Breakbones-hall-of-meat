#include "particle_collision.h"

#include <cmath>
#include <iterator>

#include "me_parkour.h"
#include "particle_source.h"
#include "world.h"

// The order of each sum is the PC's: it decides the last bit.
namespace amr::particles {
namespace {

using Matrix = float[4][4];

Vec3 times(Vec3 v, float s) { return {v.x * s, v.y * s, v.z * s}; }
Vec3 times(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
Vec3 plus(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

float column(const Matrix& m, int c, Vec3 v, const char* order, float w) {
    const float part[3] = {v.x * m[0][c], v.y * m[1][c], v.z * m[2][c]};
    float sum = part[order[0] - 'x'] + part[order[1] - 'x'];
    sum += part[order[2] - 'x'];
    return sum + m[3][c] * w;
}

Vec3 mirrored(Vec3 v, Vec3 n, float twice) { return minus(v, {twice * n.x, twice * n.y, twice * n.z}); }

float way(const CollisionRay& ray, bool local) {
    const double x = double(ray.to.x) - ray.from.x, y = double(ray.to.y) - ray.from.y, z = double(ray.to.z) - ray.from.z;
    return float(std::sqrt(local ? (x * x + z * z) + y * y : x * x + (y * y + z * z)));
}

}  // namespace

// The first half of UParticleModuleCollision::Update (0x00f6afc0).
bool collision_ray(CollidingParticle& p, const CollisionRules& rules, const CollisionSpace& space, float dt, CollisionRay* ray) {
    if (p.flags & (kParticleFrozen | kParticleIgnoresCollision)) return false;
    if (p.flags & kParticleCollisionWaits) {
        if (p.delay > p.relative) return false;
        p.flags &= ~kParticleCollisionWaits;
    }
    ray->to = plus(p.location, times(p.velocity, dt));
    ray->from = p.old;
    if (space.local) {
        const auto& m = space.world;
        ray->to = {column(m, 0, ray->to, "zyx", 1), column(m, 1, ray->to, "xzy", 1), column(m, 2, ray->to, "xzy", 1)};
        ray->from = {column(m, 0, ray->from, "zyx", 1), column(m, 1, ray->from, "zyx", 1), column(m, 2, ray->from, "zyx", 1)};
    }
    const Vec3 d = minus(ray->to, ray->from);
    ray->direction = me_normal(d, (d.z * d.z + d.y * d.y) + d.x * d.x);
    const double x = p.size.x, y = p.size.y, z = p.size.z;
    const double size = std::sqrt((x * x + y * y) + z * z);
    const float ahead = 1.f / rules.dir_scalar;
    const Vec3 reach{float(space.scale.x * size), float(space.scale.y * size), float(space.scale.z * size)};
    ray->end = plus(times(times(reach, ray->direction), ahead), ray->to);
    return true;
}

// The second half, for a ray that met something.
CollisionResult collide(CollidingParticle& p, const CollisionRules& rules, const CollisionSpace& space, const CollisionRay& ray,
                        const CollisionContact& contact) {
    CollisionResult result;
    const Vec3 n = contact.normal;
    bool counts = !(rules.pawns_are_free && contact.pawn);
    if (counts && rules.only_vertical) {
        constexpr float tiny = 1e-4f;
        const bool none = std::fabs(n.x) < tiny && std::fabs(n.y) < tiny && std::fabs(n.z) < tiny;
        counts = none || !(1. > std::fabs(double(n.z)) + rules.vertical_fudge);
    }
    if (p.left <= 0) {
        switch (rules.when_used_up) {
        case 0: result.killed = true; break;
        case 1: p.flags |= kParticleFrozen; break;
        case 2: p.flags |= kParticleIgnoresCollision; break;
        case 3: p.flags |= kParticleKeepsPlace; break;
        case 4: p.flags |= kParticleKeepsRotation; break;
        case 5: p.flags |= kParticleKeepsPlace | kParticleKeepsRotation; break;
        default: break;
        }
        return result;
    }
    result.bounced = true;
    const auto& m = space.world;
    const auto& back = space.inverse;
    Vec3 before = p.velocity, base = p.base_velocity;
    float twice;
    if (space.local) {
        before = {column(m, 0, before, "zyx", 0), column(m, 1, before, "xzy", 0), column(m, 2, before, "xzy", 0)};
        base = {column(m, 0, base, "zyx", 0), column(m, 1, base, "xzy", 0), column(m, 2, base, "xzy", 0)};
        twice = ((base.x * n.x + base.z * n.z) + base.y * n.y) * 2.f;
    } else {
        twice = ((base.x * n.x + base.y * n.y) + base.z * n.z) * 2.f;
    }
    base = times(mirrored(base, n, twice), p.damping);
    if (space.local)
        base = {column(back, 0, base, "zyx", 0), column(back, 1, base, "xzy", 0), column(back, 2, base, "xzy", 0)};
    p.base_velocity = base;
    p.rotation_rate *= p.damping_rotation.x;
    p.mesh_rate = times(p.mesh_rate, p.damping_rotation);
    const Vec3 d = ray.direction;
    const Vec3 bounce = times(times(mirrored(d, n, ((d.x * n.x + d.z * n.z) + d.y * n.y) * 2.f), way(ray, space.local)), p.damping);
    p.velocity = {};
    // A local emitter goes on from the end of the tick, the other from its start. So does the PC.
    const Vec3 rest = times(bounce, 1.f - contact.time);
    if (space.local) {
        const Vec3 at = plus(rest, ray.to);
        p.location = {column(back, 0, at, "zyx", 1), column(back, 1, at, "xzy", 1), column(back, 2, at, "xzy", 1)};
    } else {
        p.location = plus(rest, p.location);
    }
    result.push = minus({-0.f, -0.f, -0.f}, minus(bounce, before));
    if (counts) --p.left;
    return result;
}

// PC 0x012ca640, with 0x012cb6d0 for one material and 0x012ca750 for the cue.
Object* landing_sound(World& w, Object* material, Object* fallback, uint8_t kind) {
    static constexpr const char* cues[] = {"LightShell", "HeavyShell", "ShotgunShell", "SmallGlasShatter", "MediumGlasShatter",
                                           "LargeGlasShatter"};
    const auto cue = [&](Object* of) -> Object* {
        Object* property = of ? w.get_object(of, "PhysicalMaterialProperty") : nullptr;
        if (kind >= std::size(cues) || !property || !apt::is_a(property, "TdPhysicalMaterialProperty")) return nullptr;
        Object* sounds = w.get_object(property, "TdPhysicalMaterialImpactSounds");
        return sounds ? w.get_object(sounds, cues[kind]) : nullptr;
    };
    for (; material; material = w.get_object(material, "Parent"))
        if (auto* found = cue(material)) return found;
    return cue(fallback);
}

}  // namespace amr::particles
