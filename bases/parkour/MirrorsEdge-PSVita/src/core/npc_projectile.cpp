#include "npc_projectile.h"

#include <algorithm>
#include <cstring>
#include <string>

#include "actor_collision.h"
#include "combat_radius.h"
#include "animtree.h"
#include "kismet.h"
#include "movement.h"
#include "natives_kynapse.h"
#include "npc_notifies.h"
#include "projectile.h"
#include "ue_math.h"
#include "weapon_contact.h"
#include "world.h"

namespace amr {
namespace {
Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 scale(Vec3 a, float b) { return {a.x*b, a.y*b, a.z*b}; }
float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec3 normal(Vec3 v) {
    const float squared = dot(v, v);
    if (squared < 1.e-8f) return {};
    return squared == 1.f ? v : scale(v, 1.f / detmath::sqrt(squared));
}

template<class T> T get(const Struct* type, const uint8_t* bytes, const char* name, T fallback = {}) {
    const auto* p = type ? type->find_prop(names().make(name)) : nullptr;
    if (p && bytes && p->elem_size == sizeof(T)) std::memcpy(&fallback, bytes + p->offset, sizeof(T));
    return fallback;
}
template<class T> void set(const Struct* type, uint8_t* bytes, const char* name, T value) {
    const auto* p = type ? type->find_prop(names().make(name)) : nullptr;
    if (p && bytes && p->elem_size == sizeof(T)) std::memcpy(bytes + p->offset, &value, sizeof(T));
}

template<class T> T read(Object* object, const char* name, T fallback = {}) {
    return object ? get<T>(object->cls, object->props, name, fallback) : fallback;
}


void trace(World& world, const std::string& line) {
    if (auto* kismet = world.kismet(); kismet && kismet->trace_enabled())
        kismet->trace_line("f" + std::to_string(world.frame()) + " NPC projectile " + line);
}

void reset_projectile_impl(Vm& vm, Frame& frame, Object* weapon, Object* projectile) {
    if (!projectile) return;
    auto& world = *vm.world;
    auto* config = world.get_object(projectile, "ProjTrace");
    const bool direct = config &&
        (config->is_a(vm.linker().find_class("AliceGame.AliceGameProjectileTrace_DirectLine")) ||
         config->is_a(vm.linker().find_class("AliceGame.AliceGameProjectileTrace_DirectLineInfinity")));
    const bool curved = config && config->is_a(vm.linker().find_class("AliceGame.AliceGameProjectileTrace_CurveToDestNoXY"));
    if ((!direct && !curved) || !weapon || !weapon->is_a(vm.linker().find_class("AliceGame.WeaponForNPC")))
        vm.fail(&frame, "unresolved NPC projectile trace initializer: " + projectile->cls->path() +
            " weapon=" + (weapon ? weapon->cls->path() : "None") +
            " trace=" + (config ? config->cls->path() : "None"));
    auto* shooter = world.get_object(weapon, "Instigator");
    if (!shooter) return;
    const auto* brain = kynapse_controller_brain(world, world.get_object(shooter, "Controller"));
    auto* target = brain ? brain->enemy : nullptr;
    auto position = world.get_vec(projectile, "Location");
    auto velocity = world.get_vec(projectile, "Velocity");
    const float max_distance = world.get_float(projectile, "MaxShotDist");
    const float speed = world.get_float(projectile, "Speed");
    Vec3 destination = add(position, scale(normal(velocity), max_distance));
    if (target && !world.event_parms(target, "GetTargetLocation", [&](Function* fn, uint8_t* parms) {
        // The cooked/native wrappers use Weapon or W as the first argument.
        for (auto* p : fn->own_props) {
            if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Object) {
                put_object(parms + p->offset, weapon);
                break;
            }
        }
    }, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop) std::memcpy(&destination, parms + fn->return_prop->offset, sizeof(destination));
    }, true)) vm.fail(&frame, "NPC target GetTargetLocation failed");

    const auto sockets = read<ScriptArray>(weapon, "RangeAttackSocketArray");
    const int32_t index = read<int32_t>(weapon, "CurrentRangeAttackSocketIndex", -1);
    const Name socket = sockets.data && index >= 0 && index < sockets.num ?
        static_cast<const Name*>(sockets.data)[index] : world.get_name(weapon, "RangeAttackSocket");
    if (!(speed > 0.f)) vm.fail(&frame, "NPC projectile trace has nonpositive RefSpeed");
    if (direct || world.get_bool(weapon, "bUseReferenceFireSocket")) {
        world.set_object(config, "TargetEnemyActor", target);
        world.set_float(config, "RefSpeed", speed);
        world.set_vec(config, "DestLocation", destination);
        init_projectile_trace(vm, config, weapon, projectile, max_distance);
        position = world.get_vec(projectile, "Location");
    } else {
        Vec3 socket_location;
        Rot3 socket_rotation;
        if (animtree_world_socket(world, read<Object*>(shooter, "Mesh"), shooter, socket, &socket_location, &socket_rotation)) {
            world.event_parms(projectile, "SetLocation", [&](Function* fn, uint8_t* parms) {
                set(fn, parms, "NewLocation", socket_location);
            }, {}, true);
            position = world.get_vec(projectile, "Location");
            world.set_rot(projectile, "Rotation", socket_rotation);
            float vector[3];
            rot_to_vector(socket_rotation.pitch, socket_rotation.yaw, vector);
            velocity = scale({vector[0], vector[1], vector[2]}, speed);
        }
        const auto initial = npc_projectile_trace_init(position, velocity, destination, speed, max_distance,
            world.get_bool(config, "bNeedUpdateAccelarationWhenInit"));
        world.set_bool(config, "bInRebounding", false);
        world.set_object(config, "TargetEnemyActor", target);
        world.set_float(config, "RefSpeed", speed);
        world.set_float(config, "FlightTime", initial.flight_time);
        world.set_vec(config, "DestLocation", initial.destination);
        world.set_vec(projectile, "Velocity", initial.velocity);
        world.set_vec(projectile, "Acceleration", initial.acceleration);
        if (!world.get_bool(projectile, "bPersistentProjectile"))
            world.set_float(projectile, "LifeSpan", initial.life_span);
    }
    world.set_vec(projectile, "LastLocation", position);
    world.set_bool(projectile, "bInExplodeDamage", false);
    world.set_float(projectile, "RadiusDamageLeftTime", world.get_float(projectile, "RadiusDamageTime"));
    trace(world, "launch " + projectile->path() + " socket=" + names().str(socket) + " target=" +
          (target ? target->path() : "None") + " flight=" + std::to_string(world.get_float(config, "FlightTime")));
}

void get_target_location(Vm& vm, Frame& frame, Object* actor, uint8_t* result) {
    vm.get_object(frame);
    vm.get_bool(frame);
    vm.finish(frame);
    if (result) put_vec(result, vm.world->get_vec(actor, "Location"));
}

struct Tracker {
    ScriptArray* array = nullptr;
    Struct* type = nullptr;
    size_t stride = 0;
    uint8_t* item(int32_t i) const { return static_cast<uint8_t*>(array->data) + size_t(i)*stride; }
};

Tracker pawn_tracker(World& world, Object* projectile) {
    auto* info = world.get_object(projectile, "RangeAttackActorList");
    auto* prop = world.prop_of(info, "AttackPawnList");
    auto* elem = prop_inner(prop);
    auto* type = prop_struct_type(elem);
    if (!type || !info->props) return {};
    return {reinterpret_cast<ScriptArray*>(info->props + prop->offset), type, size_t(prop_element_stride(elem))};
}

void get_bottom_height(Vm& vm, Frame& frame, Object* pawn, uint8_t* result) {
    vm.finish(frame);
    auto& world = *vm.world;
    auto* cylinder = read<Object*>(pawn,"CylinderComponent");
    const auto world_z = cylinder ? std::optional<float>(collision_component_origin(world,pawn,cylinder).z) :
                                    std::nullopt;
    if (result) put_float(result,combat_bottom_height(world.get_vec(pawn,"Location").z,world_z,
                                                    world.get_float(cylinder,"CollisionHeight")));
}

void tick_tracker(const Tracker& tracker, float dt) {
    if (!tracker.array) return;
    for (int32_t i = 0; i < tracker.array->num; ++i) {
        auto* item = tracker.item(i);
        const float left = get<float>(tracker.type,item,"LeftRetriggerTime")-dt;
        set(tracker.type,item,"LeftRetriggerTime",left < .0001f ? -1.f : left);
    }
}

uint8_t* tracked(const Tracker& tracker, Object* target) {
    for (int32_t i = 0; tracker.array && i < tracker.array->num; ++i) {
        auto* item = tracker.item(i);
        if (get<Object*>(tracker.type,item,"AttackActor") == target) return item;
    }
    return nullptr;
}

void register_pawn_hit(World& world, Object* projectile, const Tracker& tracker, Object* target) {
    if (!tracker.array) return;
    auto* entry = tracked(tracker,target);
    if (!entry) {
        const auto i = tracker.array->num;
        array_resize(*tracker.array,i+1,tracker.stride);
        entry = tracker.item(i);
        set(tracker.type,entry,"AttackActor",target);
        note_reference(world.get_object(projectile,"RangeAttackActorList"),target);
        set(tracker.type,entry,"LeftTriggerCount",read<int32_t>(projectile,"RadiusAttackMaxTriggerCount",1));
    }
    set(tracker.type,entry,"LeftTriggerCount",get<int32_t>(tracker.type,entry,"LeftTriggerCount")-1);
    set(tracker.type,entry,"LeftRetriggerTime",world.get_float(projectile,"RadiusAttackRetrigerTime"));
}

void get_rebound_target(Vm& vm, Frame& frame, Object* actor, uint8_t* result) {
    vm.get_object(frame);
    vm.finish(frame);
    if (result) put_vec(result, vm.world->get_vec(actor, "Location"));
}

bool pawn_query(World& world, Object* pawn, const char* name) {
    bool result = false;
    world.event_parms(pawn, name, {}, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop) result = bool_get(fn->return_prop, parms + fn->return_prop->offset);
    });
    return result;
}

void pawn_line_check_material(Vm& vm, Frame& frame, Object*, uint8_t* result) {
    vm.finish(frame);
    if (result) put_bool(result, false);
}

// Alice's bounds lane does not have a hit triangle. Resolve feedback from
// the authored shield body (including its physical material and socket),
// not from the owner's body-damage material.
void shield_radius_effect(Vm& vm, Frame& frame, Object*, uint8_t*) {
    auto* target = vm.get_object(frame);
    uint8_t shield_scratch[8]{}, collision_scratch[32]{};
    Property* shield_prop = nullptr;
    auto* shield = vm.get_ref(frame, shield_scratch, &shield_prop);
    Property* result_prop = nullptr;
    auto* collision = vm.get_ref(frame, collision_scratch, &result_prop);
    vm.get_bool(frame);
    vm.finish(frame);
    const auto* result = prop_struct_type(result_prop);
    const auto* shield_type = prop_struct_type(shield_prop);
    if (!shield_type || (shield == shield_scratch && size_t(shield_type->props_size) > sizeof shield_scratch))
        return;
    const auto index = get<int32_t>(shield_type, shield, "ShieldIndex", -1);
    auto& w = *vm.world;
    if (!result || (collision == collision_scratch && size_t(result->props_size) > sizeof collision_scratch) ||
        index != 0 || !target || !target->props ||
        !target->is_a(w.linker().find_class("AliceGame.AlicePawn"))) return;
    const auto* p = w.prop_of(target, "AliceShield");
    const auto* info = prop_struct_type(p);
    if (!info) return;
    auto* asset = get<Object*>(info, target->props + p->offset, "ShieldPhysicsAsset");
    const auto bodies = read<ScriptArray>(asset, "BodySetup");
    for (int32_t i = 0; bodies.data && i < bodies.num; ++i) {
        auto* body = static_cast<Object* const*>(bodies.data)[i];
        if (!w.get_object(body, "PhysMaterial")) continue;
        set(result, collision, "HitBodySetUp", body);
        set(result, collision, "EffectSocketIndex", int32_t(-1));
        break;
    }
}

void shield_feedback(World& world, Object* projectile, Object* target, bool spin,
                     Vec3 position, Vec3 direction, bool area) {
    world.event_parms(projectile, "PlayShieldRangeAttackEffect", [&](Function* fn, uint8_t* parms) {
        set(fn, parms, "TargetPawn", target);
        set(fn, parms, "HurtOrigin", position);
        set(fn, parms, "HitNormal", direction);
        if (auto* p = fn->find_prop(names().make("bExplodeDamage")))
            bool_set(p, parms + p->offset, area);
        if (auto* p = fn->find_prop(names().make("ShieldResult"))) {
            const auto* type = prop_struct_type(p);
            auto* row = parms + p->offset;
            set(type, row, "ShieldIndex", int32_t(0));
            if (const auto* bit = type ? type->find_prop(names().make("bSpinningShield")) : nullptr)
                bool_set(bit, row + bit->offset, spin);
        }
    });
}

void return_projectile(World& world, Object* projectile, Object* target, Object* shooter, Vec3 position) {
    auto velocity = scale(world.get_vec(projectile, "Velocity"), -1.f);
    world.set_vec(projectile, "Velocity", velocity);
    if (auto* config = world.get_object(projectile, "ProjTrace")) {
        Vec3 destination = world.get_vec(shooter, "Location");
        world.event_parms(shooter, "GetReboundTargetLocation", [&](Function* fn, uint8_t* parms) {
            set(fn, parms, "RequestedBy", projectile);
        }, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) std::memcpy(&destination, parms + fn->return_prop->offset, sizeof destination);
        }, true);
        if (!world.is_live(projectile)) return;
        const bool always_max = world.get_bool(config, "bAlwaysMaxShotDistance");
        const auto rebound = npc_projectile_rebound(position, destination, world.get_float(config, "RefSpeed"),
                                                   world.get_float(projectile, "MaxShotDist"), always_max);
        velocity = rebound.velocity;
        world.set_object(config, "TargetEnemyActor", always_max ? nullptr : shooter);
        world.set_vec(config, "DestLocation", rebound.destination);
        world.set_bool(config, "bInRebounding", true);
        world.set_float(config, "FlightTime", rebound.flight_time);
        world.set_float(projectile, "LifeSpan", rebound.life_span);
        world.set_vec(projectile, "Velocity", velocity);
        world.set_vec(projectile, "Acceleration", rebound.acceleration);
        const float direction[] = {velocity.x, velocity.y, velocity.z};
        int32_t angles[3];
        vector_to_rot(direction, angles);
        world.set_rot(projectile, "Rotation", {angles[0], angles[1], angles[2]});
    }
    shield_feedback(world, projectile, target, true, position, normal(velocity), false);
    trace(world, "rebound " + projectile->path() + " toward " + shooter->path());
}

template<class Overlap>
ShieldTest alice_shield_contact(World& world, Object* alice, Vec3 incoming, bool spin, Overlap overlaps) {
    const auto* prop = world.prop_of(alice, "AliceShield");
    const auto* info = prop_struct_type(prop);
    if (!info || !pawn_query(world, alice, "IsShieldBlocking") || !world.is_live(alice) || !alice->props)
        return ShieldTest::Unavailable;
    const auto* data = alice->props + prop->offset;
    if (spin) {
        // The spinning lane uses the receiving pawn's bounds and front angles.
        const float direction[] = {incoming.x, incoming.y, incoming.z};
        int32_t angles[3]{};
        if (dot(incoming, incoming) >= .0001f) vector_to_rot(direction, angles);
        if (!vorpal_front_angles({angles[0], angles[1], angles[2]}, world.get_rot(alice, "Rotation"),
                                get<Rot3>(info, data, "ShieldOrientRefAngle"),
                                get<float>(info, data, "ShieldAreaAngle0"),
                                get<float>(info, data, "ShieldAreaAngle1"), dot(incoming, incoming)))
            return ShieldTest::Unavailable;
        std::vector<MeleeBounds> bounds;
        if (!combat_pawn_geometry(world, alice, 0, bounds)) return ShieldTest::Unavailable;
        return std::any_of(bounds.begin(), bounds.end(), overlaps) ? ShieldTest::Overlap : ShieldTest::Miss;
    }
    std::vector<MeleeBounds> bounds;
    if (!weapon_melee_bounds(world, alice, read<Object*>(alice, "Mesh"),
                             get<Object*>(info, data, "ShieldPhysicsAsset"), bounds))
        return ShieldTest::Unavailable;
    return std::any_of(bounds.begin(), bounds.end(), overlaps) ? ShieldTest::Overlap : ShieldTest::Miss;
}

void check_pawns(World& world, Object* projectile, Object* shooter, Vec3 last, Vec3 current, bool area) {
    if (!world.is_live(projectile) || (area && !world.is_live(shooter))) return;
    const auto query = projectile_query_sphere(area,last,current, world.get_float(projectile,"CheckRadius"),
                                                       world.get_float(projectile,"DamageRadius"));
    auto* npc_class = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    auto* alice_class = world.linker().find_class("AliceGame.AlicePawn");
    auto* clone_class = world.linker().find_class("AliceGame.AliceClonePawn");
    std::vector<Object*> candidates;
    for (auto* target : world.actors()) {
        if (!world.is_live(target) || !target->is_a(world.pawn_class())) continue;
        const auto shape = actor_shape(world,target);
        const auto center = shape.valid() ? shape.location : world.get_vec(target,"Location");
        if (combat_sphere_overlaps(query,{sub(center,shape.half_extent),add(center,shape.half_extent),true}))
            candidates.push_back(target);
    }
    for (auto* target : candidates) {
        if (!world.is_live(projectile)) return;
        if (!world.is_live(target)) continue;
        const auto tracker = pawn_tracker(world,projectile);
        if (!tracker.array) return;
        const bool valid = world.get_bool(target,"bCollideActors") && !world.get_bool(target,"bHidden") &&
                           read<int32_t>(target,"Health") > 0;
        const bool npc = target->is_a(npc_class);
        const bool player = target->is_a(alice_class) || target->is_a(clone_class);
        const auto* entry = tracked(tracker,target);
        const auto remaining = entry ? std::optional<int32_t>(get<int32_t>(tracker.type,entry,"LeftTriggerCount")) :
                                      std::nullopt;
        const bool tracker_admits = combat_tracker_admits(remaining, get<float>(tracker.type, entry, "LeftRetriggerTime"));
        const bool hit_npc = read<int32_t>(projectile,"bNPCProjectileHitNPC") != 0;
        const bool reboundable = read<int32_t>(projectile, "bReboundableNPCProjectile") != 0;
        const bool returning = !area && reboundable &&
            world.get_bool(world.get_object(projectile, "ProjTrace"), "bInRebounding");
        const bool admitted = returning ?
            npc_rebound_target_admitted(hit_npc, npc, target == shooter, valid && tracker_admits) :
            projectile_contact_admitted(valid, false, target == shooter, npc, player, hit_npc, tracker_admits, true);
        if (!admitted) continue;
        const auto overlap = [&](const MeleeBounds& bounds) {
            return area ? combat_sphere_overlaps(query,bounds) : npc_projectile_direct_overlap(last,current,bounds);
        };
        std::vector<MeleeBounds> bodies;
        const bool body_hit = combat_pawn_geometry(world,target,world.get_byte(target,"PawnDamageCollisionModeFilter"),bodies)
            && std::any_of(bodies.begin(),bodies.end(),overlap);
        const bool alice = target->is_a(alice_class);
        bool spin = false;
        ShieldTest shield = ShieldTest::Unavailable;
        if (alice && world.get_bool(target, "bInShield")) {
            spin = pawn_query(world, target, "IsDoingDeflectSpinning");
            shield = alice_shield_contact(world, target, scale(sub(current, last), -1.f), spin, overlap);
        } else if (body_hit && npc_can_shield(world,target)) {
            trace(world, std::string("unresolved NPC shield receiver for ") + target->path());
            return;
        }
        const auto lane = npc_projectile_shield_lane(static_cast<uint8_t>(shield), body_hit,
                                                       !area && reboundable && alice && spin,
                                                       world.is_live(shooter));
        if (lane == ProjectileShieldLane::AbandonReturn) return;
        if (lane == ProjectileShieldLane::Return) {
            return_projectile(world, projectile, target, shooter, current);
            return;
        }
        const bool shield_hit = lane == ProjectileShieldLane::Shield;
        if (shield_hit && world.is_live(shooter))
            shield_feedback(world, projectile, target, spin, current, normal(sub(current, last)), area);
        if ((!body_hit && !shield_hit) || !world.is_live(shooter)) continue;
        if (!world.is_live(projectile) || !world.is_live(target)) return;
        const Vec3 momentum = combat_safe_normal(sub(current,world.get_vec(target,"Location")));
        if (!area) {
            const auto shape = actor_shape(world,target);
            world.set_bool(projectile,"bAITouch",true);
            if (!world.event_parms(projectile,"Touch",[&](Function* fn,uint8_t* parms) {
                set(fn,parms,"Other",target);
                set(fn,parms,"OtherComp",shape.component);
                set(fn,parms,"HitLocation",current);
                set(fn,parms,"HitNormal",momentum);
            })) return;
            if (!world.is_live(projectile) || !world.is_live(shooter) || !world.is_live(target)) return;
            if (world.get_object(projectile,"RigidBall")) {
                trace(world,"unresolved NPC projectile RigidBall veto at 0x82AE686C");
                return;
            }
        }
        // Touch can put the projectile into cooked shutdown before this point.
        const auto hit_tracker = pawn_tracker(world,projectile);
        if (!hit_tracker.array) return;
        register_pawn_hit(world,projectile,hit_tracker,target);
        if (shield_hit) {
            if (!area) return;
            continue;
        }
        world.set_byte(target,"CurrentDmgStrength",world.get_byte(projectile,"DamageStrength"));
        const int32_t damage = radius_damage_packet(world.get_float(projectile,area ? "RadiusDamageValue" : "Damage"),
            read<int32_t>(projectile,"DamageForNPCs",-1),npc);
        auto* controller = world.get_object(shooter,"Controller");
        auto* damage_type = read<Object*>(projectile,"MyDamageType");
        npc_projectile_prepare_knockback(world,projectile,target,current);
        if (!world.is_live(projectile) || !world.is_live(shooter)) return;
        if (!world.is_live(target)) {
            if (!area) return;
            continue;
        }
        if (!world.event_parms(target,"TakeDamage",[&](Function* fn,uint8_t* parms) {
            set(fn,parms,"Damage",damage);
            set(fn,parms,"DamageAmount",damage);
            set(fn,parms,"EventInstigator",controller);
            set(fn,parms,"InstigatedBy",controller);
            set(fn,parms,"HitLocation",current);
            set(fn,parms,"Momentum",momentum);
            set(fn,parms,"DamageType",damage_type);
            set(fn,parms,"DamageCauser",projectile);
        })) return;
        trace(world,std::string(area ? "radius TakeDamage " : "TakeDamage ")+target->path()+
                    " raw="+std::to_string(damage)+" type="+
                    (damage_type ? names().str(damage_type->name) : std::string("None")));
        if (!area || !world.is_live(projectile)) return;
    }
}
}  // namespace

NpcProjectileTraceInit npc_projectile_trace_init(Vec3 position, Vec3 velocity, Vec3 destination,
                                                 float speed, float max_distance, bool accelerate) {
    const Vec3 segment = scale(normal({velocity.x, velocity.y, 0.f}), max_distance);
    const float squared = dot(segment, segment);
    const float along = squared > 0.f ? std::clamp(dot(sub(destination, position), segment) / squared, 0.f, 1.f) : 0.f;
    const Vec3 projected = add(position, scale(segment, along));
    destination.x = projected.x;
    destination.y = projected.y;
    const Vec3 displacement = sub(destination, position);
    const float alignment = dot(normal(velocity), normal(displacement));
    if (alignment > .0001f) velocity = {velocity.x/alignment, velocity.y/alignment, velocity.z/alignment};
    const float distance = detmath::sqrt(dot(displacement, displacement));
    const float time = distance / speed;
    const Vec3 acceleration = accelerate && time > .0001f ?
        sub(scale(displacement, 2.f/(time*time)), scale(velocity, 2.f/time)) : Vec3{};
    return {destination, velocity, acceleration, time, time + (max_distance-distance > .0001f ? 2.f : .2f)};
}

NpcProjectileTraceInit npc_projectile_rebound(Vec3 position, Vec3 destination, float speed,
                                             float max_range, bool always_max) {
    if (always_max) destination = add(position, scale(normal(sub(destination, position)), max_range));
    const auto delta = sub(destination, position);
    const float flight_time = (speed > 0.f ? detmath::sqrt(dot(delta, delta)) / speed : 0.f) + 10.f;
    return {destination, scale(normal(delta), speed), {}, flight_time, flight_time + .1f};
}

ProjectileShieldLane npc_projectile_shield_lane(uint8_t shield, bool body_hit,
                                                 bool return_eligible, bool source_live) {
    if (shield == 0 || (shield == 1 && body_hit)) {
        if (!return_eligible) return ProjectileShieldLane::Shield;
        return source_live ? ProjectileShieldLane::Return : ProjectileShieldLane::AbandonReturn;
    }
    return body_hit ? ProjectileShieldLane::Body : ProjectileShieldLane::None;
}

bool npc_rebound_target_admitted(bool hit_npc, bool npc, bool original, bool common_admission) {
    return common_admission && (hit_npc ? npc : original);
}

float npc_projectile_flight_time(float previous, float dt) { return previous - dt; }

bool npc_projectile_direct_overlap(Vec3 last, Vec3 current, const MeleeBounds& target) {
    MeleeBounds segment;
    segment.include(last);
    segment.include(current);
    return melee_bounds_overlap(segment, target);
}

bool npc_projectile_class_admitted(bool instigator, bool hit_npc, bool npc, bool player) {
    return !instigator && (player || (hit_npc && npc));
}

int32_t npc_projectile_direct_damage(float ordinary, int32_t npc_override, bool npc) {
    return radius_damage_packet(ordinary,npc_override,npc);
}

void reset_npc_projectile(Vm& vm, Frame& frame, Object* weapon, Object* projectile) {
    reset_projectile_impl(vm, frame, weapon, projectile);
}

void register_npc_projectile_natives(Vm& vm) {
    vm.register_native("AliceGame.AliceGameWeapon.ResetProjectileInitPara",
        [](Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
            auto* projectile = vm.get_object(frame);
            vm.finish(frame);
            reset_npc_projectile(vm, frame, weapon, projectile);
        });
    vm.register_native("Engine.Actor.GetTargetLocation", get_target_location);
    vm.register_native("Engine.Actor.GetReboundTargetLocation", get_rebound_target);
    vm.register_native("AliceGame.AliceGameKynapsePawn.GetReboundTargetLocation", get_rebound_target);
    vm.register_native("AliceGame.AliceGamePawn.GetBottomHeight", get_bottom_height);
    vm.register_native("Engine.Pawn.IsLineCheckPhysMatResult", pawn_line_check_material);
    vm.register_native("AliceGame.NpcProjectile.GetRadiusShieldDamageEffect", shield_radius_effect);
}

static void move_projectile(World& world, Object* projectile, float dt) {
    constexpr uint8_t phys_projectile = 6;
    if (!world.is_live(projectile)) return;
    if (!world.get_bool(projectile,"bInExplodeDamage") &&
        dt > 0.f && world.get_byte(projectile,"Physics") == phys_projectile) {
        auto velocity = world.get_vec(projectile, "Velocity");
        velocity = add(velocity, scale(world.get_vec(projectile, "Acceleration"), dt));
        const float limit = world.get_float(projectile, "MaxSpeed");
        if (limit > 0.f && dot(velocity, velocity) > limit*limit) velocity = scale(normal(velocity), limit);
        world.set_vec(projectile, "Velocity", velocity);
        const Vec3 position = world.get_vec(projectile, "Location");
        const Vec3 next = add(position, scale(velocity, dt));
        CollisionHit hit;
        ActorLineTrace policy{projectile, ActorTraceTargets::World};
        policy.complex = world.get_bool(projectile, "bCollideComplex");
        const auto query = policy.geometry_query();
        auto* geometry = collision_world();
        const bool blocked = geometry && world.get_bool(projectile, "bCollideWorld") &&
            geometry->line_trace(position, next, actor_shape(world, projectile).half_extent, &hit,
                                 nullptr, -2.f, false, SweepContact::Any, &query);
        world.set_vec(projectile, "Location", blocked ? hit.location : next);
        if (blocked) {
            if (!world.event_parms(projectile, "HitWall", [&](Function* fn, uint8_t* parms) {
                set(fn, parms, "HitNormal", hit.normal);
                auto* wall = hit.source == CollisionSource::Bsp || !hit.actor ? world.world_info() : hit.actor;
                set(fn, parms, "Wall", wall);
                set(fn, parms, "WallComp", hit.component);
            })) return;
        }
    }
}

// AliceGameProjectile range pass, AimSwitch lane. A successful component
// check is always a Touch, even if cooked DamageByProjectile vetoes the shot.
void alice_projectile_aim_switch_contacts(World& world, Object* projectile) {
    if (!world.is_live(projectile) ||
        !projectile->is_a(world.linker().find_class("AliceGame.AliceProjectile"))) return;
    auto* aim_switch = world.linker().find_class("AliceGame.AimSwitchActorBase");
    if (!aim_switch) return;
    const Vec3 last = world.get_vec(projectile, "LastLocation");
    const Vec3 current = world.get_vec(projectile, "Location");
    if (dot(sub(current, last), sub(current, last)) == 0.f) return;
    std::vector<Object*> candidates;
    for (auto* target : world.actors()) {
        if (world.is_live(target) && target->is_a(aim_switch) && world.get_bool(target, "bCollideActors"))
            candidates.push_back(target);
    }
    for (auto* target : candidates) {
        if (!world.is_live(projectile)) break;
        if (!world.is_live(target)) continue;
        Object* component = read<Object*>(target, "CollisionComponent");
        if (!actor_component_line_hit(world, target, component, last, current)) continue;
        world.event_parms(target, "DamageByProjectile", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props) {
                if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object) {
                    put_object(parms + p->offset, projectile);
                    break;
                }
            }
        });
        if (!world.is_live(projectile)) break;
        world.set_bool(projectile, "bAITouch", true);
        const Vec3 hit_normal = combat_safe_normal(sub(current, world.get_vec(target, "Location")));
        world.event_parms(projectile, "Touch", [&](Function* fn, uint8_t* parms) {
            set(fn, parms, "Other", target);
            set(fn, parms, "OtherComp", component);
            set(fn, parms, "HitLocation", current);
            set(fn, parms, "HitNormal", hit_normal);
        });
    }
}

void tick_alice_projectile(World& world, Object* projectile, float dt) {
    if (!world.is_live(projectile)) return;
    // The sweep is this tick's movement segment, even when placed projectiles
    // have never run a launch initializer. The world origin is a valid point.
    world.set_vec(projectile, "LastLocation", world.get_vec(projectile, "Location"));
    move_projectile(world, projectile, dt);
    alice_projectile_aim_switch_contacts(world, projectile);
    if (world.is_live(projectile))
        world.set_vec(projectile, "LastLocation", world.get_vec(projectile, "Location"));
}

void tick_npc_projectile(World& world, Object* projectile, float dt) {
    move_projectile(world, projectile, dt);
    if (!world.is_live(projectile)) return;
    if (auto* trace_config = world.get_object(projectile, "ProjTrace"); trace_config)
        world.set_float(trace_config, "FlightTime", npc_projectile_flight_time(world.get_float(trace_config, "FlightTime"), dt));
    tick_tracker(pawn_tracker(world,projectile),dt);
    auto* shooter = world.get_object(projectile,"Instigator");
    const auto current = world.get_vec(projectile,"Location");
    const bool exploding = world.get_bool(projectile,"bInExplodeDamage");
    // Physics can dispatch HitWall -> Explode before TickSpecial in this
    // same tick. The range continuation still needs the pre-impact segment.
    const float old_left = world.get_float(projectile,"RadiusDamageLeftTime");
    const auto plan = projectile_radius_tick_plan(!exploding || world.is_live(shooter),exploding,
        world.get_bool(projectile,"bNeedRangeAttackWhenExplode"),old_left,dt);
    if (plan.pass != ProjectilePass::None) {
        const bool area = plan.pass == ProjectilePass::Radius;
        if (area && old_left == world.get_float(projectile,"RadiusDamageTime"))
            trace(world,"radius begin "+projectile->path()+" value="+std::to_string(world.get_float(projectile,"RadiusDamageValue")));
        check_pawns(world,projectile,shooter,world.get_vec(projectile,"LastLocation"),current,area);
    }
    if (!world.is_live(projectile)) return;
    if (plan.pass == ProjectilePass::RangeOnce)
        world.set_bool(projectile,"bNeedRangeAttackWhenExplode",plan.continuation);
    if (plan.left != old_left) world.set_float(projectile,"RadiusDamageLeftTime",plan.left);
    world.set_vec(projectile,"LastLocation",current);
}
}  // namespace amr
