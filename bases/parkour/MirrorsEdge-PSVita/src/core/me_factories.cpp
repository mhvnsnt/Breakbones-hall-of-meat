#include "me_factories.h"

#include <cstdio>

#include "actor_collision.h"
#include "animtree.h"
#include "linker.h"
#include "me_level_factories.h"
#include "me_parkour.h"
#include "me_world.h"
#include "particle_source.h"
#include "world.h"

namespace amr {
namespace {
Object* spawn(World& w, Object* factory, const Vec3& at, const Rot3& rotation) {
    auto* type = me_made_class(factory);
    return type ? w.spawn(type, nullptr, Name{}, at, rotation, nullptr, nullptr, nullptr, me_factory_level(w, factory)) : nullptr;
}

// 0x00ee1d40, a mesh that can move.
Object* dynamic_mesh(World& w, Object* factory, const Vec3& at, const Rot3& rotation) {
    auto* actor = spawn(w, factory, at, rotation);
    auto* mesh = actor ? w.get_object(factory, "StaticMesh") : nullptr;
    auto* component = mesh ? w.get_object(actor, "StaticMeshComponent") : nullptr;
    if (!component) return actor;
    w.call_with_object(component, names().make("SetStaticMesh"), mesh, "StaticMeshComponent.SetStaticMesh");
    w.set_object(actor, "ReplicatedMesh", mesh);
    w.set_vec(actor, "DrawScale3D", w.get_vec(factory, "DrawScale3D"));
    w.set_bool(actor, "bNoEncroachCheck", w.get_bool(factory, "bNoEncroachCheck"));
    for (const char* flag : {"bNotifyRigidBodyCollision", "bUseCompartment", "bCastDynamicShadow"})
        w.set_bool(component, flag, w.get_bool(factory, flag));
    set_collision_type(w, actor, w.get_byte(factory, "CollisionType"));
    return actor;
}

// The one kind of distribution that the levels use here holds one vector.
Vec3 drawn(World& w, Object* factory, const char* field) {
    auto* distribution = w.get_object(factory, field);
    if (!distribution) return {};
    if (w.prop_of(distribution, "Constant")) return w.get_vec(distribution, "Constant");
    std::fprintf(stderr, "factory %s: %s is no constant, taken as zero\n", factory->path().c_str(), field);
    return {};
}

// 0x00ee1ea0, a loose thing with a speed.
Object* rigid_body(Vm& vm, Object* factory, const Vec3& at, const Rot3& rotation) {
    World& w = *vm.world;
    auto* actor = dynamic_mesh(w, factory, at, rotation);
    if (!actor) return nullptr;
    auto* component = w.get_object(actor, "StaticMeshComponent");
    Vec3 speed = w.get_vec(factory, "InitialVelocity");
    const Vec3 more = drawn(w, factory, "AdditionalVelocity");
    speed = {speed.x + more.x, speed.y + more.y, speed.z + more.z};
    Vec3 spin = drawn(w, factory, "InitialAngularVelocity");
    if (w.get_bool(factory, "bLocalSpaceInitialVelocity")) {
        const Quat turn = quat_from_rot(rotation);
        speed = quat_rotate(turn, speed);
        spin = quat_rotate(turn, spin);
    }
    w.set_byte(component, "RBChannel", w.get_byte(factory, "RBChannel"));
    w.set_bool(actor, "bDamageAppliesImpulse", w.get_bool(factory, "bDamageAppliesImpulse"));
    w.set_vec(actor, "Velocity", speed);
    if (!vm.me_state) return actor;
    auto& bodies = vm.me_state->rigid_bodies;
    if (auto* body = bodies.of(w, component, actor)) {
        body->angular = spin;
        const bool moves = speed.x != 0 || speed.y != 0 || speed.z != 0 || spin.x != 0 || spin.y != 0 || spin.z != 0;
        if (moves || w.get_bool(factory, "bStartAwake")) bodies.wake(component);
    }
    return actor;
}
}  // namespace

// 0x00ee1a67: a factory with bSpawnInSameLevel makes its thing in the level of its action, and the thing leaves with it.
Object* me_factory_level(World& w, Object* factory) {
    if (!w.get_bool(factory, "bSpawnInSameLevel")) return nullptr;
    const auto* type = w.linker().find_class("Engine.Level");
    Object* level = factory->outer;
    while (level && !(type && level->is_a(type))) level = level->outer;
    return level;
}

bool me_factory_create(Vm& vm, Object* factory, const Vec3& at, const Rot3& rotation, Object*& actor) {
    World& w = *vm.world;
    const auto kind = factory->cls->path();
    if (kind == "Engine.ActorFactoryRigidBody") actor = rigid_body(vm, factory, at, rotation);
    else if (kind == "Engine.ActorFactoryDynamicSM") actor = dynamic_mesh(w, factory, at, rotation);
    else if (kind == "Engine.ActorFactoryStaticMesh") actor = spawn(w, factory, at, rotation);  // its class is static: none
    else return false;
    return true;
}
}  // namespace amr
