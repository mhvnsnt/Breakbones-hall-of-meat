// GOG 41238 player natives. The reflected host layouts are not the PC offsets.
#include "field_row.h"
#include "me_world.h"
#include "me_ai.h"
#include "me_cover.h"
#include "me_matinee.h"
#include "me_navigation.h"
#include "me_trace.h"
#include "me_training.h"
#include "morph.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "actor_collision.h"
#include "animtree.h"
#include "audio_runtime.h"
#include "host_checks.h"
#include "kismet.h"
#include "linker.h"
#include "matinee.h"
#include "movement.h"
#include "particle_source.h"
#include "props.h"
#include "ue_math.h"

namespace amr {
void me_set_control_strength(World& w, Object* control, float strength, float blend) {
    // USkelControlBase::SetSkelControlStrength (PC 0x00d10650). A repeated request may only shorten a blend.
    strength = std::max(0.f, std::min(1.f, strength));
    blend = std::max(0.f, blend);
    enum { Target, Left, Now };
    static FieldRows<3> rows{{{{"StrengthTarget", PropKind::Float}, {"BlendTimeToGo", PropKind::Float}, {"ControlStrength", PropKind::Float}}}};
    const FieldView held(rows, w, control, head_focus_bind_slow);
    if (strength == held.number(Target) && blend >= held.number(Left)) return;
    held.set(Target, strength);
    held.set(Left, blend);
    if (!blend) held.set(Now, strength);
}
namespace {
Property* field(Struct* type, const char* name, PropKind kind) {
    auto* p = type ? type->find_prop(names().make(name)) : nullptr;
    if (!p || p->pk != kind)
        throw VmError{std::string("unexpected PC field: ") + name};
    return p;
}

struct Array {
    ScriptArray& values;
    Property* inner;
    int stride;

    Array(Object* owner, const char* name, PropKind kind, const FieldAt* cached = nullptr)
        : Array(owner, cached ? cached->prop : field(owner->cls, name, PropKind::Array)) {
        if (!inner || inner->pk != kind || stride <= 0 || values.num < 0 ||
            (values.num && !values.data)) throw VmError{std::string("invalid array: ") + name};
    }
    uint8_t* at(int i) const {
        return static_cast<uint8_t*>(values.data) + size_t(i) * stride;
    }
    void resize(int n) {
        array_resize(values, n, stride);
        if (values.num != n) throw VmError{"player array allocation failed"};
    }
private:
    Array(Object* owner, const Property* p)
        : values(*reinterpret_cast<ScriptArray*>(owner->props + p->offset)),
          inner(prop_inner(p)), stride(inner ? prop_element_stride(inner) : 0) {}
};

void init_moves(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto& world = *vm.world;
    Array classes(pawn, "MoveClasses", PropKind::Class);
    Array moves(pawn, "Moves", PropKind::Object);
    auto* base = vm.linker().find_class("TdGame.TdMove");
    if (!base || classes.stride != sizeof(Object*) || moves.stride != sizeof(Object*))
        vm.fail(&f, "incompatible TdPawn movement arrays");
    auto** types = static_cast<Object**>(classes.values.data);
    moves.resize(classes.values.num);
    auto** slots = static_cast<Object**>(moves.values.data);
    const bool bot = pawn->is_a(vm.linker().find_class("TdGame.TdBotPawn"));
    // 0x012bdfd0: the two wall-run directions use the same mutable move as
    // the generic wall-run. Slot 4 constructs it using MoveClasses[40].
    constexpr int right = 4, left = 5, shared = 40;
    for (int i = 0; i < classes.values.num; ++i) {
        if (!types[i]) {
            slots[i] = nullptr;
            continue;
        }
        if (i == left || i == shared) {
            slots[i] = slots[right];
            continue;
        }
        const int source = i == right ? shared : i;
        Object* type = source < classes.values.num ? types[source] : nullptr;
        if (!type || type->kind != ObjKind::Class || !class_is_a(static_cast<Class*>(type), base))
            vm.fail(&f, "invalid MoveClasses entry " + std::to_string(source));
        auto* move = world.new_subobject(static_cast<Class*>(type), pawn, nullptr,
            names().make(names().str(type->name) + "_" + std::to_string(i)));
        world.set_object(move, "PawnOwner", pawn);
        if (bot) world.set_object(move, "BotOwner", pawn);
        slots[i] = move;
        note_reference(pawn, move);
    }
}

void get_move(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    if (result) *result = vm.world->get_byte(pawn, "MovementState");
}

void is_in_move(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const auto move = vm.get_byte(f);
    vm.finish(f);
    const uint32_t match = move == vm.world->get_byte(pawn, "MovementState");
    if (result) std::memcpy(result, &match, sizeof match);
}

void sync_legs(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto* first = vm.world->get_object(pawn, "MasterSync1p");
    auto* third = vm.world->get_object(pawn, "MasterSync3p");
    if (!first || !third || first == third || first->package || third->package)
        vm.fail(&f, "missing private MasterSync nodes");
    Array src(first, "Groups", PropKind::Struct), dst(third, "Groups", PropKind::Struct);
    auto* group = prop_struct_type(dst.inner);
    if (!group || prop_struct_type(src.inner) != group || src.values.num < dst.values.num)
        vm.fail(&f, "incompatible MasterSync groups");
    // 0x012b9f80 copies the two shared values, not the node arrays or rates.
    auto* shared = field(group, "bUseSharedMasterControlNode", PropKind::Bool);
    auto* pos = field(group, "SharedMasterRelativePosition", PropKind::Float);
    auto* delta = field(group, "SharedMasterMoveDelta", PropKind::Float);
    for (int i = 0; i < dst.values.num; ++i) {
        if (!bool_get(shared, dst.at(i) + shared->offset)) continue;
        for (auto* p : {pos, delta})
            std::memcpy(dst.at(i) + p->offset, src.at(i) + p->offset, sizeof(float));
    }
}

template<bool with_shadow>
void set_owner_no_see(Vm& vm, Frame& f, Object* component, uint8_t*) {
    const bool hide = vm.get_bool(f);
    vm.finish(f);
    vm.world->set_bool(component, with_shadow ? "bOwnerNoSeeWithShadow" : "bOwnerNoSee", hide);
}

void play_in_editor(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // Both the host and Vita run cooked game packages, not a PIE session.
    const uint32_t editor = 0;
    if (result) std::memcpy(result, &editor, sizeof editor);
}

float length_squared(Vec3 v) {
    return v.x*v.x + v.y*v.y + v.z*v.z;
}

void set_root_offset(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    Vec3 offset;
    vm.get_struct(f, &offset, sizeof offset);
    float blend = std::max(0.f, vm.get_float(f));
    uint8_t space = vm.get_byte(f);
    if (!vm.last_parm_given()) space = 1;
    vm.finish(f);
    auto& w = *vm.world;
    // PC 0x012b2430: a zero offset fades the existing translation out.
    const float target = length_squared(offset) > .1f*.1f ? 1.f : 0.f;
    for (const char* name : {"RootControl1p", "RootControl3p"}) {
        auto* control = w.get_object(pawn, name);
        if (!control) continue;
        if (control->package) vm.fail(&f, "root offset would modify a template");
        if (target) {
            w.set_vec(control, "BoneTranslation", offset);
            w.set_byte(control, "BoneTranslationSpace", space);
        }
        me_set_control_strength(w, control, target, blend);
    }
}

int read_int(Object* o, const char* name) {
    int value;
    std::memcpy(&value, o->props + field(o->cls, name, PropKind::Int)->offset, sizeof value);
    return value;
}

void set_aim_profile(Vm& vm, Frame& f, Object* node, uint8_t*) {
    const Name requested = vm.get_name(f);
    vm.finish(f);
    auto& w = *vm.world;
    // 0x00cef790 searches the template when present, but writes the index
    // and invalidates the bone mapping only on the live node (0x00cf6330).
    auto* model = w.get_object(node, "TemplateNode");
    Array profiles(model ? model : node, "Profiles", PropKind::Struct);
    auto* name = field(prop_struct_type(profiles.inner), "ProfileName", PropKind::Name);
    for (int i = 0; i < profiles.values.num; ++i) {
        Name candidate;
        std::memcpy(&candidate, profiles.at(i) + name->offset, sizeof candidate);
        if (candidate != requested) continue;
        if (i == read_int(node, "CurrentProfileIndex")) return;
        if (node->package) vm.fail(&f, "aim profile would modify a template");
        auto* index = field(node->cls, "CurrentProfileIndex", PropKind::Int);
        std::memcpy(node->props + index->offset, &i, sizeof i);
        Array(node, "RequiredBones", PropKind::Byte).resize(0);
        Array(node, "BoneToAimCpnt", PropKind::Int).resize(0);
        // Graph-only startup has no decoded reference skeleton. Never
        // present a stale mapping as the bone indices of the new profile.
        return;
    }
}

void set_difficulty(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const int level = vm.get_int(f);
    vm.finish(f);
    if (level < 0 || level > 2) return;
    // 0x012b25c0 selects the same column in the six per-pawn settings.
    const bool chase = vm.world && vm.world->get_bool(pawn, "bChaseAI");
    const char* columns[] = {"Easy", "Medium", "Hard"};
    for (const char* key : {"ArmorBulletsHead", "ArmorBulletsBody", "ArmorBulletsLegs",
                            "ArmorMeleeHead", "ArmorMeleeBody", "ArmorMeleeLegs"}) {
        const auto settings = std::string(key) + (chase ? "Settings_CHASE" : "Settings");
        auto* table = field(pawn->cls, settings.c_str(), PropKind::Struct);
        auto* src = field(prop_struct_type(table), columns[level], PropKind::Float);
        auto* dest = field(pawn->cls, key, PropKind::Float);
        std::memcpy(pawn->props + dest->offset, pawn->props + table->offset + src->offset, sizeof(float));
    }
}

float mobility_multiplier(World& w, Object* pawn) {
    return std::clamp(1.f - w.get_float(pawn, "TaserDamageLevel") * .01f, 0.f, 1.f);
}

void mobility(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    const float value = mobility_multiplier(*vm.world, pawn);
    if (result) std::memcpy(result, &value, sizeof value);
}

void regenerate_health(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const float elapsed = w.get_float(pawn, "TimeSinceLastDamage") + dt;
    const float recovery = w.get_float(pawn, "TimeSinceLastTaserDamage") + dt;
    w.set_float(pawn, "TimeSinceLastDamage", elapsed);
    w.set_float(pawn, "TimeSinceLastTaserDamage", recovery);
    const auto health = read_int(pawn, "Health");
    const auto maximum = read_int(pawn, "MaxHealth");
    if (elapsed >= w.get_float(pawn, "RegenerateDelay") && health >= 0 && health < maximum) {
        float fraction = w.get_float(pawn, "HealthFrac") + dt*w.get_float(pawn, "RegenerateHealthPerSecond");
        // 0x012b195f sets MXCSR to 0x3f80 (round down) for this conversion.
        const int points = ue_trunc(std::floor(fraction));
        if (points > 0) {
            fraction -= float(points);
            const int updated = health + std::min(points, maximum - health);
            std::memcpy(pawn->props + field(pawn->cls, "Health", PropKind::Int)->offset, &updated, sizeof updated);
        }
        w.set_float(pawn, "HealthFrac", fraction);
    }
    auto decay = [&](const char* amount, const char* rate) {
        const auto previous = w.get_float(pawn, amount);
        if (previous > 0.f) w.set_float(pawn, amount, std::max(0.f, previous - dt*w.get_float(pawn, rate)));
    };
    decay("StunDamageLevel", "RegenerateFromStunPerSecond");
    if (recovery >= w.get_float(pawn, "TaserRegenerateDelay"))
        decay("TaserDamageLevel", "RegenerateFromTaserPerSecond");
}

void velocity_variables(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto velocity = w.get_vec(pawn, "Velocity");
    auto update = [&](const char* magnitude, const char* direction) {
        const double x = velocity.x, y = velocity.y, z = velocity.z;
        const auto magnitude_wide = std::sqrt((z*z+y*y)+x*x);
        const float speed = float(magnitude_wide);
        if (!(magnitude_wide > 1.e-8)) {
            w.set_float(pawn, magnitude, 0.f);
            w.set_vec(pawn, direction, {});
            return false;
        }
        w.set_float(pawn, magnitude, speed);
        const float scale = 1.f / speed;
        w.set_vec(pawn, direction, {velocity.x * scale, velocity.y * scale, velocity.z * scale});
        return true;
    };
    if (!update("VelocityMagnitude", "VelocityDir")) {
        w.set_float(pawn,"VelocityMagnitude2D",0);
        w.set_vec(pawn,"VelocityDir2D",{});
        return;
    }
    velocity.z = 0.f;
    update("VelocityMagnitude2D", "VelocityDir2D");
}

struct CurvePoint {
    float in, out;
};

float interpolate(const std::vector<CurvePoint>& points, float x) {
    if (x <= points.front().in) return points.front().out;
    for (size_t i = 1; i < points.size(); ++i) {
        const auto a = points[i-1], b = points[i];
        if (x < b.in) return a.out + (b.out - a.out) * ((x - a.in) / (b.in - a.in));
    }
    return points.back().out;
}

// FInterpCurve::Eval (00D4A1D0) on the x87: only the fraction and the result round to a float.
float interpolate_x87(const std::vector<CurvePoint>& points, float x) {
    if (x <= points.front().in) return points.front().out;
    for (size_t i = 1; i < points.size(); ++i) {
        const auto a = points[i-1], b = points[i];
        if (x < b.in) return float(a.out + (double(b.out) - a.out) * ((x - a.in) / (b.in - a.in)));
    }
    return points.back().out;
}

// The PC speed curves are linear. AccelCurve_* is transient, so reconstruct
// it on the private pawn, never on its class default or the shared template.
struct PawnCurve {
    ScriptArray* points;
    int stride, x, y, mode;

    PawnCurve(Object* pawn, const char* name) {
        auto* curve = field(pawn->cls, name, PropKind::Struct);
        auto* array = field(prop_struct_type(curve), "Points", PropKind::Array);
        points = reinterpret_cast<ScriptArray*>(pawn->props + curve->offset + array->offset);
        auto* inner = prop_inner(array);
        auto* type = prop_struct_type(inner);
        x = field(type, "InVal", PropKind::Float)->offset;
        y = field(type, "OutVal", PropKind::Float)->offset;
        mode = field(type, "InterpMode", PropKind::Byte)->offset;
        stride = prop_element_stride(inner);
        if (stride <= mode || stride < std::max(x,y) + 4 || points->num < 0 ||
            (points->num && !points->data)) throw VmError{"invalid pawn curve layout"};
    }

    uint8_t* at(int index) const {
        return static_cast<uint8_t*>(points->data) + size_t(index) * stride;
    }

    CurvePoint read(int index) const {
        auto* p = at(index);
        if (p[mode] != 0) throw VmError{"unsupported non-linear pawn speed curve"};
        CurvePoint point;
        std::memcpy(&point.in, p + x, sizeof(float));
        std::memcpy(&point.out, p + y, sizeof(float));
        return point;
    }

    void derive(const PawnCurve& speed) {
        // GOG 0x012c2db0: invert ten samples per source point, then
        // finite-difference speed at uniformly spaced velocity thresholds.
        constexpr int steps = 10;
        constexpr float dt = .5f / steps;
        if (speed.points->num < 2 || speed.points->num > std::numeric_limits<int>::max()/steps)
            throw VmError{"missing or invalid pawn speed curve"};
        std::vector<CurvePoint> source, inverse;
        for (int i = 0; i < speed.points->num; ++i) {
            const auto point = speed.read(i);
            if (!std::isfinite(point.in) || !std::isfinite(point.out) ||
                (i && (point.in <= source.back().in || point.out <= source.back().out)))
                throw VmError{"non-invertible pawn speed curve"};
            source.push_back(point);
        }
        const int samples = speed.points->num * steps;
        for (int i = 0; i <= samples; ++i) {
            const float t = float(i * double(source.back().in) / samples);
            const CurvePoint point{interpolate_x87(source, t), t};
            // FInterpCurve::AddPoint (00DE4980) puts a point before those of the same place.
            inverse.insert(std::lower_bound(inverse.begin(), inverse.end(), point.in,
                                            [](const CurvePoint& p, float in) { return p.in < in; }), point);
        }
        array_resize(*points, steps + 1, stride);
        if (points->num != steps + 1) throw VmError{"pawn curve allocation failed"};
        for (int i = 0; i <= steps; ++i) {
            const float v = float(i) * source.back().out / steps;
            const float t = interpolate(inverse, v);
            const float a = (interpolate(source, t + dt) - interpolate(source, t)) * (1.f / dt);
            std::memcpy(at(i) + x, &v, sizeof v);
            std::memcpy(at(i) + y, &a, sizeof a);
        }
    }

    float acceleration(float speed, bool limited) const {
        auto a = read(0);
        if (speed <= a.in) return a.out;
        for (int i = 1; i < points->num; ++i) {
            const auto b = read(i);
            if (speed < b.in) return a.out + (b.out - a.out) * ((speed - a.in) / (b.in - a.in));
            a = b;
        }
        return limited && speed > a.in ? a.in - speed : a.out;
    }
};

float ground_friction(World& w, Object* pawn) {
    auto* volume = w.get_object(pawn, "PhysicsVolume");
    if (!volume) volume = w.get_object(w.world_info(), "DefaultPhysicsVolume");
    return volume ? w.get_float(volume, "GroundFriction") : kDefaultGroundFriction;
}

float quantize(float value) {
    return .1f * std::floor(value * 10.f + .5f);
}

uint8_t equipment_type(World& w, Object* pawn);

Vec3 sprint_acceleration(World& w, Object* pawn, Vec3 dir, int turn, float dt) {
    const Vec3 v = w.get_vec(pawn, "Velocity");
    const float speed = float(std::sqrt(double(v.x)*v.x + double(v.y)*v.y));
    w.set_float(pawn, "SpeedSprintEnergy", std::max(0.f, speed - w.get_float(pawn, "SpeedMaxBaseVelocity")));
    const bool limited = equipment_type(w, pawn) == 1;
    PawnCurve curve(pawn, limited ? "AccelCurve_HeavyWeapon" : "AccelCurve_LightWeapon");
    if (!curve.points->num)
        curve.derive(PawnCurve(pawn, limited ? "SpeedCurve_HeavyWeapon" : "SpeedCurve_LightWeapon"));
    const float thrust = curve.acceleration(speed, limited);
    Vec3 acc{dir.x*thrust, dir.y*thrust, dir.z*thrust};
    // 0x012bd920 redirects horizontal velocity over at least one frame.
    if (w.get_byte(pawn, "Physics") != PHYS_Falling) {
        const float dx = dir.x*speed - v.x, dy = dir.y*speed - v.y;
        if (dx*dx + dy*dy >= 1.e-8f) {
            const float rate = std::min(w.get_float(pawn, "SpeedSprintVelocityAccelerationFactor"), 1.f/dt);
            acc.x += dx * rate;
            acc.y += dy * rate;
        }
        const float drag = .1f * ground_friction(w, pawn);
        acc.x += v.x*drag;
        acc.y += v.y*drag;
        acc.z += v.z*drag;
    }
    const float loss = w.get_float(pawn, "SpeedTurnDecelerationFactor") * std::fabs(float(turn)) / 32768.f;
    return {quantize(acc.x - v.x*loss), quantize(acc.y - v.y*loss), quantize(acc.z - v.z*loss)};
}

Vec3 player_acceleration(World& w, Object* pawn, float forward, float strafe, int turn,
                         float dt, bool sprint) {
    const auto rot = w.get_rot(pawn, "Rotation");
    float x[3], y[3], z[3];
    matrix_axes(rot.pitch, rot.yaw, rot.roll, x, y, z);
    Vec3 direction{forward*x[0] + strafe*y[0], forward*x[1] + strafe*y[1], forward*x[2] + strafe*y[2]};
    direction = me_safe_normal_zyx(direction);
    const auto nothing = [](float v) { return std::fabs(v) < 1.e-4f; };
    if (nothing(direction.x) && nothing(direction.y) && nothing(direction.z)) {
        w.set_float(pawn, "SpeedSprintEnergy", 0.f);
        return {};
    }
    if (sprint) return sprint_acceleration(w, pawn, direction, turn, dt);
    // 0x012b57f0. The order of the sums and the double of the energy are those of the PC.
    const Vec3 v = w.get_vec(pawn, "Velocity");
    auto dot = [](const float* axis, Vec3 v) { return (v.z*axis[2] + v.y*axis[1]) + v.x*axis[0]; };
    const float along = dot(x, direction);
    const float base = w.get_float(pawn, "SpeedMaxBaseVelocity");
    const float minimum = w.get_float(pawn, "SpeedMinBaseVelocity");
    float energy = w.get_float(pawn, "SpeedSprintEnergy");
    if (energy > 0.f) {
        const float alignment = std::clamp(along, 0.f, .9f);
        const double kept = detmath::pow_double(alignment, w.get_float(pawn, "SpeedEnergyDecelerationExponent"));
        energy = float(energy - (1. - kept) * (double(w.get_float(pawn, "GroundSpeed")) - base) /
                                    w.get_float(pawn, "SpeedEnergyDecelerationTime") * dt);
        if (!(energy >= 0.f)) energy = 0.f;
        w.set_float(pawn, "SpeedSprintEnergy", energy);
    }
    // Keep the minimum speed in the normalized direction; scale only
    // the remaining speed by stick deflection. Ground drag is absent in air.
    const float extra = (base - minimum) + energy;
    const float ax = along*minimum + extra*forward, ay = dot(y, direction)*minimum + extra*strafe;
    const float vx = dot(x, v), vy = dot(y, v);
    const float walk = w.get_float(pawn, "SpeedWalkVelocityAccelerationFactor");
    const float side = w.get_float(pawn, "SpeedStrafeVelocityAccelerationFactor");
    const bool falls = w.get_byte(pawn, "Physics") == PHYS_Falling;
    const float friction = falls ? 0.f : ground_friction(w, pawn);
    const float speed[] = {v.x, v.y, v.z};
    float acc[3];
    for (int i = 0; i < 3; ++i) {
        acc[i] = (y[i]*ay - y[i]*vy)*side + (x[i]*ax - x[i]*vx)*walk;
        if (!falls) acc[i] += speed[i]*friction*.1f;
        // The PC rounds the tenths to a float for y and z only.
        const double tenths = i ? double(acc[i]*10.f) : double(acc[i])*10.;
        acc[i] = float(std::floor(tenths + .5)) * .1f;
    }
    return {acc[0], acc[1], acc[2]};
}

template<bool sprint>
void movement_acceleration(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const float forward = vm.get_float(f);
    const float strafe = vm.get_float(f);
    const int turn = vm.get_int(f);
    const float dt = vm.get_float(f);
    vm.finish(f);
    if (sprint && !(dt > 0.f)) vm.fail(&f, "invalid sprint delta");
    // PlayerMove decides on sprint once, using the velocity before physics.
    const auto acc = player_acceleration(*vm.world, pawn, forward, strafe, turn, dt, sprint);
    if (result) std::memcpy(result, &acc, sizeof acc);
}

// ATdPlayerPawn::Update1pArms (0x012b48c0). The turn of a forearm between its bone and its roll bone, -1 to 1 for
// a quarter turn, puts a shape of the arms on: without it the skin narrows at the wrist.
void update_arms(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    enum { Mesh, HasMorph, Bones, Nodes };
    static FieldRows<4> pawn_fields{{{{"Mesh", PropKind::Object}, {"bHasMorphNodes", PropKind::Bool},
                                      {"BoneNames1p", PropKind::Array}, {"MorphNodeWeight1p", PropKind::Array}}}};
    static FieldRows<1> materials{{{{"Materials", PropKind::Array}}}};
    static FieldRows<1> weights_field{{{{"NodeWeight", PropKind::Float}}}};
    const FieldView player(pawn_fields, w, pawn, world_ticks_slow);
    auto* mesh = player.link(Mesh);
    auto* tree = mesh ? animtree_runtime(w, mesh) : nullptr;
    if (!tree) return;
    // The PC does nothing unless the first material is a constant instance, of the component or else of the mesh.
    Object* material = nullptr;
    if (Array own(mesh, "Materials", PropKind::Object, materials.of(w, mesh, world_ticks_slow)); own.values.num) std::memcpy(&material, own.at(0), sizeof material);
    if (!material && tree->mesh() && !tree->mesh()->materials.empty()) material = tree->mesh()->materials[0];
    if (!material) return;
    static const Linker* owner = nullptr;
    static uint64_t generation = 0;
    static const Class* constant = nullptr;
    if (world_ticks_slow || !constant || owner != &vm.linker() || generation != class_generation()) {
        owner = &vm.linker();
        generation = class_generation();
        constant = owner->find_class("Engine.MaterialInstanceConstant");
    }
    if (!material->is_a(constant)) return;
    // Then it gives the material ten numbers for the creases of the fingers. No program here reads them.
    if (!player.flag(HasMorph)) return;
    Array bones(pawn, "BoneNames1p", PropKind::Name, player.at ? player.at + Bones : nullptr);
    Array nodes(pawn, "MorphNodeWeight1p", PropKind::Object, player.at ? player.at + Nodes : nullptr);
    if (bones.values.num < 8 || nodes.values.num < 4) return;
    static const struct { int roll, node; Name arm; } arms[] = {
        {1, 0, names().make("RightForeArm")}, {7, 2, names().make("LeftForeArm")}};
    int indices[4] = {-1, -1, -1, -1};
    bool found = false;
    for (const auto& arm : arms) {
        Name roll;
        std::memcpy(&roll, bones.at(arm.roll), sizeof roll);
        found |= tree->find_bone_index(arm.arm, &indices[arm.node]);
        found |= tree->find_bone_index(roll, &indices[arm.node + 1]);
    }
    // No script or pose change between these reads. Share the basis and the common ancestors.
    AnimTreeRuntime::BoneMatrices matrices;
    const bool ready = found && tree->bone_matrices(matrices, !pose_chain_slow);
    if (ready) matrices.prepare(indices, 4);
    for (const auto& arm : arms) {
        Mat4 upper, roll;  // identity on a failed matrix read, as in bone_matrix
        if (ready) {
            matrices.get(indices[arm.node], upper);
            matrices.get(indices[arm.node + 1], roll);
        }
        const float turn = indices[arm.node + 1] < 0 ? 0.f : forearm_turn(upper, roll);
        const auto weights = forearm_weights(turn);
        for (int side = 0; side < 2; ++side) {
            Object* node;
            std::memcpy(&node, nodes.at(arm.node + side), sizeof node);
            if (!node) continue;
            const float weight = side ? weights.other : weights.one;
            const auto* at = weights_field.of(w, node, world_ticks_slow);
            const auto offset = at ? at->offset : field(node->cls, "NodeWeight", PropKind::Float)->offset;
            std::memcpy(node->props + offset, &weight, sizeof weight);
        }
    }
}

void update_player_navigation(Vm& vm, Frame& f, Object* manager, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    if (read_int(manager, "ShieldFormations") > 0) {
        Array teams(manager, "Teams", PropKind::Object);
        for (int i = 0; i < teams.values.num; ++i)
            me_update_shield_node(w, manager, static_cast<Object**>(teams.values.data)[i]);
    }
    auto* current = w.get_object(manager, "PlayerNavigationPoint");
    auto* cursor = w.get_object(manager, "CurrentNavPointToCheck");
    auto* head = w.get_object(w.world_info(), "NavigationPointList");
    const auto last = w.get_vec(manager, "LastSeenLocation");
    auto distance = [&](Object* node) {
        auto p = w.get_vec(node, "Location");
        return length_squared({p.x-last.x, p.y-last.y, p.z-last.z});
    };
    float best = current ? distance(current) : std::numeric_limits<float>::max();
    auto* closest = current;
    // The PC manager advances a rolling search, not a full sort (0x01246c30).
    for (int i = 0; i < 50; ++i) {
        if (!cursor) {
            cursor = head;
            if (!cursor) break;
            continue;
        }
        if (w.get_bool(cursor, "bCanBePlayerNavigationPoint")) {
            const float d = distance(cursor);
            if (d < best) { closest = cursor; best = d; }
        }
        cursor = w.get_object(cursor, "nextNavigationPoint");
    }
    w.set_object(manager, "CurrentNavPointToCheck", cursor);
    if (closest != current) {
        w.set_object(manager, "PlayerNavigationPoint", closest);
        const int zero = 0;
        std::memcpy(manager->props + field(manager->cls, "NumNotifiedAI", PropKind::Int)->offset,
                    &zero, sizeof zero);
    }
}

template<bool on_controller>
void set_view_target(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* target = vm.get_object(f);
    uint8_t transition[64]{};
    Property* params = nullptr;
    const auto* value = vm.get_ref(f, transition, &params);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pc = on_controller ? self : w.get_object(self, "PCOwner");
    auto* camera = on_controller ? w.get_object(pc, "PlayerCamera") : self;
    if (!pc) vm.fail(&f, "view target without camera owner");
    if (!target) target = pc;
    if (!camera) {
        w.set_object(pc, "ViewTarget", target);
        return;
    }
    auto* vt = field(camera->cls, "ViewTarget", PropKind::Struct);
    auto* type = prop_struct_type(vt);
    auto* actor = field(type, "Target", PropKind::Object);
    auto* current = camera->props + vt->offset;
    Object* previous;
    std::memcpy(&previous, current + actor->offset, sizeof previous);
    if (previous != target) {
        if (value && params && params->pk == PropKind::Struct) {
            auto* duration = field(prop_struct_type(params), "BlendTime", PropKind::Float);
            float seconds;
            std::memcpy(&seconds, value + duration->offset, sizeof seconds);
            if (seconds > 0.f) vm.fail(&f, "timed PC camera blend not implemented");
        }
        // ACamera::AssignViewTarget (0x00e70ba0) resets the lens and
        // notifies the new target before ending the previous view.
        store_reference(camera, vt->offset + actor->offset, target);
        auto* pov = field(type, "POV", PropKind::Struct);
        auto* fov = field(prop_struct_type(pov), "FOV", PropKind::Float);
        auto* aspect = field(type, "AspectRatio", PropKind::Float);
        const float lens = w.get_float(camera, "DefaultFOV");
        const float ratio = w.get_float(camera, "DefaultAspectRatio");
        std::memcpy(current + pov->offset + fov->offset, &lens, sizeof lens);
        std::memcpy(current + aspect->offset, &ratio, sizeof ratio);
        auto notify = [&](Object* object, const char* name) {
            if (!w.event_parms(object, name, [&](Function* fn, uint8_t* args) {
                    auto* owner = field(fn, "PC", PropKind::Object);
                    std::memcpy(args + owner->offset, &pc, sizeof pc);
                })) vm.fail(&f, std::string("failed camera callback: ") + name);
        };
        notify(target, "BecomeViewTarget");
        if (previous) notify(previous, "EndViewTarget");
    }
    auto* pending = field(camera->cls, "PendingViewTarget", PropKind::Struct);
    Object* none = nullptr;
    std::memcpy(camera->props + pending->offset + actor->offset, &none, sizeof none);
    w.set_object(pc, "ViewTarget", target);
}

template<bool extended>
void trace_for_blocking(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 end, start, extent;
    vm.get_struct(f, &end, sizeof end);
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t location[sizeof(Vec3)]{}, normal[sizeof(Vec3)]{};
    auto* out_location = extended ? vm.get_ref(f, location) : nullptr;
    auto* out_normal = extended ? vm.get_ref(f, normal) : nullptr;
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "blocking trace requires a pawn and level collision");
    SweepHit hit{};
    const bool blocked = me_movement_trace_for_blocking(w, pawn, end, start, extent, &hit);
    if (extended && blocked) {
        std::memcpy(out_location, &hit.location, sizeof hit.location);
        std::memcpy(out_normal, &hit.normal, sizeof hit.normal);
    }
    const uint32_t value = blocked;
    if (result) std::memcpy(result, &value, sizeof value);
}

void swan_neck_position(Vm& vm, Frame& f, Object* neck, uint8_t* result) {
    Rot3 frame{};
    vm.get_struct(f, &frame, sizeof frame);
    vm.finish(f);
    // 0x011b3a00 projects the forward reach on XY; the neck script
    // already computed the vertical drop independently of the forward axis.
    const auto reach = vm.world->get_vec(neck, "Translation");
    float forward[3];
    rot_to_vector(frame.pitch, frame.yaw, forward);
    const Vec3 offset{forward[0]*reach.x, forward[1]*reach.x, -reach.y};
    if (result) std::memcpy(result, &offset, sizeof offset);
}

Rot3 camera_angles(const Mat4& transform) {
    // The camera joints use a different Euler order from FRotator::Vector
    // (GOG 0x012b0670). At full roll, pitch is folded into yaw.
    const auto* m = transform.m;
    auto angle = [](float value) { return int32_t(std::nearbyint(value * 10430.378f)); };
    auto axis = [](float y, float x) {
        return std::abs(x) < 1.e-8f && std::abs(y) < 1.e-8f ? 0.f : detmath::atan2(y, x);
    };
    if (std::abs(m[9]) >= 1.f) {
        const int sign = m[9] > 0.f ? 1 : -1;
        return {0, sign * angle(axis(m[2], m[0])), sign * 16384};
    }
    return {angle(axis(-m[8], m[10])), angle(axis(m[1], m[5])), angle(detmath::asin(m[9]))};
}

void camera_animation(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    uint8_t location[sizeof(Vec3)]{}, rotation[sizeof(Rot3)]{};
    vm.get_ref(f, location);  // 0x012b5690 leaves the incoming location untouched.
    auto* out = vm.get_ref(f, rotation);
    vm.finish(f);
    auto& w = *vm.world;
    auto* component = field(pawn->cls, "Mesh1p", PropKind::Component);
    Object* mesh;
    std::memcpy(&mesh, pawn->props + component->offset, sizeof mesh);
    if (!mesh) return;
    auto* tree = animtree_runtime(w, mesh);
    auto joint = [&](const char* name) {
        BoneXform pose;
        if (!tree || !tree->bone_transform(names().make(name), 1, &pose.pos, &pose.rot))
            vm.fail(&f, std::string("missing camera joint: ") + name);
        return mat4_from_xform(pose);
    };
    const auto eye = joint("EyeJoint");
    const auto relative = mat4_mul(mat4_rigid_inverse(eye), joint("CameraJoint"));
    Rot3 angles = camera_angles(eye);
    bool add = false;
    const auto read = [&](Function* fn, const uint8_t* args) {
        if (!fn->return_prop || fn->return_prop->pk != PropKind::Bool)
            vm.fail(&f, "unexpected AddCameraDeltaAnimations result");
        add = bool_get(fn->return_prop, args + fn->return_prop->offset);
    };
    if (!w.event_parms(pawn, "AddCameraDeltaAnimations", {}, std::cref(read)))
        vm.fail(&f, "AddCameraDeltaAnimations failed");
    if (add) {
        const auto delta = camera_angles(relative);
        angles.pitch += delta.pitch;
        angles.yaw += delta.yaw;
        angles.roll += delta.roll;
    }
    std::memcpy(out, &angles, sizeof angles);
}

void flush_timeline(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    // 0x012c9d80 clears diagnostic history, not sequence playback positions.
    animtree_runtime(*vm.world, self)->reset_trace_clock();
}

void flush_weights(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    animtree_runtime(*vm.world, self)->clear_trace_weights();
}

Object* stop_slot(World& w, Object* node, float blend) {
    if (!node) return nullptr;
    if (node->package) throw VmError{"cannot stop a shared animation slot"};
    Array children(node, "Children", PropKind::Struct);
    auto* child = prop_struct_type(children.inner);
    const int index = read_int(node, "CustomChildIndex");
    Object* sequence = nullptr;
    if (index > 0 && index < children.values.num) {
        auto* anim = field(child, "Anim", PropKind::Object);
        std::memcpy(&sequence, children.at(index) + anim->offset, sizeof sequence);
        if (sequence && !sequence->is_a(w.linker().find_class("Engine.AnimNodeSequence"))) sequence = nullptr;
    }
    // 0x00cf3180 leaves inactive slots alone. For a partial blend, only
    // the weight still missing from the base child contributes to time.
    if (!w.get_bool(node, "bIsPlayingCustomAnim")) return sequence;
    if (!children.values.num) throw VmError{"active animation slot without children"};
    auto* weight = field(child, "Weight", PropKind::Float);
    float base;
    std::memcpy(&base, children.at(0) + weight->offset, sizeof base);
    blend *= 1.f - base;
    if (blend < 1.e-5f) blend = 0.f;
    Array targets(node, "TargetWeight", PropKind::Float);
    targets.resize(children.values.num);
    for (int i = 0; i < children.values.num; ++i) {
        const float target = i == 0 ? 1.f : 0.f;
        std::memcpy(targets.at(i), &target, sizeof target);
        if (!blend) std::memcpy(children.at(i) + weight->offset, &target, sizeof target);
    }
    w.set_bool(node, "bIsPlayingCustomAnim", false);
    w.set_float(node, "BlendTimeToGo", blend);
    const int target = 0;
    std::memcpy(node->props + field(node->cls, "TargetChildIndex", PropKind::Int)->offset, &target, sizeof target);
    auto* tree = animtree_runtime_for_object(w, node);
    if (tree && tree->valid() && !tree->set_active_child(node, 0, blend))
        throw VmError{"missing active slot in pose graph"};
    return sequence;
}

constexpr struct { const char* first; const char* third; } custom_slots[] = {
    {"CustomCannedNode1p", "CustomCannedNode3p"},
    {"CustomCannedUpperBodyNode1p", "CustomCannedUpperBodyNode3p"},
    {"CustomFullBodyNode1p", "CustomFullBodyNode3p"},
    {"CustomFullBodyDirNode1p", "CustomFullBodyDirNode3p"},
    {"CustomUpperBodyNode1p", "CustomUpperBodyNode3p"},
    {"CustomLowerBodyNode1p", "CustomLowerBodyNode3p"},
    {"CustomCameraNode", nullptr},
    {"CustomWeaponNode1p", "CustomWeaponNode3p"},
    {nullptr, "CustomFaceNode"},
};

void stop_custom(Vm& vm, Frame& f, Object* pawn, uint8_t type, float blend) {
    auto& w = *vm.world;
    // TdPawn 0x012bab30: stop both views, but notify the current move
    // once, preferring the first-person sequence when both are present.
    if (type >= std::size(custom_slots)) return;
    const auto& slot = custom_slots[type];
    auto* first = slot.first ? stop_slot(w, w.get_object(pawn, slot.first), blend) : nullptr;
    auto* third = slot.third ? stop_slot(w, w.get_object(pawn, slot.third), blend) : nullptr;
    auto* sequence = first ? first : third;
    if (!sequence) return;
    Array moves(pawn, "Moves", PropKind::Object);
    const int index = w.get_byte(pawn, "MovementState");
    if (index >= moves.values.num) vm.fail(&f, "missing current move for animation stop");
    Object* move;
    std::memcpy(&move, moves.at(index), sizeof move);
    if (!move || w.get_name(move, "CurrentCustomAnimName") != w.get_name(sequence, "AnimSeqName")) return;
    if (!w.event_parms(move, "OnAnimationStopped", [&](Function* fn, uint8_t* args) {
            auto* seq = field(fn, "SeqNode", PropKind::Object);
            std::memcpy(args + seq->offset, &sequence, sizeof sequence);
        }, {})) vm.fail(&f, "OnAnimationStopped failed");
}

void stop_custom_anim(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const auto type = vm.get_byte(f);
    const float blend = vm.get_float(f);
    vm.finish(f);
    stop_custom(vm, f, pawn, type, blend);
}

// 0x012b2370: StopCustomAnim for each kind in turn, but not for the lower body. The move hears of each one.
void stop_all_custom_animations(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const float blend = vm.get_float(f);
    vm.finish(f);
    for (const uint8_t type : {0, 1, 2, 3, 4, 6, 7, 8}) stop_custom(vm, f, pawn, type, blend);
}

template<bool Skip>
void cutscene(Vm& vm, Frame& f, Object* controller, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    uint32_t value = 0;
    if (w.get_bool(controller, "bCinematicMode") && w.kismet() && w.kismet()->matinee()) {
        bool enabled = false;
        if (!w.event_parms(controller, "IsCutsceneSkippable", {}, [&](Function* fn, const uint8_t* args) {
                if (!fn->return_prop || fn->return_prop->pk != PropKind::Bool)
                    vm.fail(&f, "unexpected IsCutsceneSkippable result");
                enabled = bool_get(fn->return_prop, args + fn->return_prop->offset);
            })) vm.fail(&f, "IsCutsceneSkippable failed");
        bool seeked = false;
        if (enabled) value = w.kismet()->matinee()->skippable_cutscenes(Skip, &seeked);
        // PC 0x011c3910 then fades every sound of the controller, so the dialogue that Kismet
        // plays next to the cutscene ends with its subtitles. What the seek starts comes later.
        if (seeked)
            if (auto* audio = audio_instance(vm)) audio->stop_controller_sounds(controller, {}, .5f);
    }
    if (result) std::memcpy(result, &value, sizeof value);
}

void begin_anim_control(Vm& vm, Frame& f, Object*, uint8_t*) {
    // TdPlayerPawn has an array of animation sets here, unlike Pawn's
    // InterpGroup parameter. The script installs them in Mesh1p/Mesh3p.
    // MeMatineeCast::pose_player writes the clip in the slots of her trees.
    uint8_t scratch[sizeof(ScriptArray)]{};
    Property* array = nullptr;
    vm.get_ref(f, scratch, &array);
    if (array) prop_destroy(array, scratch);
    vm.finish(f);
}

void finish_anim_control(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    // The script restores physics, input and animation sets.
    vm.finish(f);
    for (const char* mesh : {"Mesh1p", "Mesh3p"})
        if (auto* tree = animtree_runtime(*vm.world, vm.world->get_object(pawn, mesh))) tree->scene_over();
    if (vm.me_state && vm.me_state->matinee_cast) vm.me_state->matinee_cast->end_player();
}

void all_anim_nodes(Vm& vm, Frame& f, Object* component, uint8_t*) {
    Object* filter = vm.get_object(f);
    uint8_t scratch[sizeof(Object*)]{};
    auto* out = vm.get_ref(f, scratch);
    vm.finish(f);
    auto* node = vm.linker().find_class("Engine.AnimNode");
    auto* base = filter && filter->kind == ObjKind::Class ? static_cast<Class*>(filter) : node;
    if (!base || !class_is_a(base, node)) vm.fail(&f, "expected AnimNode class");
    // CacheAnimNodes runs before the first pose. The iterator must not
    // include SkelControls even when the caller passes no class filter.
    auto* tree = animtree_runtime(*vm.world, component);
    const bool ready = tree && tree->graph_ready();
    size_t next = 0;
    vm.iterate(f, [&] {
        while (ready && next < tree->nodes().size()) {
            auto* n = tree->nodes()[next++];
            if (!n->is_a(base)) continue;
            std::memcpy(out, &n, sizeof n);
            return true;
        }
        return false;
    });
}

uint8_t equipment_type(World& w, Object* pawn) {
    auto* item = w.get_object(pawn, "MyWeapon");
    return item ? w.get_byte(item, "WeaponType") : 0;
}

void get_equipment_type(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    if (result) *result = equipment_type(*vm.world, pawn);
}

void walking_state(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto state = w.get_byte(pawn, "OverrideWalkingState");
    if (state == 6) {  // WAS_None: use horizontal speed and the pawn's thresholds.
        const auto v = w.get_vec(pawn, "Velocity");
        const auto speed = detmath::sqrt(v.x*v.x + v.y*v.y);
        state = 0;
        for (auto* threshold : {"SneakVelocity", "WalkVelocity", "JogVelocity", "RunVelocity", "SprintVelocity"}) {
            if (speed < w.get_float(pawn, threshold)) break;
            ++state;
        }
        if (equipment_type(w, pawn) == 1) {
            if (state == 1) state = 2;
            if (state == 5) state = 4;
        }
    }
    w.set_byte(pawn, "CurrentWalkingState", state);
}

void set_material_scalar(Object* instance, Name key, float value) {
    Array scalars(instance, "ScalarParameterValues", PropKind::Struct);
    auto* type = prop_struct_type(scalars.inner);
    auto* name = field(type, "ParameterName", PropKind::Name);
    auto* amount = field(type, "ParameterValue", PropKind::Float);
    int i = 0;
    for (; i < scalars.values.num; ++i) {
        Name current;
        std::memcpy(&current, scalars.at(i) + name->offset, sizeof current);
        if (current == key) break;
    }
    if (i == scalars.values.num) {
        scalars.resize(i + 1);
        std::memcpy(scalars.at(i) + name->offset, &key, sizeof key);
    }
    std::memcpy(scalars.at(i) + amount->offset, &value, sizeof value);
}

// 0x01267330.
void step_hud_fade(Vm& vm, Object* hud, float dt, float real) {
    auto& w = *vm.world;
    auto* effect = w.get_object(hud, "FadeEffect");
    if (!effect || !w.get_bool(effect, "bShowInGame")) return;
    const bool in = w.get_bool(hud, "bIsFadingIn");
    const float previous = w.get_float(hud, "FadeAmount");
    if (!in && previous <= 0.f) return;
    const float delta = std::min(.066f, w.get_bool(hud, "bUseRealTimeFade") ? real : dt);
    const char* duration = in ? "FadeInTime" : "FadeOutTime";
    const float seconds = w.get_float(hud, duration);
    const float step = seconds > 0.f ? delta / seconds : 1.f;
    const auto t = std::clamp(previous + (in ? step : -step), 0.f, 1.f);
    w.set_float(hud, "FadeAmount", t);
    if ((in && t == 1.f) || (!in && t == 0.f)) {
        if (in) w.set_bool(effect, "bShowInGame", false);
        auto* defaults = vm.linker().find_class("TdGame.TdHUD")->cdo;
        w.set_float(hud, duration, w.get_float(defaults, duration));
        const float latent = w.get_float(hud, "LatentFadeIn");
        const bool reverse = !in && latent > 0.f;
        auto* callback = field(hud->cls, reverse ? "__OnMaxFade__Delegate" : "__OnDoneFade__Delegate",
                               PropKind::Delegate);
        ScriptDelegate d;
        std::memcpy(&d, hud->props + callback->offset, sizeof d);
        if (d.object && !d.function.none()) {
            w.event(d.object, names().str(d.function).c_str());
            prop_destroy(callback, hud->props + callback->offset);
        }
        if (reverse) {
            w.set_bool(hud, "bIsFadingIn", true);
            w.set_float(hud, "FadeInTime", std::max(.0166f, latent));
            w.set_float(hud, "FadeOutTime", 0.f);
            w.set_float(hud, "LatentFadeIn", 0.f);
        }
        if (in) return;
    }
    auto* instance = w.get_object(hud, "FadeEffectMaterialInstance");
    if (!instance || instance->package) throw VmError{"missing private HUD fade material"};
    // A cubic with zero tangents.
    set_material_scalar(instance, names().make("FadeInAmount"), t*t*(3.f - 2.f*t));
}

void hud_post_process(Vm& vm, Frame& f, Object* hud, uint8_t*) {
    const float dt = vm.get_float(f);
    const float real = vm.get_float(f);
    vm.finish(f);
    step_hud_fade(vm, hud, dt, real);
}

// 0x012b4f10: two hand sweeps, offset to either side of the body. The
// velocity projection extends the reach when running towards a wall. They ask
// what a move would (0x011f3f40 with 0x22c6), and a hand does not rest on a BlockingVolume.
uint8_t wall_contact(World& w, Object* pawn) {
    if (w.get_byte(pawn, "WeaponAnimState") == 3 || read_int(pawn, "Health") < 1 ||
        !w.get_object(pawn, "Controller")) return 0;
    const auto facing = w.get_rot(pawn, "Rotation"), look = w.get_rot(w.get_object(pawn, "Controller"), "Rotation");
    float dir[3], view[3];
    rot_to_vector(facing.pitch, facing.yaw, dir);
    rot_to_vector(look.pitch, look.yaw, view);
    const float apart = std::min(0.f, view[2]) * -15.f;  // as she looks down each hand rests further out
    auto dot = [&](Vec3 v) { return dir[0]*v.x + dir[1]*v.y + dir[2]*v.z; };
    const float reach = std::max(40.f, dot(w.get_vec(pawn, "Velocity")) * .7f * .4f);
    auto origin = w.get_vec(pawn, "Location");
    origin.z += w.get_byte(pawn, "MovementState") == 15 ? 26.f : 68.f;
    Vec3 normal{};
    // Both hands, no script between them: one look for the walls and the movers near her.
    const uint64_t batch = collision_world()->next_probe_batch();
    me_trace::WalkBlockers movers;
    auto hand = [&](float side, const char* field_name) {
        Vec3 start{origin.x - side*dir[1], origin.y + side*dir[0], origin.z};
        Vec3 end{start.x + dir[0]*reach, start.y + dir[1]*reach, start.z + dir[2]*reach};
        SweepHit hit;
        if (!me_trace::movement_hit(w, pawn, start, end, {2,2,5}, 0x26c6, hit, true, true, SweepContact::Any, batch, &movers,
                                    batch != 0) || hit.source == CollisionSource::Brush || dot(hit.normal) >= -.5f)
            return false;
        const float out = side > 0.f ? apart : -apart;
        w.set_vec(pawn, field_name, {hit.location.x - dir[1]*out, hit.location.y + dir[0]*out, hit.location.z});
        normal = hit.normal;
        return true;
    };
    const bool right = hand(14.f, "AgainstWallRightHand");
    const bool left = hand(-14.f, "AgainstWallLeftHand");
    if (!left && !right) return 0;
    normal.z += .1f;
    const float scale = 1.f / detmath::sqrt(length_squared(normal));
    w.set_vec(pawn, "AgainstWallNormal", {normal.x*scale, normal.y*scale, normal.z*scale});
    if ((left && right) || equipment_type(w, pawn) == 1) return 1;
    return left ? 2 : 3;
}

void check_wall(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    const auto state = wall_contact(*vm.world, pawn);
    if (result) *result = state;
}

void update_wall(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    const auto contact = wall_contact(w, pawn);
    if (!contact) {
        if (w.get_byte(pawn, "MovementState") != 1) return;
        Array moves(pawn, "Moves", PropKind::Object);
        auto* walking = moves.values.num > 1 ? static_cast<Object**>(moves.values.data)[1] : nullptr;
        auto* base = vm.linker().find_class("TdGame.TdMove");
        if (!walking || !base || !base->cdo) vm.fail(&f, "missing walking look constraints");
        for (const char* name : {"MinLookConstraint", "MaxLookConstraint"})
            w.set_rot(walking, name, w.get_rot(base->cdo, name));
        return;
    }
    w.set_byte(pawn, "AgainstWallState", contact);
    w.set_timer(pawn, .15f, false, names().make("StopAgainstWall"), pawn);
    w.set_bool(pawn, "bConstrainLook", true);
    auto low = w.get_rot(pawn, "MinLookConstraint");
    auto high = w.get_rot(pawn, "MaxLookConstraint");
    low.pitch = -5000;
    high.pitch = 32768;
    w.set_rot(pawn, "MinLookConstraint", low);
    w.set_rot(pawn, "MaxLookConstraint", high);
    // 012BD8D3: no sight stays zoomed with her hands on a wall.
    auto* controller = w.get_object(pawn, "Controller");
    auto* weapon = w.get_object(pawn, "MyWeapon");
    auto* players = vm.linker().find_class("TdGame.TdPlayerController");
    if (weapon && w.get_bool(weapon, "bCanZoom") && players && controller->is_a(players)) w.event(controller, "UnZoom");
}

void local_enemies(Vm& vm, Frame& f, Object* pc, uint8_t*) {
    uint8_t scratch[sizeof(Object*)]{};
    auto* out = vm.get_ref(f, scratch);
    vm.finish(f);
    Array list(pc, "LocalEnemies", PropKind::Struct);
    const auto* enemy = field(prop_struct_type(list.inner), "Enemy", PropKind::Object);
    const int count = list.values.num;
    int i = 0;
    vm.iterate(f, [&] {
        Object* other = nullptr;
        while (i < count && i < list.values.num) {
            std::memcpy(&other, list.at(i++) + enemy->offset, sizeof other);
            if (vm.world->is_live(other)) break;
            other = nullptr;
        }
        if (out) std::memcpy(out, &other, sizeof other);
        return other != nullptr;
    });
}

void maintain_enemies(Vm& vm, Frame& f, Object* pc, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* own = w.get_object(pc, "Pawn");
    auto* td = vm.linker().find_class("TdGame.TdPawn");
    if (!td) vm.fail(&f, "missing TdPawn class");
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    Array list(pc, "LocalEnemies", PropKind::Struct);
    auto* type = prop_struct_type(list.inner);
    auto* enemy = field(type, "Enemy", PropKind::Object);
    auto* visible = field(type, "bVisible", PropKind::Bool);
    auto* cursor = field(pc->cls, "NextLocalEnemyToCheckLOS", PropKind::Int);
    int next = read_int(pc, "NextLocalEnemyToCheckLOS");
    auto target = [&](int i) {
        Object* a;
        std::memcpy(&a, list.at(i) + enemy->offset, sizeof a);
        return a;
    };
    auto recent = [&](Object* a, float limit) {
        return now - w.get_float(a, "LastRenderTime") < limit;
    };
    auto eligible = [&](Object* a) {
        return own && a != own && w.is_live(a) && read_int(a, "Health") > 0 &&
               w.get_object(a, "Controller") && recent(a, 1.f);
    };
    // 0x011c35c0: preserve per-entry visibility and network time across
    // ticks. Insert newcomers at the cursor, then test just one pawn.
    for (int i = 0; i < list.values.num;) {
        if (eligible(target(i))) { ++i; continue; }
        const int last = list.values.num - 1;
        std::memmove(list.at(i), list.at(i+1), size_t(last-i) * list.stride);
        list.resize(last);
        if (i < next) --next;
    }
    size_t index = 0;
    while (auto* actor = w.next_actor_of_class(td, &index)) {
        if (!eligible(actor)) continue;
        int i = 0;
        while (i < list.values.num && target(i) != actor) ++i;
        if (i != list.values.num) continue;
        if (next < 0 || next >= i) next = 0;
        list.resize(i + 1);
        std::memmove(list.at(next+1), list.at(next), size_t(i-next) * list.stride);
        std::memset(list.at(next), 0, list.stride);
        std::memcpy(list.at(next) + enemy->offset, &actor, sizeof actor);
        note_reference(pc, actor);
    }
    if (list.values.num) {
        if (next < 0 || next >= list.values.num) next = 0;
        auto* other = target(next);
        bool seen = false;
        if (recent(other, .2f)) {
            auto* camera = w.get_object(pc, "PlayerCamera");
            if (!camera) vm.fail(&f, "no local camera for visibility query");
            auto* vt = field(camera->cls, "ViewTarget", PropKind::Struct);
            auto* pov = field(prop_struct_type(vt), "POV", PropKind::Struct);
            auto* loc = field(prop_struct_type(pov), "Location", PropKind::Struct);
            auto* origin = camera->props + vt->offset + pov->offset + loc->offset;
            if (!w.event_parms(pc, "LineOfSightTo", [&](Function* fn, uint8_t* args) {
                    std::memcpy(args + field(fn, "Other", PropKind::Object)->offset, &other, sizeof other);
                    std::memcpy(args + field(fn, "chkLocation", PropKind::Struct)->offset, origin, sizeof(Vec3));
                }, [&](Function* fn, const uint8_t* args) {
                    seen = bool_get(fn->return_prop, args + fn->return_prop->offset);
                }, true)) vm.fail(&f, "local visibility query failed");
        }
        bool_set(visible, list.at(next) + visible->offset, seen);
        next = (next + 1) % list.values.num;
    }
    std::memcpy(pc->props + cursor->offset, &next, sizeof next);
}

// PC 0x011c2dc0. The comparison against range uses the weighted
// alignment. Distance contributes to the score. The actual move checks
// reach separately when the attack makes contact.
float target_score(Vec3 delta, const float forward[3], float range) {
    const float squared = delta.z * delta.z + delta.y * delta.y + delta.x * delta.x;
    if (!(squared >= 1.e-8f)) return 0.f;
    const float length = detmath::sqrt(squared);
    const float inv = 1.f / length;
    const float dot = (delta.z * inv) * forward[2] + (delta.y * inv) * forward[1] +
                      (delta.x * inv) * forward[0];
    const float aim = .8f * dot;
    if (!(aim > 0.f && aim <= range)) return 0.f;
    return aim + (range - length) / range * (1.f - .8f);
}

Object* best_local_target(World& w, Object* controller, float range, bool from_camera) {
    if (!controller || !(range > 0.f)) return nullptr;
    auto* pawn = w.get_object(controller, "Pawn");
    if (!pawn || !w.is_live(pawn)) return nullptr;
    Array list(controller, "LocalEnemies", PropKind::Struct);
    if (!list.values.num) return nullptr;

    // GetMeleeTarget uses the pawn transform, GetAATarget the camera.
    PlayerCameraPOV view;
    if (from_camera) view = me_player_view(w, controller);
    else {
        view.location = w.get_vec(pawn, "Location");
        view.rotation = w.get_rot(pawn, "Rotation");
    }
    float forward[3];
    rot_to_vector(view.rotation.pitch, view.rotation.yaw, forward);
    auto* type = prop_struct_type(list.inner);
    auto* enemy = field(type, "Enemy", PropKind::Object);
    auto* visible = field(type, "bVisible", PropKind::Bool);
    Object* best = nullptr;
    float high = 0.f;
    for (int i = 0; i < list.values.num; ++i) {
        const auto* row = list.at(i);
        if (!bool_get(visible, row + visible->offset)) continue;
        Object* other = nullptr;
        std::memcpy(&other, row + enemy->offset, sizeof other);
        if (!other || !w.is_live(other)) continue;
        const Vec3 at = w.get_vec(other, "Location");
        const Vec3 delta{at.x-view.location.x, at.y-view.location.y, at.z-view.location.z};
        const float score = target_score(delta, forward, range);
        if (score > high) {
            high = score;
            best = other;
        }
    }
    return best;
}

template <bool FromCamera>
void get_player_target(Vm& vm, Frame& f, Object* pc, uint8_t* result) {
    const float range = vm.get_float(f);
    vm.finish(f);
    auto* target = best_local_target(*vm.world, pc, range, FromCamera);
    if (result) put_object(result, target);
}

// ---- SP01 bot combat natives. The reflected host layouts are not the PC
// offsets; the semantics below come from MirrorsEdge.exe (GOG 41238):
//   0x012362e0 GetMaxCombatDistance, 0x01232f40 its _Internal twin,
//   0x01236890 GetPreferredCombatDistance, 0x01233490 its _Internal twin,
//   0x01236340 ClassifyAIFiringRange, 0x01236380 SetAIFiringState,
//   0x011ee3e0 TdAIController::PostSuperTick enemy vector maintenance.

// The weapon asks the pawn that owns it if he chases her: 011F3660, 0120C890, 0120C8C0, 0120C8F0, 0120C920, 0120C950.
namespace range {
namespace gun {
enum { Owner, Max, MaxChase, Preferred, PreferredChase, Count };
FieldRows<Count> rows{{{{"Owner", PropKind::Object}, {"CombatRange_Max", PropKind::Float}, {"CombatRange_Max_CHASE", PropKind::Float},
    {"CombatRange_Preferred", PropKind::Float}, {"CombatRange_Preferred_CHASE", PropKind::Float}}}};
}
namespace guard {
enum { Temporary, TemporaryRange, ForceMax, ForcedMax, ForcePreferred, ForcedPreferred, Weapon, Walking, Chase, Count };
FieldRows<Count> rows{{{{"bUseTemporaryCombatRange", PropKind::Bool}, {"TemporaryCombatRange", PropKind::Float},
    {"bForceCombatRange_Max", PropKind::Bool}, {"ForcedCombatRange_Max", PropKind::Float},
    {"bForceCombatRange_Preferred", PropKind::Bool}, {"ForcedCombatRange_Preferred", PropKind::Float},
    {"MyWeapon", PropKind::Object}, {"bIsWalking", PropKind::Bool}, {"bChaseAI", PropKind::Bool}}}};
}
namespace brain {
enum { Pawn, Action, Aggression, Least, Most, Preferred, Count };
FieldRows<Count> rows{{{{"myPawn", PropKind::Object}, {"CurrentAdvanceAction", PropKind::Byte}, {"AggressionLevel", PropKind::Byte},
    {"fMinCombatDistance", PropKind::Float}, {"fMaxCombatDistance", PropKind::Float}, {"fPreferredCombatDistance", PropKind::Float}}}};
}
}  // namespace range

bool weapon_chases(World& w, Object* weapon) {
    auto* owner = FieldView(range::gun::rows, w, weapon, guard_ticks_slow).link(range::gun::Owner);
    return owner && owner->is_a(w.linker().find_class("TdGame.TdBotPawn")) && FieldView(range::guard::rows, w, owner, guard_ticks_slow).flag(range::guard::Chase);
}

float weapon_combat_range(World& w, Object* weapon, bool preferred) {
    const bool chase = weapon_chases(w, weapon);
    const FieldView gun(range::gun::rows, w, weapon, guard_ticks_slow);
    if (preferred) return gun.number(chase ? range::gun::PreferredChase : range::gun::Preferred);
    return gun.number(chase ? range::gun::MaxChase : range::gun::Max);
}

constexpr float kDefaultCombatDistance = 500.f;   // _DAT_01adcebc
constexpr float kNearDistanceSquared = 240000.f;  // _DAT_01cb5e70

float combat_distance(World& w, Object* pawn, bool preferred, bool internal) {
    namespace rg = range::guard;
    const FieldView guard(rg::rows, w, pawn, guard_ticks_slow);
    if (!internal && guard.flag(rg::Temporary)) return guard.number(rg::TemporaryRange);
    if (guard.flag(preferred ? rg::ForcePreferred : rg::ForceMax)) return guard.number(preferred ? rg::ForcedPreferred : rg::ForcedMax);
    if (Object* weapon = guard.link(rg::Weapon)) return weapon_combat_range(w, weapon, preferred);
    return kDefaultCombatDistance;
}

void get_max_combat_distance(Vm& vm, Frame& f, Object* pawn, uint8_t* result, bool internal) {
    vm.finish(f);
    const float distance = combat_distance(*vm.world, pawn, false, internal);
    if (result) std::memcpy(result, &distance, sizeof distance);
}

void get_max_combat_distance_public(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    get_max_combat_distance(vm, f, pawn, result, false);
}

void get_max_combat_distance_internal(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    get_max_combat_distance(vm, f, pawn, result, true);
}

void get_preferred_combat_distance(Vm& vm, Frame& f, Object* pawn, uint8_t* result, bool internal) {
    vm.finish(f);
    const float distance = combat_distance(*vm.world, pawn, true, internal);
    if (result) std::memcpy(result, &distance, sizeof distance);
}

void get_preferred_combat_distance_public(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    get_preferred_combat_distance(vm, f, pawn, result, false);
}

void get_preferred_combat_distance_internal(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    get_preferred_combat_distance(vm, f, pawn, result, true);
}

void get_min_combat_distance(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    // 0x01236dc0: the least range of the weapon, but never past the distance that he prefers.
    float distance = kDefaultCombatDistance;
    Object* weapon = w.get_object(pawn, "Weapon") ? w.get_object(pawn, "MyWeapon") : nullptr;
    if (w.get_bool(pawn, "bUseTemporaryCombatRange")) distance = w.get_float(pawn, "TemporaryCombatRange");
    else if (weapon) distance = std::min(w.get_float(weapon, "CombatRange_Min"), combat_distance(w, pawn, true, false));
    if (result) std::memcpy(result, &distance, sizeof distance);
}

// 0x01236340: AIFiringRange for a squared distance — beyond the weapon's
// (chase-aware) maximum is Far(2), inside sqrt(240000) is Near(0), else
// Combat(1).
uint8_t classify_firing_range(World& w, Object* pawn, float distance_squared) {
    float range = kDefaultCombatDistance;
    if (Object* weapon = w.get_object(pawn, "MyWeapon")) range = weapon_combat_range(w, weapon, false);
    if (range * range < distance_squared) return 2;
    if (distance_squared < kNearDistanceSquared) return 0;
    return 1;
}

void classify_ai_firing_range(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const float distance_squared = vm.get_float(f);
    vm.finish(f);
    const uint8_t range = classify_firing_range(*vm.world, pawn, distance_squared);
    if (result) *result = range;
}

// 0x01236380: only the aimed mood (0) is accepted, and only when something
// changed. The burst timing tables of the weapon for the new range are
// copied onto the pawn; the mood is then stored as aimed. A guard without a
// weapon is judged later: a range stored now would hide the change.
void set_ai_firing_state(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const uint8_t mood = vm.get_byte(f);
    const float distance_squared = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    Object* weapon = w.get_object(pawn, "Weapon") ? w.get_object(pawn, "MyWeapon") : nullptr;
    if (!weapon) return;
    const uint8_t range = classify_firing_range(w, pawn, distance_squared);
    if (w.get_byte(pawn, "FiringMood") == mood && w.get_byte(pawn, "FiringRange") == range) return;
    if (mood != 0) return;
    const bool chase = weapon_chases(w, weapon);
    const char* table = range == 0 ? "AimedBurst_Near" : range == 1 ? "AimedBurst_Mid" : "AimedBurst_Far";
    std::string name(table);
    if (chase) name += "_CHASE";
    auto* burst = field(weapon->cls, name.c_str(), PropKind::Struct);
    // AIBurstInfo layout: int BurstMin, int BurstMax, float DelayMin,
    // float DelayMax (16 bytes, PC 0x0120c8f0/920/950 element order).
    if (burst->elem_size != 16) vm.fail(&f, "unexpected AIBurstInfo layout");
    const uint8_t* src = weapon->props + burst->offset;
    auto store = [&](const char* key, int at) {
        auto* dest = field(pawn->cls, key, at < 8 ? PropKind::Int : PropKind::Float);
        std::memcpy(pawn->props + dest->offset, src + at, 4);
    };
    store("CurrentBurstMin", 0);
    store("CurrentBurstMax", 4);
    store("BurstDelayMin", 8);
    store("BurstDelayMax", 12);
    w.set_byte(pawn, "FiringMood", 0);
    w.set_byte(pawn, "FiringRange", range);
}

void get_firing_range(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    const uint8_t range = vm.world->get_byte(pawn, "FiringRange");
    if (result) *result = range;
}

// PC 0x01233500: 1 (crouched) and 2 (melee) of the AI animation controller are
// the same in EPose, everything else is standing.
void get_current_pose(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* animation = w.get_object(pawn, "myAnimationController");
    const uint8_t state = animation ? w.get_byte(animation, "AnimationState") : 0;
    if (result) *result = state == 1 || state == 2 ? state : 0;
}

// PC 0x01233740 stores the six values blindly into the factory drop table.
void set_main_weapon_ammo_drop(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    int values[6];
    for (int& v : values) v = vm.get_int(f);
    vm.finish(f);
    auto& w = *vm.world;
    const char* keys[] = {"FactoryAmmoDrop_Easy", "FactoryAmmoDrop_Medium", "FactoryAmmoDrop_Hard",
                          "FactoryAmmoDisarm_Easy", "FactoryAmmoDisarm_Medium", "FactoryAmmoDisarm_Hard"};
    for (int i = 0; i < 6; ++i) {
        auto* dest = field(pawn->cls, keys[i], PropKind::Int);
        std::memcpy(pawn->props + dest->offset, &values[i], 4);
    }
    (void)w;
}

// --- TdAIController enemy tracking, PC 0x011ee3e0 (PostSuperTick). ---

// Eye height of an actor whose controller has no manager to track the player.
Vec3 enemy_tracking_position(World& w, Object* actor) {
    Vec3 at = w.get_vec(actor, "Location");
    if (Object* cylinder = w.get_object(actor, "CylinderComponent"))
        at.z += w.get_float(cylinder, "CollisionHeight") * .5f;
    return at;
}

void update_enemy_vectors(World& w, Object* controller, Object* pawn, Vec3 from, Vec3 to) {
    const Vec3 diff{to.x - from.x, to.y - from.y, to.z - from.z};
    const float len2 = length_squared(diff);
    w.set_float(controller, "EnemyDistanceSq", len2);
    const float len = detmath::sqrt(len2);
    w.set_float(controller, "EnemyDistance", len);
    if (len > 1.e-8f) {
        const float scale = 1.f / len;
        w.set_vec(controller, "EnemyDir", {diff.x * scale, diff.y * scale, diff.z * scale});
    } else {
        w.set_vec(controller, "EnemyDir", {});
    }
    const float flat2 = diff.x * diff.x + diff.y * diff.y;
    const float flat = detmath::sqrt(flat2);
    w.set_float(controller, "EnemyDistance2d", flat);
    Vec3 flat_dir{};
    if (flat > 1.e-8f) {
        const float scale = 1.f / flat;
        flat_dir = {diff.x * scale, diff.y * scale, 0.f};
    }
    w.set_vec(controller, "EnemyDir2D", flat_dir);
    const Rot3 rotation = w.get_rot(pawn, "Rotation");
    float forward[3];
    rot_to_vector(rotation.pitch, rotation.yaw, forward);
    w.set_float(controller, "EnemyDot", flat_dir.x * forward[0] + flat_dir.y * forward[1]);
}

// 0x011ea070. How hard a bot presses: 0 normal, 1 against an armed player,
// 2 suppressed. A team can force the first two.
void update_aggression(World& w, Object* controller) {
    auto* team = w.get_object(controller, "Team");
    if (const uint8_t forced = team ? w.get_byte(team, "ForcedAggressionLevel") : 2; forced != 2) {
        w.set_byte(controller, "AggressionLevel", forced != 0);
        return;
    }
    if (w.get_float(controller, "Suppression") < 0.f) {
        w.set_byte(controller, "AggressionLevel", 2);
        return;
    }
    auto* enemy = w.get_object(controller, "Enemy");
    if (!enemy || !w.get_object(enemy, "Weapon") || w.get_bool(controller, "IAmShieldMaster")) {
        w.set_byte(controller, "AggressionLevel", 0);
        return;
    }
    if (!w.get_byte(controller, "AggressionLevel")) {
        auto* weapon = w.get_object(w.get_object(controller, "myEnemy"), "MyWeapon");
        const bool heavy = weapon && w.get_byte(weapon, "WeaponType") == 1;
        const uint8_t line = !heavy ? 19 : w.get_byte(weapon, "DecalTypeToUse") == 2 ? 24 : 22;
        for (const uint8_t vo : {line, uint8_t(8)})
            w.event_parms(controller, "Say", [&](Function* fn, uint8_t* args) {
                const float sure = 1.f;
                const int32_t answer = 33;
                for (auto* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                    if (p->pk == PropKind::Float) std::memcpy(args + p->offset, &sure, sizeof sure);
                    if (p->pk == PropKind::Byte) args[p->offset] = p->name == names().make("VO") ? vo : uint8_t(answer);
                    if (p->pk == PropKind::Int) std::memcpy(args + p->offset, &answer, sizeof answer);
                }
            });
    }
    w.set_byte(controller, "AggressionLevel", 1);
}

// 0x011eaa60, once per tick before the state code. The scripts compare them
// with EnemyDistance to run or walk, to come closer and to back away. Every
// AI class shares this body: the scripted one of TdAI_Pursuit has no caller.
void update_combat_distances(World& w, Object* controller) {
    namespace rb = range::brain;
    const FieldView brain(rb::rows, w, controller, guard_ticks_slow);
    auto* pawn = brain.link(rb::Pawn);
    if (!pawn) return;
    const uint8_t action = brain.byte(rb::Action);
    const uint8_t aggression = brain.byte(rb::Aggression);
    float most = 999999.f, preferred = 999999.f;
    if (aggression < 2) {
        most = combat_distance(w, pawn, false, false) + (aggression ? 600.f : 0.f);
        preferred = combat_distance(w, pawn, true, false) + (aggression || action ? 400.f : 0.f);
        if (FieldView(range::guard::rows, w, pawn, guard_ticks_slow).flag(range::guard::Walking)) most += 400.f;
    }
    brain.set(rb::Least, action == 2 ? 400.f : 250.f);
    brain.set(rb::Most, most);
    brain.set(rb::Preferred, preferred);
}

// 0x011eb320, at the speed the two close in on each other.
float time_to_melee(World& w, Object* controller, Object* enemy, Vec3 dir) {
    const float flat = w.get_float(controller, "EnemyDistance2d");
    const float reach = w.get_float(w.get_object(controller, "myTemplate"), "MeleeRange");
    if (reach > flat) return 0.f;
    const Vec3 a = w.get_vec(w.get_object(controller, "Pawn"), "Velocity"), b = w.get_vec(enemy, "Velocity");
    const float closing = dir.x * (a.x - b.x) + dir.y * (a.y - b.y) + dir.z * (a.z - b.z);
    return closing > 0.f ? (flat - reach) / closing : 99999.f;
}

void td_ai_pre_super_tick(Vm& vm, Frame& f, Object* controller, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    if (!vm.world) return;
    me_check_bot_fire(*vm.world, controller);
    // 011EA140 refreshes an absent navigation anchor before motion,
    // respecting both the immobility and scripted-movement gates.
    auto& w = *vm.world;
    const auto head = [&] {
        if (bot_heads_off) return;
        if (auto* focus = w.get_object(controller, "HeadFocus")) me_tick_head_focus(w, focus);
    };
    if (w.get_bool(controller, "bIsImmobile")) {
        head();
        me_tick_bot_aim(w, controller, dt);
        return;
    }
    w.set_bool(controller, "bHasDoneEnemyReachableTest", false);
    auto* pawn = w.get_object(controller, "Pawn");
    if (pawn && !w.get_object(pawn, "Anchor")) w.event(controller, "UpdateAnchor");
    if (!pawn || read_int(pawn, "Health") <= 0) return;
    me_update_route_distance(w, controller);
    update_aggression(w, controller);
    update_combat_distances(w, controller);
    head();
    me_tick_bot_aim(w, controller, dt);
}

void td_ai_post_super_tick(Vm& vm, Frame& f, Object* controller, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    if (!vm.world) return;
    auto& w = *vm.world;
    auto* pawn = w.get_object(controller, "myPawn");
    auto* manager = w.get_object(controller, "AIManager");
    if (!pawn || !manager) return;
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    const Vec3 at = w.get_vec(pawn, "Location"), view = w.get_vec(manager, "PlayerViewLocation");
    Vec3 toward{at.x - view.x, at.y - view.y, at.z - view.z};
    const float away = detmath::sqrt(length_squared(toward)), unit = away > 1.e-4f ? 1.f / away : 0.f;
    toward = {toward.x * unit, toward.y * unit, toward.z * unit};
    const Rot3 look = w.get_rot(manager, "PlayerViewRotation");
    float ahead[3];
    rot_to_vector(look.pitch, look.yaw, ahead);
    const float seen = toward.x * ahead[0] + toward.y * ahead[1] + toward.z * ahead[2];
    w.set_float(controller, "PlayerLookingTowardsMeDot", seen);
    w.set_bool(controller, "PlayerLookingTowardsMe", seen > .6f);
    if (seen > .6f) w.set_float(controller, "PlayerLookingTowardsMeTimeStamp", now);
    w.set_float(controller, "TimeSincePlayerLookedAtMe",
                now - w.get_float(controller, "PlayerLookingTowardsMeTimeStamp"));

    if (auto* enemy = w.get_object(controller, "Enemy"); enemy && w.is_live(enemy)) {
        const Vec3 eye = w.get_vec(manager, "PlayerViewpointLocation");
        update_enemy_vectors(w, controller, pawn, w.get_vec(pawn, "ViewPointLocation"), eye);
        if (!w.get_bool(controller, "bIsImmobile")) {
            const Vec3 dir = w.get_vec(controller, "EnemyDir2D"), v = w.get_vec(enemy, "Velocity");
            w.set_float(controller, "fTimeUntilPlayerWithinMeleeRange", time_to_melee(w, controller, enemy, dir));
            const float closing = std::max(0.f, -(v.x * dir.x + v.y * dir.y + v.z * dir.z));
            w.set_float(controller, "CrouchRange", closing * (5.f / 7.f) + 500.f);
        }
        if (auto* mine = w.get_object(controller, "myEnemy"); mine && w.get_byte(mine, "MovementState") == 1) {
            if (w.get_bool(controller, "EnemyVisible")) w.set_vec(controller, "LastActuallySeenLocation", eye);
            me_set_last_seen(w, manager, mine, {});
        }
    }

    const float old = w.get_float(controller, "Suppression");
    if (old != 0.f) {
        const float next = old < 0.f ? old + dt / w.get_float(controller, "SuppressionRecoveryTime")
                                     : old - dt / w.get_float(controller, "SuppressionDeclineTime");
        w.set_float(controller, "Suppression", (next < 0.f) == (old < 0.f) ? next : 0.f);
    }
}

void td_ai_update_combat_distances(Vm& vm, Frame& f, Object* controller, uint8_t*) {
    vm.finish(f);
    if (vm.world) update_combat_distances(*vm.world, controller);
}

// 0x011e7e60 forwards to GetMaxCombatDistance of the pawn.
void td_ai_get_combat_distance(Vm& vm, Frame& f, Object* controller, uint8_t* result) {
    vm.finish(f);
    const float distance = me_bot_combat_distance(*vm.world, controller);
    if (result) std::memcpy(result, &distance, sizeof distance);
}
}  // namespace

void me_pawn_begin(World& w, Object* pawn) {
    // ATdPawn::PostBeginPlay 012C34E0. The history starts as one full window in which nobody moved.
    for (const char* weapon : {"LightWeapon", "HeavyWeapon"}) {
        const PawnCurve speed(pawn, (std::string("SpeedCurve_") + weapon).c_str());
        if (speed.points->num) PawnCurve(pawn, (std::string("AccelCurve_") + weapon).c_str()).derive(speed);
    }
    auto* slots = w.prop_of(pawn, "ASPollSlots");
    int32_t count = 0;
    std::memcpy(&count, pawn->props + slots->offset, sizeof count);
    count = std::max(count, 10);
    std::memcpy(pawn->props + slots->offset, &count, sizeof count);
    const float window = std::max(w.get_float(pawn, "ASFilterTime"), 1.f), interval = window / float(count);
    w.set_float(pawn, "ASFilterTime", window);
    w.set_float(pawn, "ASPollInterval", interval);
    for (const char* key : {"ASTimeData", "ASDistanceData"}) {
        auto& a = *reinterpret_cast<ScriptArray*>(pawn->props + w.prop_of(pawn, key)->offset);
        array_resize(a, 0, sizeof(float));
        array_resize(a, count, sizeof(float));
        if (a.num != count) throw VmError{"cannot allocate TdPawn speed history"};
        std::fill_n(static_cast<float*>(a.data), count, key[2] == 'T' ? interval : 0.f);
    }
}

float me_bot_combat_distance(World& w, Object* controller) {
    Object* pawn = w.get_object(controller, "myPawn");
    return pawn ? combat_distance(w, pawn, false, false) : kDefaultCombatDistance;
}

PlayerCameraPOV me_player_view(World& w, Object* controller) {
    PlayerCameraPOV view;
    if (read_camera_cache(w.get_object(controller, "PlayerCamera"), &view)) return view;
    auto* actor = w.get_object(controller, "ViewTarget");
    if (!actor) actor = w.get_object(controller, "Pawn");
    view.location = w.get_vec(actor, "Location");
    view.rotation = w.get_rot(actor, "Rotation");
    return view;
}

void me_track_player_without_team(World& w, Object* controller) {
    auto* pawn = w.get_object(controller, "myPawn");
    if (!pawn) pawn = w.get_object(controller, "Pawn");
    auto* enemy = w.get_object(controller, "Enemy");
    if (!pawn || !enemy || !w.is_live(enemy)) return;
    update_enemy_vectors(w, controller, pawn, enemy_tracking_position(w, pawn), enemy_tracking_position(w, enemy));
}

double me_move_speed_scale(World& w, Object* pawn, Object* move) {
    return double(mobility_multiplier(w, pawn)) * (move ? w.get_float(move, "SpeedModifier") : 1.f);
}

Vec3 me_walk_velocity(World& w, Object* pawn, Vec3 v, Vec3 acc, Vec3 floor, float ground_speed, float dt,
                      bool bot) {
    Array moves(pawn, "Moves", PropKind::Object);
    const int state = bot ? 1 : w.get_byte(pawn, "MovementState");
    auto* move = moves.values.num > state ? static_cast<Object**>(moves.values.data)[state] : nullptr;
    const double mobility = me_move_speed_scale(w, pawn, move);
    // ATdBotPawn::CalcVelocity (0x01233c10) consumes the time saved
    // by TdBotPawn.Tick and overrides GroundFriction when walking.
    float friction = 8.f;
    if (bot) {
        // A step resumed with only a fraction of the tick remaining
        // must not integrate the controller's full interval a second time.
        dt = std::min(dt, w.get_float(pawn, "ThisTick"));
        if (dt <= 0.f) return v;
    } else {
        // ATdPlayerPawn::physWalking (0x012bf102..0x012bf30d) projects the
        // floor gradient onto the current heading before calling CalcVelocity.
        // Floor stores the contact point in this port, so use the sweep normal.
        const float speed2 = v.x*v.x + v.y*v.y;
        const float slope2 = floor.x*floor.x + floor.y*floor.y;
        float grade = 0.f;
        if (speed2 >= 1.e-8f && slope2 >= 1.e-8f) {
            const float uphill = -(v.x*floor.x + v.y*floor.y) / detmath::sqrt(speed2*slope2);
            grade = uphill * detmath::sqrt(std::max(0.f, 1.f - floor.z*floor.z));
        }
        const float modifier = move ? w.get_float(move, "FrictionModifier") : 1.f;
        // 012BF298 bypasses the walking clamp for all three sliding moves.
        const bool sliding = state == 16 || state == 38 || state == 48;
        const float scale = sliding
            ? w.get_float(pawn, grade >= 0.f ? "UpwardSlideFrictionScale" : "DownwardSlideFrictionScale")
            : w.get_float(pawn, grade >= 0.f ? "UpwardWalkFrictionScale" : "DownwardWalkFrictionScale");
        float factor = (1.f + grade*scale) * modifier;
        if (!sliding) factor = std::clamp(factor, w.get_float(pawn, "MinWalkFrictionModify"),
                                         w.get_float(pawn, "MaxWalkFrictionModify"));
        friction = ground_friction(w, pawn) * factor;
    }

    // The acceleration natives include +0.1 * GroundFriction * v. The
    // matching subtraction in 0x012b3ac3 is essential to follow the cooked
    // speed curve. Braking instead uses the normal substepped stop rule.
    const float size2 = acc.x*acc.x + acc.y*acc.y;
    if (size2 > 0.f) {
        const float rate = float(mobility * w.get_float(pawn, "AccelRate"));
        const float force = size2 > rate*rate ? rate / detmath::sqrt(size2) : 1.f;
        v.x = v.x - v.x*friction*dt*.1f + acc.x*force*dt;
        v.y = v.y - v.y*friction*dt*.1f + acc.y*force*dt;
    } else {
        v = brake_walking_velocity(v, dt, friction * w.get_float(pawn, "BrakingFrictionStrength"));
    }
    const float maximum = float(ground_speed * mobility);
    const float final2 = v.x*v.x + v.y*v.y;
    if (final2 > maximum*maximum) {
        const float factor = maximum / detmath::sqrt(final2);
        v.x *= factor;
        v.y *= factor;
    }
    return v;
}

bool me_movement_trace_for_blocking(World& w, Object* pawn, Vec3 end, Vec3 start, Vec3 extent, SweepHit* out_hit) {
    if (!pawn || !collision_world()) return false;
    // PC 0x011f3f40 forces PawnOwner.bCollideWorld true for the duration of
    // the query, writes the persistent hit record at 0x01f75ce0 (clearing
    // Actor on miss), and restores only that flag on exit.
    const bool collided = w.get_bool(pawn, "bCollideWorld");
    w.set_bool(pawn, "bCollideWorld", true);
    // 0x011f97e0 passes 0x22ce, any contact, and 0x011f3f40 adds 0x400.
    SweepHit met{};
    const bool found = me_trace::movement_hit(w, pawn, start, end, extent, 0x26ce, met, true, true);
    w.set_bool(pawn, "bCollideWorld", collided);
    if (auto* me = w.vm().me_state) me->last_movement_trace_actor = found ? met.actor : nullptr;
    if (out_hit) {
        if (found) *out_hit = met;
        else {
            out_hit->time = 1.f;
            out_hit->actor = nullptr;
        }
    }
    return found;
}

Object* me_melee_target(World& w, Object* controller, float range) {
    return best_local_target(w, controller, range, false);
}

void register_me_player_natives(Vm& vm) {
    const struct { const char* name; NativeFn fn; } entries[] = {
        {"TdGame.TdPawn.InitMoveObjects", init_moves},
        {"TdGame.TdPawn.GetMove", get_move},
        {"TdGame.TdPawn.IsInMove", is_in_move},
        {"TdGame.TdPawn.SyncLegMovement", sync_legs},
        {"TdGame.TdPawn.SetRootOffset", set_root_offset},
        {"TdGame.TdPawn.SetArmorDifficultyLevel", set_difficulty},
        {"TdGame.TdBotPawn.SetArmorDifficultyLevel", set_difficulty},
        {"TdGame.TdPawn.GetMobilityMultiplier", mobility},
        {"TdGame.TdPawn.GetWalkAcceleration", movement_acceleration<false>},
        {"TdGame.TdPawn.GetSprintAcceleration", movement_acceleration<true>},
        {"Engine.Camera.SetViewTarget", set_view_target<false>},
        {"Engine.PlayerController.SetViewTarget", set_view_target<true>},
        {"TdGame.TdPawn.GetCameraAnimation", camera_animation},
        {"TdGame.TdSwanNeck.GetSwanNeckPos", swan_neck_position},
        {"TdGame.TdMove.MovementTraceForBlockingEx", trace_for_blocking<true>},
        {"TdGame.TdMove.MovementTraceForBlocking", trace_for_blocking<false>},
        {"TdGame.TdPawn.StopCustomAnim", stop_custom_anim},
        {"TdGame.TdPawn.StopAllCustomAnimations", stop_all_custom_animations},
        {"TdGame.TdPlayerPawn.MAT_BeginAnimControl", begin_anim_control},
        {"TdGame.TdPlayerPawn.MAT_FinishAnimControl", finish_anim_control},
        {"TdGame.TdPawn.UpdateVelocityVariables", velocity_variables},
        {"TdGame.TdPawn.UpdateWalkingState", walking_state},
        {"TdGame.TdPawn.RegenerateHealth", regenerate_health},
        {"TdGame.TdHUD.SetPostProcessVars", hud_post_process},
        {"TdGame.TdPlayerController.LocalEnemyActors", local_enemies},
        {"TdGame.TdPlayerController.CheckCutsceneSkippable", cutscene<false>},
        {"TdGame.TdPlayerController.SkipCutscene", cutscene<true>},
        {"TdGame.TdPlayerPawn.GetMobilityMultiplier", mobility},
        {"TdGame.TdPlayerPawn.Update1pArms", update_arms},
        {"TdGame.TdPawn.GetWeaponType", get_equipment_type},
        {"TdGame.TdPlayerPawn.CheckAgainstWall", check_wall},
        {"TdGame.TdPlayerPawn.UpdateAgainstWall", update_wall},
        {"TdGame.TdSkeletalMeshComponent.FlushAnimSequenceTimeLine", flush_timeline},
        {"TdGame.TdSkeletalMeshComponent.FlushAnimSequenceWeightBoxes", flush_weights},
        {"Engine.SkeletalMeshComponent.AllAnimNodes", all_anim_nodes},
        {"Engine.AnimNodeAimOffset.SetActiveProfileByName", set_aim_profile},
        {"TdGame.TdAIManager.UpdatePlayerNavigationPoint", update_player_navigation},
        {"TdGame.TdPlayerController.MaintainEnemyList", maintain_enemies},
        {"TdGame.TdPlayerController.GetMeleeTarget", get_player_target<false>},
        {"TdGame.TdPlayerController.GetAATarget", get_player_target<true>},
        {"Engine.PrimitiveComponent.SetOwnerNoSee", set_owner_no_see<false>},
        {"Engine.PrimitiveComponent.SetOwnerNoSeeWithShadow", set_owner_no_see<true>},
        {"Engine.WorldInfo.IsPlayInEditor", play_in_editor},
        {"TdGame.TdBotPawn.GetMinCombatDistance", get_min_combat_distance},
        {"TdGame.TdBotPawn.GetMaxCombatDistance", get_max_combat_distance_public},
        {"TdGame.TdBotPawn.GetMaxCombatDistance_Internal", get_max_combat_distance_internal},
        {"TdGame.TdBotPawn.GetPreferredCombatDistance", get_preferred_combat_distance_public},
        {"TdGame.TdBotPawn.GetPreferredCombatDistance_Internal", get_preferred_combat_distance_internal},
        {"TdGame.TdBotPawn.ClassifyAIFiringRange", classify_ai_firing_range},
        {"TdGame.TdBotPawn.SetAIFiringState", set_ai_firing_state},
        {"TdGame.TdBotPawn.GetFiringRange", get_firing_range},
        {"TdGame.TdBotPawn.GetCurrentPose", get_current_pose},
        {"TdGame.TdBotPawn.SetMainWeaponAmmoDrop", set_main_weapon_ammo_drop},
        {"TdGame.TdAIController.PreSuperTick", td_ai_pre_super_tick},
        {"TdGame.TdAIController.PostSuperTick", td_ai_post_super_tick},
        {"TdGame.TdAIController.UpdateCombatDistances", td_ai_update_combat_distances},
        {"TdGame.TdAIController.GetCombatDistance", td_ai_get_combat_distance},
    };
    for (const auto& e : entries)
        if (!vm.register_native(e.name, e.fn))
            throw std::runtime_error(std::string("missing player declaration: ") + e.name);
}

namespace {
// AController::GetTeamNum 0x00fa45a0, APawn 0x00f2e4c0.
uint8_t team_number(World& w, Object* pawn) {
    auto* controller = w.get_object(pawn, "Controller");
    auto* info = w.get_object(controller ? controller : pawn, "PlayerReplicationInfo");
    if (!controller && !info)
        if (auto* vehicle = w.get_object(pawn, "DrivenVehicle")) return team_number(w, vehicle);
    auto* team = w.get_object(info, "Team");
    return team ? uint8_t(read_int(team, "TeamIndex")) : 0xff;
}

bool of_class(World& w, Object* actor, const char* cls) { return actor && actor->is_a(w.linker().find_class(cls)); }
}  // namespace

bool look_ahead_slow = std::getenv("ME_LOOK_AHEAD_SLOW") != nullptr;
bool look_lens_slow = std::getenv("ME_LOOK_LENS_SLOW") != nullptr;

namespace {
// What the game keeps of the long line from the camera.
struct Ahead {
    Object* target = nullptr;
    bool enemy = false;
    Object* shown = nullptr;  // the object that ActivateLOI is for
    bool found = false;
    Vec3 at{};
    float distance = 0.f;
};

constexpr uint32_t look_flags = 0xa24df;
enum : uint8_t { Sticky = 1, Shown = 2 };

// Both flags are in the packages. No script and no native function writes them.
uint8_t look_marks(const Object* actor) {
    if (!actor || !actor->cls) return 0;
    return uint8_t((apt::is_a(actor, "InterpActor") && apt::property(actor, "bIsStickyWhenAimedAt").flag() ? Sticky : 0) |
                   (apt::property(actor, "bLOIObject").flag() ? Shown : 0));
}

float nothing_ahead(World& w) {
    return w.get_float(w.linker().find_class("TdGame.TdHUD")->cdo, "TargetingMaxDistance");
}

Ahead whole_line(World& w, bool shows, Object* pawn, Vec3 start, Vec3 end) {
    Ahead out;
    SweepHit hit;
    if (!me_trace::movement_hit(w, pawn, start, end, {}, look_flags, hit, false, true)) {
        out.distance = nothing_ahead(w);
        return out;
    }
    out.found = true;
    out.at = hit.location;
    const double x = double(start.x) - hit.location.x, y = double(start.y) - hit.location.y, z = double(start.z) - hit.location.z;
    out.distance = float(std::sqrt((z*z + y*y) + x*x));
    if (hit.actor && shows && w.get_bool(hit.actor, "bLOIObject")) {
        auto* info = w.get_object(w.world_info(), "GRI");
        const auto* kept = w.prop_of(info, "GameClass");
        const auto* game = kept ? *reinterpret_cast<Object* const*>(info->props + kept->offset) : nullptr;
        if (!game || names().str(game->name) != "TdSPTimeTrialGame") out.shown = hit.actor;
    }
    if (of_class(w, hit.actor, "Engine.Pawn") && read_int(hit.actor, "Health") > 0) {
        out.enemy = team_number(w, hit.actor) != team_number(w, pawn);
        out.target = hit.actor;
    } else if (of_class(w, hit.actor, "Engine.InterpActor") && w.get_bool(hit.actor, "bIsStickyWhenAimedAt")) {
        out.target = hit.actor;
    }
    return out;
}

// Who reads the distance: TdHudEffectManager, in the script tick of the HUD, one tick after the look. The lens takes it
// up to AutofocusMaxDistance and not at all while she is faster than 300 (UpdateDOF, byte 163), from there on every
// distance is the same to it. The picture of the slow time has the distance itself.
// The lens feeds nothing but the pictures of me_hit_picture and the start of a hit's own blur. Without both, no distance
// matters to it.
float focus_reach(World& w, Object* hud) {
    if (!hit_pictures && !near_focus && !look_lens_slow) return 0.f;
    auto* lens = w.get_object(w.get_object(hud, "EffectManager"), "DOFAndBloomPP");
    return lens && w.get_bool(lens, "bAutofocus") ? w.get_float(lens, "AutofocusMaxDistance") : 0.f;
}
bool focus_moves(World& w, Object* pawn) { return !(w.get_float(pawn, "VelocityMagnitude") > 300.f); }

// True when the whole line can give something else than "nothing": a living pawn, a sticky mover or an object of the
// runner's vision on it, any body within `reach`, or with `walls` anything at all within it.
bool look_matters(World& w, bool shows, Object* pawn, Vec3 start, Vec3 end, float reach, bool walls) {
    const uint8_t wanted = Sticky | (shows ? Shown : 0);
    if (collision_world()->may_meet(start, end, wanted, look_marks)) return true;
    const Vec3 way{end.x - start.x, end.y - start.y, end.z - start.z};
    const float length = std::sqrt(way.x*way.x + way.y*way.y + way.z*way.z);
    // The PC takes up to 4 units off a contact.
    const float part = reach > 0.f && length > 0.f ? std::min(1.f, (reach + 8.f) / length) : 0.f;
    ActorLineTrace policy{pawn, ActorTraceTargets::Blocking};
    policy.flags = look_flags;
    policy.complex = (look_flags & 0x20000u) != 0;
    const auto bodies = actors_on_line(w, pawn, start, end, part > 0.f ? part : -1.f, policy, [&](Object* actor) {
        return (of_class(w, actor, "Engine.Pawn") && read_int(actor, "Health") > 0) || (look_marks(actor) & wanted);
    });
    if (bodies.wanted || bodies.soon) return true;
    if (!walls || !(part > 0.f)) return false;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(pawn, look_flags);
    query.filter = &filter;
    const Vec3 near{start.x + way.x*part, start.y + way.y*part, start.z + way.z*part};
    SweepHit hit;
    return collision_world()->line_trace(start, near, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
}

// A line that was left out. What is nearer than `clear` was looked for and is not there.
struct LeftOut {
    const Object* hud = nullptr;
    uint64_t world = 0;
    Vec3 start{}, end{};
    float clear = 0.f;
} left_out;

#if ME_HOST_CHECKS
struct LookAudit {
    unsigned long long looks = 0, cast = 0, late = 0, read = 0, other = 0;
    unsigned long long solid = 0, movers = 0, more = 0, met[4]{};  // the lines of aim(): at a pawn, a sticky mover, an object that is shown, left out
    float distance = -1.f;
    uint32_t dice = 1;
    bool on = std::getenv("ME_CHECK_LOOK_AHEAD") != nullptr;
    ~LookAudit() {
        if (on) std::fprintf(stderr, "ME_CHECK_LOOK_AHEAD looks=%llu whole=%llu late=%llu distance read=%llu other=%llu, "
                             "more lines=%llu pawn=%llu sticky=%llu shown=%llu left out=%llu, from inside a solid=%llu sticky there=%llu\n",
                             looks, cast, late, read, other, more, met[0], met[1], met[2], met[3], solid, movers);
    }
    void look(const Ahead& whole, bool matters, float reach) {
        ++looks;
        cast += matters;
        distance = whole.distance;
        compare(whole, matters, reach);
    }
    // She seldom looks at one of the few on her own. So look at each of them, and somewhere else.
    void aim(World& w, Object* pawn, Vec3 start, float length, float reach) {
        const auto cast_at = [&](Vec3 start, Vec3 way) {
            const float size = std::sqrt(way.x*way.x + way.y*way.y + way.z*way.z);
            if (!(size > 1.f)) return;
            const float by = length / size;
            const Vec3 end{start.x + way.x*by, start.y + way.y*by, start.z + way.z*by};
            const bool matters = look_matters(w, true, pawn, start, end, reach, true);
            const auto whole = whole_line(w, true, pawn, start, end);
            ++more;
            met[0] += of_class(w, whole.target, "Engine.Pawn");
            met[1] += of_class(w, whole.target, "Engine.InterpActor");
            met[2] += whole.shown != nullptr;
            met[3] += !matters;
            compare(whole, matters, reach);
        };
        const auto part = [&] { return float((dice = dice * 1664525u + 1013904223u) >> 16) / 65536.f - .5f; };
        for (Object* o : w.actors()) {
            if (!o || !w.is_live(o) || o == pawn || !(look_marks(o) || of_class(w, o, "Engine.Pawn"))) continue;
            movers += look_marks(o) & Sticky;
            const auto body = actor_shape(w, o);
            const Vec3 at = body.valid() ? body.location : w.get_vec(o, "Location"), half = body.valid() ? body.half_extent : Vec3{32, 32, 32};
            // From her eyes, and from a place close to it, where no wall is between. Up to a tenth past its edge.
            const Vec3 to{at.x + part()*2.2f*half.x, at.y + part()*2.2f*half.y, at.z + part()*2.2f*half.z};
            const float out = 1.f + part(), away = half.x + half.y + half.z + 200.f;
            const Vec3 close{to.x + part()*2.f*out*away, to.y + part()*2.f*out*away, to.z + part()*2.f*out*away};
            for (const Vec3& from : {start, close}) {
                const Vec3 way{to.x - from.x, to.y - from.y, to.z - from.z};
                if (way.x*way.x + way.y*way.y + way.z*way.z < length*length) cast_at(from, way);
            }
        }
        for (int i = 0; i < 4; ++i) cast_at(start, {part()*9.f, part()*9.f, part()*9.f});
    }
    // The first difference of the target, the crosshair or the object that is shown stops the program.
    void compare(const Ahead& whole, bool matters, float reach) {
        // From inside a BSP solid the distance is 0 and no wall is near.
        if (!matters && whole.found && whole.distance == 0.f) ++solid;
        if (!matters && (whole.target || whole.enemy || whole.shown || (whole.found && whole.distance > 0.f && whole.distance < reach)))
            throw std::logic_error("the long line was left out and met " +
                                   std::string(whole.target ? whole.target->path() : whole.shown ? whole.shown->path() : "a near wall"));
    }
    void reads(World& w, Object* hud, bool slow_time, float reach) {
        if (distance < 0.f || !(slow_time || reach > 0.f)) return;
        ++read;
        const auto seen = [&](float d) { return slow_time ? d : std::min(d, reach); };
        const float now = w.get_float(hud, "TargetingHitDistance");
        if (seen(now) == seen(distance)) return;
        ++other;
        std::fprintf(stderr, "ME_CHECK_LOOK_AHEAD the reader has %.9g, the look had %.9g\n", now, distance);
    }
};
LookAudit& look_audit() {
    static LookAudit audit;
    return audit;
}
#endif
}  // namespace

void me_look_ahead(World& w, Object* hud) {
    left_out.hud = nullptr;
    if (w.get_bool(hud, "bAnimatedFocusDistance")) return;
    auto* player = w.get_object(hud, "PlayerOwner");
    auto* pawn = w.get_object(player, "Pawn");
    PlayerCameraPOV view;
    Ahead ahead;
    ahead.distance = -1.f;
    if (pawn && read_view_target(w.get_object(player, "PlayerCamera"), &view) && collision_world()) {
        float way[3];
        rot_to_vector(view.rotation.pitch, view.rotation.yaw, way);
        const float reach = w.get_float(hud, "TargetingMaxDistance");
        const Vec3 start = view.location;
        const Vec3 end{way[0]*reach + start.x, way[1]*reach + start.y, way[2]*reach + start.z};
        const bool shows = w.get_bool(player, "bCanSeeLOI");
        const float focus = look_ahead_slow ? 0.f : focus_reach(w, hud);
        const bool walls = focus_moves(w, pawn);
        const bool cast = look_ahead_slow || look_matters(w, shows, pawn, start, end, focus, walls);
#if ME_HOST_CHECKS
        if (look_audit().on) {
            look_audit().look(whole_line(w, shows, pawn, start, end), cast, walls ? focus : 0.f);
            look_audit().aim(w, pawn, start, reach, focus);
        }
#endif
        if (cast) ahead = whole_line(w, shows, pawn, start, end);
        else left_out = {hud, w.generation(), start, end, walls ? focus : 0.f};
    }
    if (ahead.distance < 0.f) ahead.distance = nothing_ahead(w);
    if (ahead.found) w.set_vec(hud, "TargetingHitLocation", ahead.at);
    if (ahead.shown) {
        w.set_bool(hud, "bCrosshairOnEnemy", false);
        w.event(ahead.shown, "ActivateLOI");
    }
    w.set_bool(hud, "bCrosshairOnEnemy", ahead.enemy);
    w.set_object(hud, "TargetingActor", ahead.target);
    w.set_float(hud, "TargetingHitDistance", ahead.distance);
}

void me_settle_look(World& w, Object* hud) {
    const LeftOut line = left_out;
    left_out.hud = nullptr;
#if ME_HOST_CHECKS
    if (line.hud != hud && !look_audit().on) return;
#else
    if (line.hud != hud) return;
#endif
    auto* player = w.get_object(hud, "PlayerOwner");
    auto* pawn = w.get_object(player, "Pawn");
    if (!pawn) return;
    const bool slow_time = w.get_bool(w.get_object(hud, "EffectManager"), "bReactionTimeActivated");
    const float reach = focus_moves(w, pawn) ? focus_reach(w, hud) : 0.f;
    // A cutscene that began since then has put its own distance there.
    if (line.hud == hud && line.world == w.generation() && collision_world() && (slow_time || reach > line.clear) &&
        w.get_float(hud, "TargetingHitDistance") == nothing_ahead(w)) {
        w.set_float(hud, "TargetingHitDistance", whole_line(w, w.get_bool(player, "bCanSeeLOI"), pawn, line.start, line.end).distance);
#if ME_HOST_CHECKS
        ++look_audit().late;
#endif
    }
#if ME_HOST_CHECKS
    if (look_audit().on && !w.get_bool(hud, "bAnimatedFocusDistance")) look_audit().reads(w, hud, slow_time, reach);
#endif
}

namespace {
// The place of the view target. The fields of the structs are found once for each class of camera.
bool view_place(World& w, Object* camera, Vec3* place) {
    static FieldRows<1> rows{{{{"ViewTarget", PropKind::Struct}}}};
    static const Property* known = nullptr;
    static uint64_t generation = 0;
    static int32_t offset = -1;
    PlayerCameraPOV view;
    if (const auto* at = rows.of(w, camera, world_ticks_slow)) {
        if (known != at->prop || generation != class_generation()) {
            const auto* pov = apt::find_property(prop_struct_type(at->prop), "POV");
            const auto* type = pov ? prop_struct_type(pov) : nullptr;
            const auto *location = apt::find_property(type, "Location"), *rotation = apt::find_property(type, "Rotation");
            known = at->prop;
            generation = class_generation();
            offset = location && rotation && location->size() == int(sizeof(Vec3)) && rotation->size() == int(sizeof(Rot3)) &&
                     apt::find_property(type, "FOV") ? pov->offset + location->offset : -1;
        }
        if (offset >= 0) {
            std::memcpy(place, camera->props + at->offset + offset, sizeof *place);
#if ME_HOST_CHECKS
            static const bool check = std::getenv("ME_CHECK_FIELD_ROWS") != nullptr;
            if (check && (!read_view_target(camera, &view) || std::memcmp(place, &view.location, sizeof *place)))
                throw std::logic_error("another place of the view target");
#endif
            return true;
        }
    }
    if (!read_view_target(camera, &view)) return false;
    *place = view.location;
    return true;
}
}  // namespace

void me_tick_flare(World& w, Object* flare, Object* camera) {
    Vec3 view;
    if (!view_place(w, camera, &view)) return;
    enum { Rotation, Location, Light, Cone, MaxScale, FlareScale, Component };
    static FieldRows<7> rows{{{{"Rotation", PropKind::Struct}, {"Location", PropKind::Struct}, {"Light", PropKind::Object},
        {"Cone", PropKind::Float}, {"MaxScale", PropKind::Float}, {"FlareScale", PropKind::Float},
        {"ParticleSystemComponent", PropKind::Object}}}};
    static FieldRows<1> light_rows{{{{"Location", PropKind::Struct}}}};
    static FieldRows<1> component_rows{{{{"Scale", PropKind::Float}}}};
    const auto* at_flare = rows.of(w, flare, world_ticks_slow);
    const auto minus = [](Vec3 a, Vec3 b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; };
    const auto rotation = at_flare ? at_flare[Rotation].read<Rot3>(flare) : w.get_rot(flare, "Rotation");
    float d[3];
    rot_to_vector(rotation.pitch, rotation.yaw, d);
    const Vec3 at = at_flare ? at_flare[Location].read<Vec3>(flare) : w.get_vec(flare, "Location");
    const Vec3 eye = me_safe_normal_zyx(minus(view, at));
    float facing = (d[1]*eye.y + d[2]*eye.z) + d[0]*eye.x;
    if (!(facing >= 0.f)) facing = 0.f;
    if (auto* light = at_flare ? at_flare[Light].link(flare) : w.get_object(flare, "Light")) {
        // The light thrown back by the flare, as by a mirror that faces its way.
        const auto* at_light = light_rows.of(w, light, world_ticks_slow);
        const Vec3 to = me_safe_normal_zyx(minus(at_light ? at_light->read<Vec3>(light) : w.get_vec(light, "Location"), at));
        const Vec3 back = me_safe_normal_zyx({(d[0] - to.x) + d[0], (d[1] - to.y) + d[1], (d[2] - to.z) + d[2]});
        facing = (back.z*eye.z + back.y*eye.y) + back.x*eye.x;
        if (!(facing >= 0.f)) facing = 0.f;
    }
    const int cone = int(at_flare ? at_flare[Cone].number(flare) : w.get_float(flare, "Cone"));
    double power = 1, base = facing;
    for (unsigned n = unsigned(std::abs(cone)); n; base *= base) {
        if (n & 1) power *= base;
        n >>= 1;
    }
    const float scale = float(cone < 0 ? 1 / power : power);
    if (at_flare) {
        const float size = at_flare[MaxScale].number(flare) * scale;
        at_flare[FlareScale].set(w, flare, scale);
        auto* component = at_flare[Component].link(flare);
        if (const auto* held = component_rows.of(w, component, world_ticks_slow)) {
            if (held->number(component) != size) held->set(w, component, size);
        } else if (component && w.get_float(component, "Scale") != size) {
            w.set_float(component, "Scale", size);
        }
        return;
    }
    const float size = w.get_float(flare, "MaxScale") * scale;
    w.set_float(flare, "FlareScale", scale);
    auto* component = w.get_object(flare, "ParticleSystemComponent");
    if (component && w.get_float(component, "Scale") != size) w.set_float(component, "Scale", size);
}

void me_set_material_scalar(Object* instance, Name parameter, float value) {
    set_material_scalar(instance, parameter, value);
}

void me_tick_hud(Vm& vm, Object* hud, float dt) {
    auto& w = *vm.world;
    me_look_ahead(w, hud);
    if (w.get_bool(w.get_object(w.world_info(), "Game"), "TdPaused")) return;
    // PostRender gives the real time to the PC, one frame late.
    const float real = w.get_float(w.world_info(), "SavedDeltaSeconds");
    step_hud_fade(vm, hud, dt, real);
    me_step_hud_effects(w, hud, dt, real);
}
}  // namespace amr
