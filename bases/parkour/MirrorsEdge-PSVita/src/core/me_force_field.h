#pragma once
// The force fields of a level (RB_CylindricalForceActor, RB_RadialForceActor), as something that one point can ask: its place
// goes in, the push comes out. A loose thing and a particle ask the same function, as on the PC. World units.
#include <algorithm>
#include <cmath>
#include <vector>

#include "detmath.h"
#include "me_parkour.h"

namespace amr {

class World;
struct Object;

struct MeCylinderField {
    Vec3 base;             // the middle of the lower end
    Vec3 axis;             // to the middle of the upper end
    float radius = 0, top_radius = 0;
    float radial = 0, rotational = 0, lift = 0;
    float falloff = 1;     // the share of the height where the lift begins to fall
    float escape = 0;      // `leaving`: what is faster than this is let go
    bool leaving = true;   // the radial part takes only what moves away from the axis, and is strongest at the edge
};

struct MeRoundField {
    Vec3 origin;
    float radius = 0, strength = 0;
    float swirl = 0;       // round the z axis, the same everywhere in the field
    bool linear = false;   // the strength falls to 0 at the radius
};

// The length as the PC has it on the x87: 53 bits until it is stored. Near the axis the direction is all rounding, so a last
// bit decides the push there. The PC adds the squares in the order in which they are given here.
inline double me_field_length(double a, double b, double c) { return detmath::sqrt(a * a + b * b + c * c); }

// 0x00ea79e0. False when the point is outside: no push.
inline bool me_field_push(const MeCylinderField& f, Vec3 at, Vec3 speed, Vec3* push) {
    *push = {};
    const double whole = me_field_length(f.axis.x, f.axis.y, f.axis.z);
    if (whole < .0001) return false;
    const float height = float(whole);
    const float over = 1.f / height;
    const Vec3 a{f.axis.x * over, f.axis.y * over, f.axis.z * over};
    const float along = ((at.z - f.base.z) * a.z + (at.y - f.base.y) * a.y) + (at.x - f.base.x) * a.x;
    if (along < 0 || along > height) return false;
    const Vec3 out{at.x - (f.base.x + a.x * along), at.y - (f.base.y + a.y * along), at.z - (f.base.z + a.z * along)};
    const float share = over * along, wide = (f.top_radius - f.radius) * share + f.radius;
    const double far = me_field_length(out.z, out.y, out.x);
    const float away = float(far);
    if (away > wide) return false;
    if (far > .0001) {
        const float one = 1.f / away, edge = away / wide, near = 1.f - edge;
        const Vec3 n{out.x * one, out.y * one, out.z * one};
        *push = {push->x + (n.y * a.z - n.z * a.y) * near * f.rotational, push->y + (n.z * a.x - n.x * a.z) * near * f.rotational,
                 push->z + (n.x * a.y - n.y * a.x) * near * f.rotational};
        float k = near;
        bool held = true;
        if (f.leaving) {
            const double leaves = (double(n.x) * speed.x + double(n.z) * speed.z) + double(n.y) * speed.y;
            held = leaves > .0001 && f.escape > me_field_length(speed.y, speed.z, speed.x);
            k = edge;
        }
        if (held) *push = {push->x + n.x * k * f.radial, push->y + n.y * k * f.radial, push->z + n.z * k * f.radial};
    }
    const float keep = share > f.falloff ? 1.f - (share - f.falloff) / (1.f - f.falloff) : 1.f;
    *push = {push->x + f.lift * a.x * keep, push->y + f.lift * a.y * keep, push->z + a.z * f.lift * keep};
    return true;
}

// 0x00ea6dd0
inline bool me_field_push(const MeRoundField& f, Vec3 at, Vec3 /*speed*/, Vec3* push) {
    *push = {};
    const double x = double(at.x) - f.origin.x, y = double(at.y) - f.origin.y, z = double(at.z) - f.origin.z;
    const double away = me_field_length(z, x, y);
    if (away > f.radius) return false;
    const Vec3 n = me_normalized({float(x), float(y), float(z)});
    // A point in the middle of a field without a size: 0 / 0 on the PC, no push here.
    const float k = !f.linear ? f.strength : f.radius > 0 ? (1.f - float(away) / f.radius) * f.strength : 0.f;
    // The swirl is the cross product with z, zeros and all.
    *push = {n.x * k + (n.z * 0.f - n.y) * f.swirl, (n.x - n.z * 0.f) * f.swirl + n.y * k, (n.y * 0.f - n.x * 0.f) * f.swirl + n.z * k};
    return true;
}

// One field that is on, with the actor that makes it.
struct MeForceField {
    Object* actor = nullptr;
    bool round = false;
    bool bodies = false, cloth = false, particles = false;  // whom it is meant for
    uint32_t channels = 0;  // of the bodies that it takes, one bit for each ERBCollisionChannel
    MeCylinderField cylinder;
    MeRoundField ball;
    float torque = 0;       // of a round field on each body, about the z axis of the world (0x00ea7190)
    Vec3 low, high;         // the box round it, in the world

    // The force on a point, in the units of the actor. False outside. The PC gives it the speed of a body in metres a second and takes
    // the answer as newtons.
    bool push(Vec3 at, Vec3 speed, Vec3* out) const { return round ? me_field_push(ball, at, speed, out) : me_field_push(cylinder, at, speed, out); }
};

// The fields that are on in this tick, 0x00ea8250 and 0x00ea7360. Read once a tick after the actors: bodies and particles ask
// the same list. A round field of the impulse kind is on for one tick and goes off by itself.
class MeForceFields {
public:
    void tick(World& world);
    const std::vector<MeForceField>& active() const { return active_; }
    void clear() { active_.clear(); }
    // The others go on: a drawn particle asks this list until the next tick.
    void remove(const Object* actor) { active_.erase(std::remove_if(active_.begin(), active_.end(), [&](const MeForceField& f) { return f.actor == actor; }), active_.end()); }

private:
    std::vector<MeForceField> active_;
};

}  // namespace amr
