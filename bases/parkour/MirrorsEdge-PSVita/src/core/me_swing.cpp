#include "me_swing.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "animtree.h"
#include "me_parkour.h"
#include "me_world.h"
#include "movement.h"
#include "particle_source.h"
#include "props.h"
#include "ue_math.h"
#include "world.h"

namespace amr {
bool (*me_swing_holds)(World&, Object*, Vec3) = volume_contains_point;

namespace {
constexpr float pi = 3.1415926535897932f;

Vec3 offset(Vec3 p, Vec3 d, float amount) {
    return {p.x + amount*d.x, p.y + amount*d.y, p.z + amount*d.z};
}

Vec3 location(World& w, Object* move, float angle) {
    return me_swing_position(w.get_vec(move, "SwingLocation"), w.get_vec(move, "SwingDirection"),
                             w.get_float(move, "SwingPendulumLength"), angle);
}

// AActor::SetLocation checks placement on PC. A bar moves the same flying
// cylinder every frame, so sweep the displacement and let the normal flying
// touch pass update contacts once. FarMoveActor would rescan the entire map.
void move_cylinder(World& w, Object* pawn, const ActorShape& body, Vec3 target) {
    const auto p = body.location;
    const Vec3 delta{target.x - p.x, target.y - p.y, target.z - p.z};
    if (delta.x == 0.f && delta.y == 0.f && delta.z == 0.f) return;
    const auto ext = body.half_extent;
    auto end = target;
    if (auto* cw = collision_world(); cw && w.get_bool(pawn, "bCollideWorld")) {
        const auto filter = blocking_volume_trace_filter(pawn);
        LineTraceQuery query{};
        query.filter = &filter;
        SweepHit hit;
        if (cw->sweep_cylinder(p, end, ext.x, ext.z, &hit, &delta, &query)) end = hit.location;
    }
    CollisionHit hit;
    if (w.get_bool(pawn, "bCollideActors") && actor_blocking_sweep(w, pawn, p, end, ext.x, ext.z, &hit))
        end = hit.location;
    w.set_vec(pawn, "Location", end);
}

void get_pawn_location(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    const float angle = vm.get_float(f);
    vm.finish(f);
    const auto p = location(*vm.world, move, angle);
    if (result) std::memcpy(result, &p, sizeof p);
}

void get_pawn_angle(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 p{};
    vm.get_struct(f, &p, sizeof p);
    vm.finish(f);
    auto& w = *vm.world;
    const float angle = me_swing_angle(w.get_vec(move, "SwingLocation"), w.get_vec(move, "SwingDirection"), p);
    if (result) std::memcpy(result, &angle, sizeof angle);
}

// 0x011f3290 tests the proposed grip point against the bar's own brush.
bool can_shimmy(World& w, Object* move, float delta) {
    auto* volume = w.get_object(move, "Volume");
    if (!w.is_live(volume)) return false;
    return me_swing_holds(w, volume, offset(w.get_vec(move, "SwingLocation"), w.get_vec(move, "BarDirection"), delta));
}

void can_shimmy_native(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    const float delta = vm.get_float(f);
    vm.finish(f);
    const uint32_t ok = can_shimmy(*vm.world, move, delta);
    if (result) std::memcpy(result, &ok, sizeof ok);
}

// 0x011f3170. The clip can run backwards, but ShimmyVelocity already carries the direction.
void update_shimmy(World& w, Object* move, float dt) {
    if (!w.get_bool(move, "bIsShimmying")) return;
    auto* node = w.get_object(move, "CustomAnimNode");
    const float delta = float(double(w.get_float(node, "NodeTotalWeight")) * w.get_float(move, "ShimmyVelocity") * dt);
    if (!node || !can_shimmy(w, move, delta)) {
        w.event(move, "AbortShimmy");
        return;
    }
    w.set_vec(move, "SwingLocation", offset(w.get_vec(move, "SwingLocation"), w.get_vec(move, "BarDirection"), delta));
    const float left = w.get_float(move, "ShimmyTime") - dt;
    w.set_float(move, "ShimmyTime", left);
    if (left < 0.f) w.event(move, "AbortShimmy");
}

void update_shimmy_native(Vm& vm, Frame& f, Object* move, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    update_shimmy(*vm.world, move, dt);
}

void check_for_target_volume(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 unused{};
    vm.get_struct(f, &unused, sizeof unused);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    ActorLineTrace query{pawn, ActorTraceTargets::All, true};
    query.flags = 0x408;
    auto* target = me_swing_target(w, move, [&](const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit& hit) {
        return actor_trace(w, pawn, start, end, extent, false, &hit, &query);
    });
    if (result) std::memcpy(result, &target, sizeof target);
}
}  // namespace

Object* me_swing_target(World& w, Object* move, const MeVolumeTrace& trace) {
    auto* volume = w.get_object(move, "Volume");
    // 0x01206770 traces from the volume origin along SwingDirection, even
    // when JumpOff passes a zero vector. It steps 10 units behind a volume
    // that is no swing, or her own one, and gives up after eleven of them.
    if (w.is_live(volume)) {
        const auto d = w.get_vec(move, "SwingDirection"), from = w.get_vec(volume, "Location");
        float reach = 500.f / w.get_float(move, "MaxSwingVelocity") * w.get_float(move, "SwingVelocity");
        if (!(reach > 0.f)) reach = 0.f;
        auto start = offset(from, d, 100.f);
        const auto end = offset(from, d, reach + 100.f);
        const auto* cls = w.linker().find_class("TdGame.TdSwingVolume");
        for (int n = 0; n < 11; ++n) {
            SweepHit hit;
            if (!trace(start, end, {1, 1, 1}, hit)) break;
            if (hit.actor && hit.actor != volume && hit.actor->is_a(cls)) return hit.actor;
            start = offset(hit.location, d, 10.f);
        }
    }
    return nullptr;
}

void me_swing_shimmy(World& w, Object* move, float dt) { update_shimmy(w, move, dt); }

// PC 0x011f3330 and 0x011f8fb0. Zero hangs vertically below the grip.
Vec3 me_swing_position(Vec3 pivot, Vec3 direction, float length, float angle) {
    const float s = float(std::sin(double(angle))), c = float(std::cos(double(angle)));
    return {pivot.x - (c * 0.f - direction.x * s) * length, pivot.y - (c * 0.f - direction.y * s) * length,
            pivot.z - (c - direction.z * s) * length};
}

float me_swing_angle(Vec3 pivot, Vec3 direction, Vec3 location) {
    // Into the swing plane, without the part along the bar.
    const Vec3 d{location.x - pivot.x, location.y - pivot.y, location.z - pivot.z};
    const auto rot = me_vector_rotation(direction);
    float x[3], y[3], z[3];
    rot_axes(rot.pitch, rot.yaw, rot.roll, x, y, z);
    Vec3 v{(d.z * x[2] + d.x * x[0]) + d.y * x[1], 0.f, (d.x * z[0] + d.z * z[2]) + d.y * z[1]};
    if (const float size2 = v.x * v.x + v.z * v.z; size2 > 1.e-8f) v = me_safe_normal(v);
    const double side = std::asin(double(-1.f > v.x ? -1.f : 1.f > v.x ? v.x : 1.f));
    const float angle = float(v.z > 0.f ? double(pi) - side : side);
    return angle > pi ? angle - 2.f * pi : angle;
}

void MeSwingArc::advance(float dt, float limit, int hint, bool interpolating) {
    // TdMove_Swing 0x0120b800. Pump only in the current direction. The
    // cosine limit applies to the outward half of each swing.
    if (!interpolating) {
        velocity = float(velocity - std::sin(double(angle)) * dt * 10.);
        velocity -= velocity * dt * .8f;
        if (hint == 3 && velocity >= 0) velocity += dt * 3.f;
        else if (hint == 4 && velocity <= 0) velocity -= dt * 3.f;
    }
    const float most = float(std::cos(double(angle)) * limit);
    if (angle > 0 && velocity > most) velocity = most;
    if (angle < 0 && velocity < -most) velocity = -most;
    if (!interpolating) {
        const float next = velocity * dt + angle;
        angle = -pi > next ? -pi : pi >= next ? next : pi;
    }
}

// TdMove's PLM_SimJump (0x011fd501). TdMove_SwingJump sets the speed, target
// and gravity for a transfer. A free release stays in ordinary falling physics.
Vec3 me_swing_transfer_velocity(Vec3 delta, float speed, float vertical, float gravity, float dt) {
    if (!(dt > 0 && speed > 0)) return {};
    const float t = std::max(dt, detmath::sqrt(delta.x*delta.x + delta.y*delta.y) / speed);
    const float g = std::fabs(gravity);
    Vec3 velocity{delta.x / t, delta.y / t, delta.z / t};
    if (t > dt) velocity.z += .5f * g * t;
    else if (delta.z > 0) velocity.z = std::min(velocity.z, 2.f * detmath::sqrt(g * delta.z));
    else velocity.z = std::max(velocity.z, vertical - g * dt);
    return velocity;
}

namespace {
void advance_me_swing(World& w, Object* pawn, const ActorShape& body, Object* move, Object* volume, float dt) {
    const bool turning = w.get_bool(move, "bIsTurning");
    const bool blending = w.get_bool(move, "bIsInterpolatingInto");
    const int hint = turning || w.get_bool(move, "bIsShimmying") ? 0 : w.get_byte(pawn, "MoveActionHint");
    MeSwingArc arc{w.get_float(move, "SwingAngle"), w.get_float(move, "SwingVelocity")};
    const auto sign = [](float x) { return (x > 0.f) - (x < 0.f); };
    const int before = sign(arc.angle);
    arc.advance(dt, w.get_float(move, "MaxSwingVelocity"), hint, blending);
    w.set_float(move, "SwingVelocity", arc.velocity);
    w.set_float(move, "SwingAngle", arc.angle);
    if (turning && sign(arc.angle) != before) w.event(move, "OnMoveTimer");
    update_shimmy(w, move, dt);

    const float angle = w.get_float(move, "SwingAngle");
    auto target = location(w, move, angle);
    if (blending) {
        const auto p = w.get_vec(pawn, "Location");
        const Vec3 delta{target.x - p.x, target.y - p.y, target.z - p.z};
        const float duration = w.get_float(move, "AnimBlendTime");
        if ((delta.z*delta.z + delta.y*delta.y) + delta.x*delta.x < 4.f || duration == 0.f)
            w.set_bool(move, "bIsInterpolatingInto", false);
        else
            target = offset(p, delta, w.get_float(move, "MoveActiveTime") / duration);  // past the bar too, as on the PC
    }
    if (w.get_bool(volume, "bSnapToCenter")) {
        const auto grip = w.get_vec(move, "SwingLocation"), center = w.get_vec(volume, "Location");
        const double x = double(grip.x) - center.x, y = double(grip.y) - center.y;
        if (std::sqrt(y*y + x*x) > 1.e-8)
            w.set_vec(move, "SwingLocation", {grip.x - (grip.x - center.x) * dt * 2.f, grip.y - (grip.y - center.y) * dt * 2.f,
                                              grip.z - (grip.z - center.z) * dt * 2.f});
    }
    move_cylinder(w, pawn, body, target);
}
}  // namespace

void me_finish_swing(World& w, Object* move) {
    // TdMove_Swing +11c (0x011f8e20) sets rotation after timer and age.
    const float angle = w.get_float(move, "SwingAngle");
    w.event_parms(move, "SetPawnRotation", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("RadAngle"));
        if (!p || p->pk != PropKind::Float) throw VmError{"unexpected TdMove_Swing.SetPawnRotation ABI"};
        std::memcpy(args + p->offset, &angle, sizeof angle);
    });
}

void me_advance_swing(World& w, Object* pawn, const ActorShape& body, Object* move, float dt) {
    auto* volume = w.get_object(move, "Volume");
    if (w.is_live(volume)) {
        advance_me_swing(w, pawn, body, move, volume, dt);
    } else {
        w.set_object(move, "Volume", nullptr);
        w.event(move, "LetGo");
    }
}

void register_me_swing_natives(Vm& vm) {
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"TdGame.TdMove_Swing.GetPawnLocation", get_pawn_location},
        {"TdGame.TdMove_Swing.GetPawnAngle", get_pawn_angle},
        {"TdGame.TdMove_Swing.CanShimmy", can_shimmy_native},
        {"TdGame.TdMove_Swing.UpdateShimmy", update_shimmy_native},
        {"TdGame.TdMove_Swing.CheckForTargetVolume", check_for_target_volume},
    };
    for (const auto& e : entries)
        if (!vm.register_native(e.path, e.fn))
            throw std::runtime_error(std::string("missing ME declaration: ") + e.path);
}
}  // namespace amr
