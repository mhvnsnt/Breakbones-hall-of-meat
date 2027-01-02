// The native flight of the pursuit helicopter. Its AI is script. The PC moves the aircraft in
// TickSpecial, because Initialize puts it in PHYS_None.
#include "me_helicopter.h"
#include "me_parkour.h"
#include "me_trace.h"

#include "actor_collision.h"
#include "animtree.h"
#include "natives_engine.h"
#include "particle_image.h"
#include "particle_life.h"
#include "particle_source.h"
#include "ue_math.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace amr {
namespace {
Vec3 plus(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 times(Vec3 v, float s) { return {v.x * s, v.y * s, v.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
// The PC keeps lengths and powers in 64 bits until it stores them.
double length(Vec3 v) { return std::sqrt((double(v.x) * v.x + double(v.y) * v.y) + double(v.z) * v.z); }
Vec3 scaled(Vec3 v, double s) { return {float(v.x * s), float(v.y * s), float(v.z * s)}; }
Vec3 forward(Rot3 r) {
    float out[3];
    rot_to_vector(r.pitch, r.yaw, out);
    return {out[0], out[1], out[2]};
}
int32_t yaw_of(Vec3 v) {
    const float in[3] = {v.x, v.y, v.z};
    int32_t out[3];
    vector_to_rot(in, out);
    return out[1];
}
double decay(float base, float dt) { return std::pow(double(base), double(dt)); }

// The gunners sit in the two doors: script attaches them to the body with a place and a yaw
// (TdPawn.SetAsGunner). They turn and lean with it, and touch nothing on the way.
void carry_crew(World& w, Object* heli) {
    const auto attached = apt::property(heli, "Attached");
    const int count = attached.array().num;
    if (count <= 0) return;
    const Vec3 at = w.get_vec(heli, "Location");
    const Quat turn = quat_from_rot(w.get_rot(heli, "Rotation"));
    for (int i = 0; i < count; ++i) {
        auto* rider = attached.element(i).object();
        if (!w.is_live(rider) || w.get_object(rider, "Base") != heli || !w.get_bool(rider, "bHardAttach")) continue;
        w.set_vec(rider, "Location", plus(at, quat_rotate(turn, w.get_vec(rider, "RelativeLocation"))));
        w.set_rot(rider, "Rotation",
                  rot_from_quat(quat_mul(turn, quat_from_rot(w.get_rot(rider, "RelativeRotation")))));
        actor_refresh_collision_components(rider);
    }
}

void fly(World& w, Object* heli, float dt);
}  // namespace

Vec3 MeHelicopterFlight::translate(float dt) {
    const Vec3 gap = minus(wanted, location);
    const double x = double(wanted.x) - location.x, y = double(wanted.y) - location.y, z = double(wanted.z) - location.z;
    const float distance = float(std::sqrt((x * x + z * z) + y * y));
    const Vec3 dir = me_safe_normal(gap);
    if (hovering) {
        const float damp = float(decay(.2f, dt));
        velocity = times(velocity, damp);
        acceleration = times(acceleration, damp);
        if (distance > 500.f) {
            acceleration = plus(acceleration, times(times(dir, 1500.f), dt));
        } else if (distance > 200.f) {
            acceleration = plus(acceleration, times(times(dir, 300.f), dt));
        } else {
            // On station the aircraft drifts along a slowly turning direction.
            noise.pitch += int32_t(5000.f * dt);
            noise.roll += int32_t(7000.f * dt);
            acceleration = plus(acceleration, times(times(forward(noise), 100.f), dt));
        }
    } else {
        // Speed away from the wanted direction is braked first. The force that is left pushes ahead.
        const float ahead = (velocity.z * dir.z + velocity.y * dir.y) + velocity.x * dir.x;
        const Vec3 along = ahead > 0.f ? times(dir, ahead) : Vec3{};
        const Vec3 lateral = minus(velocity, along);
        const float brake = float(std::min(length(lateral) / max_velocity * 1.5, 1.));
        const auto pushed = [&](Vec3 v, float share) { return times(times(times(v, dt), force), share); };
        acceleration = plus(acceleration, plus(pushed(dir, 1.f - brake), pushed(times(me_safe_normal(lateral), -1.f), brake)));
        const double size = length(acceleration);
        if (size > max_acceleration) acceleration = scaled(acceleration, max_acceleration / size);
        velocity = plus(times(lateral, float(decay(.4f, dt))), times(along, float(decay(.85f, dt))));
    }
    velocity = plus(velocity, times(acceleration, dt));
    if (length(velocity) > max_velocity) velocity = scaled(velocity, decay(.5f, dt));
    return plus(location, times(velocity, dt));
}

void MeHelicopterFlight::turn(Vec3 before, float dt) {
    Vec3 nose = forward(rotation);
    nose.z = 0.f;
    nose = me_safe_normal(nose);
    // The aircraft leans into its acceleration. On station it also shows the braking.
    const Vec3 pull = hovering ? plus(times(times(minus(velocity, before), 1.5f), 1.f / dt), acceleration) : acceleration;
    const float pitch_arc = std::clamp((pull.x * nose.x + pull.y * nose.y) * .001f, -1.f, 1.f);
    const float roll_arc = std::clamp((pull.x * nose.y - pull.y * nose.x) * .00166667f, -1.f, 1.f);
    const int32_t pitch = int32_t(std::asin(double(pitch_arc)) * -3000.);
    const int32_t roll = int32_t(std::asin(double(roll_arc)) * -3500.);

    const int32_t bearing = yaw_of(minus(aim, location));
    const int32_t right = bearing + 0x4000, left = bearing - 0x4000;
    auto delta = [](int32_t to, int32_t from) { return int32_t(int16_t(uint16_t(to - from))); };
    int32_t yaw = left;
    if (side == 1) yaw = right;
    else if (side == 4) yaw = std::abs(delta(right, rotation.yaw)) < std::abs(delta(left, rotation.yaw)) ? right : left;
    else if (side != 0)
        yaw = velocity.x == 0.f && velocity.y == 0.f && velocity.z == 0.f ? rotation.yaw : yaw_of(velocity);

    const int32_t dp = delta(pitch, rotation.pitch), dr = delta(roll, rotation.roll);
    int32_t dy = delta(yaw, rotation.yaw);
    // Near a half turn it keeps the direction in which it already turns.
    if (std::abs(dy) > 27000) dy = spin.yaw >= 0 ? std::abs(dy) : -std::abs(dy);

    auto axis = [dt](int32_t& rate, int32_t error, float gain, float stiffness, float against) {
        const int32_t target = int32_t(float(error) * .0002f * gain);
        const int32_t push = std::clamp(int32_t(float(target - rate) * stiffness), -10000, 10000);
        rate += int32_t(float(push) * dt);
        const auto sign = [](int32_t v) { return (v > 0) - (v < 0); };
        rate = int32_t(rate * decay(sign(rate) == sign(error) ? .8f : against, dt));
    };
    axis(spin.pitch, dp, 5000.f, 5.f, .2f);
    axis(spin.yaw, dy, 10000.f, 1.3f, .1f);
    axis(spin.roll, dr, 10000.f, 8.f, .1f);
    rotation.pitch += int32_t(float(spin.pitch) * dt);
    rotation.yaw += int32_t(float(spin.yaw) * dt);
    rotation.roll += int32_t(float(spin.roll) * dt);
}

void me_tick_helicopter(World& w, Object* heli, float dt) {
    fly(w, heli, dt);
    if (w.is_live(heli)) carry_crew(w, heli);
}

namespace {
MeHelicopterFlight flight_of(World& w, Object* heli) {
    MeHelicopterFlight flight;
    flight.location = w.get_vec(heli, "Location");
    flight.velocity = w.get_vec(heli, "Velocity");
    flight.acceleration = w.get_vec(heli, "Acceleration");
    flight.wanted = w.get_vec(heli, "WantedPosition");
    flight.aim = w.get_vec(heli, "AimAtPoint");
    flight.rotation = w.get_rot(heli, "Rotation");
    flight.spin = w.get_rot(heli, "RotationVelocity");
    flight.noise = w.get_rot(heli, "HoveringNoiceDirection");
    flight.max_acceleration = w.get_float(heli, "MaxAcceleration");
    flight.force = w.get_float(heli, "Force");
    flight.max_velocity = w.get_float(heli, "MaxVelocity");
    flight.side = w.get_byte(heli, "AimWithThisSide");
    flight.hovering = w.get_bool(heli, "bHovering");
    return flight;
}

void store_flight(World& w, Object* heli, const MeHelicopterFlight& flight) {
    w.set_vec(heli, "Velocity", flight.velocity);
    w.set_vec(heli, "Acceleration", flight.acceleration);
    w.set_rot(heli, "Rotation", flight.rotation);
    w.set_rot(heli, "RotationVelocity", flight.spin);
    w.set_rot(heli, "HoveringNoiceDirection", flight.noise);
}

struct RotorDust {
    bool found;
    Vec3 floor;
    float amount;
    int lod;
};

// 0122FBE0: the wind of the rotor raises dust from a floor less than 2000 units below, more of it when the floor is near.
RotorDust dust_below(World& w, Object* heli, Object* player) {
    const Vec3 from = w.get_vec(heli, "Location");
    SweepHit floor;
    if (!me_trace::movement_hit(w, heli, from, {from.x, from.y, from.z - 2000.f}, {}, 0x2086, floor)) return {};
    const double away = length(minus(floor.location, w.get_vec(player, "Location")));
    return {true, floor.location, 1.f - floor.time, away < 1000. ? 0 : float(away) < 5000.f ? 1 : 2};
}

void raise_dust(World& w, Object* heli, Object* player) {
    auto* emitter = w.get_object(heli, "HeliDustEffectEmitter");
    if (!w.get_bool(heli, "bIsHeliDustEffectActive") || !w.is_live(player) || !w.is_live(emitter)) return;
    auto* cloud = w.get_object(emitter, "ParticleSystemComponent");
    if (!cloud || !collision_world()) return;
    const auto dust = dust_below(w, heli, player);
    w.set_bool(cloud, "bSuppressSpawning", !dust.found);
    if (!dust.found) return;
    static const Name amount = names().make("FX_HeliHeight_DustAmount");
    auto* life = w.particle_life();
    if (life) life->set_parameter(cloud, amount, 1, &dust.amount);
    actor_checked_far_move(w, emitter, dust.floor);
    if (life && life->owns(cloud)) life->set_lod(cloud, dust.lod);
}

void fly(World& w, Object* heli, float dt) {
    // APawn::TickSpecial counts the move timer of a pawn without physics.
    if (auto* bot = w.get_object(heli, "Controller"); bot && w.get_byte(heli, "Physics") == 0)
        w.set_float(bot, "MoveTimer", w.get_float(bot, "MoveTimer") - dt);
    // Without an enemy it stands still in the air.
    auto* pilot = w.get_object(heli, "myController");
    if (!w.is_live(pilot) || !w.get_object(pilot, "Enemy")) return;

    auto flight = flight_of(w, heli);
    flight.advance(std::min(dt, .05f), [&](Vec3 to) {
        actor_checked_far_move(w, heli, to);
        return w.get_vec(heli, "Location");
    });
    if (!w.is_live(heli)) return;
    store_flight(w, heli, flight);
    raise_dust(w, heli, w.get_object(pilot, "Player"));
}
}  // namespace
}  // namespace amr
