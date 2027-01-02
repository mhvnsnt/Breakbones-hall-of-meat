#include "projectile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "actor_collision.h"
#include "animtree.h"
#include "linker.h"
#include "movement.h"
#include "npc_projectile.h"
#include "ue_math.h"
#include "world.h"
#include "weapon_contact.h"

namespace amr {
#ifdef AMR_FIGHT_DIAGNOSTICS
bool projectile_aim_trace() {
    static const bool enabled = std::getenv("AMR_AIM_TRACE") != nullptr;
    return enabled;
}
#endif
namespace {

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 subtract(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 scale(Vec3 a, float factor) { return {a.x * factor, a.y * factor, a.z * factor}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Vec3 safe_normal(Vec3 v) {
    const float squared = dot(v, v);
    if (squared == 1.f) return v;
    return squared < 1e-8f ? Vec3{} : scale(v, 1.f / detmath::sqrt(squared));
}

Vec3 forward(Rot3 rotation) {
    float vector[3];
    rot_to_vector(rotation.pitch, rotation.yaw, vector);
    return {vector[0], vector[1], vector[2]};
}

Rot3 direction_rotation(Vec3 direction) {
    const float vector[] = {direction.x, direction.y, direction.z};
    int32_t angles[3];
    vector_to_rot(vector, angles);
    return {angles[0], angles[1], angles[2]};
}

int32_t normalized(int32_t angle) {
    return int32_t((uint32_t(angle) + 32768u) & 65535u) - 32768;
}

int32_t bounded_angle(int32_t original, int32_t desired, float tolerance) {
    const int32_t cap = int32_t(std::min(std::abs(tolerance) * 182.0416565f, 32768.f));
    return cap > 1 ? normalized(original + std::clamp(normalized(desired - original), -cap, cap))
                   : original;
}

int32_t integer(World& world, Object* actor, const char* field, int32_t fallback = 0) {
    const auto* p = world.prop_of(actor, field);
    if (!p || p->pk != PropKind::Int || !actor->props) return fallback;
    int32_t value;
    std::memcpy(&value, actor->props + p->offset, sizeof value);
    return value;
}

Object* object_property(World& world, Object* actor, const char* field) {
    const auto* p = world.prop_of(actor, field);
    if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class) ||
        !actor->props)
        return nullptr;
    Object* value;
    std::memcpy(&value, actor->props + p->offset, sizeof value);
    return value;
}

bool socket_at(World& world, Object* weapon, int32_t index, Name* socket) {
    auto* p = world.prop_of(weapon, "RangeAttackSocketArray");
    const auto* inner = prop_inner(p);
    if (!inner || inner->pk != PropKind::Name || index < 0) return false;
    const auto& sockets = *reinterpret_cast<const ScriptArray*>(weapon->props + p->offset);
    if (!sockets.data || index >= sockets.num) return false;
    *socket = static_cast<const Name*>(sockets.data)[index];
    return true;
}

Object* weapon_mesh(Vm& vm, Object* weapon) {
    Function* getter = vm.find_function(weapon, names().make("GetWeaponMesh"));
    if (!getter) return nullptr;
    if (auto native = vm.native_of(getter)) {
        Frame call;
        call.node = getter;
        call.object = weapon;
        call.parm_buffer = true;
        Object* mesh = nullptr;
        native(vm, call, weapon, reinterpret_cast<uint8_t*>(&mesh));
        return mesh;
    }
    Object* mesh = nullptr;
    vm.world->event_parms(weapon, "GetWeaponMesh", {}, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop) std::memcpy(&mesh, parms + fn->return_prop->offset, sizeof mesh);
    });
    return mesh;
}

bool world_socket(Vm& vm, Object* mesh, Name socket, Vec3* location, Rot3* rotation) {
    if (!mesh) return false;
    auto* fn = static_cast<Function*>(vm.linker().find(
        "Engine.SkeletalMeshComponent.GetSocketWorldLocationAndRotation", "Function"));
    const auto native = vm.native_of(fn);
    if (!native) {
        auto* tree = animtree_runtime(*vm.world, mesh);
        return tree && tree->socket_transform(socket, 0, location, rotation);
    }
    const Property* args[4]{};
    size_t count = 0;
    for (const Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && count < 4)
            args[count++] = p;
    if (count != 4) return false;
    std::vector<uint8_t> parms(size_t(fn->props_size));
    std::memcpy(parms.data() + args[0]->offset, &socket, sizeof socket);
    std::memcpy(parms.data() + args[1]->offset, location, sizeof *location);
    std::memcpy(parms.data() + args[2]->offset, rotation, sizeof *rotation);
    Frame frame;
    frame.object = mesh;
    frame.node = fn;
    frame.locals = parms.data();
    frame.parm_buffer = true;
    uint32_t found = 0;
    native(vm, frame, mesh, reinterpret_cast<uint8_t*>(&found));
    if (!found) return false;
    std::memcpy(location, parms.data() + args[1]->offset, sizeof *location);
    std::memcpy(rotation, parms.data() + args[2]->offset, sizeof *rotation);
    return true;
}

Object* socket_definition(World& world, Object* mesh, Name socket) {
    auto* asset = world.get_object(mesh, "SkeletalMesh");
    const auto* p = world.prop_of(asset, "Sockets");
    if (!asset || !asset->props || !p || p->pk != PropKind::Array) return nullptr;
    const auto& sockets = *reinterpret_cast<const ScriptArray*>(asset->props + p->offset);
    if (!sockets.data) return nullptr;
    for (int32_t i = 0; i < sockets.num; ++i) {
        auto* candidate = static_cast<Object* const*>(sockets.data)[i];
        if (candidate && world.get_name(candidate, "SocketName") == socket) return candidate;
    }
    return nullptr;
}

void relocate(World& world, Object* projectile, Vec3 requested) {
    if (!world.is_live(projectile)) return;
    if (auto* collision = collision_world(); collision && world.get_bool(projectile, "bCollideWorld")) {
        const auto shape = actor_shape(world, projectile);
        SweepHit hit;
        if (collision->line_trace(requested, requested, shape.half_extent, &hit, nullptr, -2.f,
                                  false, SweepContact::Clearance))
            return;
    }
    world.set_vec(projectile, "Location", requested);
}

void apply_reference_socket(Vm& vm, Object* weapon, Object* projectile, Object* trace,
                            Object* mesh, Name initial, Name reference, float range, float speed) {
    World& world = *vm.world;
    const int32_t location_space = integer(world, weapon, "ReferenceFireSocketLocationSpace", -1);
    const int32_t rotation_space = integer(world, weapon, "ReferenceFireSocketRotationSpace", -1);
    Vec3 location;
    Rot3 rotation;
    if ((location_space == 0 || rotation_space == 0) &&
        world_socket(vm, mesh, reference, &location, &rotation)) {
        if (location_space == 0) relocate(world, projectile, location);
        if (rotation_space == 0) world.set_rot(projectile, "Rotation", rotation);
    }
    if (location_space == 1 || rotation_space == 1) {
        auto* from = socket_definition(world, mesh, initial);
        auto* to = socket_definition(world, mesh, reference);
        if (from && to) {
            auto current = world.get_rot(projectile, "Rotation");
            if (location_space == 1) {
                const auto offset = subtract(world.get_vec(to, "RelativeLocation"),
                                             world.get_vec(from, "RelativeLocation"));
                float x[3], y[3], z[3];
                rot_axes(current.pitch, current.yaw, current.roll, x, y, z);
                const Vec3 delta{offset.x * x[0] + offset.y * y[0] + offset.z * z[0],
                                 offset.x * x[1] + offset.y * y[1] + offset.z * z[1],
                                 offset.x * x[2] + offset.y * y[2] + offset.z * z[2]};
                relocate(world, projectile, add(world.get_vec(projectile, "Location"), delta));
            }
            if (rotation_space == 1) {
                const auto first = world.get_rot(from, "RelativeRotation");
                const auto second = world.get_rot(to, "RelativeRotation");
                current.pitch = normalized(current.pitch + normalized(second.pitch - first.pitch));
                current.yaw = normalized(current.yaw + normalized(second.yaw - first.yaw));
                current.roll = normalized(current.roll + normalized(second.roll - first.roll));
                world.set_rot(projectile, "Rotation", current);
            }
        }
    }
    const auto direction = safe_normal(forward(world.get_rot(projectile, "Rotation")));
    world.set_vec(projectile, "Velocity", scale(direction, speed));
    if (world.get_object(trace, "TargetEnemyActor"))
        world.set_vec(trace, "DestLocation", add(world.get_vec(projectile, "Location"), scale(direction, range)));
}

}  // namespace

void init_projectile_trace(Vm& vm, Object* trace, Object* weapon, Object* projectile, float max_distance) {
    World& world = *vm.world;
    world.set_bool(trace, "bInRebounding", false);
    if (!projectile) return;
    auto* instigator = world.get_object(weapon, "Instigator");
    if (!weapon || !instigator) vm.fail(nullptr, "projectile trace initialization requires the firing weapon and its instigator");

    const float speed = world.get_float(trace, "RefSpeed");
    const bool use_reference = world.get_bool(weapon, "bUseReferenceFireSocket");
    const bool use_max = world.get_bool(trace, "bAlwaysMaxShotDistance");
    Name first = world.get_name(weapon, "RangeAttackSocket");
    Name reference;
    const bool has_reference = socket_at(world, weapon, integer(world, weapon, "CurrentRangeAttackSocketIndex", -1),
                                         &reference);
    if (!use_reference && has_reference) first = reference;

    Vec3 socket_location = world.get_vec(instigator, "Location");
    Rot3 socket_rotation = world.get_rot(instigator, "Rotation");
    Object* mesh = weapon_mesh(vm, weapon) ? weapon_mesh(vm, weapon) : nullptr;
    const uint8_t mode = world.get_byte(trace, "ProjInitType");
    if (world_socket(vm, mesh, first, &socket_location, &socket_rotation) && mode <= 1) {
        relocate(world, projectile, socket_location);
        const Vec3 position = world.get_vec(projectile, "Location");
#ifdef AMR_FIGHT_DIAGNOSTICS
        if (projectile_aim_trace())
            std::fprintf(stderr,
                "AIM reference %s socket=%s requested=%.4f,%.4f,%.4f rot=%d,%d,%d accepted=%.4f,%.4f,%.4f\n",
                projectile->path().c_str(), names().str(first).c_str(),
                socket_location.x, socket_location.y, socket_location.z,
                socket_rotation.pitch, socket_rotation.yaw, socket_rotation.roll,
                position.x, position.y, position.z);
#endif
        Vec3 dest = world.get_vec(trace, "DestLocation");
        if (mode == 0) {
            if (use_max) dest = add(socket_location, scale(safe_normal(subtract(dest, socket_location)), max_distance));
            const Vec3 velocity = scale(safe_normal(subtract(dest, position)), speed);
            world.set_vec(projectile, "Velocity", velocity);
            world.set_rot(projectile, "Rotation", direction_rotation(velocity));
        } else {
            const Rot3 aim = direction_rotation(subtract(dest, position));
            socket_rotation.yaw = bounded_angle(socket_rotation.yaw, aim.yaw,
                                                 world.get_float(trace, "AngleToleranceXY"));
            socket_rotation.pitch = bounded_angle(socket_rotation.pitch, aim.pitch,
                                                   world.get_float(trace, "AngleToleranceZ"));
            world.set_rot(projectile, "Rotation", socket_rotation);
            const Vec3 direction = safe_normal(forward(socket_rotation));
            world.set_vec(projectile, "Velocity", scale(direction, speed));
            if (use_max) dest = add(socket_location, scale(direction, max_distance));
        }
        if (use_max) {
            world.set_vec(trace, "DestLocation", dest);
            world.set_object(trace, "TargetEnemyActor", nullptr);
        }
        if (use_reference && has_reference)
            apply_reference_socket(vm, weapon, projectile, trace, mesh, first, reference, max_distance, speed);
    }

    const Vec3 position = world.get_vec(projectile, "Location");
    Vec3 destination = world.get_vec(trace, "DestLocation");
    Vec3 velocity = world.get_vec(projectile, "Velocity");
    if (world.get_bool(trace, "bNoXYAcceleration")) {
        const Vec3 segment = scale(safe_normal({velocity.x, velocity.y, 0.f}), max_distance);
        const float squared = dot(segment, segment);
        const float along = squared > 0.f
            ? std::clamp(dot(subtract(destination, position), segment) / squared, 0.f, 1.f) : 0.f;
        const Vec3 projected = add(position, scale(segment, along));
        destination.x = projected.x;
        destination.y = projected.y;
        world.set_vec(trace, "DestLocation", destination);
    }
    const Vec3 displacement = subtract(destination, position);
    const float alignment = dot(safe_normal(velocity), safe_normal(displacement));
    if (alignment > .0001f) {
        velocity = {velocity.x / alignment, velocity.y / alignment, velocity.z / alignment};
        world.set_vec(projectile, "Velocity", velocity);
    }
    const float distance = detmath::sqrt(dot(displacement, displacement));
    const float time = distance / speed;
    world.set_float(trace, "FlightTime", time);
    if (!world.get_bool(projectile, "bPersistentProjectile"))
        world.set_float(projectile, "LifeSpan", time + (max_distance - distance > .0001f ? 2.f : .2f));
    Vec3 acceleration{};
    if (world.get_bool(trace, "bNeedUpdateAccelarationWhenInit") && time > .0001f)
        acceleration = subtract(scale(displacement, 2.f / (time * time)), scale(velocity, 2.f / time));
    world.set_vec(projectile, "Acceleration", acceleration);
}

void relocate_pepper_projectile(Vm& vm, Object* trace, Object* weapon, Object* projectile) {
    if (!projectile || !weapon) return;
    World& world = *vm.world;
    Vec3 location = world.get_vec(projectile, "Location");
    Rot3 rotation = world.get_rot(projectile, "Rotation");
    if (world_socket(vm, weapon_mesh(vm, weapon), world.get_name(trace, "ReplacedFireSocket"),
                     &location, &rotation))
        relocate(world, projectile, location);
#ifdef AMR_FIGHT_DIAGNOSTICS
    if (projectile_aim_trace()) {
        const auto accepted = world.get_vec(projectile, "Location");
        const auto velocity = world.get_vec(projectile, "Velocity");
        std::fprintf(stderr,
            "AIM muzzle %s socket=%s requested=%.4f,%.4f,%.4f rot=%d,%d,%d accepted=%.4f,%.4f,%.4f velocity=%.4f,%.4f,%.4f\n",
            projectile->path().c_str(), names().str(world.get_name(trace, "ReplacedFireSocket")).c_str(),
            location.x, location.y, location.z, rotation.pitch, rotation.yaw, rotation.roll,
            accepted.x, accepted.y, accepted.z, velocity.x, velocity.y, velocity.z);
    }
#endif
}

namespace {

constexpr uint8_t kPhysProjectile = 6;
constexpr double kTrackerEpsilon = .0001;

template<class T>
T read_field(const Struct* type, const uint8_t* bytes, const char* field) {
    T value{};
    if (const auto* p = type->find_prop(names().make(field)))
        std::memcpy(&value, bytes + p->offset, sizeof value);
    return value;
}

template<class T>
void write_field(const Struct* type, uint8_t* bytes, const char* field, const T& value) {
    if (const auto* p = type->find_prop(names().make(field)))
        std::memcpy(bytes + p->offset, &value, sizeof value);
}

struct AttackRows {
    ScriptArray* array = nullptr;
    const Struct* type = nullptr;
    int32_t stride = 0;

    uint8_t* at(int32_t index) const {
        return static_cast<uint8_t*>(array->data) + size_t(index) * stride;
    }
};

AttackRows attack_rows(World& world, Object* projectile, const char* field) {
    Object* tracker = world.get_object(projectile, "RangeAttackActorList");
    const auto* p = world.prop_of(tracker, field);
    if (!tracker || !tracker->props || !p || p->pk != PropKind::Array) return {};
    const auto* inner = prop_inner(p);
    const auto* type = prop_struct_type(inner);
    if (!type) return {};
    return {reinterpret_cast<ScriptArray*>(tracker->props + p->offset), type, prop_element_stride(inner)};
}

void tick_tracker(const AttackRows& rows, float dt) {
    if (!rows.array) return;
    for (int32_t i = 0; i < rows.array->num; ++i) {
        auto* entry = rows.at(i);
        if (read_field<int32_t>(rows.type, entry, "LeftTriggerCount") <= 0) continue;
        const float left = read_field<float>(rows.type, entry, "LeftRetriggerTime") - dt;
        write_field(rows.type, entry, "LeftRetriggerTime", left < kTrackerEpsilon ? -1.f : left);
    }
}

uint8_t* tracked_target(const AttackRows& rows, const Object* target) {
    if (!rows.array) return nullptr;
    for (int32_t i = 0; i < rows.array->num; ++i)
        if (read_field<Object*>(rows.type, rows.at(i), "AttackActor") == target) return rows.at(i);
    return nullptr;
}

void register_body_hit(World& world, Object* projectile, const AttackRows& rows,
                       Object* target, uint8_t* entry) {
    const int32_t count = entry ? read_field<int32_t>(rows.type, entry, "LeftTriggerCount")
                                : integer(world, projectile, "RadiusAttackMaxTriggerCount");
    if (!entry) {
        const int32_t index = rows.array->num;
        array_resize(*rows.array, index + 1, rows.stride);
        entry = rows.at(index);
        write_field(rows.type, entry, "AttackActor", target);
        note_reference(world.get_object(projectile, "RangeAttackActorList"), target);
    }
    write_field(rows.type, entry, "LeftTriggerCount", count > 0 ? count - 1 : 0);
    write_field(rows.type, entry, "LeftRetriggerTime", world.get_float(projectile, "RadiusAttackRetrigerTime"));
    if (const auto* shield = rows.type->find_prop(names().make("bShieldDamage")); shield && shield->pk == PropKind::Bool)
        bool_set(shield, entry + shield->offset, false);
}

MeleeBounds segment_bounds(Vec3 start, Vec3 end) {
    MeleeBounds segment;
    segment.include(start);
    segment.include(end);
    return segment;
}

bool overlaps(MeleeBounds a, MeleeBounds b) {
    return a.valid && b.valid && a.min.x <= b.max.x && a.max.x >= b.min.x &&
           a.min.y <= b.max.y && a.max.y >= b.min.y &&
           a.min.z <= b.max.z && a.max.z >= b.min.z;
}

Object* object_at(World& world, Object* object, const char* field, int32_t index) {
    const auto* p = world.prop_of(object, field);
    const auto* inner = prop_inner(p);
    if (!inner || inner->pk != PropKind::Object || index < 0) return nullptr;
    const auto& values = *reinterpret_cast<const ScriptArray*>(object->props + p->offset);
    return values.data && index < values.num ? static_cast<Object* const*>(values.data)[index] : nullptr;
}

bool pawn_contact(World& world, Object* target, const ActorShape& shape, MeleeBounds segment) {
    const uint8_t mode = world.get_byte(target, "PawnDamageCollisionModeFilter");
    if (mode >= 1u) {
        Object* mesh = object_property(world, target, "Mesh");
        const int32_t index = integer(world, target, "CurrentCollisionPhysicsAssetID", -1);
        auto* asset = object_at(world, target, "CollisionPhysicsAssets", index);
        if (!asset) asset = world.get_object(mesh, "PhysicsAsset");
        if (!asset) asset = world.get_object(world.get_object(mesh, "SkeletalMesh"), "PhysicsAsset");
        if (mesh && asset) {
            std::vector<MeleeBounds> bodies;
            if (!weapon_melee_bounds(world, target, mesh, asset, bodies)) return false;
            return std::any_of(bodies.begin(), bodies.end(), [&](MeleeBounds box) {
                return overlaps(segment, box);
            });
        }
    }
    return shape.valid() &&
           overlaps(segment, segment_bounds(subtract(shape.location, shape.half_extent),
                                            add(shape.location, shape.half_extent)));
}

void projectile_touch(World& world, Object* projectile, Object* target, Object* component,
                      Vec3 location, Vec3 normal) {
    world.set_bool(projectile, "bAITouch", true);
    world.event_parms(projectile, "Touch", [&](Function* fn, uint8_t* parms) {
        write_field(fn, parms, "Other", target);
        write_field(fn, parms, "OtherComp", component);
        write_field(fn, parms, "HitLocation", location);
        write_field(fn, parms, "HitNormal", normal);
    });
}

void projectile_damage(World& world, Object* projectile, Object* instigator, Object* target,
                       Vec3 location, Vec3 direction) {
    const float damage = world.get_float(projectile, "Damage");
    auto* damage_type = object_property(world, projectile, "MyDamageType");
    auto* controller = world.get_object(instigator, "Controller");
    const Vec3 momentum = scale(direction, world.get_float(projectile, "MomentumTransfer"));
    world.event_parms(target, "TakeDamage", [&](Function* fn, uint8_t* parms) {
        const int32_t amount = int32_t(damage);
        write_field(fn, parms, "Damage", amount);
        write_field(fn, parms, "DamageAmount", amount);
        write_field(fn, parms, "InstigatedBy", controller);
        write_field(fn, parms, "EventInstigator", controller);
        write_field(fn, parms, "HitLocation", location);
        write_field(fn, parms, "Momentum", momentum);
        write_field(fn, parms, "DamageType", damage_type);
        write_field(fn, parms, "DamageCauser", projectile);
    });
}

bool sphere_overlaps(Vec3 center, float radius, const ActorShape& shape) {
    if (!shape.valid()) return false;
    const Vec3 delta = subtract(center, shape.location);
    const Vec3 gap{std::max(0.f, std::abs(delta.x) - shape.half_extent.x),
                   std::max(0.f, std::abs(delta.y) - shape.half_extent.y),
                   std::max(0.f, std::abs(delta.z) - shape.half_extent.z)};
    return dot(gap, gap) <= radius * radius;
}

void check_range_contacts(World& world, Object* projectile, Object* instigator, const AttackRows& rows,
                          Vec3 from, Vec3 to, float dt) {
    const auto displacement = subtract(to, from);
    const auto center = add(from, scale(displacement, .5f));
    const float radius = detmath::sqrt(dot(displacement, displacement)) * .5f +
                         world.get_float(projectile, "CheckRadius");
    const auto segment = segment_bounds(from, to);
    const auto direction = safe_normal(world.get_vec(projectile, "Velocity"));
    auto* pawn = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    auto* attached = world.linker().find_class("AliceGame.AliceGameNPCAttachedActor");
    auto* clone = world.linker().find_class("AliceGame.AliceClonePawn");
    auto* breakable = world.linker().find_class("AliceGame.GameBreakableActor");
    const Name nose_name{names().find("NoseActorBase")};
    const auto* nose_class = !nose_name.none() ? world.linker().find_class("AliceGame.NoseActorBase") : nullptr;
    const auto candidates = world.actors();
    for (auto* target : candidates) {
        if (target == projectile || target == instigator || !world.is_live(target) ||
            !world.get_bool(target, "bCollideActors")) continue;
        const bool hive = target->is_a(breakable);
        const bool kynapse = target->is_a(pawn);
        const bool nose = target->is_a(nose_class);
        if (!nose && !hive && !kynapse && !target->is_a(attached) && !target->is_a(clone)) continue;
        const auto shape = actor_shape(world, target);
        if (nose) {
            const auto location = world.get_vec(target, "Location");
            const auto offset = subtract(to, location);
            const auto from_center = subtract(center, location);
            const bool candidate = shape.valid() ? sphere_overlaps(center, radius, shape)
                                                  : dot(from_center, from_center) <= radius * radius;
            const float distance = detmath::sqrt(dot(offset, offset));
            const float cutoff = world.get_float(target, "HitRangeDistance") * dt * 60.240962982177734f;
#ifdef AMR_FIGHT_DIAGNOSTICS
            if (projectile_aim_trace() && (candidate || distance < 2400.f))
                std::fprintf(stderr,
                    "AIM snout t=%.6f %s target=%s candidate=%d from=%.4f,%.4f,%.4f to=%.4f,%.4f,%.4f distance=%.4f cutoff=%.4f admitted=%d\n",
                    world.time(), projectile->path().c_str(), target->path().c_str(), candidate,
                    from.x, from.y, from.z, to.x, to.y, to.z, distance, cutoff, candidate && distance < cutoff);
#endif
            if (!candidate || !(distance < cutoff)) continue;
            world.event_parms(target, "HitByRangeWeapon", [&](Function* fn, uint8_t* parms) {
                write_field(fn, parms, "Bullet", projectile);
            });
            projectile_touch(world, projectile, target, object_property(world, target, "CollisionComponent"),
                             to, safe_normal(offset));
            return;
        }
        // The cooked mesh forest supplies the hive's component line check
        // even when a mesh has no reflected bounds. A line hit is inside the
        // broad-phase sphere, since that sphere encloses the whole segment.
        if (hive) {
            if (shape.valid() && !sphere_overlaps(center, radius, shape)) continue;
            auto* geometry = collision_world();
            auto* component = object_property(world, target, "CollisionComponent");
            CollisionHit hit;
            if (!world.get_bool(target, "bCanBreakByAlice") || !geometry || !component ||
                !geometry->line_trace(from, to, {}, &hit, component) || hit.time >= 1.f)
                continue;
            projectile_damage(world, projectile, instigator, target, hit.location, direction);
            projectile_touch(world, projectile, target, component, hit.location, hit.normal);
            continue;
        }

        if (!sphere_overlaps(center, radius, shape)) continue;
        // Retail type 4 uses bit 15 of the pawn flag word, bSkipCheckEyeStaff.
        if (kynapse && world.get_bool(target, "bSkipCheckEyeStaff")) continue;
        if (!rows.array) continue;
        const uint8_t* entry = tracked_target(rows, target);
        if (entry && (read_field<int32_t>(rows.type, entry, "LeftTriggerCount") <= 0 ||
                      read_field<float>(rows.type, entry, "LeftRetriggerTime") >= kTrackerEpsilon))
            continue;
        if (!pawn_contact(world, target, shape, segment)) continue;
        if (world.get_bool(target, "bInShield")) {
            world.note_once("Pepper Grinder contact: shield geometry and rebound require their own handler");
            continue;
        }
        projectile_touch(world, projectile, target, shape.component, to, scale(direction, -1.f));
        const auto live_rows = attack_rows(world, projectile, "AttackPawnList");
        if (live_rows.array)
            register_body_hit(world, projectile, live_rows, target, tracked_target(live_rows, target));
        world.set_byte(target, "CurrentDmgStrength", world.get_byte(projectile, "DamageStrength"));
        projectile_damage(world, projectile, instigator, target, to, direction);
    }
}

void move_pepper_projectile(World& world, Object* projectile, float dt) {
    Vec3 velocity = world.get_vec(projectile, "Velocity");
    const Vec3 acceleration = world.get_vec(projectile, "Acceleration");
    if (dot(acceleration, acceleration) > 0.f) {
        velocity = add(velocity, scale(acceleration, dt));
        const float limit = world.get_float(projectile, "MaxSpeed");
        if (limit > 0.f && dot(velocity, velocity) > limit * limit)
            velocity = scale(safe_normal(velocity), limit);
        world.set_vec(projectile, "Velocity", velocity);
    }
    const auto from = world.get_vec(projectile, "Location");
    const auto to = add(from, scale(velocity, dt));
    CollisionHit hit;
    ActorLineTrace policy{projectile, ActorTraceTargets::World};
    policy.complex = world.get_bool(projectile, "bCollideComplex");
    const auto query = policy.geometry_query();
    auto* geometry = collision_world();
    bool blocked = false;
    if (geometry && world.get_bool(projectile, "bCollideWorld")) {
        const auto shape = actor_shape(world, projectile);
        blocked = geometry->line_trace(from, to, shape.half_extent, &hit, nullptr, -2.f, false,
                                       SweepContact::Any, &query);
    }
    world.set_vec(projectile, "Location", blocked ? hit.location : to);
    if (blocked) {
        world.event_parms(projectile, "HitWall", [&](Function* fn, uint8_t* parms) {
            write_field(fn, parms, "HitNormal", hit.normal);
            Object* wall = hit.source == CollisionSource::Bsp || !hit.actor ? world.world_info() : hit.actor;
            write_field(fn, parms, "Wall", wall);
            write_field(fn, parms, "WallComp", hit.component);
        });
    }
    if (world.is_live(projectile) && world.get_byte(projectile, "Physics") == kPhysProjectile &&
        world.get_bool(projectile, "bRotationFollowsVelocity"))
        world.set_rot(projectile, "Rotation", direction_rotation(world.get_vec(projectile, "Velocity")));
}

}  // namespace

void tick_pepper_projectile(World& world, Object* projectile, float dt) {
    if (dt > 0.f && world.get_byte(projectile, "Physics") == kPhysProjectile)
        move_pepper_projectile(world, projectile, dt);
    if (!world.is_live(projectile)) return;

    const auto pawns = attack_rows(world, projectile, "AttackPawnList");
    tick_tracker(attack_rows(world, projectile, "AttackActorList"), dt);
    tick_tracker(pawns, dt);
    if (auto* trace = world.get_object(projectile, "ProjTrace");
        trace && !world.get_bool(trace, "bInRebounding"))
        world.set_float(trace, "FlightTime", world.get_float(trace, "FlightTime") - dt);

    auto* instigator = world.get_object(projectile, "Instigator");
    const bool radius_mode = world.get_bool(projectile, "bInExplodeDamage");
    const bool final_pass = radius_mode && world.get_bool(projectile, "bNeedRangeAttackWhenExplode");
    if (instigator && (!radius_mode || final_pass)) {
        const auto from = world.get_vec(projectile, "LastLocation");
        const auto to = world.get_vec(projectile, "Location");
        check_range_contacts(world, projectile, instigator, pawns, from, to, dt);
        if (!world.is_live(projectile)) return;
        alice_projectile_aim_switch_contacts(world, projectile);
        if (!world.is_live(projectile)) return;
        if (final_pass) world.set_bool(projectile, "bNeedRangeAttackWhenExplode", false);
    }
    world.set_vec(projectile, "LastLocation", world.get_vec(projectile, "Location"));
}

}  // namespace amr
