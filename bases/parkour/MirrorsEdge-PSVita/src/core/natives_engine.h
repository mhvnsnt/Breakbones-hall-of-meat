// Engine natives the level actors call: transforms, collision flags, owner and
// base bookkeeping, and the actor iterators. Registered by function path, so
// the native indices and parameter lists come from the game's own packages.
#pragma once

#include <cstdint>
#include <functional>
#include "objects.h"

namespace amr {
struct Object;
struct Vec3;
void activate_particle_component(Object* component, Object* particle);
class World;
// Routes through the world's ParticleLife when it owns the component.
void activate_particle_component(World& world, Object* component, Object* particle);

// The flag writes the particle natives make without the lifecycle
// (particle_life 0), kept as the comparison path and for components that
// belong to class defaults or archetypes.
void particle_legacy_activate(Object* component, bool just_attached);
void particle_legacy_deactivate(Object* component);
void particle_legacy_set_template(Object* component, Object* system);

class World;
// The C++ AActor::setPhysics body behind Engine.Actor.SetPhysics: writes the
// mode and notifies the physics volume. Returns false when nothing changed.
bool update_actor_base(World& world, Object* actor, Object* base);
struct CollisionHit;
Object* component_hit_physical_material(World& world, CollisionHit& hit);
extern bool no_hit_materials;  // A/B control: a trace names the first override of the mesh, as before
Object* me_trace_physical_material(World& world, const CollisionHit& hit);  // DetermineCorrectPhysicalMaterial
Object* material_without_instances(World& world, Object* material);  // UMaterialInterface::GetMaterial
Object* mesh_first_material(World& world, Object* component, const CollisionHit& hit);  // UMeshComponent::GetMaterial(0)
bool actor_checked_far_move(World& world, Object* actor, Vec3 destination);
// Authored TdAIPlayAnimation overrides use FarMoveActor with bNoCheck.
bool actor_animation_far_move(World& world, Object* actor, Vec3 destination);
// Find the adjusted centre for a test-only FarMove without changing actor state.
bool actor_find_spot(World&, Object*, Vec3 extent, Vec3& destination);
bool actor_test_spot(World& world, Object* actor, Vec3& destination);

// Shared by the script native and SequenceEvent's bPlayerOnly gate.
bool actor_is_player_owned(World& world, Object* actor);
bool pawn_revert_slide_move(World& world, Object* pawn, Vec3 start);
void pawn_set_slide_base(World& world, Object* pawn, Object* base, Vec3 floor);
void pawn_find_base(World& world, Object* pawn);

bool actor_set_physics(World& world, Object* actor, uint8_t physics);
bool actor_set_physics(World& world, Object* actor, uint8_t physics, Object* floor_actor, Vec3 floor_normal);
float actor_gravity_z(World& world, Object* actor);
void set_mesh_material(World& world, Object* component, int32_t slot, Object* material);
void initialize_original_materials(World& world, Object* component);
void set_material_scalar_start_time(World& world, Object* instance, Name parameter, float offset);
void skeletal_detach_socket_child(World& world, Object* parent, Object* child);
void detach_registered_component(World& world, Object* owner, Object* component);

// Force-translucency proxy state after a request (retail 0x823F90E8): the
// signed rate (target - current) / duration on a fade lane longer than
// 0.0001 s. A short enable snaps current to target; a disable keeps a fade
// only below alpha 0.9999 and otherwise restores alpha 1 without one.
struct ForceTranslucencyProxy {
    float rate, current, target;
    bool fade;
};
ForceTranslucencyProxy force_translucency_proxy(bool enabled, float current, float target, float duration);

// PrimitiveComponent.EnableForceTranslucency (retail 0x823FC200). Refuses a
// request equal to the current state or a component without an owner and
// keeps the parameters. An enable writes the target alpha and sort priority,
// a disable target alpha 1; both write the duration and the proxy state.
bool primitive_enable_force_translucency(World& world, Object* component, bool enabled, float alpha,
                                         float duration, int32_t sort_priority, bool camera);

// The KillParticlesForced walk: visits the component's non-null
// EmitterInstances slots in ascending order with (slot, instance, argument),
// where argument is the force-kill call's 0.
void for_each_emitter_instance_slot(
    Object* component, const std::function<void(int32_t, uint32_t, int32_t)>& kill);

class Vm;
class World;
NativeFn alice_camera_project_native();

void tick_camera_anims(World& world, Object* camera, float dt);

// Registers the Engine.Actor, Engine.WorldInfo, Engine.DecalComponent and
// Engine.InterpActor natives implemented in natives_engine.cpp. `world` is
// used for actor enumeration, property access and events; Vm::world is set by
// World's constructor, so the two must be the same object.
void register_engine_actor_natives(Vm& vm, World& world);

// UMaterialInterface::GetPhysicalMaterial: the own one, else for an instance that of its parent.
Object* render_physical_material(World& world, Object* material);

// AActor::FastTrace: something of the world is between the two places.
bool fast_trace_blocked(World& world, Object* self, Vec3 start, Vec3 end, Vec3 extent, bool bullet);

std::string me_map_name(const std::string& file, const std::string& title, bool prefix);  // WorldInfo.GetMapName

}  // namespace amr
