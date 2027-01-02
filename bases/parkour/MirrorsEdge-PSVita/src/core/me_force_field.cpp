#include "me_force_field.h"

#include <algorithm>
#include <cstring>

#include "linker.h"
#include "ue_math.h"
#include "world.h"

namespace amr {

void MeForceFields::tick(World& w) {
    active_.clear();
    const auto read = [&](const Class* kind, bool round) {
        size_t cursor = 0;
        while (auto* a = kind ? w.next_actor_of_class(kind, &cursor) : nullptr) {
            if (!w.get_bool(a, "bForceActive") || !w.ticks_actor(a) || w.rests_in_stasis(a)) continue;
            MeForceField f;
            f.actor = a;
            f.round = round;
            f.bodies = w.get_bool(a, "bForceApplyToRigidBodies");
            f.cloth = w.get_bool(a, "bForceApplyToCloth");
            f.particles = w.get_bool(a, "bForceApplyToFluid");
            if (const auto* p = w.prop_of(a, "CollideWithChannels")) std::memcpy(&f.channels, a->props + p->offset, sizeof f.channels);
            const Vec3 at = w.get_vec(a, "Location");
            if (round) {
                const float r = w.get_float(a, "ForceRadius");
                f.ball = {at, r, w.get_float(a, "ForceStrength"), w.get_float(a, "SwirlStrength"), w.get_byte(a, "ForceFalloff") == 1};
                f.torque = w.get_float(a, "SpinTorque");
                f.low = {at.x - r, at.y - r, at.z - r};
                f.high = {at.x + r, at.y + r, at.z + r};
                if (w.get_byte(a, "RadialForceMode") == 1) w.set_bool(a, "bForceActive", false);
            } else {
                const Rot3 turn = w.get_rot(a, "Rotation");
                float x[3], y[3], z[3];
                rot_axes(turn.pitch, turn.yaw, turn.roll, x, y, z);
                auto& c = f.cylinder;
                const float height = w.get_float(a, "ForceHeight"), up = w.get_float(a, "HeightOffset");
                c.axis = {z[0] * height, z[1] * height, z[2] * height};
                c.base = {at.x + z[0] * up - c.axis.x * .5f, at.y + z[1] * up - c.axis.y * .5f, at.z + z[2] * up - c.axis.z * .5f};
                c.radius = w.get_float(a, "ForceRadius");
                c.top_radius = w.get_float(a, "ForceTopRadius");
                c.radial = w.get_float(a, "RadialStrength");
                c.rotational = w.get_float(a, "RotationalStrength");
                c.lift = w.get_float(a, "LiftStrength");
                c.falloff = w.get_float(a, "LiftFalloffHeight");
                c.escape = w.get_float(a, "EscapeVelocity");
                c.leaving = !w.get_bool(a, "bForceApplyToProjectiles");
                // The box round the turned one.
                const float wide = std::max(c.radius, c.top_radius), half = height * .5f;
                const auto reach = [&](int k) { return std::fabs(x[k]) * wide + std::fabs(y[k]) * wide + std::fabs(z[k]) * half; };
                const Vec3 middle{at.x + z[0] * up, at.y + z[1] * up, at.z + z[2] * up};
                f.low = {middle.x - reach(0), middle.y - reach(1), middle.z - reach(2)};
                f.high = {middle.x + reach(0), middle.y + reach(1), middle.z + reach(2)};
            }
            active_.push_back(f);
        }
    };
    read(w.linker().find_class("Engine.RB_RadialForceActor"), true);
    read(w.linker().find_class("Engine.RB_CylindricalForceActor"), false);
}

}  // namespace amr
