#include "find_spot.h"
#include "checkpoint_runtime.h"
// Engine natives of the first level: actor transforms, collision flags,
// ownership, bases, the actor iterators and the small WorldInfo/component
// queries the level packages call.
//
// Behaviour follows the game's own recompiled bodies (the SUB_ addresses are
// in docs/ENGINE_NATIVES.md). Many of them are thin wrappers over a virtual
// AActor method: the wrapper only reads its parameters and forwards. We keep
// the script-visible part (property writes, events, return values) and log
// once, per native, when a system this runtime does not have (collision,
// physics simulation, render/attached components, level streaming, local
// players) would have done more. Nothing is silently stubbed.
#include "me_flare.h"
#include "natives_engine.h"
#include "me_trace.h"
#include "projectile.h"
#include "particle_life.h"
#include "me_decal_marks.h"

#include "perf.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "props.h"
#include "actor_collision.h"
#include "animtree.h"
#include "face_anim.h"
#include "streaming.h"
#include "weapon_contact.h"
#include "npc_projectile.h"
#include "clock_bomb.h"

#include "audio_runtime.h"
#include "collision.h"
#include "collision_instanced.h"
#include "detmath.h"
#include "kismet.h"
#include "mesh.h"
#include "me_matinee.h"
#include "me_parkour.h"
#include "me_ai.h"
#include "me_helicopter.h"
#include "me_native_gaps.h"
#include "me_ai.h"
#include "me_navigation.h"
#include "me_ragdoll.h"
#include "me_world.h"
#include "movement.h"
#include "npc_notifies.h"
#include "package.h"
#include "particle_source.h"
#include "host_checks.h"
#include "pc_matrix.h"
#include "player.h"
#include "ue_math.h"
#include "vm.h"
#include "world.h"

namespace amr {
#if ME_HOST_CHECKS
bool no_hit_materials = std::getenv("ME_NO_HIT_MATERIALS") != nullptr;
#else
bool no_hit_materials = false;
#endif
namespace {

// The fixed render surface this runtime presents, and the engine camera's
// cooked clipping planes, used by AlicePlayerCamera.Project.
constexpr float kRuntimeSurfaceWidth = 960.f;
constexpr float kRuntimeSurfaceHeight = 544.f;
constexpr float kProjectNear = 16.f;
constexpr float kProjectFar = 20000.f;
constexpr float kPiOver180 = 3.14159265358979323846f / 180.f;

World& W(Vm& vm, Frame& f) {
    if (!vm.world) vm.fail(&f, "engine native called without a World");
    return *vm.world;
}

// One log line per native for the part that the runtime cannot simulate.
void log_once(Vm& vm, const char* native, const char* what) {
    if (vm.world) {
        char buffer[256];
        const size_t a = std::strlen(native), b = std::strlen(what);
        if (a + 2 + b <= sizeof buffer) {
            std::memcpy(buffer, native, a);
            std::memcpy(buffer + a, ": ", 2);
            std::memcpy(buffer + a + 2, what, b);
            const auto& notes = vm.world->notes();
            if (notes.find(std::string_view(buffer, a + 2 + b)) != notes.end()) return;
        }
    }
    const std::string text = std::string(native) + ": " + what;
    if (vm.world) vm.world->note_once(text);
    else vm.log().push_back(text);
}

// Newly reached when a live RouteBeginPlay visits WorldInfo's spawned manager.
// The native wrapper sub_82A8A058 forwards to virtual slot 1032. This runtime
// has no fracture-part pool/rigid-body system; retain that explicit limitation.
void n_CreateFSMParts(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
    log_once(vm, "Engine.FractureManager.CreateFSMParts",
             "fracture-part pool and rigid bodies are not simulated");
}

// --- property access -------------------------------------------------------
// World only exposes get/set for Bool, Float, Object, Name, Vector and
// Rotator. The natives here also need byte values (Physics, CollisionType),
// component references (CollisionComponent) and the owner's Children array,
// so those go through World::prop() and the property storage directly.

Object* get_obj_ref(World& w, Object* o, const char* name) {
    Property* p = w.prop(name);
    if (!p || !o || !o->props) return nullptr;
    if (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class)
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

// A property declared outside Engine.Actor (Controller.Player, Pawn...) needs
// the object's own class, not the World's Actor-only memo.
Object* obj_ref(World& w, Object* o, const char* name) {
    Property* p = w.prop_of(o, name);
    if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component &&
               p->pk != PropKind::Class) || !o || !o->props)
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

uint8_t get_byte(World& w, Object* o, const char* name, uint8_t def) {
    Property* p = w.prop(name);
    if (!p || p->pk != PropKind::Byte || !o || !o->props) return def;
    return o->props[p->offset];
}

void set_byte(World& w, Object* o, const char* name, uint8_t v) {
    Property* p = w.prop(name);
    if (!p || p->pk != PropKind::Byte || !o || !o->props) return;
    o->props[p->offset] = v;
}

// A component's properties are not on Engine.Actor, so they are looked up on
// the component object's own class.
Property* class_prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

void set_float_on(Object* o, const char* name, float v) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return;
    std::memcpy(o->props + p->offset, &v, 4);
}

void set_bool_on(Object* o, const char* name, bool v) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return;
    bool_set(p, o->props + p->offset, v);
}

void set_int_on(Object* o, const char* name, int32_t v) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Int || !o->props) return;
    std::memcpy(o->props + p->offset, &v, 4);
}

bool bool_on(Object* o, const char* name) {
    Property* p = class_prop(o, name);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}

float float_on(Object* o, const char* name, float def) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return def;
    float v = def;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

int32_t int_on(Object* o, const char* name, int32_t def = 0) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Int || !o->props) return def;
    int32_t v = def;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

ScriptArray* object_array(Object* owner, const char* field) {
    Property* ap = class_prop(owner, field);
    if (!ap || ap->pk != PropKind::Array || !owner->props) return nullptr;
    Property* inner = prop_inner(ap);
    if (!inner || (inner->pk != PropKind::Object && inner->pk != PropKind::Component) ||
        inner->elem_size != sizeof(Object*)) return nullptr;
    return reinterpret_cast<ScriptArray*>(owner->props + ap->offset);
}

Object* object_array_at(const ScriptArray& arr, int32_t i) {
    Object* item = nullptr;
    std::memcpy(&item, static_cast<uint8_t*>(arr.data) + size_t(i) * sizeof item, sizeof item);
    return item;
}

void object_array_remove_at(ScriptArray& arr, int32_t i) {
    constexpr size_t size = sizeof(Object*);
    auto* slot = static_cast<uint8_t*>(arr.data) + size_t(i) * size;
    std::memmove(slot, slot + size, size_t(arr.num - i - 1) * size);
    array_resize(arr, arr.num - 1, size);
}

bool array_remove(Object* owner, const char* field, Object* item) {
    ScriptArray* arr = object_array(owner, field);
    if (!arr) return false;
    for (int32_t i = 0; i < arr->num; ++i) {
        if (object_array_at(*arr, i) != item) continue;
        object_array_remove_at(*arr, i);
        return true;
    }
    return false;
}

void array_add(Object* owner, const char* field, Object* item) {
    ScriptArray* arr = object_array(owner, field);
    if (!arr) return;
    for (int32_t i = 0; i < arr->num; ++i)
        if (object_array_at(*arr, i) == item) return;
    array_resize(*arr, arr->num + 1, sizeof item);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * sizeof item,
                &item, sizeof item);
    note_reference(owner, item);
}

// First Object/Component/Class parameter, filled from `arg` (an Object**).
void fill_first_object_parm(Function* fn, uint8_t* parms, const void* arg) {
    for (Property* p : fn->own_props) {
        if (!(p->prop_flags & CPF_Parm)) continue;
        if (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class)
            continue;
        std::memcpy(parms + p->offset, arg, sizeof(Object*));
        return;
    }
}

bool same_vec(const Vec3& a, const Vec3& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool same_rot(const Rot3& a, const Rot3& b) {
    return a.pitch == b.pitch && a.yaw == b.yaw && a.roll == b.roll;
}

// --- transforms ------------------------------------------------------------
bool far_move_actor(World& world, Object* actor, Vec3 destination, bool no_check, bool attached_move);

// The retail execs 0x82588838 / 0x825888D0 share FarMoveActor with the
// Alice pawn wrapper. Keep the old direct write for legacy replay tapes.
void set_location(Vm& vm, Frame& f, Object* self, uint8_t* r, const char* native, bool no_check) {
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    vm.finish(f);
    World& w = W(vm, f);
    // A checkpoint move must also detach the pawn from a cinematic
    // bone. Otherwise the next Matinee tick rewinds the teleport.
    // On PC every teleported pawn also loses its Base and gets a flat Floor
    // (measured, tools/pc_oracle/tapes/sp00_stairs.tape).
    if (retail_extent_enabled() || (vm.me_state && (obj_ref(w, self, "BaseSkelComponent") ||
                                                    (self && self->is_a(w.pawn_class()))))) {
        const bool moved = far_move_actor(w, self, loc, no_check, false);
        if (r) put_bool(r, moved);
        return;
    }
    if (!self || !w.is_live(self)) {
        if (r) put_bool(r, false);
        return;
    }
    if (same_vec(w.get_vec(self, "Location"), loc)) {
        if (r) put_bool(r, true);
        return;
    }
    w.set_vec(self, "Location", loc);
    // SetLocation can reset the same pawn between two movement ticks.
    // Leave the old brush now, before TdPawn.Tick can re-enter its move
    // using the previous ActiveMovementVolume at the new location.
    if (vm.me_state && self->is_a(w.pawn_class()))
        actor_refresh_destination_zone(w, self);
    log_once(vm, native,
             "the pawn physics tick sweeps its own moves (movement.cpp), but this script move is "
             "not swept and moves no based actors or component transforms; Location is written "
             "directly");
    if (r) put_bool(r, true);
}

struct RotationAxes {
    float x[3], y[3], z[3];

    explicit RotationAxes(Rot3 rotation) {
        rot_axes(rotation.pitch, rotation.yaw, rotation.roll, x, y, z);
    }

    Vec3 project(Vec3 direction) const {
        return {direction.x * x[0] + direction.y * x[1] + direction.z * x[2],
                direction.x * y[0] + direction.y * y[1] + direction.z * y[2],
                direction.x * z[0] + direction.y * z[1] + direction.z * z[2]};
    }

    Vec3 expand(Vec3 local) const {
        return {local.x * x[0] + local.y * y[0] + local.z * z[0],
                local.x * x[1] + local.y * y[1] + local.z * z[1],
                local.x * x[2] + local.y * y[2] + local.z * z[2]};
    }
};

Vec3 actor_draw_scale(World& world, Object* actor) {
    const float scalar = world.get_float(actor, "DrawScale");
    const auto axes = world.get_vec(actor, "DrawScale3D");
    return {axes.x * scalar, axes.y * scalar, axes.z * scalar};
}

Object* sister_portal(World& world, Object* portal) {
    auto* capture = obj_ref(world, portal, "SceneCapture");
    auto* capture_class = world.linker().find_class("Engine.SceneCapturePortalComponent");
    if (!capture || !capture->is_a(capture_class)) return nullptr;
    return world.get_object(portal, "SisterPortal");
}

// The direction path uses orientation only. A hit point goes through the
// actor transforms, including PrePivot, and reflects across the portal plane.
void n_TransformPortalDirection(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 value{};
    vm.get_struct(f, &value, sizeof value);
    vm.finish(f);
    World& world = W(vm, f);
    if (auto* sister = sister_portal(world, self)) {
        const RotationAxes source(world.get_rot(self, "Rotation"));
        const RotationAxes destination(world.get_rot(sister, "Rotation"));
        value = destination.expand(source.project(value));
    }
    if (result) put_vec(result, value);
}

void n_TransformPortalHit(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 value{};
    vm.get_struct(f, &value, sizeof value);
    vm.finish(f);
    World& world = W(vm, f);
    if (auto* sister = sister_portal(world, self)) {
        const RotationAxes source(world.get_rot(self, "Rotation"));
        const auto origin = world.get_vec(self, "Location");
        const auto pivot = world.get_vec(self, "PrePivot");
        const auto scale = actor_draw_scale(world, self);
        const auto relative = source.project({value.x - origin.x, value.y - origin.y, value.z - origin.z});
        Vec3 local{-(relative.x / scale.x + pivot.x),
                   relative.y / scale.y + pivot.y, relative.z / scale.z + pivot.z};
        const RotationAxes destination(world.get_rot(sister, "Rotation"));
        const auto destination_origin = world.get_vec(sister, "Location");
        const auto destination_pivot = world.get_vec(sister, "PrePivot");
        const auto destination_scale = actor_draw_scale(world, sister);
        const auto offset = destination.expand({(local.x - destination_pivot.x) * destination_scale.x,
                                                (local.y - destination_pivot.y) * destination_scale.y,
                                                (local.z - destination_pivot.z) * destination_scale.z});
        value = {destination_origin.x + offset.x, destination_origin.y + offset.y, destination_origin.z + offset.z};
    }
    if (result) put_vec(result, value);
}

// AActor Move (native 266, retail 0x82588738): GWorld->MoveActor(this, Delta,
// Rotation, 0, Hit), the same mover call moveSmooth makes. Without collision
// sweeps the live actor moves by the whole delta and the move succeeds.
void n_Move(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 delta{};
    vm.get_struct(f, &delta, sizeof delta);
    vm.finish(f);
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) {
        if (r) put_bool(r, false);
        return;
    }
    Vec3 loc = w.get_vec(self, "Location");
    loc.x += delta.x;
    loc.y += delta.y;
    loc.z += delta.z;
    w.set_vec(self, "Location", loc);
    log_once(vm, "Engine.Actor.Move",
             "collision sweeps, base movement and component transforms are not simulated; "
             "Location moves by the whole delta");
    if (r) put_bool(r, true);
}

constexpr uint8_t me_uncontrolled_fall = 72;

// The generic blend tree doesn't select the Td movement branch. Use the
// live slots so the authored camera joints follow the pose. On recovery,
// never interrupt FallingLandDie or another clip that replaced the loop.
void me_fall_pose(World& w, Object* pawn, bool play) {
    const auto clip = names().make("fallinguncontrolled");
    for (const char* key : {"CustomCannedNode1p", "CustomCannedNode3p"}) {
        auto* slot = w.get_object(pawn, key);
        auto* tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
        if (!tree) continue;
        if (play && tree->find_sequence(clip))
            tree->play_custom_anim(slot, clip, 1.f, .2f, .2f, true, true, 0.f);
        else if (!play && tree->played_animation(slot) == clip &&
                 w.get_bool(tree->custom_sequence(slot), "bPlaying")) {
            // A Td slot blends to its source but a looping child has no
            // natural end. Stop advancing the fall and blend from the
            // current pose without rewinding the camera to frame zero.
            tree->stop_custom_anim(slot, .2f);
            w.set_bool(tree->custom_sequence(slot), "bPlaying", false);
        }
    }
}

void me_fall_impact(Vm& vm, Object* pawn) {
    if (auto* audio = audio_instance(vm); audio && audio->ready()) {
        auto* cue = vm.linker().find("A_Bodyfalls.Faith.Death_Impact", "SoundCue");
        if (cue) audio->actor_play_sound(pawn, cue, nullptr, false, nullptr);
    }
}

void n_SetLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    // SP00 PreventDeath resets the same pawn synchronously inside Landed. Her health is back when Landed asks for the
    // sound of the impact, so the training has none.
    if (vm.me_state && f.node && f.node->name == names().make("ResetPlayer") &&
        f.node->outer == vm.linker().find_class("TdGame.TdSPTutorialGame") &&
        vm.world->get_byte(self, "MovementState") == me_uncontrolled_fall) {
        // The script has just started its own blink, black at once.
        if (auto* hud = vm.me_state->hud) white_fades_off ? hud->checkpoint_blackout() : hud->clear_death();
        me_fall_pose(*vm.world, self, false);
    }
    set_location(vm, f, self, r, "Engine.Actor.SetLocation", false);
}
void n_SetLocationNoCheck(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    set_location(vm, f, self, r, "Engine.Actor.SetLocationNoCheck", true);
}

// AActor::SetRotation (SUB_82588968 -> SUB_826A6A38): forwards to the C++
// rotation setter, which returns false for a dead actor.
void n_SetRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Rot3 rot{};
    vm.get_struct(f, &rot, sizeof rot);
    vm.finish(f);
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) {
        if (r) put_bool(r, false);
        return;
    }
    if (same_rot(w.get_rot(self, "Rotation"), rot)) {
        if (r) put_bool(r, true);
        return;
    }
    w.set_rot(self, "Rotation", rot);
    log_once(vm, "Engine.Actor.SetRotation",
             "attached actors and component transforms are not rotated; Rotation is written directly");
    if (r) put_bool(r, true);
}

// AActor::SetPhysics (SUB_82672A28): reads the new EPhysics and calls the C++
// setter, which notifies the current physics volume with PhysicsChangedFor.
void n_SetPhysics(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t physics = vm.get_byte(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!actor_set_physics(w, self, physics)) return;
    log_once(vm, "Engine.Actor.SetPhysics",
             "rigid-body physics is not implemented (the pawn tick simulates walking and falling, "
             "movement.cpp); Physics is written and PhysicsChangedFor is notified");
}

// AActor::SetHidden (SUB_8258A2F8): bHidden, then mark the components' render
// state dirty.
void n_SetHidden(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool hidden = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    if (w.get_bool(self, "bHidden") == hidden) return;
    w.set_bool(self, "bHidden", hidden);
    log_once(vm, "Engine.Actor.SetHidden",
             "render components are not simulated; bHidden is written without marking components "
             "dirty");
}

// AActor::SetDrawScale / SetDrawScale3D (SUB_825885F8 / SUB_825886A0): write the
// property and mark components dirty.
void n_SetDrawScale(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float scale = vm.get_float(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_float(self, "DrawScale", scale);
    log_once(vm, "Engine.Actor.SetDrawScale",
             "component transforms and bounds are not simulated; DrawScale is written");
}
void n_SetDrawScale3D(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 scale{};
    vm.get_struct(f, &scale, sizeof scale);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_vec(self, "DrawScale3D", scale);
    log_once(vm, "Engine.Actor.SetDrawScale3D",
             "component transforms and bounds are not simulated; DrawScale3D is written");
}

// --- collision -------------------------------------------------------------
// AActor::SetCollision (SUB_826A6398 -> SUB_8245F188). The retail
// profile uses the current actor flags for omitted arguments and ends
// existing touches on disable. Neither lane rewrites CollisionType.
void n_SetCollision(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool col = vm.get_bool(f);
    const bool col_given = f.parm_buffer || vm.last_parm_given();
    bool block = vm.get_bool(f);
    const bool block_given = f.parm_buffer || vm.last_parm_given();
    bool ignore = vm.get_bool(f);
    const bool ignore_given = f.parm_buffer || vm.last_parm_given();
    vm.finish(f);
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    const bool retail = retail_extent_enabled();
    if (retail) {
        const bool old_col = w.get_bool(self, "bCollideActors");
        const bool old_block = w.get_bool(self, "bBlockActors");
        const bool old_ignore = w.get_bool(self, "bIgnoreEncroachers");
        if (!col_given) col = old_col;
        if (!block_given) block = old_block;
        if (!ignore_given) ignore = old_ignore;
        if (col == old_col && block == old_block && ignore == old_ignore) return;
        if (old_col && !col) actor_clear_collision_touches(w, self);
        if (!w.is_live(self)) return;
    }
    w.set_bool(self, "bCollideActors", col);
    w.set_bool(self, "bBlockActors", block);
    w.set_bool(self, "bIgnoreEncroachers", ignore);
    if (retail) {
        actor_refresh_collision_components(self);
#ifndef __vita__
        static const bool trace_moves = std::getenv("AMR_MOVE_TRACE") != nullptr;
        if (trace_moves) {
            std::printf("move tick %d SetCollision %s collide=%d block=%d ignore=%d world=%d type=%u\n",
                        w.frame(), self->path().c_str(), col, block, ignore,
                        w.get_bool(self, "bCollideWorld"), unsigned(w.get_byte(self, "CollisionType")));
        }
#endif
        w.event(self, "CollisionChanged");
    }
    log_once(vm, "Engine.Actor.SetCollision",
             "the flags are written and the touch pass reads them; encroachment checks are not "
             "simulated");
}

// AActor::SetCollisionSize (SUB_825884C0 -> SUB_8245F9B0): writes the height
// and radius on the CylinderComponent and updates its bounds.
void n_SetCollisionSize(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float radius = vm.get_float(f);
    float height = vm.get_float(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    if (Object* comp = get_obj_ref(w, self, "CollisionComponent")) {
        set_float_on(comp, "CollisionHeight", height);
        set_float_on(comp, "CollisionRadius", radius);
    }
    log_once(vm, "Engine.Actor.SetCollisionSize",
             "the cylinder primitives serve movement and touch as boxes (actor_collision.cpp), "
             "but this write rebuilds nothing; the height and radius are written to "
             "CollisionComponent when it exists");
}

// AActor::SetCollisionType (SUB_82588570 -> SUB_8245EA58). The current
// CollisionComponent, not just brush actors, supplies the trace channels.
void n_SetCollisionType(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const uint8_t type = vm.get_byte(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!w.is_live(self)) return;
    if (!set_collision_type(w, self, type)) return;
    log_once(vm, "Engine.Actor.SetCollisionType",
             "collision flags update live; PhysX reattachment and immediate touch refresh are not modeled");
}

// AActor::SetTickIsDisabled (SUB_8258A800 -> SUB_82460C68): moves the actor
// between the level's ticking lists. World::tick checks the same property, so
// the flag alone is equivalent here.
void n_SetTickIsDisabled(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool disabled = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_bool(self, "bTickIsDisabled", disabled);
}

// --- ownership and base ----------------------------------------------------
// AActor::SetOwner (SUB_82588D68 -> SUB_82461130): rejects a dead actor, a
// self/cycle base, tells the old owner LostChild, moves the actor between
// Children arrays, then tells the new owner GainedChild.
void n_SetOwner(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* new_owner = vm.get_object(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    Object* old_owner = w.get_object(self, "Owner");
    if (old_owner == new_owner) return;
    for (Object* a = new_owner; a; a = w.get_object(a, "Owner"))
        if (a == self) return;  // would create an ownership cycle
    if (old_owner) {
        w.event(old_owner, "LostChild", fill_first_object_parm, &self);
        array_remove(old_owner, "Children", self);
    }
    w.set_object(self, "Owner", new_owner);
    if (new_owner) {
        array_add(new_owner, "Children", self);
        w.event(new_owner, "GainedChild", fill_first_object_parm, &self);
    }
}

static bool skeletal_base_frame(World& world, Object* base, Object* component,
                                Name bone, BoneXform& frame) {
    if (!world.is_live(base) || bone.none() || !component || component->outer != base || !world.vm().me_state)
        return false;
    if (const auto* cast = world.vm().me_state->matinee_cast)
        if (const auto* binding = cast->find(component))
            return binding->bone_transform(world, bone, 0, frame);
    auto* tree = world.find_animtree_runtime(component);
    return tree && tree->bone_transform(bone, 0, &frame.pos, &frame.rot);
}

}  // namespace
// 0x00d1d906 to 0x00d1db1e. bIgnoreBaseRotation is not asked there.
bool me_place_on_bone(World& world, Object* child, const Object* component) {
    auto* with = obj_ref(world, child, "BaseSkelComponent");
    BoneXform bone;
    if (!with || (component && with != component) ||
        !skeletal_base_frame(world, with->outer, with, world.get_name(child, "BaseBoneName"), bone)) return false;
    world.set_vec(child, "Location", xform_point(bone, world.get_vec(child, "RelativeLocation")));
    const auto turn = rot_from_quat(quat_mul(bone.rot, quat_from_rot(world.get_rot(child, "RelativeRotation"))));
    world.set_rot(child, "Rotation", turn);
    if (!child->is_a(world.pawn_class())) return true;
    // 0x00d1db08: her controller turns with her. PlayerTick then gives each of the two the turn of the other
    // (TdPlayerController.UpdateRotation), so without this they are one tick apart for the whole scene.
    auto* controller = world.get_object(child, "Controller");
    if (world.is_live(controller) && apt::is_a(controller, "PlayerController") && world.get_bool(controller, "bCinematicMode"))
        world.set_rot(controller, "Rotation", turn);
    return true;
}

#if ME_HOST_CHECKS
static const bool carried_old = std::getenv("ME_CARRIED_OLD") != nullptr;  // A/B control: no touches on the way
#else
static constexpr bool carried_old = false;
#endif

void me_place_attached(World& world, const ScriptArray& attached, const Object* component, int depth) {
    if (depth > 8) return;
    for (int32_t i = 0; i < attached.num; ++i) {
        auto* child = object_array_at(attached, i);
        if (!world.is_live(child)) continue;
        const Vec3 from = world.get_vec(child, "Location");
        if (!me_place_on_bone(world, child, component)) continue;
        if (const auto* more = object_array(child, "Attached"); more && more->num) me_place_attached(world, *more, nullptr, depth + 1);
        // 0x00d1dad7 moves it with MoveActor: touches begin (0x00c12edb), then others end (0x00c12ee8). Every touch of ours
        // is one of a pawn. One that a scene carries has no physics that would look for them.
        if (!carried_old && world.is_live(child) && child->is_a(world.pawn_class())) pawn_was_carried(world, child, from);
    }
}

namespace {

// USkeletalMesh::FindSocket 0x00d26f80.
static Object* find_socket(World& world, Object* mesh, Name name) {
    const auto* sockets = mesh ? object_array(mesh, "Sockets") : nullptr;
    for (int32_t i = 0; sockets && i < sockets->num; ++i)
        if (auto* socket = object_array_at(*sockets, i); socket && world.get_name(socket, "SocketName") == name) return socket;
    return nullptr;
}

// Rotation of an actor in the frame of its base (0x00b91d10).
static void set_relative_rotation(World& world, Object* actor, Object* base) {
    world.set_rot(actor, "RelativeRotation",
                  pc_rotator(pc_matrix(world.get_rot(actor, "Rotation")) *
                             transposed(pc_matrix(world.get_rot(base, "Rotation")))));
}

// APawn::SetBase (0x00b94730) keeps the floor, also when the base stays the same. The player with a locked base
// (0x012b2550) keeps nothing.
static void set_pawn_floor(World& world, Object* pawn, const Vec3& floor) {
    if (!world.get_bool(pawn, "bLockBase")) world.set_vec(pawn, "Floor", floor);
}

// 0x00b943b6: a component that has this bone, and no other component that moves its bones.
static bool has_bone(World& world, Object* component, Name bone) {
    if (bone.none() || obj_ref(world, component, "ParentAnimComponent")) return false;
    if (const auto* cast = world.vm().me_state ? world.vm().me_state->matinee_cast : nullptr)
        if (const auto* rig = cast->find(component)) return rig->bone_index(bone) >= 0;
    auto* tree = world.find_animtree_runtime(component);
    int index = -1;
    return tree && tree->find_bone_index(bone, &index) && index >= 0;
}

// AActor::SetBase (0x00b94230) of Mirror's Edge.
static void me_set_actor_base(World& world, Object* actor, Object* base, Object* component, Name bone, bool notify) {
    if (actor->is_a(world.pawn_class()) && world.get_bool(actor, "bLockBase")) return;
    for (Object* below = base; below; below = world.get_object(below, "Base"))
        if (below == actor) return;
    // What cannot move does not stand on what can.
    if (base && (world.get_bool(actor, "bStatic") || !world.get_bool(actor, "bMovable")) &&
        ((!world.get_bool(base, "bStatic") && world.get_bool(base, "bMovable")) || world.get_bool(base, "bDeleteMe")))
        return;
    Object* previous = world.get_object(actor, "Base");
    if (previous == base && obj_ref(world, actor, "BaseSkelComponent") == component &&
        world.get_name(actor, "BaseBoneName") == bone) return;
    const auto store_skeleton = [&](Object* with, Name at) {
        if (const auto* field = class_prop(actor, "BaseSkelComponent")) store_reference(actor, field->offset, with);
        world.set_name(actor, "BaseBoneName", at);
    };
    // The bits of the three events in the probe mask of a state.
    constexpr unsigned kBaseChange = 18, kAttach = 19, kDetach = 20;
    // The world itself keeps no list of what stands on it, and hears nothing.
    if (previous && !world.get_bool(previous, "bWorldGeometry")) {
        array_remove(previous, "Attached", actor);
        if (world.lifecycle_probe(previous, kDetach)) world.event(previous, "Detach", fill_first_object_parm, &actor);
    }
    world.set_object(actor, "Base", base);
    store_skeleton(nullptr, {});
    if (base && !world.get_bool(base, "bWorldGeometry")) {
        const bool hard = world.get_bool(actor, "bHardAttach");
        const Vec3 at = world.get_vec(actor, "Location"), from = world.get_vec(base, "Location");
        if (!hard || world.get_byte(actor, "Role") == 3) {
            world.set_vec(actor, "RelativeLocation", {at.x - from.x, at.y - from.y, at.z - from.z});
            set_relative_rotation(world, actor, base);
        }
        // 0x00b94381: a name is first the name of a socket, and then the actor starts at the place of that socket.
        auto* socket = component ? find_socket(world, obj_ref(world, component, "SkeletalMesh"), bone) : nullptr;
        if (socket) bone = world.get_name(socket, "BoneName");
        if (socket && has_bone(world, component, bone)) {
            store_skeleton(component, bone);
            world.set_vec(actor, "RelativeLocation", world.get_vec(socket, "RelativeLocation"));
            world.set_rot(actor, "RelativeRotation", world.get_rot(socket, "RelativeRotation"));
        } else if (component && has_bone(world, component, bone)) {
            store_skeleton(component, bone);
            // Rebase the current world pose onto the NEW
            // bone before script applies the action's relative offset.
            BoneXform frame;
            if (skeletal_base_frame(world, base, component, bone, frame)) {
                const auto q = quat_normalize(frame.rot);
                const Quat inverse{-q.x, -q.y, -q.z, q.w};
                world.set_vec(actor, "RelativeLocation", quat_rotate(inverse, {at.x - frame.pos.x, at.y - frame.pos.y, at.z - frame.pos.z}));
                world.set_rot(actor, "RelativeRotation",
                              rot_from_quat(quat_mul(inverse, quat_from_rot(world.get_rot(actor, "Rotation")))));
            }
        } else if (hard) {
            PcMatrix back;
            back.m[3][0] = -from.x, back.m[3][1] = -from.y, back.m[3][2] = -from.z;
            const auto local = pc_matrix(world.get_rot(actor, "Rotation"), at) * (back * pc_inverse_rotation(world.get_rot(base, "Rotation")));
            world.set_vec(actor, "RelativeLocation", {local.m[3][0], local.m[3][1], local.m[3][2]});
            world.set_rot(actor, "RelativeRotation", pc_rotator(local));
        }
        array_add(base, "Attached", actor);
        if (world.lifecycle_probe(base, kAttach)) world.event(base, "Attach", fill_first_object_parm, &actor);
    }
    if (notify && world.lifecycle_probe(actor, kBaseChange)) world.event(actor, "BaseChange");
}

void set_actor_base(World& world, Object* actor, Object* base, Object* skeletal_component,
                    Name bone, bool notify_actor) {
    if (!world.is_live(actor)) return;
    if (world.linker().profile() == GameProfile::MirrorsEdge)
        return me_set_actor_base(world, actor, base, skeletal_component, bone, notify_actor);
    // AActor::SetBase (GOG 0x00b942dd..0x00b942f8) clears both skeletal
    // references on detach, even if the caller supplied a component or bone.
    if (!base) {
        skeletal_component = nullptr;
        bone = {};
    }
    Object* previous = world.get_object(actor, "Base");
    if (previous == base && obj_ref(world, actor, "BaseSkelComponent") == skeletal_component &&
        world.get_name(actor, "BaseBoneName") == bone) return;
    if (previous) array_remove(previous, "Attached", actor);
    world.set_object(actor, "Base", base);
    if (const auto* field = class_prop(actor, "BaseSkelComponent"))
        store_reference(actor, field->offset, skeletal_component);
    world.set_name(actor, "BaseBoneName", bone);
    // UE3 0x00b9444c. Rebase the current world pose onto the NEW
    // bone before script applies the action's relative offset.
    if (base && skeletal_component) {
        BoneXform frame;
        if (skeletal_base_frame(world, base, skeletal_component, bone, frame)) {
            const auto q = quat_normalize(frame.rot);
            const Quat inverse{-q.x, -q.y, -q.z, q.w};
            const auto pos = world.get_vec(actor, "Location");
            const Vec3 delta{pos.x - frame.pos.x, pos.y - frame.pos.y, pos.z - frame.pos.z};
            world.set_vec(actor, "RelativeLocation", quat_rotate(inverse, delta));
            const auto orientation = quat_from_rot(world.get_rot(actor, "Rotation"));
            world.set_rot(actor, "RelativeRotation", rot_from_quat(quat_mul(inverse, orientation)));
        }
    }
    if (base) array_add(base, "Attached", actor);
    if (notify_actor) world.event(actor, "BaseChange");
}

// AActor::SetBase (SUB_826A64D8) exposes the actor and skeletal base references.
void n_SetBase(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* new_base = vm.get_object(f);
    Vec3 floor{};
    vm.get_struct(f, &floor, sizeof floor);
    if (!vm.last_parm_given()) floor = {0, 0, 1};
    Object* skel = vm.get_object(f);
    Name attach = vm.get_name(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    // APawn::SetBase stores NewFloor before the unchanged-base fast path.
    // The very next command can turn off the wall before its first sweep.
    if (w.linker().profile() == GameProfile::MirrorsEdge && self &&
        self->is_a(w.linker().find_class("Engine.Pawn")))
        set_pawn_floor(w, self, floor);
    set_actor_base(w, self, new_base, skel, attach, true);
    log_once(vm, "Engine.Actor.SetBase",
             "Base, Attached and skeletal base references are maintained");
}

bool find_destination_spot(World& world, Object* actor, Vec3 extent, Vec3& destination) {
    auto* collision = movement_collision_for(destination);
    if (!collision) return true;
    const bool complex = world.get_bool(actor, "bCollideComplex");
    const bool retail = world.linker().profile() == GameProfile::MirrorsEdge;
    // FindSpot (0x00c14ea0) inherits bCollideComplex, but the octree
    // calls ShouldTrace with a null source (0x0102ba5f), even for a pawn.
    const auto filter = retail ? blocking_volume_trace_filter(nullptr) : CollisionActorFilter{};
    return find_spot(*collision, extent, complex, filter ? &filter : nullptr, retail, &destination);
}

void n_FindSpot(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 extent{}, temporary{}, location{};
    vm.get_struct(f, &extent, sizeof extent);
    auto* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&temporary));
    vm.finish(f);
    if (out) std::memcpy(&location, out, sizeof location);
    const bool found = find_destination_spot(W(vm, f), self, extent, location);
    if (out) std::memcpy(out, &location, sizeof location);
    if (result) put_bool(result, found);
}

bool far_move_actor(World& world, Object* actor, Vec3 destination, bool no_check, bool attached_move) {
    if (!world.is_live(actor)) return false;
    if ((world.begun_play() || world.get_bool(world.world_info(), "bBegunPlay")) &&
        (world.get_bool(actor, "bStatic") || !world.get_bool(actor, "bMovable")))
        return false;
    const Vec3 before = world.get_vec(actor, "Location");
    const bool me = world.linker().profile() == GameProfile::MirrorsEdge;
    bool placed = true;
    if (!no_check) {
        const bool fit_world = world.get_bool(actor, "bCollideWorld") ||
            (world.get_bool(actor, "bCollideWhenPlacing") && world.get_byte(world.world_info(), "NetMode") != 3);
        if (fit_world) placed = find_destination_spot(world, actor,
                                                      actor_shape(world, actor).half_extent, destination);
        if (placed && !world.get_bool(actor, "bNoEncroachCheck"))
            placed = !actor_destination_encroached(world, actor, destination);
        const auto now = world.get_vec(actor, "Location");
        const uint8_t physics = world.get_byte(actor, "Physics");
        const bool encroacher = world.get_bool(actor, "bCollideActors") &&
            (physics == 7 || physics == 10 || (!me && world.get_bool(actor, "bCollideAsEncroacher")));
        if (!encroacher && (now.x != before.x || now.y != before.y || now.z != before.z)) return placed;
    }
    if (placed) {
        world.set_bool(actor, "bJustTeleported", true);
        if (!attached_move) {
            if (actor->is_a(world.linker().find_class("Engine.Pawn")))
                set_pawn_floor(world, actor, {0.f, 0.f, 1.f});
            set_actor_base(world, actor, nullptr, nullptr, Name{}, true);
        }
        if (const auto* children = object_array(actor, "Attached"); children && children->num > 0) {
            const auto* begin = static_cast<Object* const*>(children->data);
            const std::vector<Object*> based(begin, begin + children->num);
            const bool helicopter = me_is_helicopter(world, actor);
            for (Object* child : based) {
                if (!child || child == actor || world.get_object(child, "Base") != actor) continue;
                // Its flight step puts the crew in place after the turn (me_helicopter.cpp).
                if (helicopter && world.get_bool(child, "bHardAttach")) continue;
                const Vec3 origin = world.get_vec(child, "Location");
                // 0x00c154d0, with this order of the sums. The base is still at its old place.
                if (me) {
                    const Vec3 now = world.get_vec(actor, "Location");
                    far_move_actor(world, child, {origin.x + destination.x - now.x, origin.y + destination.y - now.y,
                                                  origin.z + destination.z - now.z}, no_check, true);
                    continue;
                }
                far_move_actor(world, child, {origin.x + (destination.x - before.x),
                                               origin.y + (destination.y - before.y),
                                               origin.z + (destination.z - before.z)}, no_check, true);
            }
        }
        world.set_vec(actor, "Location", destination);
    }
    actor_refresh_collision_components(actor);
    // The PC (0x00c15290) leaves the relative place alone: here it would be measured from the old place of the base.
    if (!me && attached_move && !world.get_bool(actor, "bHardAttach") &&
        world.get_byte(actor, "Physics") != 7 && !obj_ref(world, actor, "BaseSkelComponent")) {
        if (auto* base = world.get_object(actor, "Base")) {
            const auto origin = world.get_vec(base, "Location");
            const auto location = world.get_vec(actor, "Location");
            world.set_vec(actor, "RelativeLocation",
                          {location.x - origin.x, location.y - origin.y, location.z - origin.z});
        }
    }
    if (world.get_bool(actor, "bCollideActors")) actor_refresh_destination_touches(world, actor);
    if (placed) actor_refresh_destination_zone(world, actor);
    return placed;
}

void n_FarMoveSetLocation(Vm& vm, Frame& frame, Object* self, uint8_t*) {
    Vec3 destination;
    vm.get_struct(frame, &destination, sizeof destination);
    const bool no_check = vm.get_bool(frame);
    vm.finish(frame);
    far_move_actor(W(vm, frame), self, destination, no_check, false);
}

// --- queries ---------------------------------------------------------------
// AActor::IsInPersistentLevel (SUB_8258C690): the actor's outer level is
// compared with WorldInfo.PersistentLevel; the optional flag also accepts the
// loaded level of a streaming level.
void n_IsInPersistentLevel(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool include_streaming = vm.get_bool(f);
    if (!vm.last_parm_given()) include_streaming = false;
    vm.finish(f);
    World& w = W(vm, f);
    Object* persistent = w.world_info() ? w.world_info()->outer : nullptr;
    bool in = self && self->outer && self->outer == persistent;
    if (!in && include_streaming)
        log_once(vm, "Engine.Actor.IsInPersistentLevel",
                 "level streaming is implemented (streaming.cpp) but bIncludeStreamingLevels is "
                 "ignored; only the persistent level is recognised");
    if (r) put_bool(r, in);
}

// UWorldInfo::IsConsoleBuild (SUB_825853F8): true for ConsoleType 0 (Any) and
// 1 (Xbox 360); this build is the Xenon one.
void n_IsConsoleBuild(Vm& vm, Frame& f, Object*, uint8_t* r) {
    uint8_t console_type = vm.get_byte(f);
    if (!vm.last_parm_given()) console_type = 0;
    vm.finish(f);
    if (r) put_bool(r, console_type <= 1);
}

// UDecalComponent::GetDecalMaterial (SUB_8250A5F0): the DecalMaterial
// property, unchanged.
void n_GetDecalMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    Object* material = nullptr;
    if (self && self->props) {
        Property* p = class_prop(self, "DecalMaterial");
        if (p && p->pk == PropKind::Object) std::memcpy(&material, self->props + p->offset, sizeof material);
    }
    if (r) put_object(r, material);
}

// UInterpActor::SetShadowParentOnAllAttachedComponents (SUB_824FF2E0): a bare
// virtual call on the actor's components.
void n_SetShadowParentOnAllAttachedComponents(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.InterpActor.SetShadowParentOnAllAttachedComponents",
             "attached components are not simulated; there is no shadow parent to set");
}

// AActor::GetLanguage (SUB_8258CEE0): forwards to the engine's language. The
// packages ship the English .int localization, and this runtime has no
// platform locale, so it reports INT.
void n_GetLanguage(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.Actor.GetLanguage",
             "no platform locale is configured; returning INT (the packages' .int locale)");
    if (r) put_str(r, "INT");
}

// AActor::SetForcedInitialReplicatedProperty (SUB_82588DF0): adds or removes an
// engine-internal property from the forced initial replication list.
void n_SetForcedInitialReplicatedProperty(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* property = vm.get_object(f);
    bool add = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)property;
    (void)add;
    log_once(vm, "Engine.Actor.SetForcedInitialReplicatedProperty",
             "network replication is not implemented; the forced initial property list is not kept");
}

// UPrimitiveComponent::SetHidden (SUB_823FBB50): HiddenGame and HiddenEditor,
// then the render state update.
void n_SetComponentHidden(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool hidden = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        set_bool_on(self, "HiddenGame", hidden);
        set_bool_on(self, "HiddenEditor", hidden);
    }
    log_once(vm, "Engine.PrimitiveComponent.SetHidden",
             "render components are not simulated; HiddenGame and HiddenEditor are written");
}

// USkeletalMeshComponent::SetHasPhysicsAssetInstance stores whether the mesh
// carries a physics asset. No physics asset is instantiated here; the flag is
// written so scripts read back what they set.
void n_SetHasPhysicsAssetInstance(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool has = vm.get_bool(f);
    vm.finish(f);
    if (self && self->props) set_bool_on(self, "bHasPhysicsAssetInstance", has);
    log_once(vm, "Engine.SkeletalMeshComponent.SetHasPhysicsAssetInstance",
             "physics assets are not instantiated; the flag is written");
}

// UPrimitiveComponent::SetActorCollision (PC 0x00d32520): this cook's declaration has exactly two bool parameters
// (no AlwaysCheckCollision). Mirror's Edge writes the flags of the component alone: a weapon thrown away turns off
// its mesh and the pickup keeps touching with its cylinder.
void n_PrimitiveSetActorCollision(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool collide = vm.get_bool(f);
    const bool block = vm.get_bool(f);
    vm.finish(f);
    if (!self || !self->props) return;
    set_bool_on(self, "CollideActors", collide);
    set_bool_on(self, "BlockActors", block);
    if (vm.linker().profile() == GameProfile::MirrorsEdge) return;
    if (Object* owner = W(vm, f).get_object(self, "Owner")) {
        W(vm, f).set_bool(owner, "bCollideActors", collide);
        set_bool_on(owner, "bBlockActors", block);
    }
}

// UPrimitiveComponent::RigidBodyIsAwake queries the physics body's sim state.
// TdPickup.CheckForRigidBodySleepState asks it every second. An actor without
// a body here is at rest. A figure that fell answers for all its parts (0x00d46860).
MeRagdoll* fallen(Vm& vm, Object* component);
void n_RigidBodyIsAwake(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name bone = vm.get_name(f);
    vm.finish(f);
    (void)bone;
    if (const auto* parts = fallen(vm, self)) {
        if (r) put_bool(r, !parts->asleep());
        return;
    }
    const auto* body = vm.me_state ? vm.me_state->rigid_bodies.find(self) : nullptr;
    if (r) put_bool(r, body && !body->asleep);
}

// UPrimitiveComponent::SetBlockRigidBody (SUB_827AA8F0): stores the flag, then
// tells the physics body. There is no physics body here.
void n_SetBlockRigidBody(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool block = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) set_bool_on(self, "BlockRigidBody", block);
    log_once(vm, "Engine.PrimitiveComponent.SetBlockRigidBody",
             "BlockRigidBody is written; only a loose prop has a body that reads it");
}

void n_ComponentSetActorCollision(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool collide = vm.get_bool(f);
    const bool block = vm.get_bool(f);
    const bool always = vm.get_bool(f);
    vm.finish(f);
    set_bool_on(self, "CollideActors", collide);
    set_bool_on(self, "BlockActors", block);
    set_bool_on(self, "AlwaysCheckCollision", always);
}

void n_ComponentSetTraceBlocking(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool zero = vm.get_bool(f);
    const bool nonzero = vm.get_bool(f);
    vm.finish(f);
    set_bool_on(self, "BlockZeroExtent", zero);
    set_bool_on(self, "BlockNonZeroExtent", nonzero);
}

// UMeshComponent::GetNumElements (SUB_823FCEC8): the number of mesh elements
// of the component's asset. No mesh asset is loaded, so there are none.
void n_GetNumElements(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.MeshComponent.GetNumElements",
             "the component's mesh asset is not loaded here (placed meshes are decoded only for "
             "the collision world and the renderer); returning 0 elements");
    if (r) put_int(r, 0);
}

// UGameEffectSpeedController::QueueReset (SUB_8225FFC8): resets the game-speed
// effect queue. The controller is script state (a queue and two cursors); the
// C++ consumer that turns it into time dilation does not exist here.
void n_QueueReset(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* ap = class_prop(self, "SpeedControlParaQueue")) {
            if (ap->pk == PropKind::Array) {
                auto* arr = reinterpret_cast<ScriptArray*>(self->props + ap->offset);
                Property* inner = prop_inner(ap);
                if (inner) {
                    for (int32_t i = 0; i < arr->num; ++i)
                        prop_destroy_elem(inner, static_cast<uint8_t*>(arr->data) +
                                                      size_t(i) * size_t(inner->elem_size));
                    array_resize(*arr, 0, inner->elem_size);
                }
            }
        }
        set_int_on(self, "QueueFrontIndex", 0);
        set_int_on(self, "QueueEndIndex", 0);
    }
    log_once(vm, "Engine.GameEffectSpeedController.QueueReset",
             "the game-speed effect system is not implemented; the parameter queue is cleared");
}

// AActor::ConsoleCommand (SUB_82588290): runs a console command through the
// local player's viewport, returns the command's output.
void n_ConsoleCommand(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string command = vm.get_str(f);
    bool to_log = vm.get_bool(f);
    if (!vm.last_parm_given()) to_log = true;
    vm.finish(f);
    vm.log().push_back("ConsoleCommand(" + command + (to_log ? ", bWriteToLog=true" : "") + ") on " +
                       (self ? self->path() : std::string("None")) +
                       ": console output is not implemented, returning an empty string");
    if (r) put_str(r, "");
}

void n_PlayerConsoleCommand(Vm& vm, Frame& f, Object* controller, uint8_t* r) {
    const std::string command = vm.get_str(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    constexpr std::string_view trophy_prefix = "trophy unlock=";
    // Cooked ChapterCompleted uses both "unlock=N" and "unlock= N".
    const auto first = command.find_first_not_of(" \t", trophy_prefix.size());
    const auto end = command.find_last_not_of(" \t");
    const bool trophy = command.compare(0, trophy_prefix.size(), trophy_prefix) == 0 &&
        first != std::string::npos && first <= end &&
        std::all_of(command.begin() + first, command.begin() + end + 1,
                    [](char c) { return c >= '0' && c <= '9'; });
    // The local-player FExec route is qualified on standalone. Keep the
    // original diagnostics for listen-server emulation and bare VM probes.
    if (vm.world && vm.world->local_player() && vm.world->get_byte(vm.world->world_info(), "NetMode") == 0) {
        if (vm.world->get_object(controller, "Player"))
            if (!player_script_exec(*vm.world, controller, command) && trophy)
                vm.log().push_back("Trophy request (not awarded): " + command);
    } else if (trophy) {
        vm.log().push_back("Trophy request (not awarded): " + command);
    } else {
        vm.fail(&f, "PlayerController.ConsoleCommand: unsupported command " + command);
    }
    if (r) put_str(r, "");
}

// AActor::GetALocalPlayerController (SUB_8258BDB8) is implemented with the
// local player, after the iterator section: it returns the first controller
// whose Player is set.

// --- iterators -------------------------------------------------------------
// AllActors / DynamicActors (SUB_826A8768 / SUB_826A8A00): a foreach over the
// live actors that are a BaseClass; DynamicActors skips bStatic actors. The
// loop body runs through Vm::iterate, exactly like EX_DynArrayIterator.
// On the PC the variable of the loop is None once the loop has met all.
bool end_of_loop(uint8_t* out) {
    std::memset(out, 0, sizeof(Object*));
    return false;
}

void actor_iterator(Vm& vm, Frame& f, const char* native, bool dynamic_only) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    Object* iface = vm.get_object(f);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    if (iface) log_once(vm, native, "interface filtering is not implemented; only BaseClass is checked");
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (Object* a = w.next_actor_of_class(base, &next)) {
            if (!a || !w.is_live(a)) continue;
            if (dynamic_only && w.get_bool(a, "bStatic")) continue;
            std::memcpy(out, &a, sizeof a);
            return true;
        }
        return end_of_loop(out);
    });
}

void n_AllActors(Vm& vm, Frame& f, Object*, uint8_t*) {
    actor_iterator(vm, f, "Engine.Actor.AllActors", false);
}
void n_DynamicActors(Vm& vm, Frame& f, Object*, uint8_t*) {
    actor_iterator(vm, f, "Engine.Actor.DynamicActors", true);
}

// UWorldInfo::AllControllers (0x00eef040): the list of controllers, the newest first.
void n_AllControllers(Vm& vm, Frame& f, Object*, uint8_t*) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    // The loop body can spawn or destroy controllers. Snapshot the live
    // pointers before entering script, even for nested iterators.
    Object* local[16];
    const auto& all = w.controllers();
    std::vector<Object*> large;
    if (all.size() > 16) large.resize(all.size());
    auto* list = large.empty() ? local : large.data();
    size_t count = 0;
    for (size_t i = all.size(); i-- > 0;)
        if (w.is_live(all[i])) list[count++] = all[i];
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (next < count) {
            Object* a = list[next++];
            if ((base && !a->is_a(base)) || !w.is_live(a)) continue;
            std::memcpy(out, &a, sizeof a);
            return true;
        }
        return end_of_loop(out);
    });
}
// UWorldInfo::AllNavigationPoints (SUB_826A51D8): the same loop as AllActors but entered from WorldInfo.
void n_AllNavigationPoints(Vm& vm, Frame& f, Object*, uint8_t*) {
    actor_iterator(vm, f, "Engine.WorldInfo.AllNavigationPoints", false);
}

// UWorldInfo::AllPawns (0x00eef2d0): the list of pawns, the newest first, with the optional centre/radius filter.
void n_AllPawns(Vm& vm, Frame& f, Object*, uint8_t*) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    Vec3 test_location{};
    vm.get_struct(f, &test_location, sizeof test_location);
    const bool have_location = vm.last_parm_given();
    const float test_radius = vm.get_float(f);
    const bool have_radius = vm.last_parm_given();
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    const bool radius_filter = have_location && have_radius && test_radius > 0.f;
    const float radius2 = test_radius * test_radius;
    const auto list = w.pawn_list();
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (next < list.size()) {
            Object* a = list[next++];
            if ((base && !a->is_a(base)) || !w.is_live(a)) continue;
            if (radius_filter) {
                const Vec3 loc = w.get_vec(a, "Location");
                const float dx = loc.x - test_location.x;
                const float dy = loc.y - test_location.y;
                const float dz = loc.z - test_location.z;
                if (dx * dx + dy * dy + dz * dz > radius2) continue;
            }
            std::memcpy(out, &a, sizeof a);
            return true;
        }
        return end_of_loop(out);
    });
}

float cylinder_member(Object* owner, const char* struct_name, const char* member) {
    Property* sp = class_prop(owner, struct_name);
    if (!sp || sp->pk != PropKind::Struct || !sp->ref || !owner || !owner->props) return 0.f;
    auto* type = static_cast<Struct*>(sp->ref);
    Property* fp = type->find_prop(names().make(member));
    if (!fp || fp->pk != PropKind::Float || fp->elem_size < 4) return 0.f;
    float value = 0.f;
    std::memcpy(&value, owner->props + sp->offset + fp->offset, 4);
    return value;
}

// UNavigationPoint::GetAllNavInRadius: queries the navigation actors around a
// point. The retail native normally uses the navigation octree; the runtime's
// actor list is the same authoritative set, walked in spawn order. The query
// clears the out array, filters blocked nodes/networks/path size when those
// optional arguments are supplied, and reports whether anything was found.
void n_GetAllNavInRadius(Vm& vm, Frame& f, Object*, uint8_t* r) {
    World& w = W(vm, f);
    Object* chk_actor = vm.get_object(f);
    Vec3 point{};
    vm.get_struct(f, &point, sizeof point);
    const float radius = vm.get_float(f);
    ScriptArray tmp{};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp), &out_prop);
    const bool skip_blocked = vm.get_bool(f);
    const bool skip_blocked_given = vm.last_parm_given();
    const int32_t network_id = vm.get_int(f);
    const bool network_given = vm.last_parm_given();
    float min_size[2] = {0.f, 0.f};
    vm.get_struct(f, min_size, sizeof min_size);
    const bool min_size_given = vm.last_parm_given();
    vm.finish(f);
    array_free(tmp);

    struct Hit {
        Object* nav = nullptr;
        float distance2 = 0.f;
    };
    std::vector<Hit> found;
    Class* nav_class = vm.linker().find_class("Engine.NavigationPoint");
    if (!nav_class) {
        if (r) put_bool(r, false);
        return;
    }
    const float radius2 = radius * radius;
    size_t next = 0;
    while (Object* nav = w.next_actor_of_class(nav_class, &next)) {
        if (!nav || !w.is_live(nav)) continue;
        const Vec3 loc = w.get_vec(nav, "Location");
        const float dx = loc.x - point.x;
        const float dy = loc.y - point.y;
        const float dz = loc.z - point.z;
        const float distance2 = dx * dx + dy * dy + dz * dz;
        if (distance2 > radius2) continue;
        if (skip_blocked_given && skip_blocked && w.get_bool(nav, "bBlocked")) continue;
        if (network_given && network_id >= 0 && int_on(nav, "NetworkID", -1) != network_id) continue;
        if (min_size_given && (min_size[0] > 0.f || min_size[1] > 0.f)) {
            const float max_radius = cylinder_member(nav, "MaxPathSize", "Radius");
            const float max_height = cylinder_member(nav, "MaxPathSize", "Height");
            if (max_radius < min_size[0] || max_height < min_size[1]) continue;
        }
        // The PC implementation never uses ChkActor after parsing it; the
        // network, blocked and MaxPathSize filters above are its only tests.
        (void)chk_actor;
        found.push_back({nav, distance2});
    }
    // The octree implementation inserts each hit before the first farther
    // entry, so script sees the points sorted nearest-first.
    std::stable_sort(found.begin(), found.end(), [](const Hit& a, const Hit& b) {
        return a.distance2 < b.distance2;
    });

    if (out && out_prop && out_prop->pk == PropKind::Array) {
        Property* inner = prop_inner(out_prop);
        if (inner && inner->pk == PropKind::Object && inner->elem_size >= int32_t(sizeof(Object*))) {
            auto* arr = reinterpret_cast<ScriptArray*>(out);
            array_resize(*arr, 0, inner->elem_size);
            array_resize(*arr, int32_t(found.size()), inner->elem_size);
            for (size_t i = 0; i < found.size(); ++i) {
                Object* nav = found[i].nav;
                std::memcpy(static_cast<uint8_t*>(arr->data) + i * size_t(inner->elem_size), &nav,
                            sizeof nav);
            }
        }
    }
    if (r) put_bool(r, !found.empty());
}

}  // namespace

// 0x00b8b680. The title of the level when it has one; else its file, without what stands before a dash.
std::string me_map_name(const std::string& file, const std::string& title, bool prefix) {
    if (prefix) return file;
    if (!title.empty()) return title;
    const auto dash = file.find('-');
    return dash == std::string::npos ? file : file.substr(dash + 1);
}

namespace {

// UWorldInfo::GetMapName (SUB_82585DA8): the persistent level's package name.
void n_GetMapName(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool include_prefix = vm.get_bool(f);
    if (!vm.last_parm_given()) include_prefix = false;
    vm.finish(f);
    World& w = W(vm, f);
    Object* level = w.world_info() ? w.world_info()->outer : nullptr;
    std::string name = level && level->package ? level->package->name() : "";
    if (w.world_info() && w.linker().profile() == GameProfile::MirrorsEdge) {
        const auto* title = w.world_info()->cls->find_prop(names().make("Title"));
        name = me_map_name(name, title ? str_get(*reinterpret_cast<const ScriptArray*>(w.world_info()->props + title->offset)) : "", include_prefix);
    }
    if (r) put_str(r, name);
}

// UGameEngine::GetOnlineSubsystem (SUB_825A8D80): returns the game engine's
// online subsystem. This runtime has no online subsystem, so it returns None;
// GameInfo.InitGame and PlayerController.PostBeginPlay both guard the result.
void n_GetOnlineSubsystem(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.GameEngine.GetOnlineSubsystem",
             "no online subsystem exists; returning None (the game guards it)");
    if (r) put_object(r, nullptr);
}

// UGameInfo::GetNextPlayerID (SUB_82586BF0): the body keeps a process-global
// counter, returns its old value and increments it (the frame offset it bumps
// is the bytecode cursor, i.e. the EndFunctionParms token).
void n_GetNextPlayerID(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    static int32_t next_id = 0;
    if (r) put_int(r, next_id++);
}

// APawn::SetAnchor (SUB_82574BD8): forwards NewAnchor to the C++ virtual
// (slot 1100), which stores it on the pawn and updates the navigation handle.
void n_SetAnchor(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* anchor = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (vm.me_state && self) {
        me_set_bot_anchor(W(vm, f), self, anchor);
        return;
    }
    if (self && self->props) {
        if (Property* p = class_prop(self, "Anchor"))
            if (p->pk == PropKind::Object) store_reference(self, p->offset, anchor);
    }
    log_once(vm, "Engine.Pawn.SetAnchor",
             "the navigation graph is not simulated; Anchor is written, AnchorItem is not resolved");
}

// APawn::ClearPathStep (SUB_825756E8): a virtual call (slot 1180) that drops the
// pawn's current path step. There is no navigation path here.
void n_ClearPathStep(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.Pawn.ClearPathStep",
             "no navigation path is built; there is no path step to clear");
}

// APawn::SetDesiredRotation (SUB_82573A88): store the target rotator and the
// two flags; the C++ side interpolates the pawn's rotation towards it, which
// needs the physics tick this runtime does not have.
void n_SetDesiredRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Rot3 target{};
    vm.get_struct(f, &target, sizeof target);
    bool lock = vm.get_bool(f);
    if (!vm.last_parm_given()) lock = false;
    bool unlock = vm.get_bool(f);
    if (!vm.last_parm_given()) unlock = false;
    float interpolation = vm.get_float(f);
    if (!vm.last_parm_given()) interpolation = -1.f;
    vm.finish(f);
    if (retail_extent_enabled() || W(vm, f).get_byte(self, "Physics") == PHYS_Slide) {
        const bool changed = set_retail_desired_rotation(W(vm, f), self, target, lock, unlock, interpolation);
        if (r) put_bool(r, changed);
        return;
    }
    bool changed = false;
    if (self && self->props) {
        if (Property* p = class_prop(self, "DesiredRotation")) {
            if (p->pk == PropKind::Struct) {
                Rot3 old{};
                std::memcpy(&old, self->props + p->offset, sizeof old);
                changed = old.pitch != target.pitch || old.yaw != target.yaw || old.roll != target.roll;
                std::memcpy(self->props + p->offset, &target, sizeof target);
            }
        }
        if (Property* p = class_prop(self, "bDesiredRotationSet"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, true);
        if (Property* p = class_prop(self, "bLockDesiredRotation"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, lock);
        if (Property* p = class_prop(self, "bUnlockWhenReached"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, unlock);
    }
    if (changed || lock || unlock)
        log_once(vm, "Engine.Pawn.SetDesiredRotation",
                 "rotation interpolation needs the physics tick; the target rotator and flags are "
                 "written");
    if (r) put_bool(r, changed);
}

// UE3's actor component arrays can be inherited or absent on placed actors.
// Read their host layout rather than assuming the cooked element size.
struct ComponentArray {
    const ScriptArray* array;
    int32_t stride;

    int32_t size() const { return array && array->data && stride >= int32_t(sizeof(Object*)) ? array->num : 0; }
    Object* at(int32_t i) const {
        Object* component = nullptr;
        std::memcpy(&component, static_cast<const uint8_t*>(array->data) + size_t(i) * stride,
                    sizeof component);
        return component;
    }
};

ComponentArray component_array(Object* actor, const char* field) {
    const Property* p = class_prop(actor, field);
    if (!p || p->pk != PropKind::Array || !actor->props) return {};
    const Property* inner = prop_inner(p);
    if (!inner || (inner->pk != PropKind::Component && inner->pk != PropKind::Object)) return {};
    return {reinterpret_cast<const ScriptArray*>(actor->props + p->offset), prop_element_stride(inner)};
}

bool is_template_object(const Object* o) {
    for (; o; o = o->outer)
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) return true;
    return false;
}

// AActor::AllOwnedComponents (SUB_826A9360). Include placed subobjects even
// when the serialized actor never overrides the CDO's Components array.
void n_AllOwnedComponents(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    uint8_t* out = vm.get_ref(f, temp);
    vm.finish(f);
    const Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    const Class* component_class = vm.linker().find_class("Engine.ActorComponent");
    std::vector<Object*> owned;
    if (self && self->cls && self->props && component_class) {
        World& w = W(vm, f);
        const bool self_is_template = is_template_object(self);
        const auto add = [&](Object* c) {
            if (!c || !c->is_a(component_class) || (base && !c->is_a(base))) return;
            if (c->outer != self &&
                ((!self_is_template && is_template_object(c)) || obj_ref(w, c, "Owner") != self))
                return;
            if (std::find(owned.begin(), owned.end(), c) == owned.end()) owned.push_back(c);
        };
        // Preserve the attached-component order before adding unlisted subobjects.
        for (const char* field : {"Components", "AllComponents"}) {
            const auto list = component_array(self, field);
            for (int32_t i = 0; i < list.size(); ++i) add(list.at(i));
        }
        for (const Property* p : self->cls->all_props) {
            if (p->pk != PropKind::Component) continue;
            const auto stride = prop_element_stride(p);
            if (stride < int32_t(sizeof(Object*))) continue;
            for (int32_t i = 0; i < p->array_dim; ++i) {
                Object* c = nullptr;
                std::memcpy(&c, self->props + p->offset + size_t(i) * stride, sizeof c);
                add(c);
            }
        }
        for (Object* c : vm.linker().export_children(self, component_class)) add(c);
    }
    size_t next = 0;
    vm.iterate(f, [&]() {
        if (next == owned.size()) return false;
        Object* c = owned[next++];
        if (out) std::memcpy(out, &c, sizeof c);
        return true;
    });
}

// AActor::BasedActors (SUB_826A8EF0): a foreach over the actor's Attached
// list, the actors whose Base is this one, skipping the ones marked deleted.
// The engine keeps that list in SetBase; nothing else fills it.
void n_BasedActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    World& w = W(vm, f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    Property* ap = self && self->cls ? self->cls->find_prop(names().make("Attached")) : nullptr;
    ScriptArray* arr = ap && ap->pk == PropKind::Array && self->props
                           ? reinterpret_cast<ScriptArray*>(self->props + ap->offset)
                           : nullptr;
    Property* inner = arr ? prop_inner(ap) : nullptr;
    const auto stride = inner ? prop_element_stride(inner) : 0;
    int32_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (!arr || !arr->data || stride < int32_t(sizeof(Object*))) return false;
        while (next < arr->num) {
            Object* a = nullptr;
            std::memcpy(&a, static_cast<uint8_t*>(arr->data) + size_t(next++) * size_t(stride),
                        sizeof a);
            if (!a) continue;
            if (!w.is_live(a) || w.get_object(a, "Base") != self) continue;
            if (base && !a->is_a(base)) continue;
            if (out) std::memcpy(out, &a, sizeof a);
            return true;
        }
        return false;
    });
}

// UPlayerController::SetViewTarget (SUB_82576F30): stores the actor and lets
// the camera blend. The PlayerCamera is scripted, but there is no viewport
// client and no native blend, so only ViewTarget is kept.
void n_SetViewTarget(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* target = vm.get_object(f);
    uint8_t params[64] = {0};
    // TransitionParams is an optional struct; get_struct skips an omitted value.
    vm.get_struct(f, params, sizeof params);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ViewTarget"))
            if (p->pk == PropKind::Object) store_reference(self, p->offset, target);
    }
    log_once(vm, "Engine.PlayerController.SetViewTarget",
             "the PlayerCamera object exists and its POV is scripted, but there is no viewport "
             "client and no native blend; ViewTarget is written and the blend is skipped");
}

// UPlayerController::HasClientLoadedCurrentWorld (SUB_82576E10): a local
// player on a listen server always has the current world loaded.
void n_HasClientLoadedCurrentWorld(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, true);
}

// UUIInteraction::GetDataStoreClient (SUB_82510208): the game's UI data store.
// The UI data store is not implemented (the GFx natives keep a script-side
// movie state only), so there is none.
void n_GetDataStoreClient(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.UIInteraction.GetDataStoreClient",
             "the UI data store is not implemented (the GFx natives keep a script-side movie "
             "state only, natives_gfx.cpp); returning None");
    if (r) put_object(r, nullptr);
}

// Both completion actions reach TryWriteProfeile after OnLevelCompleted
// has notified the player. There is no UE3 UIInteraction or online profile
// service on Vita. Hand off to the local profile and modal chapter screen.
void n_GetCurrentUIController(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (vm.me_state && vm.me_state->hud && f.node && f.node->name == names().make("TryWriteProfeile") &&
        f.node->outer == vm.linker().find_class("TdGame.TdSPGame")) {
        auto* game = vm.world->get_object(vm.world->world_info(), "Game");
        auto* tutorial = vm.linker().find_class("TdGame.TdSPTutorialGame");
        if (game) vm.me_state->hud->chapter_complete(tutorial && game->is_a(tutorial)
                                                        ? MeChapter::SP00 : MeChapter::SP01);
    }
    if (r) put_object(r, nullptr);
}

// AAliceGameInfo::getAliceGameEngine (SUB_82A8AD60): the C++ virtual (slot
// 1080) that returns the game engine singleton. World keeps a bare
// AliceGameEngine instance for it (CurrentUserID -1: no signed-in profile).
void n_GetAliceGameEngine(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, W(vm, f).game_engine());
}

// AGameInfo::GetGameEngine (SUB_82586D40): the same engine singleton.
void n_GetGameEngine(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, W(vm, f).game_engine());
}

// The host's Streaming owner advances outfit loads and invokes their
// per-request completion. There is no separate per-pawn polling queue.
void n_UpdateAliceDressLoading(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
}

void n_IsLoadingWonderlandDressPackage(Vm& vm, Frame& f, Object* pawn, uint8_t* r) {
    const uint8_t dress = vm.get_byte(f);
    vm.finish(f);
    auto& w = W(vm, f);
    if (r) put_bool(r, w.get_byte(pawn, "AliceDressLoadStep") != 0 &&
                       w.get_byte(pawn, "PendingWonderlandDress") == dress);
}

// WorldInfo.ForceGarbageCollection (0x00b51af0) can also come from a controller without a UI.
// Departing levels already queue their objects. The Kismet action waits for that queue.
void n_ForceGarbageCollection(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_bool(f);
    vm.finish(f);
}

// AWorldInfo::NotifyMatchStarted (0x00c108f0). GameInfo.StartMatch asks for the startup and the beginning of the levels
// that are in. No script asks for `loaded`: the world sends LevelLoaded itself when a level comes in.
void n_NotifyMatchStarted(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool startup = vm.get_bool(f);
    if (!vm.last_parm_given()) startup = true;
    bool beginning = vm.get_bool(f);
    if (!vm.last_parm_given()) beginning = true;
    bool loaded = vm.get_bool(f);
    if (!vm.last_parm_given()) loaded = false;
    vm.finish(f);
    (void)r;
    if (vm.linker().profile() == GameProfile::MirrorsEdge)
        if (auto* kismet = W(vm, f).kismet()) kismet->match_started(startup, beginning);
    if (loaded)
        log_once(vm, "Engine.WorldInfo.NotifyMatchStarted",
                 "a script asks for LevelLoaded again; the world sends it only when a level comes in");
}

// UWorldInfo::IsInSeamlessTravel (SUB_82585B68): a process global that is only
// set during a seamless map change. There is no map travel here.
void n_IsInSeamlessTravel(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}

// UGFxMovie::Start (SUB_82A0A4E8): loads the movie and starts playback through
// the Scaleform virtual (slot 300). No Scaleform renderer exists; the scenario's
// GFx movie player (natives_gfx.cpp) overrides this native, so this fallback
// starts no movie and returns false.
void n_GFxMovieStart(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool paused = vm.get_bool(f);
    if (!vm.last_parm_given()) paused = false;
    vm.finish(f);
    (void)paused;
    log_once(vm, "GFxUI.GFxMovie.Start",
             "no Scaleform renderer exists; every scenario run overrides this native with the GFx "
             "movie player (natives_gfx.cpp), which opens a script-side movie state — this "
             "fallback runs only without that registration and Start returns false");
    if (r) put_bool(r, false);
}

// UPrimitiveComponent::SetTranslation (SUB_823FC640): writes Translation and
// marks the component's transform dirty; there is no render or physics body.
void n_SetTranslation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 translation{};
    vm.get_struct(f, &translation, sizeof translation);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Translation"))
            if (p->pk == PropKind::Struct) {
                std::memcpy(self->props + p->offset, &translation, sizeof translation);
                W(vm, f).stored(self, p);
            }
    }
    log_once(vm, "Engine.PrimitiveComponent.SetTranslation",
             "component transforms are not simulated; Translation is written");
}

// UPrimitiveComponent::SetScale writes the scalar before deferring the
// transform update. The host reads the scalar directly as component state.
void n_SetScale(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float scale = vm.get_float(f);
    vm.finish(f);
    auto& world = W(vm, f);
    if (self && world.get_float(self, "Scale") != scale)
        world.set_float(self, "Scale", scale);
}

void n_SetAbsolute(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& world = W(vm, f);
    constexpr const char* properties[] = {"AbsoluteTranslation", "AbsoluteRotation", "AbsoluteScale"};
    bool values[3];
    for (size_t i = 0; i < 3; ++i) {
        values[i] = vm.get_bool(f);
        if (!vm.last_parm_given()) values[i] = world.get_bool(self, properties[i]);
    }
    vm.finish(f);
    for (size_t i = 0; i < 3; ++i) world.set_bool(self, properties[i], values[i]);
    world.set_bool(self, "bNeedsUpdateTransform", true);
}

void n_SetDepthPriorityGroup(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto group = vm.get_byte(f);
    vm.finish(f);
    World& world = W(vm, f);
    if (world.get_byte(self, "DepthPriorityGroup") != group) {
        world.set_byte(self, "DepthPriorityGroup", group);
        world.set_bool(self, "bNeedsReattach", true);
    }
}

void n_SetParticleFov(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float fov = vm.get_float(f);
    vm.finish(f);
    W(vm, f).set_float(self, "FOV", fov);
}

void n_PointLightSetTranslation(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 translation{};
    vm.get_struct(f, &translation, sizeof translation);
    vm.finish(f);
    World& world = W(vm, f);
    world.set_vec(self, "Translation", translation);
    world.set_bool(self, "bNeedsUpdateTransform", true);
}

// ULightComponent::execSetLightProperties (00ED95B0): an omitted argument
// keeps the current value. The flash of a grenade fades through it.
void n_LightSetProperties(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& world = W(vm, f);
    float brightness = vm.get_float(f);
    const bool has_brightness = vm.last_parm_given();
    uint8_t color[4]{};
    vm.get_struct(f, color, sizeof color);
    const bool has_color = vm.last_parm_given();
    Object* function = vm.get_object(f);
    const bool has_function = vm.last_parm_given();
    vm.finish(f);
    if (has_brightness) world.set_float(self, "Brightness", brightness);
    if (has_function) world.set_object(self, "Function", function);
    if (const auto* p = world.prop_of(self, "LightColor"); has_color && p && p->size() == int(sizeof color))
        std::memcpy(self->props + p->offset, color, sizeof color);
}

void n_GetWeaponMesh(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    World& world = W(vm, f);
    Object* owner = world.get_byte(self, "WeaponPositionType") == 2
        ? world.get_object(self, "Instigator") : self;
    if (result) put_object(result, obj_ref(world, owner, "Mesh"));
}

void n_ExplosionLightSetTemplate(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& world = W(vm, f);
    const auto* function = vm.find_function(self, names().make("SetTemplate"), true);
    const auto* argument = function ? function->find_prop(names().make("Template")) : nullptr;
    auto* layout = prop_struct_type(argument);
    if (!layout) vm.fail(&f, "AliceExplosionLight.SetTemplate has no template layout");
    std::vector<uint8_t> value(size_t(layout->props_size), 0);
    vm.get_struct(f, value.data(), value.size());
    vm.finish(f);
    const auto copy = [&](const char* name) {
        const auto* source = layout->find_prop(names().make(name));
        const auto* dest = world.prop_of(self, name);
        if (!source || !dest || source->pk != dest->pk) return;
        const auto* input = value.data() + source->offset;
        auto* output = self->props + dest->offset;
        if (dest->pk == PropKind::Bool) bool_set(dest, output, bool_get(source, input));
        else prop_copy(dest, output, input);
    };
    copy("TimeShift");
    copy("HighDetailFrameTime");
    copy("bCheckFrameRate");
    if (const auto* shadows = layout->find_prop(names().make("CastShadows"))) {
        const bool cast = bool_get(shadows, value.data() + shadows->offset);
        for (const char* flag : {"CastShadows", "CastStaticShadows", "CastDynamicShadows",
                                 "bCastCompositeShadow"})
            world.set_bool(self, flag, cast);
    }
    if (!f.parm_buffer) struct_destroy(layout, value.data());
}

void n_ExplosionLightReset(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    World& world = W(vm, f);
    if (!world.get_bool(self, "bEnabled")) {
        world.set_bool(self, "bEnabled", true);
        world.set_bool(self, "bNeedsReattach", true);
    }
    set_int_on(self, "TimeShiftIndex", 0);
    world.set_float(self, "Lifetime", 0.f);
}

// UPrimitiveComponent::SetScale3D: writes Scale3D when it changes and marks the
// transform dirty; there is no render or physics body to update.
void n_SetScale3D(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 scale{};
    vm.get_struct(f, &scale, sizeof scale);
    vm.finish(f);
    if (self && self->props) {
        if (Property* p = class_prop(self, "Scale3D"))
            if (p->pk == PropKind::Struct) {
                std::memcpy(self->props + p->offset, &scale, sizeof scale);
                W(vm, f).stored(self, p);
            }
    }
    log_once(vm, "Engine.PrimitiveComponent.SetScale3D",
             "component transforms are not simulated; Scale3D is written");
}

// APawn::IsHumanControlled(optional PawnController): true when the given
// controller, or the pawn's Controller, is a PlayerController.
void n_IsHumanControlled(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* given = vm.get_object(f);
    if (!vm.last_parm_given()) given = nullptr;
    vm.finish(f);
    Object* controller = given;
    if (!controller && self && self->props) {
        if (Property* p = class_prop(self, "Controller"))
            if (p->pk == PropKind::Object) std::memcpy(&controller, self->props + p->offset, sizeof controller);
    }
    Class* pc = vm.linker().find_class("Engine.PlayerController");
    if (r) put_bool(r, controller && pc && controller->is_a(pc));
}

// USkeletalMeshComponent::AttachComponent (SUB_82712E00, PC 0x00d25080 and 0x00d24e40): the component enters the list of
// the mesh with its bone, offset, angle and scale, and follows the bone. With a bone that the mesh has not it stays in the
// list and is nowhere to be seen.
bool remove_skeletal_attachment(Object* mesh, Object* component,
                                std::vector<Object*>* pending = nullptr);

void attachments_add(Object* skel, Object* component, Name bone, const Vec3* loc = nullptr, const Rot3* rot = nullptr,
                     const Vec3* scale = nullptr);

void n_AttachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    Name bone = vm.get_name(f);
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    Rot3 rot{};
    vm.get_struct(f, &rot, sizeof rot);
    Vec3 scale{};
    vm.get_struct(f, &scale, sizeof scale);
    if (!vm.last_parm_given()) scale = {1, 1, 1};
    vm.finish(f);
    (void)r;
    if (!component || !component->props || !self || !self->props) return;
    World& world = W(vm, f);
    const auto previous = world.skeletal_attachment(component);
    if (previous.parent && previous.parent != self) remove_skeletal_attachment(previous.parent, component);
    attachments_add(self, component, bone, &loc, &rot, &scale);
    world.set_skeletal_attachment(component, self);
    ParticleLife* life = world.particle_life();
    if (!life) return;
    if (obj_ref(world, self, "SkeletalMesh") && !animtree_has_bone(world, self, bone)) return life->detached(component);
    particles::VisualPose offset;
    offset.origin = loc;
    collision_rot_axes(rot.pitch, rot.yaw, rot.roll, &offset.axes[0].x, &offset.axes[1].x, &offset.axes[2].x);
    offset.scale = scale;
    life->attached(component, world.get_object(self, "Owner"), self, bone, offset);
}

// USkeletalMeshComponent::IsComponentAttached: whether the given component is
// attached to this skeletal mesh component. The runtime tracks the skeletal
// attachment parent of every attached component; the optional bone filter is
// not kept, so a matching parent answers true regardless of the bone.
void n_IsComponentAttached(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    const Name bone = vm.get_name(f);
    vm.finish(f);
    (void)bone;
    bool attached = false;
    if (self && component)
        attached = W(vm, f).skeletal_attachment(component).parent == self;
    if (r) put_bool(r, attached);
    log_once(vm, "Engine.SkeletalMeshComponent.IsComponentAttached",
             "the optional bone name filter is not tracked; the answer is true for any bone "
             "as long as the component is attached to this skeletal mesh");
}

void n_AttachComponentToSocket(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* component = vm.get_object(f);
    const Name socket = vm.get_name(f);
    vm.finish(f);
    if (!component || !component->props || !self || !self->props) return;
    World& world = W(vm, f);
    Object* mesh = obj_ref(world, self, "SkeletalMesh");
    if (!mesh) return;

    // UE3 falls back to the supplied bone name when the mesh has no such socket.
    Name bone = socket;
    Name attachment_socket{};
    if (const ScriptArray* sockets = object_array(mesh, "Sockets")) {
        for (int32_t i = 0; i < sockets->num; ++i) {
            Object* entry = object_array_at(*sockets, i);
            if (!entry || world.get_name(entry, "SocketName") != socket) continue;
            bone = world.get_name(entry, "BoneName");
            attachment_socket = socket;
            break;
        }
    }
    const auto previous = world.skeletal_attachment(component);
    if (previous.parent && previous.parent != self)
        remove_skeletal_attachment(previous.parent, component);
    attachments_add(self, component, bone);
    world.set_skeletal_attachment(component, self, attachment_socket);
    if (ParticleLife* life = world.particle_life())
        life->attached(component, world.get_object(self, "Owner"), self, socket);
    // An invisible shooter fires as soon as it has its gun, before its first tick.
    if (Object* gun = world.get_object(self, "Owner"); gun && vm.me_state && apt::is_a(gun, "TdWeapon") &&
        apt::is_a(world.get_object(gun, "Instigator"), "TdDummyPawn")) me_place_flash(world, gun);
}

void n_DetachSkeletalComponent(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    if (!component || !component->props || !self || !self->props) return;
    World& world = W(vm, f);
    const bool removed = remove_skeletal_attachment(self, component);
    if (removed || world.skeletal_attachment(component).parent == self) {
        if (ParticleLife* life = world.particle_life()) life->detached(component);
        world.detach_skeletal_attachment(self, component);
        set_bool_on(component, "bAttached", false);
    }
}


// AActor::Trace (SUB_826A70C8, native 277): the line/volume trace against the
// level collision geometry. Actor hits are limited to world geometry for now:
// the collision world holds the BSP, BlockingVolume brushes and placed static
// meshes, not the other actors' collision cylinders. The result is the owning
// level actor / component; HitLocation is the contact point of the swept box.
void fill_trace_hit(uint8_t* info, Property* info_prop, const CollisionHit& hit) {
    if (!info || !info_prop || info_prop->pk != PropKind::Struct || !info_prop->ref) return;
    Struct* s = static_cast<Struct*>(info_prop->ref);
    if (Property* p = s->find_prop(names().make("Actor"))) {
        if (p->pk == PropKind::Object || p->pk == PropKind::Component)
            std::memcpy(info + p->offset, &hit.actor, sizeof(Object*));
    }
    if (Property* p = s->find_prop(names().make("Component"))) {
        if (p->pk == PropKind::Object || p->pk == PropKind::Component)
            std::memcpy(info + p->offset, &hit.component, sizeof(Object*));
    }
}

bool trace_geometry(CollisionHit* hit, const Vec3& start, const Vec3& end, const Vec3& extent,
                    const Object* only_component = nullptr, const LineTraceQuery* query = nullptr) {
    CollisionWorld* cw = collision_world();
    if (!cw) return false;
    return cw->line_trace(start, end, extent, hit, only_component, -2.f, false,
                          SweepContact::Any, query);
}

void log_trace_gap(Vm& vm, const char* native) {
    if (collision_world())
        log_once(vm, native,
                 "traces use cooked level collision and actor primitives; material and full rigid "
                 "body results are unavailable and level caches can omit complex-only mesh data");
    else
        log_once(vm, native, "no level collision world is installed");
}

Object* concrete_trace_material(World& w, Object* material) {
    auto* instances = w.linker().find_class("Engine.MaterialInstance");
    std::set<Object*> seen;
    while (material && material->is_a(instances) && seen.insert(material).second)
        material = obj_ref(w, material, "Parent");
    if (material && material->is_a(w.linker().find_class("Engine.Material"))) return material;
    return nullptr;
}

Object* trace_physical_material(World& w, const CollisionHit& hit, Object*& material) {
    auto* mesh = obj_ref(w, hit.component, "StaticMesh");
    const auto* slots = object_array(hit.component, "Materials");
    const auto slot = [&](size_t i) -> Object* {
        auto* override = slots && i < size_t(slots->num) ? object_array_at(*slots, int32_t(i)) : nullptr;
        return override ? override : static_mesh_trace_slot(w.linker(), mesh, i);
    };
    material = hit.material_interface;
    if (!material && hit.source == CollisionSource::StaticMesh) {
        const auto section = static_mesh_trace_section(mesh, hit.mesh_triangle);
        if (section >= 0) material = slot(size_t(section));
    }
    if (auto* override = obj_ref(w, hit.component, "PhysMaterialOverride")) return override;
    if (hit.producer_phys_material) return hit.producer_phys_material;
    if (hit.source == CollisionSource::Convex || hit.source == CollisionSource::Box ||
        hit.source == CollisionSource::Sphere)
        if (auto* body_mat = obj_ref(w, static_mesh_trace_body(w.linker(), mesh), "PhysMaterial"))
            return body_mat;
    if (material) return render_physical_material(w, material);
    if (hit.component && hit.component->is_a(w.linker().find_class("Engine.MeshComponent"))) {
        const size_t count = std::max(static_mesh_trace_slots(mesh), size_t(slots ? slots->num : 0));
        for (size_t i = 0; i < count; ++i)
            if (auto* physical = render_physical_material(w, slot(i))) return physical;
    }
    return nullptr;
}

// UStaticMeshComponent::GetMaterial (0x00be3ec0): the override of the component, else the element of the mesh.
Object* element_material(World& w, Object* component, const alc3::MeshMaterials& list, uint32_t i) {
    const auto* own = object_array(component, "Materials");
    if (own && i < uint32_t(own->num)) if (auto* material = object_array_at(*own, int32_t(i))) return material;
    const auto* mesh = obj_ref(w, component, "StaticMesh");
    return mesh && mesh->package && i < list.count ? w.linker().resolve(mesh->package, list.list()[i]) : nullptr;
}

// The list of the cook belongs to the mesh that the level was saved with.
const alc3::MeshMaterials* hit_materials(World& w, const CollisionHit& hit) {
    if (no_hit_materials || !hit.materials || hit.source == CollisionSource::Bsp) return nullptr;
    const auto* mesh = obj_ref(w, hit.component, "StaticMesh");
    return mesh && mesh->export_index == hit.materials->mesh ? hit.materials : nullptr;
}

// What the check of a component leaves in the hit on the PC: the body for a hull (0x00dbb10a), the material for a line on a
// triangle (0x00db015a) or on the BSP (0x00f0c67e).
void me_hit_materials(World& w, CollisionHit& hit) {
    if (no_hit_materials || hit.producer_phys_material || hit.material_interface) return;
    if (hit.source == CollisionSource::Bsp) {
        if (hit.materials && hit.actor && hit.section >= 0 && uint32_t(hit.section) < hit.materials->count)
            hit.material_interface = w.linker().resolve(hit.actor->package, hit.materials->list()[hit.section]);
        return;
    }
    const auto* list = hit_materials(w, hit);
    if (!list) return;
    if (hit.source != CollisionSource::StaticMesh)
        hit.producer_phys_material = obj_ref(w, w.linker().resolve(obj_ref(w, hit.component, "StaticMesh")->package, list->body), "PhysMaterial");
    else if (hit.section >= 0)
        hit.material_interface = element_material(w, hit.component, *list, uint32_t(hit.section));
}

}  // namespace

// DetermineCorrectPhysicalMaterial (0x00ef6ff0) of Actor.Trace.
Object* me_trace_physical_material(World& w, const CollisionHit& hit) {
    if (auto* override = obj_ref(w, hit.component, "PhysMaterialOverride")) return override;
    if (hit.producer_phys_material) return hit.producer_phys_material;
    if (hit.material_interface) return render_physical_material(w, hit.material_interface);
    // 0x00ef6510: only the mesh of a StaticMeshActor, the first element that has one.
    if (!hit.actor || !hit.actor->is_a(w.linker().find_class("Engine.StaticMeshActor"))) return nullptr;
    const auto* list = hit_materials(w, hit);
    auto* component = list ? obj_ref(w, hit.actor, "StaticMeshComponent") : nullptr;
    if (!component || obj_ref(w, component, "StaticMesh") != obj_ref(w, hit.component, "StaticMesh")) return nullptr;
    for (uint32_t i = 0; i < list->count; ++i)
        if (auto* physical = render_physical_material(w, element_material(w, component, *list, i))) return physical;
    return nullptr;
}

namespace {

void publish_retail_trace_info(World& w, uint8_t* out, Property* property, const CollisionHit& hit) {
    const auto* type = prop_struct_type(property);
    if (!out || !type) return;
    auto write = [&](const char* name, const auto& value) {
        const auto* p = type->find_prop(names().make(name));
        if (p && p->size() == sizeof(value))
            std::memcpy(out + p->offset, &value, sizeof(value));
    };
    Object* material = hit.material_interface;
    Object* physical = !hit.hit ? nullptr : w.linker().profile() == GameProfile::MirrorsEdge && !no_hit_materials ? me_trace_physical_material(w, hit)
                                                                                           : trace_physical_material(w, hit, material);
    write("Material", concrete_trace_material(w, material));
    write("PhysMaterial", physical);
    write("Item", hit.item);
    write("LevelIndex", hit.level_index);
    write("BoneName", hit.bone_name);
    write("HitComponent", hit.component);
}

// Host-only record of Engine.Actor.Trace inputs and outputs. AMR_TRACE_RECORD names the
// file; when it is unset or empty, nothing is written and nothing is built.
// It is compiled out on the Vita: the eboot's segment layout has no room for
// the stdio and string code, and the console cannot read a host path anyway.
#ifndef __vita__
struct TraceRecord {
    FILE* file = nullptr;
    TraceRecord() {
        const char* path = std::getenv("AMR_TRACE_RECORD");
        if (path && *path) file = std::fopen(path, "w");
    }
    bool on() const { return file != nullptr; }
};

TraceRecord& trace_record() {
    static TraceRecord record;
    return record;
}

std::string hex_bits(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    char text[9];
    std::snprintf(text, sizeof text, "%08x", bits);
    return text;
}

std::string hex_vec(const Vec3& v) {
    return hex_bits(v.x) + "," + hex_bits(v.y) + "," + hex_bits(v.z);
}

void put_hex(FILE* out, const void* data, size_t size) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) std::fprintf(out, "%02x", bytes[i]);
}
#endif  // !__vita__


enum ScriptTraceFlag : int32_t {
    TraceBullet = 1,
    TracePhysicsVolumes = 2,
    TraceSkipMovers = 4,
    TraceBlocking = 8,
    TraceForceController = 16,
};

ActorLineTrace script_line_trace(Object* source, ActorTraceTargets targets, int32_t extra) {
    if (targets != ActorTraceTargets::World && (extra & TraceBlocking))
        targets = ActorTraceTargets::Blocking;
    return {source, targets, bool(extra & TracePhysicsVolumes), bool(extra & TraceSkipMovers),
            bool(extra & TraceBullet), uint32_t(extra)};
}

void n_Trace(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t loc_tmp[16] = {0}, norm_tmp[16] = {0};
    Property* loc_prop = nullptr;
    Property* norm_prop = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t* norm = vm.get_ref(f, norm_tmp, &norm_prop);
    Vec3 end{};
    vm.get_struct(f, &end, sizeof end);
    Vec3 start{};
    vm.get_struct(f, &start, sizeof start);
    const bool start_given = f.parm_buffer || vm.last_parm_given();
    if (!start_given) start = W(vm, f).get_vec(self, "Location");
    bool trace_actors = vm.get_bool(f);
    const bool actors_given = f.parm_buffer || vm.last_parm_given();
    World& w = W(vm, f);
    if (!actors_given) trace_actors = w.get_bool(self, "bCollideActors");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    const bool hit_info_given = info != info_tmp && info_prop && prop_struct_type(info_prop);
    const int32_t extra = vm.get_int(f);
    vm.finish(f);
    const bool retail = retail_extent_enabled();
    Object* source = script_trace_source(self, !retail && (extra & TraceForceController) != 0);
    const auto targets = trace_actors ? ActorTraceTargets::Projectile : ActorTraceTargets::World;
    auto script = script_line_trace(source, targets, extra);
    if (retail)
        script.flags = retail_script_trace_flags(trace_actors, hit_info_given, extra,
                                                w.get_bool(self, "bMoveIgnoresDestruction"));
    auto query = script.geometry_query();
    query.material = query.bsp_material = retail && hit_info_given;
    query.retail_kdop = retail;
    const auto filter = blocking_volume_trace_filter(source, script.flags);
    query.filter = filter ? &filter : nullptr;

    CollisionHit hit;
    bool found;
    bool from_actor = false;
    {
        perf::RootZone<perf::RootCollision> root;
        perf::Zone z(perf::kTraceBody);
        found = trace_geometry(&hit, start, end, extent, nullptr, &query);
        // Both games step back from the contact. Mirror's Edge also does it for the level BSP and for brushes (0x00f0c8e4, 0x00f0dc28).
        if (found && retail) {
            if (w.linker().profile() == GameProfile::MirrorsEdge) me_trace::component_contact(hit, start, end, extent);
            else adjust_retail_trace_hit(hit, start, end);
        }
    }
    CollisionHit actor_hit;
    if (found) script.latest = hit.time;
    if (actor_trace(w, source, start, end, extent, false, &actor_hit, &script) &&
        (!found || actor_hit.time <= hit.time)) {
        hit = actor_hit;
        found = true;
        from_actor = true;
    }
    Object* hit_actor = nullptr;
    if (found) {
        if (query.material && w.linker().profile() == GameProfile::MirrorsEdge) me_hit_materials(w, hit);
        // A BSP triangle is owned by a ULevel in the collision data.
        // Actor.Trace must publish a live Actor, including to TakeDamage.
        if (hit.source == CollisionSource::Bsp && w.linker().profile() == GameProfile::MirrorsEdge)
            hit.actor = w.world_info();
        hit_actor = hit.actor;
        const Vec3 contact = retail ? hit.location : Vec3{hit.location.x - extent.x * hit.normal.x,
                           hit.location.y - extent.y * hit.normal.y,
                           hit.location.z - extent.z * hit.normal.z};
        if (loc) std::memcpy(loc, &contact, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
        if (norm) std::memcpy(norm, &hit.normal, std::min<size_t>(12, size_t(norm_prop ? norm_prop->size() : 12)));
    } else {
        const Vec3 miss = retail ? Vec3{} : end;
        if (loc) std::memcpy(loc, &miss, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
        if (norm) std::memset(norm, 0, size_t(norm_prop ? norm_prop->size() : 12));
    }
    if (info)
        for (size_t i = 0; i < size_t(info_prop ? info_prop->size() : 0); ++i) info[i] = 0;
    if (retail) {
        if (hit_info_given) publish_retail_trace_info(w, info, info_prop, hit);
    } else {
        if (found) fill_trace_hit(info, info_prop, hit);
        log_trace_gap(vm, "Engine.Actor.Trace");
    }
    if (r) put_object(r, hit_actor);
#ifdef __vita__
    (void)from_actor;  // only the host record below reads it
#else
    if (trace_record().on()) {
        // Host-only bit record of one call: inputs, caller and the bytes the
        // native wrote. Off unless AMR_TRACE_RECORD names a file.
        FILE* out = trace_record().file;
        const size_t loc_n = loc ? (loc_prop ? size_t(loc_prop->size()) : 12) : 0;
        const size_t norm_n = norm ? (norm_prop ? size_t(norm_prop->size()) : 12) : 0;
        const size_t info_n = info ? size_t(info_prop ? info_prop->size() : 0) : 0;
        const std::string caller = f.object ? f.object->path() : "-";
        const std::string function = f.node ? f.node->path() : "-";
        const std::string actor_path = hit_actor ? hit_actor->path() : "None";
        const std::string start_text = hex_vec(start);
        const std::string end_text = hex_vec(end);
        const std::string extent_text = hex_vec(extent);
        const std::string time_text = hex_bits(hit.time);
        std::fprintf(out, "%d %s | %s | in start=%s end=%s extent=%s actors=%d extra=%d"
                          " given=%d%d loc=%llu norm=%llu info=%llu | out found=%d from_actors=%d"
                          " actor=%s time=%s loc=",
                     W(vm, f).frame(), caller.c_str(), function.c_str(), start_text.c_str(),
                     end_text.c_str(), extent_text.c_str(), trace_actors ? 1 : 0, extra,
                     start_given ? 1 : 0, actors_given ? 1 : 0,
                     static_cast<unsigned long long>(loc ? loc_n : 0),
                     static_cast<unsigned long long>(norm ? norm_n : 0),
                     static_cast<unsigned long long>(info ? info_n : 0),
                     found ? 1 : 0, from_actor ? 1 : 0, actor_path.c_str(),
                     time_text.c_str());
        if (loc) put_hex(out, loc, loc_n);
        std::fprintf(out, " norm=");
        if (norm) put_hex(out, norm, norm_n);
        std::fprintf(out, " info=");
        if (info) put_hex(out, info, info_n);
        std::fprintf(out, " ret=%s\n", actor_path.c_str());
    }
#endif
}

}  // namespace

bool fast_trace_blocked(World& w, Object* self, Vec3 start, Vec3 end, Vec3 extent, bool bullet) {
    auto script = script_line_trace(self, ActorTraceTargets::World, bullet ? TraceBullet : 0);
    auto query = script.geometry_query();
    // Mirror's Edge asks with 0x2286 (00EEFE70), without the bits of the
    // triangles: a mesh answers with its simple shape or not at all. With both
    // shapes, the base of a stair was found two units above the floor.
    if (w.linker().profile() == GameProfile::MirrorsEdge) query.simple_line = query.simple_box = !bullet;
    const auto filter = blocking_volume_trace_filter(self);
    query.filter = filter ? &filter : nullptr;
    CollisionHit hit;
    auto* geometry = collision_world();
    const bool level = !extent.x && !extent.y && !extent.z
        ? geometry && geometry->ray_blocked(start,end,&query,self,RayPurpose::Obstruction)
        : trace_geometry(&hit,start,end,extent,nullptr,&query);
    return level || actor_trace(w, self, start, end, extent, false, &hit, &script);
}

namespace {

// AActor::FastTrace (SUB_826A7C40, native 548): true when the trace is clear.
void n_FastTrace(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 end{};
    vm.get_struct(f, &end, sizeof end);
    Vec3 start{};
    vm.get_struct(f, &start, sizeof start);
    if (!f.parm_buffer && !vm.last_parm_given()) start = W(vm, f).get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    const bool bullet = vm.get_bool(f);
    vm.finish(f);
    const bool blocked = fast_trace_blocked(W(vm, f), self, start, end, extent, bullet);
    log_trace_gap(vm, "Engine.Actor.FastTrace");
    if (r) put_bool(r, !blocked);
}

// AActor::TraceComponent (SUB_826A7620): a trace against one component's
// triangles. Returns true on a hit; HitLocation/HitNormal receive the contact.
void n_TraceComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t loc_tmp[16] = {0}, norm_tmp[16] = {0};
    Property* loc_prop = nullptr;
    Property* norm_prop = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t* norm = vm.get_ref(f, norm_tmp, &norm_prop);
    Object* component = vm.get_object(f);
    Vec3 end{};
    vm.get_struct(f, &end, sizeof end);
    Vec3 start{};
    vm.get_struct(f, &start, sizeof start);
    if (!f.parm_buffer && !vm.last_parm_given()) start = W(vm, f).get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    const bool complex_collision = vm.get_bool(f);
    vm.finish(f);

    CollisionHit hit;
    // The target checks the supplied component, then calls its LineCheck
    // directly (SUB_826A7620, loc_826A7A08); None must not become a world trace.
    LineTraceQuery query;
    query.complex = complex_collision;
    const bool found = component && trace_geometry(&hit, start, end, extent, component, &query);
    if (found) {
        const Vec3 contact{hit.location.x - extent.x * hit.normal.x,
                           hit.location.y - extent.y * hit.normal.y,
                           hit.location.z - extent.z * hit.normal.z};
        if (loc) std::memcpy(loc, &contact, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
        if (norm) std::memcpy(norm, &hit.normal, std::min<size_t>(12, size_t(norm_prop ? norm_prop->size() : 12)));
    } else {
        if (loc) std::memcpy(loc, &end, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
        if (norm) std::memset(norm, 0, size_t(norm_prop ? norm_prop->size() : 12));
    }
    if (info)
        for (size_t i = 0; i < size_t(info_prop ? info_prop->size() : 0); ++i) info[i] = 0;
    if (found) fill_trace_hit(info, info_prop, hit);
    log_trace_gap(vm, "Engine.Actor.TraceComponent");
    if (r) put_bool(r, found);
}

// AActor::TraceActors (SUB_826A97C0, native 309): a foreach over the actors a
// segment hits, nearest first. Each iteration writes Actor, HitLoc and HitNorm;
// the trace runs once, before the loop. Actor primitives are the same ones the
// touch pass uses (cylinders/boxes/bounds), together with level geometry.
void n_TraceActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t actor_tmp[sizeof(Object*)] = {0};
    Property* actor_prop = nullptr;
    uint8_t* out_actor = vm.get_ref(f, actor_tmp, &actor_prop);
    uint8_t loc_tmp[16] = {0}, norm_tmp[16] = {0};
    Property* loc_prop = nullptr;
    Property* norm_prop = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t* norm = vm.get_ref(f, norm_tmp, &norm_prop);
    Vec3 end{};
    vm.get_struct(f, &end, sizeof end);
    Vec3 start{};
    vm.get_struct(f, &start, sizeof start);
    if (!f.parm_buffer && !vm.last_parm_given()) start = w.get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    const int32_t extra = vm.get_int(f);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    auto script = script_line_trace(self, ActorTraceTargets::All, extra);
    auto hits = actor_trace_hits(w, self, start, end, extent, false, &script);
    auto query = script.geometry_query(&hits);
    const auto filter = blocking_volume_trace_filter(self, script.flags);
    query.filter = filter ? &filter : nullptr;
    CollisionHit nearest;
    trace_geometry(&nearest, start, end, extent, nullptr, &query);
    std::stable_sort(hits.begin(), hits.end(),
                     [](const CollisionHit& a, const CollisionHit& b) { return a.time < b.time; });
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (next < hits.size()) {
            const CollisionHit& h = hits[next++];
            if (!h.actor || w.get_bool(h.actor, "bDeleteMe") || (base && !h.actor->is_a(base))) continue;
            if (out_actor) std::memcpy(out_actor, &h.actor, sizeof h.actor);
            const Vec3 contact{h.location.x - extent.x * h.normal.x,
                               h.location.y - extent.y * h.normal.y,
                               h.location.z - extent.z * h.normal.z};
            if (loc) std::memcpy(loc, &contact, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
            if (norm) std::memcpy(norm, &h.normal, std::min<size_t>(12, size_t(norm_prop ? norm_prop->size() : 12)));
            if (info) {
                for (size_t i = 0; i < size_t(info_prop ? info_prop->size() : 0); ++i) info[i] = 0;
                fill_trace_hit(info, info_prop, h);
            }
            return true;
        }
        if (out_actor) std::memset(out_actor, 0, sizeof(Object*));
        return false;
    });
    log_trace_gap(vm, "Engine.Actor.TraceActors");
}

float distance_squared(Vec3 a, Vec3 b) {
    const Vec3 delta{a.x - b.x, a.y - b.y, a.z - b.z};
    return delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
}

bool record_pawn_noise(World& world, Object* pawn, Vec3 location, float loudness) {
    struct NoiseSlot {
        const char* time;
        const char* position;
        const char* loudness;
    };
    constexpr NoiseSlot slots[] = {
        {"noise1time", "noise1spot", "noise1loudness"},
        {"noise2time", "noise2spot", "noise2loudness"},
    };
    const float now = float(world.time());
    constexpr float max_overlap = .2f;
    constexpr float min_overlap = .18f;
    constexpr float nearby_squared = 50.f * 50.f;
    float time[2], old_loudness[2];
    bool nearby[2];
    for (size_t i = 0; i < 2; ++i) {
        time[i] = world.get_float(pawn, slots[i].time);
        old_loudness[i] = world.get_float(pawn, slots[i].loudness);
        nearby[i] = distance_squared(location, world.get_vec(pawn, slots[i].position)) < nearby_squared;
        if (time[i] > now - max_overlap && nearby[i] && old_loudness[i] >= .9f * loudness)
            return false;
    }
    const NoiseSlot* selected = nullptr;
    if (time[0] < now - min_overlap) selected = &slots[0];
    else if (time[1] < now - min_overlap) selected = &slots[1];
    else if ((nearby[0] && old_loudness[0] <= loudness) || old_loudness[1] <= loudness)
        selected = &slots[0];

    if (selected) {
        world.set_float(pawn, selected->time, now);
        world.set_vec(pawn, selected->position, location);
        world.set_float(pawn, selected->loudness, loudness);
    }
    return true;
}

bool hears_noise(World& world, Object* controller, Object* listener, Vec3 noise, float loudness) {
    return me_hears_noise(world, controller, listener, noise, loudness, [&](Vec3 eye) {
        auto* geometry = collision_world();
        if (!geometry) return true;
        // Stock TRACE_Level contains the BSP. Its cooked triangles are owned
        // by the level object, independently of placed actor collision.
        auto* level_class = world.linker().find_class("Engine.Level");
        const CollisionActorFilter bsp = [level_class](const Object* actor) {
            return actor && actor->is_a(level_class);
        };
        CollisionHit hit;
        LineTraceQuery query;
        query.filter = &bsp;
        return !geometry->line_trace(eye, noise, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
    });
}

// AActor::MakeNoise uses the instigating pawn's sound history. Each eligible
// controller still receives the original NoiseMaker, type and damped level.
void n_MakeNoise(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float loudness = vm.get_float(f);
    const Name type = vm.get_name(f);
    vm.finish(f);
    World& world = W(vm, f);
    auto* info = world.world_info();
    constexpr uint8_t client = 3;
    if (world.get_byte(info, "NetMode") == client || world.get_bool(info, "bPlayersOnly")) return;
    auto* instigator = world.get_object(self, "Instigator");
    if (!instigator || !world.get_object(instigator, "Controller")) return;
    if (self == instigator || world.get_object(self, "Owner") == instigator)
        if (auto* source = world.get_object(instigator, "Instigator"))
            loudness *= world.get_float(source, "SoundDampening");

    const auto location = world.get_vec(self, "Location");
    if (!record_pawn_noise(world, instigator, location, loudness)) return;

    auto* controller_class = vm.linker().find_class("Engine.Controller");
    auto* player_class = vm.linker().find_class("Engine.PlayerController");
    if (!controller_class) return;
    const Name event = names().make("HearNoise");
    std::vector<Object*> listeners;
    for (auto* controller : world.controller_list())  // 0x00f2eb70: the newest hears first
        if (!controller->is_a(player_class)) listeners.push_back(controller);

    for (auto* controller : listeners) {
        if (!world.is_live(controller) || !vm.is_event_probed(controller, event)) continue;
        auto* listener = world.get_object(controller, "Pawn");
        if (!listener || listener == instigator || !hears_noise(world, controller, listener, location, loudness)) continue;
        world.event_parms(controller, "HearNoise", [&](Function* fn, uint8_t* parms) {
            if (const auto* p = fn->find_prop(names().make("Loudness"))) put_float(parms + p->offset, loudness);
            if (const auto* p = fn->find_prop(names().make("NoiseMaker"))) put_object(parms + p->offset, self);
            if (const auto* p = fn->find_prop(names().make("NoiseType"))) put_name(parms + p->offset, type);
        });
    }
}

// USkeletalMeshComponent::SetParentAnimComponent: stores the component whose
// animation this one follows. No skeletal animation runs here.
void n_SetParentAnimComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* parent = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ParentAnimComponent"))
            if (p->pk == PropKind::Component) store_reference(self, p->offset, parent);
    }
    log_once(vm, "Engine.SkeletalMeshComponent.SetParentAnimComponent",
             "the anim tree is evaluated (animtree.cpp) but the parent-anim link is not used; "
             "ParentAnimComponent is written");
}

// UPlayerController::GetPlayerNetworkAddress: the local player's address. There
// is no net driver; the loopback address is what a local listen server has.
void n_GetPlayerNetworkAddress(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_str(r, "127.0.0.1:0");
}

// UGFxMovie::Advance: advances the Scaleform movie clock. No Scaleform renderer
// exists; the scenario's GFx movie player (natives_gfx.cpp) overrides this
// native, so this fallback does not advance a clock.
void n_GFxMovieAdvance(Vm& vm, Frame& f, Object*, uint8_t* r) {
    float time = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)time;
    log_once(vm, "GFxUI.GFxMovie.Advance",
             "no Scaleform renderer exists; every scenario run overrides this native with the GFx "
             "movie player (natives_gfx.cpp), which advances the script-side movie clock — this "
             "fallback runs only without that registration");
}

// AAliceGamePawn::SetMeshTranslationOffset: nudges the mesh's translation. No
// mesh component is simulated.
void n_SetMeshTranslationOffset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 offset{};
    vm.get_struct(f, &offset, sizeof offset);
    bool force = vm.get_bool(f);
    if (!vm.last_parm_given()) force = false;
    vm.finish(f);
    (void)r;
    (void)offset;
    (void)force;
    log_once(vm, "AliceGame.AliceGamePawn.SetMeshTranslationOffset",
             "mesh components are not simulated; the translation offset is dropped");
}

// UWorldInfo::GetGameSequence (SUB_825851F0): the persistent level's Kismet root.
void n_GetGameSequence(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    // The persistent level's sequence belongs to the world this Vm serves, not
    // to a process-wide instance.
    const Kismet* kismet = vm.world ? vm.world->kismet() : nullptr;
    if (r) put_object(r, kismet ? kismet->game_sequence(vm.world->world_info()) : nullptr);
}

// UGFxMovie::SetFocus: gives keyboard focus to the movie. No Scaleform renderer
// exists; the scenario's GFx movie player (natives_gfx.cpp) overrides this
// native, so this fallback cannot take focus.
void n_GFxMovieSetFocus(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool capture = vm.get_bool(f);
    bool focus = vm.get_bool(f);
    if (!vm.last_parm_given()) focus = true;
    vm.finish(f);
    (void)r;
    (void)capture;
    (void)focus;
    log_once(vm, "GFxUI.GFxMovie.SetFocus",
             "no Scaleform renderer exists; every scenario run overrides this native with the GFx "
             "movie player (natives_gfx.cpp) — this fallback runs only without that registration "
             "and the movie cannot take focus");
}

// UInventoryManager::InventoryActors (SUB_826AB1A8): a foreach over the
// InventoryChain linked list (Inventory.Inventory is the next link).
void n_InventoryActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    Object* next = nullptr;
    if (self && self->props) {
        if (Property* p = class_prop(self, "InventoryChain"))
            if (p->pk == PropKind::Object) std::memcpy(&next, self->props + p->offset, sizeof next);
    }
    World& w = W(vm, f);
    vm.iterate(f, [&]() -> bool {
        while (next) {
            Object* cur = next;
            next = nullptr;
            if (cur->props) {
                if (Property* p = class_prop(cur, "Inventory"))
                    if (p->pk == PropKind::Object) std::memcpy(&next, cur->props + p->offset, sizeof next);
            }
            if (!w.is_live(cur)) continue;
            if (base && !cur->is_a(base)) continue;
            if (out) std::memcpy(out, &cur, sizeof cur);
            return true;
        }
        return false;
    });
}

// UPlayerController::ClientUpdateLevelStreamingStatus (SUB_82577138): a
// replication call that updates the client's streaming state. No level
// streaming exists here.
void n_ClientUpdateLevelStreamingStatus(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Name package = vm.get_name(f);
    bool load = vm.get_bool(f);
    bool visible = vm.get_bool(f);
    bool block = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)package;
    (void)load;
    (void)visible;
    (void)block;
    log_once(vm, "Engine.PlayerController.ClientUpdateLevelStreamingStatus",
             "level streaming is implemented (streaming.cpp), driven by volumes and Kismet "
             "requests; this per-client streaming status is ignored");
}

// AHUD::GetConfigSettings (SUB_822F4508): refreshes the HUD's config values.
// The function has no parameters or return value in this build; there is no
// HUD renderer to configure.
void n_HUDGetConfigSettings(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.HUD.GetConfigSettings",
             "there is no HUD renderer; no config settings are refreshed");
}

// Walks Pawn.Inventory and the Inventory.Inventory links looking for a class.
Object* inventory_of_class(Vm& vm, Object* self, const char* class_path) {
    Class* want = vm.linker().find_class(class_path);
    Object* cur = nullptr;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Inventory"))
            if (p->pk == PropKind::Object) std::memcpy(&cur, self->props + p->offset, sizeof cur);
    }
    for (int guard = 0; cur && guard < 4096; ++guard) {
        if (want && cur->is_a(want)) return cur;
        Object* next = nullptr;
        if (cur->props) {
            if (Property* p = class_prop(cur, "Inventory"))
                if (p->pk == PropKind::Object) std::memcpy(&next, cur->props + p->offset, sizeof next);
        }
        cur = next;
    }
    return nullptr;
}

// AAlicePawn::GetVorpalBlade (SUB_82AAD2B8).
void n_GetVorpalBlade(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, inventory_of_class(vm, self, "AliceGame.VorpalBlade"));
}
void n_GetHobbyHorse(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    // AAlicePawn::GetHobbyHorse 0x82AAD300 -> 0x82ADF378. The
    // compatible cache is authoritative; a miss queries the inventory
    // manager without granting or selecting a weapon.
    auto& w = W(vm, f);
    auto* horse = vm.linker().find_class("AliceGame.HobbyHorse");
    Object* result = w.get_object(self, "pHobbyHorse");
    if (!result || !result->is_a(horse)) {
        result = nullptr;
        auto* inv = w.get_object(self, "InvManager");
        auto* cur = w.get_object(inv, "InventoryChain");
        for (int guard = 0; cur && guard < 4096; ++guard, cur = w.get_object(cur, "Inventory")) {
            if (!cur->is_a(horse)) continue;
            result = cur;
            w.set_object(self, "pHobbyHorse", result);
            break;
        }
    }
    if (r) put_object(r, result);
}

// GOG 011a95a0 -> 012b0940. False skips Interacted, not StartInteract.
void n_OkToInteract(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}

void n_IsLoadingLevel(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, me_loading_level(W(vm, f)));
}

// GOG 00adf770. Only the owner thread publishes streaming changes.
void n_ClientFlushLevelStreaming(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    if (vm.linker().profile() == GameProfile::MirrorsEdge) {
        if (auto* k = W(vm, f).kismet()) k->flush_level_streaming();
        return;
    }
    log_once(vm, "Engine.PlayerController.ClientFlushLevelStreaming",
             "level streaming is implemented (streaming.cpp) with synchronous loads; this "
             "per-client flush call has nothing to flush");
}

// AActor::DetachComponent (SUB_8258A660): removes ExComponent from the actor's
// Components array and, when it was there, runs UActorComponent's detach, which
// clears Owner and bAttached. The engine also notifies the texture streamer.
void n_DetachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (!component) return;
    if (ParticleLife* life = W(vm, f).particle_life()) life->detached(component);
    if (auto* marks = W(vm, f).decal_marks()) marks->detached(component);
    W(vm, f).detach_component(self, component);
    log_once(vm, "Engine.Actor.DetachComponent",
             "the component is removed from Components and loses Owner/bAttached; there is no "
             "component scene or streaming notification");
}

// UPrimitiveComponent::SetNotifyRigidBodyCollision (SUB_827AAA08): the body's
// collision group selects the notify-callback path. There is no physics body.
void n_SetNotifyRigidBodyCollision(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool notify = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "bNotifyRigidBodyCollision"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, notify);
    }
    log_once(vm, "Engine.PrimitiveComponent.SetNotifyRigidBodyCollision",
             "bNotifyRigidBodyCollision is written; only a loose prop has a body, others send no rigid "
             "body collision notifies");
}

// --- particles -------------------------------------------------------------
// The particle natives keep the component's activation state. Nothing renders,
// so no emitter instance exists and no particle is simulated.

// The flag writes UParticleSystemComponent::ActivateSystem performs before it
// (re)creates the emitter instances.
void particle_activate(Object* self, bool just_attached) {
    if (!self || !self->props) return;
    if (just_attached) set_bool_on(self, "bJustAttached", true);
    set_bool_on(self, "bSuppressSpawning", false);
    set_bool_on(self, "bWasCompleted", false);
    set_bool_on(self, "bWasDeactivated", false);
    set_bool_on(self, "bIsActive", true);
}

// UParticleSystemComponent::DeactivateSystem: stops spawning and marks the
// component as deactivated.
void particle_deactivate(Object* self) {
    if (!self || !self->props) return;
    set_bool_on(self, "bSuppressSpawning", true);
    set_bool_on(self, "bWasDeactivated", true);
}

// UParticleSystemComponent::ActivateSystem (SUB_824FF6E8): reads the optional
// `bFlagAsJustAttached`, then the C++ body clears the log flag, sets the state
// flags, initialises the system and registers the component with the particle
// data manager.
void n_ParticleActivateSystem(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool just_attached = vm.get_bool(f);
    if (!vm.last_parm_given()) just_attached = false;
    vm.finish(f);
    (void)r;
    particle_activate(self, just_attached);
    log_once(vm, "Engine.ParticleSystemComponent.ActivateSystem",
             "particles are not simulated; the activation flags are written and no emitter "
             "instance runs");
}

// UParticleSystemComponent::SetActive (SUB_82500D78): ActivateSystem only when
// the system is not already active (so looping effects are not reset), else
// DeactivateSystem.
void n_ParticleSetActive(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool now_active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    const bool active = self && self->props && bool_on(self, "bIsActive");
    const bool was_off = self && self->props &&
                         (bool_on(self, "bWasDeactivated") || bool_on(self, "bWasCompleted"));
    if (now_active) {
        if (!active || was_off) particle_activate(self, false);
    } else if (active && !was_off) {
        particle_deactivate(self);
    }
    log_once(vm, "Engine.ParticleSystemComponent.SetActive",
             "particles are not simulated; ActivateSystem/DeactivateSystem only change the "
             "component's flags");
}

// UParticleSystemComponent::KillParticlesForced (SUB_824FF798): walks the
// EmitterInstances slots in ascending order, skips null slots and calls each
// instance's force-kill method with argument 0. AMR creates no emitter
// instance before the ARCH7 particle runtime, so every slot it can meet is
// empty and the walk kills nothing. No completion event follows from here.
void n_ParticleKillParticlesForced(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    int32_t live = 0;
    for_each_emitter_instance_slot(self, [&](int32_t, uint32_t, int32_t) { ++live; });
    if (live)
        log_once(vm, "Engine.ParticleSystemComponent.KillParticlesForced.instances",
                 "a non-null emitter instance slot has no host instance to force-kill");
    log_once(vm, "Engine.ParticleSystemComponent.KillParticlesForced",
             "particle instances are absent until the ARCH7 particle runtime; the "
             "EmitterInstances walk finds no instance to force-kill");
}

// GOG 41238, ACoverLink::execAutoAdjustSlot 00ae37d0 -> 00eb7ed0.
// The first branch (GIsGame at 02027fd8, set at 0040762b) returns FALSE
// before any slot access. Only the editor adjusts cover or checks leans.
void n_AutoAdjustSlot(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.get_int(f);   // SlotIdx
    vm.get_bool(f);  // bOnlyCheckLeans
    vm.finish(f);
    if (r) put_bool(r, false);
}

// 00ae2f50 -> 00eacff0. PC Slots is at +314, stride d8, SlotMarker
// at +d4. Resolve all three through reflection for host/Vita layouts.
void n_GetSlotMarker(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t index = vm.get_int(f);
    vm.finish(f);
    if (!r) return;
    put_object(r, nullptr);
    if (index < 0 || !self || !self->props || (self->flags & RF_PendingKill)) return;
    const auto* slots = class_prop(self, "Slots");
    if (!slots || slots->pk != PropKind::Array) return;
    const auto& array = *reinterpret_cast<const ScriptArray*>(self->props + slots->offset);
    if (!array.data || index >= array.num) return;
    const auto* inner = prop_inner(slots);
    const auto* type = prop_struct_type(inner);
    const auto* field = type ? type->find_prop(names().make("SlotMarker")) : nullptr;
    if (!field || field->pk != PropKind::Object || field->offset < 0 ||
        field->offset > inner->elem_size - int32_t(sizeof(Object*))) return;
    const auto* slot = static_cast<const uint8_t*>(array.data) + size_t(index) * inner->elem_size;
    Object* marker = nullptr;
    std::memcpy(&marker, slot + field->offset, sizeof marker);
    put_object(r, marker);
}

// 00af2430 -> 00da1790 -> ULensFlareComponent::SetTemplate (00da0460).
// The source wraps the call in a component reattach context. The VM tracks
// deferred reattachment through bNeedsReattach, like SetDepthPriorityGroup.
void n_LensFlareSourceSetTemplate(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* tmpl = vm.get_object(f);
    vm.finish(f);
    if (!self || !self->props || (self->flags & RF_PendingKill)) return;
    World& world = W(vm, f);
    Object* component = obj_ref(world, self, "LensFlareComp");
    if (!component || !component->props || (component->flags & RF_PendingKill) ||
        world.get_object(component, "Template") == tmpl) return;
    world.set_object(component, "Template", tmpl);
    if (lens_flares) me_attach_flare(world, component);
    else if (tmpl && tmpl->props) {
        for (const char* field : {"OuterCone", "InnerCone", "ConeFudgeFactor", "Radius"})
            world.set_float(component, field, world.get_float(tmpl, field));
        if (world.get_bool(component, "bAutoActivate"))
            world.set_bool(component, "bIsActive", true);
    }
    world.set_bool(component, "bNeedsReattach", true);
}

// 00af28a0 -> 00da04d0: the flag, and the render copy of it. me_flares reads it every frame.
void n_LensFlareSetIsActive(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool active = vm.get_bool(f);
    vm.finish(f);
    if (self && self->props) W(vm, f).set_bool(self, "bIsActive", active);
    if (!lens_flares) W(vm, f).note_native_gap("Engine.LensFlareComponent.SetIsActive", "lens flares are not drawn", self ? self->path() : "?");
}

// 00ad3000 -> 00fc7bb0: change bit 0 of +58, then BeginDeferredReattach
// (00c169a0) only on a transition.
void n_ComponentSetEnabled(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enabled = vm.get_bool(f);
    vm.finish(f);
    if (!self || !self->props || (self->flags & RF_PendingKill)) return;
    World& world = W(vm, f);
    if (world.get_bool(self, "bEnabled") == enabled) return;
    world.set_bool(self, "bEnabled", enabled);
    world.set_bool(self, "bNeedsReattach", true);
}

// UParticleSystemComponent::SetTemplate (native, also reached through
// AEmitter::SetTemplate): stores the template and WarmupTime and restarts the
// system when it was active or auto-activates.
void particle_set_template(Object* self, Object* tmpl) {
    if (!self || !self->props) return;
    const bool was_active = bool_on(self, "bIsActive") && !bool_on(self, "bWasDeactivated");
    set_bool_on(self, "bWasCompleted", false);
    if (Property* p = class_prop(self, "Template"))
        if (p->pk == PropKind::Object) store_reference(self, p->offset, tmpl);
    float warmup = 0.f;
    if (tmpl && tmpl->props) {
        if (Property* p = class_prop(tmpl, "WarmupTime"))
            if (p->pk == PropKind::Float) std::memcpy(&warmup, tmpl->props + p->offset, 4);
    }
    set_float_on(self, "WarmupTime", warmup);
    if (tmpl && (bool_on(self, "bAutoActivate") || was_active)) particle_activate(self, false);
}

// AEmitter::SetTemplate (SUB_82958420): forwards the template to the emitter's
// ParticleSystemComponent and stores bDestroyOnSystemFinish.
void n_EmitterSetTemplate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* tmpl = vm.get_object(f);
    bool destroy_on_finish = vm.get_bool(f);
    if (!vm.last_parm_given()) destroy_on_finish = false;
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ParticleSystemComponent")) {
            if (p->pk == PropKind::Component || p->pk == PropKind::Object) {
                Object* psc = nullptr;
                std::memcpy(&psc, self->props + p->offset, sizeof psc);
                particle_set_template(psc, tmpl);
            }
        }
        set_bool_on(self, "bDestroyOnSystemFinish", destroy_on_finish);
    }
    log_once(vm, "Engine.Emitter.SetTemplate",
             "particles are not simulated; the template reaches the ParticleSystemComponent and "
             "bDestroyOnSystemFinish is written, no emitter instance is created");
}

void set_particle_parameter(World& world, Object* component, Name name, uint8_t type,
                            const char* field, const void* value, size_t size) {
    if (name.none()) return;
    auto* property = world.prop_of(component, "InstanceParameters");
    auto* inner = prop_inner(property);
    auto* layout = prop_struct_type(inner);
    if (!layout || !component->props) return;
    const auto* key = layout->find_prop(names().make("Name"));
    const auto* kind = layout->find_prop(names().make("ParamType"));
    const auto* payload = layout->find_prop(names().make(field));
    if (!key || !kind || !payload || size != size_t(payload->elem_size)) return;
    auto& rows = *reinterpret_cast<ScriptArray*>(component->props + property->offset);
    const auto stride = prop_element_stride(inner);
    int32_t index = 0;
    for (; index < rows.num; ++index) {
        const auto* row = static_cast<const uint8_t*>(rows.data) + size_t(index) * stride;
        Name existing;
        std::memcpy(&existing, row + key->offset, sizeof existing);
        if (existing == name && row[kind->offset] == type) break;
    }
    if (index == rows.num) array_resize(rows, index + 1, stride);
    auto* row = static_cast<uint8_t*>(rows.data) + size_t(index) * stride;
    std::memcpy(row + key->offset, &name, sizeof name);
    row[kind->offset] = type;
    std::memcpy(row + payload->offset, value, size);
    note_store(component, payload, row + payload->offset);
}

void n_ParticleSetVector(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto name = vm.get_name(f);
    Vec3 value{};
    vm.get_struct(f, &value, sizeof value);
    vm.finish(f);
    constexpr uint8_t vector_parameter = 2;
    set_particle_parameter(W(vm, f), self, name, vector_parameter, "Vector", &value, sizeof value);
}

void n_ParticleSetColor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto name = vm.get_name(f);
    uint8_t value[4]{};
    vm.get_struct(f, value, sizeof value);
    vm.finish(f);
    constexpr uint8_t color_parameter = 3;
    set_particle_parameter(W(vm, f), self, name, color_parameter, "Color", value, sizeof value);
}

// UParticleSystemComponent::SetLODLevel (native).
void n_ParticleSetLod(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const int32_t requested = vm.get_int(f);
    vm.finish(f);
    World& world = W(vm, f);
    Object* particle = world.get_object(self, "Template");
    const auto* distances = world.prop_of(particle, "LODDistances");
    const auto* level = world.prop_of(self, "LODLevel");
    if (!particle || !particle->props || !self || !self->props ||
        !distances || distances->pk != PropKind::Array || !level || level->pk != PropKind::Int) return;
    const auto& lods = *reinterpret_cast<const ScriptArray*>(particle->props + distances->offset);
    if (lods.num <= 0) return;
    const int32_t selected = std::clamp(requested, 0, lods.num - 1);
    auto* storage = self->props + level->offset;
    int32_t current = 0;
    std::memcpy(&current, storage, sizeof current);
    if (selected != current) {
        put_int(storage, selected);
        world.set_bool(self, "bRecacheViewRelevance", true);
    }
}

// UParticleSystemComponent::SetTemplate (native): the component entry point.
void n_ParticleSetTemplate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* tmpl = vm.get_object(f);
    vm.finish(f);
    (void)r;
    particle_set_template(self, tmpl);
    log_once(vm, "Engine.ParticleSystemComponent.SetTemplate",
             "particles are not simulated; Template and WarmupTime are written and no emitter "
             "instance is created");
}

// Retail 0x82ADB448: independent edits; no physics mode or component swap.
void n_EnableKynapsePawnPhysicalAssetCollision(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    World& world = W(vm, f);
    world.set_bool(obj_ref(world, self, "CylinderComponent"), "BlockActors", false);
    world.set_bool(obj_ref(world, self, "Mesh"), "BlockNonZeroExtent", true);
}

// The cooked TakeDamage event owns the step and visibility checks. Its
// native admission predicate accepts an empty list or an exact class match.
void n_BreakableIsValidDamageType(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* damage_type = vm.get_object(f);
    vm.finish(f);
    if (!r) return;
    auto* p = class_prop(self, "DamageTypes");
    const auto* types = p && p->pk == PropKind::Array && self->props
        ? reinterpret_cast<const ScriptArray*>(self->props + p->offset) : nullptr;
    if (!types || types->num == 0) {
        put_bool(r, true);
        return;
    }
    const auto* entries = static_cast<Object* const*>(types->data);
    put_bool(r, entries && std::find(entries, entries + types->num, damage_type) != entries + types->num);
}

// SPEC-particles: initialize the breakable's channel mask before copying it
// to the component. The cooked break script owns the spawn and template.
[[maybe_unused]] void n_BreakableSetParticlesLighting(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* emitter = vm.get_object(f);
    vm.finish(f);
    if (!self || !self->props || !emitter) return;
    auto& w = W(vm, f);
    Object* component = obj_ref(w, emitter, "ParticleSystemComponent");
    if (!component || !component->props) return;
    set_bool_on(component, "bAcceptsLights", bool_on(self, "bParticlesAcceptLights"));
    set_bool_on(component, "bAcceptsDynamicLights", bool_on(self, "bParticlesAcceptDynamicLights"));

    const Property* source = class_prop(self, "ParticleLightingChannels");
    const Property* destination = class_prop(component, "LightingChannels");
    const Struct* type = source && source->pk == PropKind::Struct ? prop_struct_type(source) : nullptr;
    if (!type || !destination || destination->pk != PropKind::Struct ||
        prop_struct_type(destination) != type) return;
    uint8_t* channels = self->props + source->offset;
    if (const Property* initialized = type->find_prop(names().make("bInitialized"));
        initialized && initialized->pk == PropKind::Bool)
        bool_set(initialized, channels + initialized->offset, true);
    prop_copy(destination, component->props + destination->offset, channels);
}

// REQ-0035: the GameBreakableActor receiver's virtual is a return-only body.
void n_BreakableRemoveDecals(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
}

void n_BreakableGetTargetLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    (void)vm.get_object(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    if (!r) return;
    auto& w = W(vm, f);
    Object* component = obj_ref(w, self, "RenderComponent");
    if (!component) {
        const auto point = w.get_vec(self, "Location");
        std::memcpy(r, &point, sizeof point);
        return;
    }
    Vec3 point{};
    const Property* bounds = class_prop(component, "Bounds");
    const auto* type = bounds ? prop_struct_type(bounds) : nullptr;
    if (type && component->props) {
        const auto* data = component->props + bounds->offset;
        if (const auto* origin = type->find_prop(names().make("Origin"));
            origin && origin->size() == sizeof point)
            std::memcpy(&point, data + origin->offset, sizeof point);
        Vec3 extent{};
        float radius = 0.f;
        if (const auto* extent_prop = type->find_prop(names().make("BoxExtent"));
            extent_prop && extent_prop->size() == sizeof extent)
            std::memcpy(&extent, data + extent_prop->offset, sizeof extent);
        if (const auto* radius_prop = type->find_prop(names().make("SphereRadius"));
            radius_prop && radius_prop->size() == sizeof radius)
            std::memcpy(&radius, data + radius_prop->offset, sizeof radius);
        if (point.x != 0.f || point.y != 0.f || point.z != 0.f ||
            extent.x != 0.f || extent.y != 0.f || extent.z != 0.f || radius != 0.f) {
            std::memcpy(r, &point, sizeof point);
            return;
        }
    }

    // DrawSphere's local bounds are centered at zero. If no bounds have been
    // published, compute the live origin that UpdateBounds would supply.
    if (component->is_a(w.linker().find_class("Engine.DrawSphereComponent"))) {
        Object* owner = obj_ref(w, component, "Owner");
        float parent[16], scale[3];
        collision_component_parent_transform(owner ? owner : self, component, parent, scale);
        point = transform_collision_point<4>(parent, {scale[0], scale[1], scale[2]},
                                             w.get_vec(component, "Translation"));
    }
    std::memcpy(r, &point, sizeof point);
}

// ADecalManager::AreDynamicDecalsEnabled (SUB_8250A3F0): a static native that
// returns GSystemSettings.bAllowDynamicDecals, the SystemSettings default
// (TRUE) of this never-configured build.
void n_AreDynamicDecalsEnabled(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.DecalManager.AreDynamicDecalsEnabled",
             "returns the SystemSettings default (enabled)");
    if (r) put_bool(r, true);
}

// UParticleSystemComponent::DeactivateSystem (SUB_824FF788): stops spawning
// and marks the component deactivated.
void n_ParticleDeactivateSystem(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    (void)r;
    particle_deactivate(self);
    log_once(vm, "Engine.ParticleSystemComponent.DeactivateSystem",
             "particles are not simulated; bSuppressSpawning and bWasDeactivated are written and "
             "no emitter instance is killed");
}

// 0x00be5640 and 0x00d19710 both prefer a non-null override to the mesh's own material.
void n_GetMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t index = vm.get_int(f);
    vm.finish(f);
    Object* material = apt::property(self, "Materials").element(index).object();
    if (!material && index >= 0 && vm.world && vm.world->linker().profile() == GameProfile::MirrorsEdge) {
        auto* mesh = obj_ref(*vm.world, self, "StaticMesh");
        if (!mesh) mesh = obj_ref(*vm.world, self, "SkeletalMesh");
        material = me_mesh_material(vm.world->linker(), mesh, index);
    }
    if (r) put_object(r, material);
}

void n_PrimitiveForceTranslucency(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const bool enabled = vm.get_bool(f);
    const float alpha = vm.get_float(f);
    const float blend_time = vm.get_float(f);
    const int32_t sort_priority = vm.get_int(f);
    const bool camera = vm.get_bool(f);
    vm.finish(f);
    const bool accepted = primitive_enable_force_translucency(W(vm, f), self, enabled, alpha, blend_time,
                                                              sort_priority, camera);
    if (r) put_bool(r, accepted);
}

void n_InitRBPhys(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* owner = w.get_object(self, "Owner");
    if (!owner || !w.get_bool(self, "bAttached")) return;
    if (w.get_byte(owner, "Physics") == 10)
        vm.fail(&f, "InitRBPhys: a dynamic rigid body requires a host physics scene");
    w.note_once("InitRBPhys: host has no rigid-body scene for fixed component bodies");
}

void n_StopAllConfigAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    (void)vm.get_float(f);
    (void)vm.get_bool(f);
    (void)vm.get_bool(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    auto* tree = animtree_runtime_for_object(W(vm, f), self);
    if (!tree) return;
    for (Object* node : tree->nodes())
        if (Object* sequence = tree->custom_sequence(node);
            sequence && W(vm, f).get_bool(sequence, "bPlaying"))
            vm.fail(&f, "StopAllConfigAnim: active configured animation callbacks are not implemented");
}

void n_SetPhysicsAsset(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* asset = vm.get_object(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (w.get_object(self, "PhysicsAssetInstance"))
        vm.fail(&f, "SetPhysicsAsset: replacing live articulated bodies is not implemented");
    w.set_object(self, "PhysicsAsset", asset);
}

// UStaticMeshComponent::SetStaticMesh (SUB_82742F88): refuses a no-op without
// bForce and a static owner, otherwise stores the mesh. A placed breakable
// collision component switches to its replacement mesh on the same tick.
// The PC (0x00be5380) asks the owner for bStatic alone: the cars of the
// streets are InterpActors, and those have bNoDelete.
void n_SetStaticMesh(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* mesh = vm.get_object(f);
    const bool pc = vm.linker().profile() == GameProfile::MirrorsEdge;  // its function has the mesh alone
    bool force = !pc && vm.get_bool(f);
    if (!pc && !vm.last_parm_given()) force = false;
    vm.finish(f);
    World& w = W(vm, f);
    Object* current = nullptr;
    Property* p = self && self->cls ? class_prop(self, "StaticMesh") : nullptr;
    if (p && p->pk == PropKind::Object && self->props)
        std::memcpy(&current, self->props + p->offset, sizeof current);
    bool changed = false;
    if (mesh != current || force) {
        Object* owner = obj_ref(w, self, "Owner");
        if (!owner && self) owner = self->outer;
        const bool owner_static =
            owner && (w.get_bool(owner, "bStatic") || (!pc && w.get_bool(owner, "bNoDelete")));
        if (!owner_static && p && p->pk == PropKind::Object && self->props) {
            store_reference(self, p->offset, mesh);
            auto* breakable = w.linker().find_class("AliceGame.GameBreakableActor");
            if (owner && breakable && owner->is_a(breakable) &&
                self == get_obj_ref(w, owner, "CollisionComponent")) {
                if (self->package && !replace_level_static_mesh(w.linker(), self)) {
                    std::memcpy(self->props + p->offset, &current, sizeof current);
                    if (mesh && mesh->package && mesh->package->released() && mesh->export_index >= 0)
                        mesh->package->report_native_export_error(size_t(mesh->export_index),
                            "breakable collision replacement is unavailable after package release");
                    else
                        log_once(vm, "Engine.StaticMeshComponent.SetStaticMesh",
                                 "breakable collision replacement failed; kept the previous mesh and collision");
                    if (r) put_bool(r, false);
                    return;
                }
                prepare_breakable_mesh_bounds(owner);
            } else if (pc) {
                if (owner && self == obj_ref(w, owner, "StaticMeshComponent")) w.mesh_swapped(owner, self, current, mesh);
                // The PC takes the component out of the level and puts it back with the new mesh (0x004a2960, 0x004a0f60).
                if (!wear_level_mesh(self) && w.get_bool(owner, "bCollideActors") && w.get_bool(self, "CollideActors"))
                    log_once(vm, "Engine.StaticMeshComponent.SetStaticMesh",
                             "the cooked collision of the level lacks the new mesh of an actor that collides: it keeps the old one");
            } else {
                log_once(vm, "Engine.StaticMeshComponent.SetStaticMesh",
                         "the mesh is written without rebuilding world geometry");
            }
            changed = true;
        }
    }
    if (r) put_bool(r, changed);
}

// The value stays in the array of the instance for its kind of parameter.
bool store_parameter(Vm& vm, Object* self, const char* array, Name parameter, const void* value, int size) {
    if (!vm.me_state || !vm.world || !self || !self->props) return false;
    Property* arr = vm.world->prop_of(self, array);
    Property* inner = arr && arr->pk == PropKind::Array ? prop_inner(arr) : nullptr;
    Struct* st = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    Property* p_name = st ? st->find_prop(names().make("ParameterName")) : nullptr;
    Property* p_val = st ? st->find_prop(names().make("ParameterValue")) : nullptr;
    if (!p_name || p_name->pk != PropKind::Name || !p_val || p_val->elem_size != size) return false;
    const int stride = prop_element_stride(inner);
    ScriptArray list{};
    std::memcpy(&list, self->props + arr->offset, sizeof list);
    for (int i = 0; list.data && i < list.num; ++i) {
        uint8_t* row = static_cast<uint8_t*>(list.data) + size_t(i) * stride;
        Name existing;
        std::memcpy(&existing, row + p_name->offset, sizeof existing);
        if (existing == parameter) {
            std::memcpy(row + p_val->offset, value, size_t(size));
            return true;
        }
    }
    const int idx = list.num;
    array_resize(list, idx + 1, stride);
    if (list.data && list.num == idx + 1) {
        std::memcpy(self->props + arr->offset, &list, sizeof list);
        uint8_t* row = static_cast<uint8_t*>(list.data) + size_t(idx) * stride;
        std::memset(row, 0, size_t(stride));
        std::memcpy(row + p_name->offset, &parameter, sizeof parameter);
        std::memcpy(row + p_val->offset, value, size_t(size));
    }
    return true;
}

// UMaterialInstance::SetScalarParameterValue (SUB_825735C0).
void n_SetScalarParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r, const char* native) {
    Name parameter = vm.get_name(f);
    float value = vm.get_float(f);
    vm.finish(f);
    (void)r;
    if (vm.me_state && self && self->package)
        vm.me_state->material_params.set(self->path(), names().str(parameter), value);
    if (store_parameter(vm, self, "ScalarParameterValues", parameter, &value, sizeof value)) return;
    log_once(vm, native,
             "the scene's materials are resolved once at load (material.cpp); runtime parameter "
             "overrides are not kept, so the scalar parameter is dropped");
}
void n_MICSetScalarParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetScalarParameterValue(vm, f, self, r,
                              "Engine.MaterialInstanceConstant.SetScalarParameterValue");
}
void n_MITVSetScalarParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetScalarParameterValue(vm, f, self, r,
                              "Engine.MaterialInstanceTimeVarying.SetScalarParameterValue");
}
void n_MISetScalarParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetScalarParameterValue(vm, f, self, r, "Engine.MaterialInstance.SetScalarParameterValue");
}

// UMaterialInterface::GetScalarParameterValue / GetTextureParameterValue /
// GetVectorParameterValue (SUB_82579360 and siblings): the base class answers
// "not found" and leaves the out value alone; only a material instance holds a
// parameter set, and no material graph is evaluated here.
void parameter_lookup_miss(Vm& vm, Frame& f, uint8_t* r, const char* native, size_t out_size) {
    uint8_t temp[16] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    if (out) std::memcpy(out, temp, out_size);
    log_once(vm, native,
             "the material resolution (material.cpp) reads cook-time parameter values only; "
             "runtime overrides are not kept, so the lookup reports false");
    if (r) put_bool(r, false);
}

void n_GetScalarParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.get_name(f);  // ParameterName
    parameter_lookup_miss(vm, f, r, "Engine.MaterialInterface.GetScalarParameterValue", 4);
}
void n_GetTextureParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.get_name(f);
    parameter_lookup_miss(vm, f, r, "Engine.MaterialInterface.GetTextureParameterValue",
                          sizeof(Object*));
}
void n_GetVectorParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.get_name(f);
    parameter_lookup_miss(vm, f, r, "Engine.MaterialInterface.GetVectorParameterValue", 16);
}

// UMaterialInstance::SetVectorParameterValue / SetTextureParameterValue
// (SUB_825734D0 and siblings): the value lands in the instance's native
// parameter set. The colour of the HUD fade is read back by me_screen_fade.
void n_SetVectorParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r, const char* native) {
    Name parameter = vm.get_name(f);
    uint8_t colour[16] = {0};
    vm.get_struct(f, colour, sizeof colour);
    vm.finish(f);
    (void)r;
    if (vm.me_state && self && self->package) {
        float rgb[3];
        std::memcpy(rgb, colour, sizeof rgb);
        vm.me_state->material_params.set_colour(self->path(), names().str(parameter), rgb);
    }
    if (store_parameter(vm, self, "VectorParameterValues", parameter, colour, sizeof colour)) return;
    log_once(vm, native,
             "the scene's materials are resolved once at load (material.cpp); runtime parameter "
             "overrides are not kept, so the vector parameter is dropped");
}
void n_MICSetVectorParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetVectorParameterValue(vm, f, self, r,
                              "Engine.MaterialInstanceConstant.SetVectorParameterValue");
}
void n_MISetVectorParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetVectorParameterValue(vm, f, self, r, "Engine.MaterialInstance.SetVectorParameterValue");
}

void n_SetTextureParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r, const char* native) {
    Name parameter = vm.get_name(f);
    Object* texture = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)parameter;
    (void)texture;
    log_once(vm, native,
             "the scene's materials are resolved once at load (material.cpp); runtime parameter "
             "overrides are not kept, so the texture parameter is dropped");
}
void n_MICSetTextureParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetTextureParameterValue(vm, f, self, r,
                               "Engine.MaterialInstanceConstant.SetTextureParameterValue");
}
void n_MISetTextureParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetTextureParameterValue(vm, f, self, r, "Engine.MaterialInstance.SetTextureParameterValue");
}

// UDecalComponent::SetDecalMaterial (SUB_8250A568): stores the material and
// reattaches the component. Nothing projects a decal here.
void n_SetDecalMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* material = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "DecalMaterial"))
            if (p->pk == PropKind::Object)
                store_reference(self, p->offset, material);
        if (auto* marks = W(vm, f).decal_marks(); marks && bool_on(self, "bAttached")) marks->attached(self);
    }
    log_once(vm, "Engine.DecalComponent.SetDecalMaterial",
             "DecalMaterial is written; a mark on a wall is made again (me_decal_marks.h)");
}

// AKActor::GetKActorPhysMaterial (SUB_824F0430): the physical material the
// rigid body's contact would use; there is no body or physics material here.
// Mirror's Edge has bodies: its script makes the sound and the dust of the prop from the answer (0x00af8fe0).
void n_GetKActorPhysMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    if (w.linker().profile() == GameProfile::MirrorsEdge && !loose_old) {
        if (r) put_object(r, me_prop_material(w, self));
        return;
    }
    log_once(vm, "Engine.KActor.GetKActorPhysMaterial",
             "physics bodies are not simulated; no physical material is resolved");
    if (r) put_object(r, nullptr);
}

// UMaterialInstance::SetParent (SUB_82573440): stores NewParent and rebuilds
// the parameter cache. The material graph is not evaluated here.
void n_MaterialSetParent(Vm& vm, Frame& f, Object* self, uint8_t* r, const char* native) {
    Object* parent = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Parent"))
            if (p->pk == PropKind::Object) store_reference(self, p->offset, parent);
    }
    log_once(vm, native,
             "the scene's materials are resolved once at load (material.cpp); Parent is written "
             "and the instance's parameter cache is not rebuilt");
}

void n_MICSetParent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_MaterialSetParent(vm, f, self, r, "Engine.MaterialInstanceConstant.SetParent");
}
void n_MITVSetParent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_MaterialSetParent(vm, f, self, r, "Engine.MaterialInstanceTimeVarying.SetParent");
}
void n_MaterialInstanceSetParent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_MaterialSetParent(vm, f, self, r, "Engine.MaterialInstance.SetParent");
}

// AActor::AttachComponent (SUB_8258A5D8): makes NewComponent owned by this
// actor and marks it attached. There is no component scene or attach socket.
void n_ActorAttachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (component && component->props) {
        if (Property* p = class_prop(component, "Owner"))
            if (p->pk == PropKind::Object) store_reference(component, p->offset, self);
        if (Property* p = class_prop(component, "bAttached"))
            if (p->pk == PropKind::Bool) bool_set(p, component->props + p->offset, true);
        array_add(self, "Components", component);
        if (ParticleLife* life = W(vm, f).particle_life()) life->attached(component, self);
        if (auto* marks = W(vm, f).decal_marks()) marks->attached(component);
    }
    log_once(vm, "Engine.Actor.AttachComponent",
             "the component scene is not simulated; Owner and bAttached are written");
}

// USkeletalMeshComponent::SetAnimTreeTemplate (native): stores the animation
// tree the component would evaluate. Animation is not simulated.
void n_SetAnimTreeTemplate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* tmpl = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "AnimTreeTemplate"))
            if (p->pk == PropKind::Object) store_reference(self, p->offset, tmpl);
        if (Property* p = class_prop(self, "bAnimTreeInitialised"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, tmpl != nullptr);
    }
    log_once(vm, "Engine.SkeletalMeshComponent.SetAnimTreeTemplate",
             "the anim tree is instantiated and evaluated from AnimTreeTemplate at spawn "
             "(animtree.cpp), but a runtime swap does not re-instantiate it; AnimTreeTemplate is "
             "written");
}

// Cooked actor and component variants share the override fields.
void n_EnableForceTranslucency(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool enable = vm.get_bool(f);
    float alpha = vm.get_float(f);
    float blend = vm.get_float(f);
    int32_t sort = vm.get_int(f);
    if (!vm.last_parm_given()) sort = 0;
    bool camera = vm.get_bool(f);
    if (!vm.last_parm_given()) camera = true;
    vm.finish(f);
    if (r) put_bool(r, self && self->props);
    (void)blend;
    (void)sort;
    (void)camera;
    if (self && self->props) {
        if (Property* p = class_prop(self, "bForceTranslucency"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, enable);
        if (Property* p = class_prop(self, "ForceTranslucencyAlpha"))
            if (p->pk == PropKind::Float) std::memcpy(self->props + p->offset, &alpha, sizeof alpha);
    }
    log_once(vm, "Engine.Actor.EnableForceTranslucency",
             "the renderer does not apply a forced-translucency fade; the translucency flags are "
             "written and no material fades");
}

// The face of a figure, face_anim.h. The other game has none.
bool has_faces(Vm& vm) { return vm.linker().profile() == GameProfile::MirrorsEdge; }

void n_MountFaceFXAnimSet(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* set = vm.get_object(f);
    vm.finish(f);
    if (has_faces(vm)) return animtree_faces(vm.linker()).mount(self, set);
    log_once(vm, "Engine.FaceFXAsset.MountFaceFXAnimSet",
             "FaceFX is not implemented; the animation set is not mounted");
}

// The action PlayFaceFXAnim asks for it through the handler of its target.
void n_PlayFaceFXAnim(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* set = vm.get_object(f);
    const auto clip = vm.get_str(f), group = vm.get_str(f);
    vm.finish(f);
    const bool plays = has_faces(vm) && animtree_faces(vm.linker()).play(self, set, clip, group);
    if (r) put_bool(r, plays);
}

void n_StopFaceFXAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (has_faces(vm)) animtree_faces(vm.linker()).stop(self);
}

void n_IsPlayingFaceFXAnim(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, has_faces(vm) && animtree_faces(vm.linker()).playing(self));
}

// Only Alice's player-pawn overrides use these cooked effects. The shared
// PlayDeathRagdoll registration address is not the Engine or Kynapse body.
void n_AlicePlayDeathRagdoll(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (bool_on(self, "bUseDeathMaterial"))
        W(vm, f).event(self, "PlayDeathParticleAndSound");
}

void n_RevertDeathRagdoll(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (bool_on(self, "bUseDeathMaterial"))
        W(vm, f).event(self, "RevertDeathMaterial");
}

// Both title Continue and the non-Wonderland death confirmation request the
// same written checkpoint through the scenario's deferred travel seam. Do
// not travel during a VM callback, or substitute the fixed startup record.
void n_LoadLastCheckpointFromTitleMenu(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
    World& world = W(vm, f);
    if (world.checkpoint_available) world.ui().request_title_continue();
    else world.note_once("LoadLastCheckpointFromTitleMenu: no validated written checkpoint");
}

// AAlicePawn::GetUserWonderlandDress (SUB_82AAE5C8): the dress the profile has
// selected. There is no profile, so the pawn's current dress is reported.
void n_GetUserWonderlandDress(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    uint8_t dress = 0;
    if (self && self->props) {
        if (Property* p = class_prop(self, "CurWonderlandDress"))
            if (p->pk == PropKind::Byte) dress = self->props[p->offset];
    }
    log_once(vm, "AliceGame.AlicePawn.GetUserWonderlandDress",
             "no profile exists; returning the pawn's current dress");
    if (r) put_byte(r, dress);
}

// AAlicePlayerController::DLCGetStatus (SUB_82AB29B0): asks the platform/DLC
// service for an item's state. No DLC or online store exists; 0 means not
// installed, and the game treats it as "no DLC content".
void n_DLCGetStatus(Vm& vm, Frame& f, Object*, uint8_t* r) {
    int32_t item = vm.get_int(f);
    vm.finish(f);
    (void)item;
    log_once(vm, "AliceGame.AlicePlayerController.DLCGetStatus",
             "no DLC or online store exists; every item reports status 0 (not installed)");
    if (r) put_int(r, 0);
}

// SetScalarStartTime sets the reflected gameplay clock. The current renderer
// resolves materials at load and does not consume runtime MITV curves.
struct ScalarRows {
    ScriptArray* array = nullptr;
    Struct* type = nullptr;
    int32_t stride = 0;
    const Property* name = nullptr;

    explicit ScalarRows(Object* material) {
        const Property* p = class_prop(material, "ScalarParameterValues");
        if (!p || p->pk != PropKind::Array || !material->props) return;
        const Property* inner = prop_inner(p);
        if (!inner || inner->pk != PropKind::Struct) return;
        type = prop_struct_type(inner);
        stride = prop_element_stride(inner);
        name = type ? type->find_prop(names().make("ParameterName")) : nullptr;
        if (stride > 0 && name && name->pk == PropKind::Name)
            array = reinterpret_cast<ScriptArray*>(material->props + p->offset);
    }

    uint8_t* row(int32_t i) const {
        return static_cast<uint8_t*>(array->data) + size_t(i) * size_t(stride);
    }

    uint8_t* find(Name want) const {
        if (array && array->data) for (int32_t i = 0; i < array->num; ++i) {
            Name found;
            std::memcpy(&found, row(i) + name->offset, sizeof found);
            if (found == want) return row(i);
        }
        return nullptr;
    }
};

void n_SetScalarStartTime(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name parameter = vm.get_name(f);
    const float relative_time = vm.get_float(f);
    vm.finish(f);
    auto& w = W(vm, f);
    ScalarRows rows(self);
    if (!rows.array) return;
    const Property* start = rows.type->find_prop(names().make("StartTime"));
    if (!start || start->pk != PropKind::Float) return;
    uint8_t* row = rows.find(parameter);
    if (!row) {
        const int32_t index = rows.array->num;
        array_resize(*rows.array, index + 1, rows.stride);
        if (rows.array->num == index) return;
        row = rows.row(index);
        std::memcpy(row + rows.name->offset, &parameter, sizeof parameter);
        if (const auto* cycle = rows.type->find_prop(names().make("CycleTime"));
            cycle && cycle->pk == PropKind::Float) {
            const float one = 1.f;
            std::memcpy(row + cycle->offset, &one, sizeof one);
        }
        // Copy the incoming scalar and curve independently. Do not copy the
        // parent's flags, clock or GUID into the new override.
        const auto* value = rows.type->find_prop(names().make("ParameterValue"));
        const auto* curve = rows.type->find_prop(names().make("ParameterValueCurve"));
        bool have_value = false, have_curve = false;
        std::set<Object*> seen{self};
        for (auto* parent = w.get_object(self, "Parent"); parent && seen.insert(parent).second;
             parent = w.get_object(parent, "Parent")) {
            ScalarRows inherited(parent);
            const uint8_t* src = inherited.find(parameter);
            if (!src) continue;
            const auto* v = inherited.type->find_prop(names().make("ParameterValue"));
            const auto* c = inherited.type->find_prop(names().make("ParameterValueCurve"));
            if (!have_value && value && v && v->pk == PropKind::Float && value->pk == v->pk) {
                std::memcpy(row + value->offset, src + v->offset, sizeof(float));
                have_value = true;
            }
            if (!have_curve && curve && c && c->pk == PropKind::Struct &&
                prop_struct_type(curve) == prop_struct_type(c)) {
                prop_copy(curve, row + curve->offset, src + c->offset);
                remember_references(self);
                have_curve = true;
            }
            if (have_value && have_curve) break;
        }
    }
    const float time = float(w.time()) + relative_time;
    std::memcpy(row + start->offset, &time, sizeof time);
    log_once(vm, "Engine.MaterialInstanceTimeVarying.SetScalarStartTime",
             "the reflected scalar clock is updated, but runtime MITV curves are not rendered");
}

// UMaterialInstanceTimeVarying::ClearRenderingThreadParameterMaps: drops the
// render-thread copies of the material parameters. There is no render thread.
void n_ClearRenderingThreadParameterMaps(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.MaterialInstanceTimeVarying.ClearRenderingThreadParameterMaps",
             "there is no render thread or material parameter map; nothing is cleared");
}

// UMeshComponent::SetMaterial: stores Material at ElementIndex in the
// Materials array. Nothing renders, so the assignment is all that happens.
void n_SetMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t index = vm.get_int(f);
    Object* material = vm.get_object(f);
    vm.finish(f);
    (void)r;
    set_mesh_material(W(vm, f), self, index, material);
    log_once(vm, "Engine.MeshComponent.SetMaterial",
             "a swap reaches the picture of Mirror's Edge where the cook knew it (vita/scene_worn.h); "
             "elsewhere it stays in the Materials array");
}

// AimSwitch Activate.BeginState owns the event and the state change. This
// native only writes the original array slots to the switch's mesh.
void n_AimSwitchPlayDeathEffect(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (!self || !self->props) return;
    World& world = W(vm, f);
    Object* mesh = nullptr;
    if (const auto* p = class_prop(self, "SkeletalMeshComponent"); p && p->pk == PropKind::Component)
        std::memcpy(&mesh, self->props + p->offset, sizeof mesh);
    const auto* materials = class_prop(self, "ActivateMaterials");
    const auto* inner = prop_inner(materials);
    if (!mesh || !materials || !inner || inner->pk != PropKind::Object) return;
    const auto& rows = *reinterpret_cast<const ScriptArray*>(self->props + materials->offset);
    const auto* material_instance = world.linker().find_class("Engine.MaterialInstance");
    const bool duplicate = world.get_bool(self, "bDuplicateMaterials");
    for (int32_t i = 0; rows.data && i < rows.num; ++i) {
        auto* material = static_cast<Object* const*>(rows.data)[i];
        if (!material || !material->is_a(material_instance)) continue;
        if (duplicate) material = world.new_subobject(material->cls, mesh, material);
        world.event_parms(mesh, "SetMaterial", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                if (p->pk == PropKind::Int) std::memcpy(parms + p->offset, &i, sizeof i);
                else if (p->pk == PropKind::Object) put_object(parms + p->offset, material);
            }
        }, {}, true);
    }
}

void snapshot_skeletal_materials(World& world, Object* component, bool ignore_user) {
    const Property* live = class_prop(component, "Materials");
    const Property* original = class_prop(component, "OriginalMaterials");
    if (!component || !component->props || !live || !original) return;
    uint8_t* snapshot = component->props + original->offset;
    prop_destroy(original, snapshot);
    uint8_t* overrides = component->props + live->offset;
    if (reinterpret_cast<ScriptArray*>(overrides)->num > 0 && !ignore_user) {
        prop_copy(original, snapshot, overrides);
    } else if (Object* mesh = world.get_object(component, "SkeletalMesh"); mesh && mesh->props) {
        const Property* authored = class_prop(mesh, "Materials");
        if (!authored) return;
        const uint8_t* defaults = mesh->props + authored->offset;
        prop_copy(live, overrides, defaults);
        prop_copy(original, snapshot, overrides);
    }
    remember_references(component);
}

void n_AutoSetMaterials(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool ignore_user = vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    const Property* components = class_prop(self, "Components");
    const auto* entries = components && self->props
        ? reinterpret_cast<const ScriptArray*>(self->props + components->offset) : nullptr;
    if (!entries || !entries->data) return;
    Class* skel_component = w.linker().find_class("Engine.SkeletalMeshComponent");
    for (int32_t i = 0; i < entries->num; ++i) {
        Object* component = static_cast<Object* const*>(entries->data)[i];
        if (!component || !component->props || !component->is_a(skel_component)) continue;
        snapshot_skeletal_materials(w, component, ignore_user);
    }
}

void n_ScalarStartTime(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name parameter = vm.get_name(f);
    const float offset = vm.get_float(f);
    vm.finish(f);
    set_material_scalar_start_time(W(vm, f), self, parameter, offset);
}

void n_ChangeLockOnHighlightMaterial(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const int32_t component = vm.get_int(f);
    const int32_t slot = vm.get_int(f);
    Object* material = vm.get_object(f);
    vm.finish(f);
    npc_set_lock_highlight_material(W(vm, f), pawn, component, slot, material);
}

void n_GetAliceKeys(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    // The cooked wrapper passes type before group.
    const int type = vm.get_byte(f);
    const int group = vm.get_byte(f);
    vm.finish(f);
    const Property* keys = class_prop(self, "AliceKeys");
    const int index = 33 * type + group;
    if (!keys || !self->props || index >= keys->array_dim)
        vm.fail(&f, "AliceGameEngine.GetAliceKeys: binding index outside the cooked table");
    if (r) std::memcpy(r, self->props + keys->offset + index * keys->elem_size, sizeof(Name));
}

void n_GetAliceKeyIndex(Vm& vm, Frame& f, Object*, uint8_t* r) {
    const int32_t index = vm.get_int(f);
    uint8_t type_scratch = 0, group_scratch = 0;
    uint8_t* type = vm.get_ref(f, &type_scratch);
    uint8_t* group = vm.get_ref(f, &group_scratch);
    vm.finish(f);
    if (index < 66) {
        *group = static_cast<uint8_t>(index % 33);
        *type = static_cast<uint8_t>(index / 33);
    }
    if (r) put_bool(r, index < 66);
}

const Package* dress_package(Linker& linker, const std::string& name) {
    for (const auto& pkg : linker.packages()) if (pkg->name() == name) return pkg.get();
    return nullptr;
}

bool dress_file_available(Linker& linker, const std::string& name) {
    for (const auto& pkg : linker.packages()) {
        const std::string& source = pkg->source_path();
        const size_t slash = source.find_last_of("/\\");
        if (slash == std::string::npos) continue;
        if (auto* file = std::fopen((source.substr(0, slash + 1) + name + ".upk").c_str(), "rb")) {
            std::fclose(file);
            return true;
        }
        // Play assets live in the same directory as the startup packages.
        break;
    }
    return false;
}

bool apply_wonderland_dress(World& w, Object* self, uint8_t dress, const char* outfit,
                            const Package* package, Object* controller, Object* movie) {
    const Property* base = w.prop_of(self, "DefaultDress");
    const Struct* type = base ? prop_struct_type(base) : nullptr;
    if (!type || !self->props) return false;
    std::vector<uint8_t> record(size_t(type->props_size), 0);
    if (!outfit) {
        std::memcpy(record.data(), self->props + base->offset, record.size());
    } else {
        if (!package) return false;
        const std::string stem = std::string("SK_Alice_") + outfit;
        const char* fields[] = {"SkelMesh", "Bow", "Ribbon", "Skirt", "Ear"};
        const std::string asset_names[] = {stem, stem + "_Bow", stem + "_Ribbon", stem + "_Skirt", stem + "_Ear"};
        Class* mesh = w.linker().find_class("Engine.SkeletalMesh");
        for (size_t i = 0; i < package->exports().size(); ++i) {
            const auto& exp = package->exports()[i];
            Object* asset = w.linker().resolve(package, int32_t(i + 1));
            if (!asset || !asset->is_a(mesh)) continue;
            const std::string name = names().str(exp.name);
            for (size_t part = 0; part < std::size(fields); ++part)
                if (name == asset_names[part])
                    if (Property* p = type->find_prop(names().make(fields[part])))
                        std::memcpy(record.data() + p->offset, &asset, sizeof asset);
        }
        Object* body = nullptr;
        if (Property* p = type->find_prop(names().make("SkelMesh")))
            std::memcpy(&body, record.data() + p->offset, sizeof body);
        if (!body) return false;
    }
    if (!w.event_parms(self, "SetWonderlandDress", [&](Function* fn, uint8_t* parms) {
        if (Property* p = fn->find_prop(names().make("NewDress")))
            std::memcpy(parms + p->offset, record.data(), record.size());
    })) return false;
    w.set_byte(self, "CurWonderlandDress", dress);
    w.set_byte(self, "PendingWonderlandDress", 12);
    w.set_byte(self, "AliceDressLoadStep", 0);
    w.set_object(self, "pAliceDressLoadingGFXMovieCallBack", nullptr);
    if (movie) w.event(controller, "SetCurAliceDressFinished", fill_first_object_parm, &movie);
    return true;
}

void n_LoadWonderlandDressPackage(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const uint8_t dress = vm.get_byte(f);
    const bool blocking = vm.get_bool(f);
    Object* movie = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (r) put_int(r, -1);
    if (w.get_byte(self, "AliceDressLoadStep") != 0) return;
    w.set_byte(self, "PendingWonderlandDress", dress);
    static constexpr const char* outfits[] = {nullptr, "Hatter", "Water", "Oriental", "Queen",
        "Doll", "Caterpillar", "Cheshire", "Chess", "QFlesh", "WRabbit", "MadHatter"};
    const char* outfit = dress < std::size(outfits) ? outfits[dress] : nullptr;
    const std::string name = outfit ? std::string("CH_Alice_") + outfit + "_SF" : std::string{};
    const Package* pkg = outfit ? dress_package(w.linker(), name) : nullptr;
    Object* controller = w.get_object(self, "Controller");
    if (outfit && !pkg) {
        if (!dress_file_available(w.linker(), name)) return;
        Streaming* streaming = streaming_instance();
        if (!streaming) vm.fail(&f, "AlicePawn.LoadWonderlandDressPackage: no host package streamer");
        if (!blocking) {
            if (!streaming->queue_asset_package(name, [&w, self, dress, outfit, name, controller](bool loaded) {
                const auto& actors = w.actors();
                if (std::find(actors.begin(), actors.end(), self) == actors.end() || !w.is_live(self)) return;
                Object* callback = w.get_object(self, "pAliceDressLoadingGFXMovieCallBack");
                if (loaded && apply_wonderland_dress(w, self, dress, outfit, dress_package(w.linker(), name),
                                                     controller, callback)) return;
                w.set_byte(self, "AliceDressLoadStep", 0);
                w.set_object(self, "pAliceDressLoadingGFXMovieCallBack", nullptr);
            })) return;
            w.set_byte(self, "AliceDressLoadStep", 1);
            w.set_object(self, "pAliceDressLoadingGFXMovieCallBack", movie);
            if (r) put_int(r, 0);
            return;
        }
        if (!streaming->load_asset_package(name)) return;
        pkg = dress_package(w.linker(), name);
    }
    if (apply_wonderland_dress(w, self, dress, outfit, pkg, controller, movie) && r) put_int(r, 1);
}

// Camera preset getters: zero the out struct and report false; there is no
// camera preset state without cameras.
void zero_out_struct(Vm& vm, Frame& f) {
    uint8_t temp[256] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    if (out) std::memset(out, 0, size_t(out_prop ? out_prop->size() : 0));
}
void n_IsSplitScreen(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);  // One local player and one viewport.
}
void n_GetCurAbilityCamera(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetCurAbilityCamera",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetCurCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetCurCameraPreset",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetActiveCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_int(f);  // index
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetActiveCameraPreset",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetActiveCameraPresetNum(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "AliceGame.AlicePawn.GetActiveCameraPresetNum",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); there are no active presets");
    if (r) put_int(r, 0);
}
void n_SetCurCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurCameraPreset",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); the preset is dropped");
}
void n_SetCurCameraPresetNull(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurCameraPresetNull",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); there is no preset to clear");
}

// AAlicePawn::SetCurAbilityCamera / SetCurAbilityCameraNull: copy the current
// ability camera preset out, or clear it. Preset state is live-pad only.
void n_SetCurAbilityCamera(Vm& vm, Frame& f, Object*, uint8_t* r) {
    uint8_t temp[256] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    (void)r;
    if (out) std::memset(out, 0, size_t(out_prop ? out_prop->size() : 0));
    log_once(vm, "AliceGame.AlicePawn.SetCurAbilityCamera",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); the ability camera preset is empty");
}
void n_SetCurAbilityCameraNull(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurAbilityCameraNull",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); there is no ability camera to clear");
}

// AAlicePlayerCamera::Project (SUB_82ABCAF0): multiplies Position by the
// camera's view-projection matrix, divides by w and scales to the screen
// half-extents, returning (X, Y, Z, W): the screen position in pixels around
// the screen centre, the clip-space depth and the clip-space w (the view-space
// distance in front of the camera). InSight tests W > 0 and |X|/|Y| against
// 0.5*ClipX/ClipY*Scale.
//
// The renderer's ViewMatrix/ProjectionMatrix properties are not built here, so
// the composer rebuilds them from CameraCache.POV (Location, Rotation, FOV) and
// the camera's ClipX/ClipY, with the cooked near/far planes. This runtime has a
// fixed 960x544 surface and no viewport client to write ClipX/ClipY, so they
// are written here from that surface the first time they are still 0.
void n_AliceCameraProject(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 pos{};
    vm.get_struct(f, &pos, sizeof pos);
    vm.finish(f);

    // CameraCache.POV.
    Vec3 loc{};
    Rot3 rot{};
    float fov = 90.f;
    Property* cc = self && self->cls ? class_prop(self, "CameraCache") : nullptr;
    if (cc && cc->pk == PropKind::Struct && cc->ref && self->props) {
        Struct* cache = static_cast<Struct*>(cc->ref);
        Property* povp = cache->find_prop(names().make("POV"));
        if (povp && povp->pk == PropKind::Struct && povp->ref) {
            Struct* pov = static_cast<Struct*>(povp->ref);
            uint8_t* base = self->props + cc->offset + povp->offset;
            if (Property* p = pov->find_prop(names().make("Location")))
                if (p->pk == PropKind::Struct) std::memcpy(&loc, base + p->offset, sizeof loc);
            if (Property* p = pov->find_prop(names().make("Rotation")))
                if (p->pk == PropKind::Struct) std::memcpy(&rot, base + p->offset, sizeof rot);
            if (Property* p = pov->find_prop(names().make("FOV")))
                if (p->pk == PropKind::Float) std::memcpy(&fov, base + p->offset, 4);
        }
    }

    // The screen half-extents the projection divides into.
    float sx = float_on(self, "ClipX", 0.f);
    float sy = float_on(self, "ClipY", 0.f);
    if (!(sx > 0.f) || !(sy > 0.f)) {
        sx = kRuntimeSurfaceWidth;
        sy = kRuntimeSurfaceHeight;
        if (self && self->props) {
            set_float_on(self, "ClipX", sx);
            set_float_on(self, "ClipY", sy);
        }
        log_once(vm, "AliceGame.AlicePlayerCamera.Project",
                 "no viewport client exists; ClipX/ClipY are set from the runtime's 960x544 "
                 "surface and the view-projection is rebuilt from CameraCache.POV");
    }

    float ax[3], ay[3], az[3];
    rot_axes(rot.pitch, rot.yaw, rot.roll, ax, ay, az);
    const float rx = pos.x - loc.x, ry = pos.y - loc.y, rz = pos.z - loc.z;
    const float vx = rx * ay[0] + ry * ay[1] + rz * ay[2];  // right
    const float vy = rx * az[0] + ry * az[1] + rz * az[2];  // up
    const float vz = rx * ax[0] + ry * ax[1] + rz * ax[2];  // forward
    const float aspect = sx / sy;
    const float tan_x = detmath::tan(fov * 0.5f * kPiOver180);
    const float tan_y = tan_x / aspect;
    float out[4] = {0.f, 0.f, 0.f, vz};
    if (vz != 0.f) {
        out[0] = (vx / (vz * tan_x)) * sx * 0.5f;
        out[1] = (vy / (vz * tan_y)) * sy * 0.5f;
        out[2] = kProjectFar / (kProjectFar - kProjectNear) -
                 (kProjectNear * kProjectFar) / ((kProjectFar - kProjectNear) * vz);
    } else {
        log_once(vm, "AliceGame.AlicePlayerCamera.Project",
                 "Position is exactly on the camera plane; the perspective divide is skipped and "
                 "the screen position is zero");
    }
    if (r) std::memcpy(r, out, sizeof out);
}

// AMorphSkeletalMeshActor::InitDuplicatedMaterial (SUB_82A8A058): the recompiled
// body forwards to a virtual that duplicates the actor's skeletal-mesh materials
// so the morph weight can drive a material instance. The script calls it from
// DoMorph, which MorphSkeletalMeshActor.Tick runs every tick, so the engine body
// has to be idempotent; there is no material instance or renderer here.
void n_InitDuplicatedMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    (void)r;
    // This shim has only one script-visible write. Reuse an already-set
    // value, while allowing script or a restored property block to clear it.
    if (auto* p = class_prop(self, "bMorphing"); p && p->pk == PropKind::Bool && self->props) {
        auto* storage = self->props + p->offset;
        if (!bool_get(p, storage)) bool_set(p, storage, true);
    }
    static bool logged = false;
    if (!logged) {
        log_once(vm, "AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial",
                 "the scene resolves one material set at load (material.cpp). The morph actor "
                 "reuses it and sets bMorphing. Morph weights do not drive materials");
        logged = true;
    }
}

// AAlicePawn::AttachToEvent (SUB_82AABFD0): forwards DesiredClass to the C++
// virtual (slot 1616) that registers the pawn with matching level events.
// Kismet events are not simulated.
void n_AttachToEvent(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* cls = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)cls;
    log_once(vm, "AliceGame.AlicePawn.AttachToEvent",
             "Kismet runs the level's events (kismet.cpp), but this pawn registration is not "
             "simulated; the pawn is not attached to any event");
}

// USkeletalMeshComponent::AllAnimNodes (native): a foreach over the nodes of
// the component's animation tree. No animation tree asset is loaded.
void n_AllAnimNodes(Vm& vm, Frame& f, Object*, uint8_t*) {
    (void)vm.get_object(f);  // BaseClass
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    log_once(vm, "Engine.SkeletalMeshComponent.AllAnimNodes",
             "the anim tree is evaluated natively (animtree.cpp) but its nodes are not exposed to "
             "this iterator; the foreach visits nothing");
    vm.iterate(f, []() { return false; });
}

// UPrimitiveComponent::SetShadowParent (native): stores the parent whose shadow
// this component follows, and marks that it is explicit. No shadows exist.
void n_SetShadowParent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* parent = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ShadowParent"))
            if (p->pk == PropKind::Component) store_reference(self, p->offset, parent);
        if (Property* p = class_prop(self, "bHasExplicitShadowParent"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, parent != nullptr);
    }
    log_once(vm, "Engine.PrimitiveComponent.SetShadowParent",
             "shadows are not simulated; ShadowParent and bHasExplicitShadowParent are written");
}

// UPrimitiveComponent::SetLightEnvironment (SUB_823FBD00): swaps the component's
// light environment and keeps the previous one. There is no lighting.
void n_SetLightEnvironment(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* env = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        Property* cur = class_prop(self, "LightEnvironment");
        Property* prev = class_prop(self, "PreviousLightEnvironment");
        if (cur && cur->pk == PropKind::Component) {
            Object* old = nullptr;
            std::memcpy(&old, self->props + cur->offset, sizeof old);
            if (prev && prev->pk == PropKind::Component)
                store_reference(self, prev->offset, old);
            store_reference(self, cur->offset, env);
        }
    }
    log_once(vm, "Engine.PrimitiveComponent.SetLightEnvironment",
             "lighting is not simulated; LightEnvironment and PreviousLightEnvironment are written");
}

// AAliceGame::AttackActorInfo::Reset (SUB_824C9360): clears the current attack
// actor, its trigger counters and both registered actor lists.
void reset_attack_actor_info(Object* self) {
    if (!self || !self->props) return;
    if (Property* p = class_prop(self, "AttackActor"))
        if (p->pk == PropKind::Object) {
            Object* none = nullptr;
            std::memcpy(self->props + p->offset, &none, sizeof none);
        }
    if (Property* p = class_prop(self, "LeftTriggerCount"))
        if (p->pk == PropKind::Int) {
            int32_t zero = 0;
            std::memcpy(self->props + p->offset, &zero, sizeof zero);
        }
    if (Property* p = class_prop(self, "LeftRetriggerTime"))
        if (p->pk == PropKind::Float) {
            float zero = 0.f;
            std::memcpy(self->props + p->offset, &zero, sizeof zero);
        }
    if (Property* p = class_prop(self, "bShieldDamage"))
        if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, false);
    for (const char* name : {"AttackActorList", "AttackPawnList"}) {
        Property* ap = class_prop(self, name);
        if (!ap || ap->pk != PropKind::Array) continue;
        auto* arr = reinterpret_cast<ScriptArray*>(self->props + ap->offset);
        Property* inner = prop_inner(ap);
        if (!inner || inner->elem_size <= 0) continue;
        for (int32_t i = 0; i < arr->num; ++i)
            prop_destroy_elem(inner, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(inner->elem_size));
        array_resize(*arr, 0, inner->elem_size);
    }
}

void n_AttackActorInfoReset(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    reset_attack_actor_info(self);
}

// AAliceCheckPointManager::RegisterWhenPostBeginPlay (SUB_82A8AB68): forwards
// to the C++ virtual (slot 1060) that records the actor in a native array used
// when a checkpoint is written. Saving is not implemented and the array is not
// script-visible.
void n_RegisterWhenPostBeginPlay(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* actor = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)actor;
    log_once(vm, "AliceGame.AliceCheckPointManager.RegisterWhenPostBeginPlay",
             "only the fixed chapter 1 startup restore exists (checkpoint.cpp); script "
             "checkpoint registration is not kept, so the actor is not recorded");
}

// AController::SetFocalPoint(FP, bOffsetFromBase): FocalPosition.Set(base, FP)
// with the pawn's Base when bOffsetFromBase. FBasedPosition::Set clears the
// position for a nearly-zero vector; a static or missing base stores the
// world position; a movable base stores FP in the base's rotation frame and
// caches the base transform.
void n_SetFocalPoint(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 fp{0, 0, 0};
    vm.get_struct(f, &fp, sizeof fp);
    const bool offset_from_base = vm.get_bool(f) && vm.last_parm_given();
    vm.finish(f);
    World& w = W(vm, f);
    Property* focal = class_prop(self, "FocalPosition");
    Struct* bp = focal ? prop_struct_type(focal) : nullptr;
    if (!focal || !bp || focal->pk != PropKind::Struct) return;
    uint8_t* at = self->props + focal->offset;
    auto field = [&](const char* name) -> uint8_t* {
        Property* p = bp->find_prop(names().make(name));
        return p ? at + p->offset : nullptr;
    };
    Object* base = nullptr;
    if (offset_from_base) {
        if (Object* pawn = w.get_object(self, "Pawn")) base = w.get_object(pawn, "Base");
    }
    const float kSmall = 1.e-4f;
    if (std::fabs(fp.x) < kSmall && std::fabs(fp.y) < kSmall && std::fabs(fp.z) < kSmall) {
        base = nullptr;
        fp = Vec3{0, 0, 0};
    } else if (base && w.get_bool(base, "bStatic")) {
        base = nullptr;
    }
    Vec3 position = fp;
    if (base) {
        const Vec3 bl = w.get_vec(base, "Location");
        const Rot3 br = w.get_rot(base, "Rotation");
        float ax[3], ay[3], az[3];
        rot_axes(br.pitch, br.yaw, br.roll, ax, ay, az);
        const float d[3] = {fp.x - bl.x, fp.y - bl.y, fp.z - bl.z};
        position = Vec3{d[0] * ax[0] + d[1] * ax[1] + d[2] * ax[2],
                        d[0] * ay[0] + d[1] * ay[1] + d[2] * ay[2],
                        d[0] * az[0] + d[1] * az[1] + d[2] * az[2]};
        if (uint8_t* p = field("CachedBaseLocation")) std::memcpy(p, &bl, sizeof bl);
        if (uint8_t* p = field("CachedBaseRotation")) std::memcpy(p, &br, sizeof br);
        if (uint8_t* p = field("CachedTransPosition")) std::memcpy(p, &fp, sizeof fp);
    }
    if (uint8_t* p = field("Base")) {
        std::memcpy(p, &base, sizeof base);
        note_reference(self, base);
    }
    if (uint8_t* p = field("Position")) std::memcpy(p, &position, sizeof position);
}

// The engine's rendering gate is separate from the user's subtitle option.
void n_SetRenderSubtitles(Vm& vm, Frame& f, Object*, uint8_t*) {
    const bool render = vm.get_bool(f);
    vm.finish(f);
    World& world = W(vm, f);
    world.set_bool(world.game_engine(), "bSubtitlesRenderingDisabled", !render);
}

// The local title keeps its existing dedicated New Game startup. Story chapter
// requests use the checkpoint manager's config table, not a saved position.
void n_LoadChapter(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const uint8_t chapter = vm.get_byte(f);
    vm.finish(f);
    World& world = W(vm, f);
    Object* level = world.world_info() ? world.world_info()->outer : nullptr;
    if (chapter == 0 && level && level->package && level->package->name() == "AliceEntry")
        world.ui().request_title_new_game();
    else if (!world.load_chapter(self, chapter))
        world.note_once("CheckPointManager.LoadChapter: chapter has no valid travel entry");
}

// SwitchToArcheType's script owns the game ID, preparation and notification.
// The native swaps the live pawn against the indexed cooked archetype and
// carries the transform, progress and backed-up Wonderland permissions.
void n_SwitchAliceArcheTypePointer(Vm& vm, Frame& f, Object* controller, uint8_t* r) {
    const uint8_t index = vm.get_byte(f);
    vm.finish(f);
    if (r) put_bool(r, false);
    World& w = W(vm, f);
    // The existing checkpoint reader restores into its original pawn.
    // Do not replace that object while the reader is applying the record, or
    // change the legacy replay profile's in-place checkpoint semantics.
    if (!retail_extent_enabled() || w.checkpoint_boot) return;
    Object* old = w.get_object(controller, "Pawn");
    auto* pawn_class = w.linker().find_class("AliceGame.AlicePawn");
    Object* game = w.get_object(w.world_info(), "Game");
    const auto* table = w.prop_of(game, "AliceCachedArcheType");
    if (!pawn_class || !old || !old->is_a(pawn_class) || !table ||
        table->pk != PropKind::Object || index >= table->array_dim) return;
    Object* model = nullptr;
    std::memcpy(&model, game->props + table->offset + size_t(index) * table->elem_size, sizeof model);
    if (!model || !model->props || !model->is_a(pawn_class)) return;

    Object* replacement = w.spawn(model->cls, nullptr, {}, w.get_vec(old, "Location"),
                                  w.get_rot(old, "Rotation"), model, nullptr);
    if (!replacement) return;
    for (const char* name : {"Health", "HealthMax", "XPValue", "CurWonderlandDress"}) {
        const auto* from = w.prop_of(old, name);
        const auto* to = w.prop_of(replacement, name);
        if (from && from == to) prop_copy(from, replacement->props + to->offset, old->props + from->offset);
    }
    const bool old_wonderland = w.get_bool(old, "bArchetypeWonderLand");
    const bool new_wonderland = w.get_bool(replacement, "bArchetypeWonderLand");
    for (const char* name : {"bCanDoubleJump", "bCanFloat", "bCanSprint", "bCanCombat", "bCanShrink",
                             "bCanLockon", "bCanAiming", "bCanShowPath", "bCanShowCat", "bCanEnableSonar",
                             "bCanClockBomb", "bCanHysteria", "bCanBlock", "bCanDeflect", "bCanDodge"}) {
        const std::string backup = std::string(name) + "BackupWonderLand";
        const bool available = w.get_bool(old, old_wonderland ? name : backup.c_str());
        w.set_bool(replacement, backup.c_str(), available);
        if (new_wonderland) w.set_bool(replacement, name, available);
    }
    const Rot3 view = w.get_rot(controller, "Rotation");
    w.event(controller, "UnPossess");
    const auto possess = [&](Object* pawn) {
        w.event_parms(controller, "Possess", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props)
                if (p->pk == PropKind::Object && (p->prop_flags & CPF_Parm)) {
                    std::memcpy(parms + p->offset, &pawn, sizeof pawn);
                    break;
                }
        });
    };
    possess(replacement);
    if (w.get_object(controller, "Pawn") != replacement) {
        w.destroy(replacement);
        possess(old);
        w.set_rot(controller, "Rotation", view);
        return;
    }
    w.set_object(controller, "MyAlicePawn", replacement);
    w.event(controller, "PostSpawnPawn");
    w.set_rot(controller, "Rotation", view);
    w.destroy(old);
    if (r) put_bool(r, true);
}

// The journal and title both test the pending checkpoint lane. The default
// state is zero even when no storage backend is installed.
void n_IsInSavingLoadingProcess(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (!r) return;
    World& world = W(vm, f);
    put_bool(r, world.get_byte(world.game_engine(), "PendingCheckpointAction") != 0);
}

// The cooked SeqAct_Checkpoint save input supplies the movie and pending
// location. The world owner snapshots at the gameplay tick boundary.
void n_SavePersistentSaveDataAndCheckPoint(Vm& vm, Frame& f, Object*, uint8_t*) {
    (void)vm.get_object(f);
    vm.finish(f);
    World& world = W(vm, f);
    if (world.checkpoint_runtime && world.local_player() &&
        world.checkpoint_runtime->request(world, world.local_player()->controller())) return;
    log_once(vm, "AliceGame.AliceGameInfo.SavePersistentSaveDataAndCheckPoint",
             "save writing is not implemented; no checkpoint or persistent data is written and "
             "GameEngine.PendingCheckpointAction is unchanged");
}

void n_GetGStoryMode(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    // The local chapter owner runs story mode, not the chapter-replay mode.
    if (r) put_bool(r, true);
}

void n_GetCheckpointPlayerController(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    auto* player = W(vm, f).local_player();
    auto* controller = player ? player->controller() : nullptr;
    if (r) std::memcpy(r, &controller, sizeof controller);
}

void n_HaveLastCheckpointFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, W(vm, f).checkpoint_available);
}
// AAliceCheckPointManager::UpdateRegisterWhenChange (and the ApplyRecord
// pair): the checkpoint manager keeps a native array of actors whose transform
// or state changed after the last save. Saving is not implemented, so the
// actor, name and file name are read and the registration is logged once.
void n_CheckpointUpdateRegister(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* actor = vm.get_object(f);
    std::string out_name = vm.get_str(f);
    std::string actor_fname = vm.get_str(f);
    vm.finish(f);
    (void)r;
    (void)actor;
    (void)out_name;
    (void)actor_fname;
    log_once(vm, "AliceGame.AliceCheckPointManager.UpdateRegisterWhenChange",
             "only the fixed chapter 1 startup restore exists (checkpoint.cpp); registration "
             "is not persisted, so the changed actor is not recorded");
}
void n_CheckpointUnregister(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* actor = vm.get_object(f);
    std::string out_name = vm.get_str(f);
    std::string actor_fname = vm.get_str(f);
    vm.finish(f);
    (void)r;
    (void)actor;
    (void)out_name;
    (void)actor_fname;
    log_once(vm, "AliceGame.AliceCheckPointManager.UnRegisterWhenApplyRecord",
             "only the fixed chapter 1 startup restore exists (checkpoint.cpp); registration "
             "is not persisted, so the actor is not unregistered");
}

// AActor::TouchingActors (SUB_826A9578): a foreach over the actors in this
// actor's Touching array (written by the touch pass), filtered by BaseClass.
void n_TouchingActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    std::vector<Object*> touching;
    Property* p = self ? w.prop_of(self, "Touching") : nullptr;
    if (p && p->pk == PropKind::Array) {
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(self->props + p->offset);
        for (int32_t i = 0; arr->data && inner && es > 0 && i < arr->num; ++i) {
            Object* a = nullptr;
            std::memcpy(&a, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof a);
            if (a && w.is_live(a)) touching.push_back(a);
        }
    }
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (next < touching.size()) {
            Object* a = touching[next++];
            if (base && !a->is_a(base)) continue;
            if (out) std::memcpy(out, &a, sizeof a);
            return true;
        }
        return false;
    });
}

// AActor::LocalPlayerControllers (SUB_826AB3C0): a foreach over the local
// players' PlayerControllers. This runtime has one local player (player.h);
// the actor list is searched for controllers whose `Player` is set, which is
// the same set a single-viewport listen server has.
void n_LocalPlayerControllers(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    Object* iface = vm.get_object(f);
    vm.finish(f);
    (void)self;
    if (iface) log_once(vm, "Engine.Actor.LocalPlayerControllers",
                        "interface filtering is not implemented; only BaseClass is checked");
    World& w = W(vm, f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    Class* pc_class = vm.linker().find_class("Engine.PlayerController");
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (Object* a = w.next_actor_of_class(pc_class, &next)) {
            if (!a || !w.is_live(a) || !pc_class || !a->is_a(pc_class)) continue;
            if (base && !a->is_a(base)) continue;
            if (!obj_ref(w, a, "Player")) continue;
            if (out) std::memcpy(out, &a, sizeof a);
            return true;
        }
        return false;
    });
}

// UWorldInfo::GetLocalPlayerPawn (SUB_82586310): the Pawn of the local player,
// the first PlayerController whose Player is set. The touch scripts use it to
// tell the local player's pawn from any other toucher.
void n_GetLocalPlayerPawn(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Class* pc_class = vm.linker().find_class("Engine.PlayerController");
    Object* pawn = nullptr;
    size_t next = 0;
    while (Object* a = w.next_actor_of_class(pc_class, &next)) {
        if (!a || !w.is_live(a) || !pc_class || !a->is_a(pc_class)) continue;
        if (!obj_ref(w, a, "Player")) continue;
        pawn = obj_ref(w, a, "Pawn");
        if (pawn) break;
    }
    if (r) put_object(r, pawn);
}

// AActor::OverlappingActors (SUB_826AAE10): an iterator over the actors whose
// collision overlaps this actor (or a radius at Loc), optionally limited to a
// BaseClass and to visible actors. The game's use path asks the pawn for the
// ContextActor it stands in, so the shape test is the actor collision primitive
// the touch pass already uses (docs/ENGINE_NATIVES.md).
void n_OverlappingActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    const float radius = vm.get_float(f);
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    const bool have_loc = vm.last_parm_given();
    bool ignore_hidden = vm.get_bool(f);
    if (!vm.last_parm_given()) ignore_hidden = false;
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    const std::vector<Object*> list =
        overlapping_actors(w, self, base, radius, have_loc ? &loc : nullptr, ignore_hidden);
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (next >= list.size()) return false;
        Object* a = list[next++];
        if (out) std::memcpy(out, &a, sizeof a);
        return true;
    });
}

// AActor::CollidingActors (SUB_826AA910) and VisibleCollidingActors
// (SUB_826AA210): iterators over the actors inside Radius of Loc. The engine
// narrows with each actor's collision; this runtime uses the same primitive
// box test as OverlappingActors, which is what the use path asks for.
void colliding_actors_iterator(Vm& vm, Frame& f, Object* self, bool visible_only) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    const float radius = vm.get_float(f);
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    const bool have_loc = vm.last_parm_given();
    bool flag = vm.get_bool(f);
    if (!vm.last_parm_given()) flag = false;
    if (visible_only) {
        Vec3 extent{};
        vm.get_struct(f, &extent, sizeof extent);
        (void)vm.get_bool(f);  // bTraceActors
    }
    Object* interface_obj = vm.get_object(f);
    uint8_t hit_temp[256] = {0};
    Property* hit_prop = nullptr;
    vm.get_ref(f, hit_temp, &hit_prop);
    vm.finish(f);
    if (interface_obj)
        log_once(vm, "Engine.Actor.CollidingActors",
                 "InterfaceClass filtering is not implemented; only BaseClass is checked");
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    const Vec3 center = have_loc ? loc : (self ? w.get_vec(self, "Location") : Vec3{});
    const std::vector<Object*> list =
        w.actors().empty() ? std::vector<Object*>{}
                           : overlapping_actors(w, self, base, radius, &center, visible_only && flag);
    // Visible: the PC asks for the sight of an actor when the loop comes to it, after the loop's work on the ones before.
    const bool sight = visible_only && self && w.linker().profile() == GameProfile::MirrorsEdge;
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        Object* a = nullptr;
        do {
            if (next >= list.size()) return false;
            a = list[next++];
        } while (sight && !colliding_actor_in_sight(w, self, a, base, center, flag));
        if (out) std::memcpy(out, &a, sizeof a);
        return true;
    });
}
void n_CollidingActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    colliding_actors_iterator(vm, f, self, false);
}
void n_VisibleCollidingActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    colliding_actors_iterator(vm, f, self, true);
}

// AActor::GetALocalPlayerController (SUB_8258BDB8): the game engine's local
// player controller, i.e. the first controller whose Player is set.
void n_GetALocalPlayerController(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Class* pc_class = vm.linker().find_class("Engine.PlayerController");
    Object* found = nullptr;
    size_t next = 0;
    while (Object* a = w.next_actor_of_class(pc_class, &next)) {
        if (!a || !w.is_live(a) || !pc_class || !a->is_a(pc_class)) continue;
        if (!obj_ref(w, a, "Player")) continue;
        found = a;
        break;
    }
    if (r) put_object(r, found);
}

// UPlayerController::SetOnlyUseControllerTiltInput (SUB_82576918),
// SetUseTiltForwardAndBack (SUB_825769B8), SetControllerTiltActive
// (SUB_82576878), SetControllerTiltDesiredIfAvailable (SUB_825767D8) and
// IsControllerTiltActive (SUB_82576790): the controller tilt input path of the
// console gamepad. The Xenon controller has no tilt here; the parameters are
// read and dropped, and the active flag stays false.
void n_SetOnlyUseControllerTiltInput(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)active;
    log_once(vm, "Engine.PlayerController.SetOnlyUseControllerTiltInput",
             "controller tilt is not simulated; the flag is dropped");
}
void n_SetUseTiltForwardAndBack(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)active;
    log_once(vm, "Engine.PlayerController.SetUseTiltForwardAndBack",
             "controller tilt is not simulated; the flag is dropped");
}
void n_SetControllerTiltActive(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)active;
    log_once(vm, "Engine.PlayerController.SetControllerTiltActive",
             "controller tilt is not simulated; the tilt input stays inactive");
}
void n_SetControllerTiltDesiredIfAvailable(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)active;
    log_once(vm, "Engine.PlayerController.SetControllerTiltDesiredIfAvailable",
             "controller tilt is not simulated; the flag is dropped");
}
void n_IsControllerTiltActive(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}

// AAlicePlayerController Bink video natives: GeneratingBinkVideos
// (SUB_82AB1680) advances the movie clock each player tick, PlayBinkFile /
// PauseBinkFile / StopBinkFile drive playback and IsPlayingBinkFile reports the
// state. Bink is not implemented; no movie plays and the state stays idle.
void n_GeneratingBinkVideos(Vm& vm, Frame& f, Object*, uint8_t* r) {
    float dt = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)dt;
    log_once(vm, "AliceGame.AlicePlayerController.GeneratingBinkVideos",
             "Bink video is not implemented; no movie clock advances");
}
void n_PlayBinkFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    std::string file = vm.get_str(f);
    bool block = vm.get_bool(f);
    if (!vm.last_parm_given()) block = false;
    bool sound_only = vm.get_bool(f);
    if (!vm.last_parm_given()) sound_only = false;
    vm.finish(f);
    (void)r;
    (void)file;
    (void)block;
    (void)sound_only;
    log_once(vm, "AliceGame.AlicePlayerController.PlayBinkFile",
             "Bink video is not implemented; no movie plays");
}
void n_PauseBinkFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool paused = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)paused;
    log_once(vm, "AliceGame.AlicePlayerController.PauseBinkFile",
             "Bink video is not implemented; there is no movie to pause");
}
void n_StopBinkFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePlayerController.StopBinkFile",
             "Bink video is not implemented; there is no movie to stop");
}
void n_IsPlayingBinkFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    std::string file = vm.get_str(f);
    vm.finish(f);
    (void)file;
    log_once(vm, "AliceGame.AlicePlayerController.IsPlayingBinkFile",
             "Bink video is not implemented; no movie is playing");
    if (r) put_bool(r, false);
}

// UEngine::GetAudioDevice (SUB_825A8F00): GEngine->GetAudioDevice(), which is
// null when there is no audio device. The host audio runtime
// (src/core/audio_runtime) is the device's provider, so while it exists the
// engine has a live device: one Engine.AudioDevice object, created on first
// use and owned by the VM that registered the audio runtime.
void n_GetAudioDevice(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    Object* dev = nullptr;
    if (AudioRuntime* a = audio_instance(vm)) {
        dev = a->device_object();
        if (!dev) {
            Class* cls = vm.linker().find_class("Engine.AudioDevice");
            if (cls && !cls->intrinsic) {
                dev = vm.new_object(cls, nullptr, names().make("AudioDevice"));
                if (dev) a->set_device_object(dev);
            }
        }
    }
    if (r) put_object(r, dev);
}

// APawn::IsDoingASpecialMove / AGamePawn::IsDoingASpecialMove (SUB_82A8EA50):
// the engine body is a virtual call (slot 1028) that reports whether the
// current special move is SM_None. SpecialMove is the byte enum; 0 is SM_None.
void n_IsDoingASpecialMove(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    const uint8_t move = self ? w.get_byte(self, "SpecialMove") : 0;
    if (r) put_bool(r, move != 0);
}

void n_DetectAABBHitGround(Vm& vm, Frame& f, Object* asset, uint8_t* result) {
    Object* material_scratch = nullptr;
    Vec3 position_scratch{};
    auto* material_out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&material_scratch));
    auto* location_out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&position_scratch));
    Object* mesh = vm.get_object(f);
    Vec3 ground{}, extent{};
    vm.get_struct(f, &ground, sizeof ground);
    vm.get_struct(f, &extent, sizeof extent);
    const bool debug = vm.get_bool(f) && vm.last_parm_given();
    vm.finish(f);
    if (!mesh || !mesh->props) {
        if (result) put_bool(result, false);
        return;
    }

    World& world = W(vm, f);
    const auto body = physics_asset_pose_bounds(world, mesh, asset);
    const Vec3 low{ground.x - extent.x, ground.y - extent.y, ground.z - extent.z};
    const Vec3 high{ground.x + extent.x, ground.y + extent.y, ground.z + extent.z};
    if (debug) {
        auto box = [](Vec3 min, Vec3 max) {
            const auto point = [](Vec3 v) {
                return std::to_string(v.x) + "," + std::to_string(v.y) + "," + std::to_string(v.z);
            };
            return "[" + point(min) + " -> " + point(max) + "]";
        };
        vm.log().push_back("DetectAABBHitGround ragdoll " + box(body.min, body.max) + " ground " + box(low, high));
    }
    const bool hit = body.min.x <= high.x && low.x <= body.max.x &&
                     body.min.y <= high.y && low.y <= body.max.y &&
                     body.min.z <= high.z && low.z <= body.max.z;
    if (hit) {
        const Vec3 location{(body.min.x + body.max.x) * .5f,
                            (body.min.y + body.max.y) * .5f, high.z};
        std::memcpy(location_out, &location, sizeof location);
        if (Object* material = physics_asset_first_body_material(asset))
            std::memcpy(material_out, &material, sizeof material);
    }
    if (result) put_bool(result, hit);
}

Object* current_attack_target_actor(World& w, Object* self) {
    auto* controller = w.get_object(self, "Controller");
    Object* target = nullptr;
    if (controller && controller->is_a(w.linker().find_class("AliceGame.AlicePlayerController"))) {
        const bool locked = w.get_bool(controller, "bTargetingModeActive");
        target = w.get_object(controller, locked ? "TargetingActor" : "PreTargetingActor");
        if (target && target->is_a(w.linker().find_class("AliceGame.AliceGameKynapsePawn"))) {
            Property* lane = w.prop_of(controller, locked ? "TargetNPCSocket" : "PreTargetNPCSocket");
            Struct* type = lane ? prop_struct_type(lane) : nullptr;
            if (Property* pawn = type ? type->find_prop(names().make("Pawn")) : nullptr) {
                Object* alternate = nullptr;
                std::memcpy(&alternate, controller->props + lane->offset + pawn->offset, sizeof alternate);
                if (alternate) target = alternate;
            }
        }
    }
    return target;
}

void n_GetCurrentAttackTargetActor(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, current_attack_target_actor(W(vm, f), self));
}

void n_IsShieldBlocking(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, W(vm, f).get_bool(self, "bInShield"));
}

void n_ActivateShieldBlocking(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool active = vm.get_bool(f);
    vm.finish(f);
    W(vm, f).set_bool(self, "bInShield", active);
}

void n_EnableAirControl(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enabled = vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (!enabled) w.set_float(self, "OldAirControl", w.get_float(self, "AirControl"));
    w.set_float(self, "AirControl", enabled ? w.get_float(self, "OldAirControl") : 0.f);
}

void n_EnableTranslateIK(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enabled = vm.get_bool(f);
    vm.finish(f);
    W(vm, f).set_bool(self, "bUseTranslateIK", enabled);
}

// GameBreakableActor's authored DamageTypes array is an exact class
// allowlist. Visibility and break-step selection stay in TakeDamage.
[[maybe_unused]] void n_IsValidBreakableDamageType(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Object* damage_type = vm.get_object(f);
    vm.finish(f);
    World& world = W(vm, f);
    Property* property = world.prop_of(self, "DamageTypes");
    Property* inner = prop_inner(property);
    if (!self || !self->props || !inner || inner->pk != PropKind::Class)
        vm.fail(&f, "missing GameBreakableActor.DamageTypes class array");
    const auto& types = *reinterpret_cast<const ScriptArray*>(self->props + property->offset);
    const auto* entries = static_cast<const uint8_t*>(types.data);
    const size_t stride = prop_element_stride(inner);
    bool accepted = types.num == 0;
    for (int32_t i = 0; i < types.num && !accepted; ++i) {
        Object* entry = nullptr;
        std::memcpy(&entry, entries + size_t(i) * stride, sizeof entry);
        accepted = entry == damage_type;
    }
    if (result) put_bool(result, accepted);
}

void n_SetBreakableParticlesLighting(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* emitter = vm.get_object(f);
    vm.finish(f);
    World& world = W(vm, f);
    Object* component = obj_ref(world, emitter, "ParticleSystemComponent");
    const auto* source = world.prop_of(self, "ParticleLightingChannels");
    const auto* destination = world.prop_of(component, "LightingChannels");
    const auto* channels = prop_struct_type(source);
    const auto* initialized = channels ? channels->find_prop(names().make("bInitialized")) : nullptr;
    if (!component || !component->props || !self || !self->props ||
        !initialized || prop_struct_type(destination) != channels)
        vm.fail(&f, "SetParticlesLighting requires an emitter component and matching light channels");

    world.set_bool(component, "bAcceptsLights", world.get_bool(self, "bParticlesAcceptLights"));
    world.set_bool(component, "bAcceptsDynamicLights", world.get_bool(self, "bParticlesAcceptDynamicLights"));
    uint8_t* mask = self->props + source->offset;
    bool_set(initialized, mask + initialized->offset, true);
    struct_copy(channels, component->props + destination->offset, mask);
}

void n_EnableAliceCollision(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enable = vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    Object* controller = w.get_object(self, "Controller");
    const bool suppressed = controller && controller->is_a(w.linker().find_class("Engine.PlayerController")) &&
                            w.get_bool(controller, "bCheatFlying");
    const bool block = enable && !suppressed;
    w.set_byte(self, "CollisionType", block ? 2 : 4);
    w.set_byte(self, "ReplicatedCollisionType", block ? 2 : 4);
    w.set_bool(self, "bNetDirty", true);
    if (Object* component = obj_ref(w, self, "CollisionComponent")) {
        // Both profiles participate in overlap queries. TouchAll does not block actors.
        w.set_bool(self, "bCollideActors", true);
        w.set_bool(self, "bBlockActors", block);
        w.set_bool(self, "BlockRigidBody", block);
        w.set_bool(component, "CollideActors", true);
        w.set_bool(component, "BlockActors", block);
        w.set_bool(component, "BlockRigidBody", block);
        w.set_bool(component, "BlockZeroExtent", true);
        w.set_bool(component, "BlockNonZeroExtent", true);
    }
    w.set_bool(self, "bCollideWorld", block);
}

void n_CanUnShrinking(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* cylinder = obj_ref(w, self, "CylinderComponent");
    Class* pawn_class = w.linker().find_class("Engine.Pawn");
    Object* archetype = self->archetype;
    if (!archetype || !archetype->is_a(pawn_class))
        archetype = w.get_bool(w.world_info(), "bBegunPlay") ? self->cls->cdo : self;
    if (!cylinder || !obj_ref(w, archetype, "CylinderComponent")) {
        if (r) put_bool(r, true);
        return;
    }
    float offset = 0.f;
    w.event_parms(self, "GetUnshrinkBaseOffsetZ", {}, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop) std::memcpy(&offset, parms + fn->return_prop->offset, sizeof offset);
    });
    const float radius = w.get_float(self, "UnshrinkRadius");
    const float height = w.get_float(self, "UnshrinkHeight");
    Vec3 location = w.get_vec(self, "Location");
    location.z += height - w.get_float(cylinder, "CollisionHeight") + offset;
    const ActorShape candidate{ActorShape::Kind::Cylinder, location, {radius, radius, height}, cylinder};
    Object* controller = w.get_object(self, "Controller");
    Object* base = w.get_object(self, "Base");
    auto test_hit = [&](Object* actor, Object* component) {
        bool blocked = false;
        if (actor && actor == base) {
            Object* mesh_component = obj_ref(w, actor, "Mesh");
            if (!mesh_component) mesh_component = component;
            Object* mesh = w.get_object(mesh_component, "SkeletalMesh");
            if (!mesh) mesh = w.get_object(mesh_component, "StaticMesh");
            const std::string mesh_name = mesh ? names().str(mesh->name) : std::string{};
            if (mesh_name.find("KeyHole") != std::string::npos) return false;
            blocked = mesh_name.find("JellyfishPlatA") != std::string::npos;
            if (!blocked && double(w.get_vec(self, "Floor").z) > 0.8) return false;
        }
        const bool collides = should_alice_collide(w, controller, actor, component);
        Object* blocker = collides ? actor : nullptr;
        w.event(controller, "setUnshrinkBlockActor", fill_first_object_parm, &blocker);
        return blocked || collides;
    };
    bool blocked = false;
    SweepHit hit;
    if (auto* collision = movement_collision(); collision &&
        collision->sweep_cylinder(candidate.location, candidate.location, radius, height, &hit))
        blocked = test_hit(hit.actor, hit.component);
    for (Object* other : w.actors()) {
        if (blocked) break;
        if (other == self || other == hit.actor || !w.is_live(other) || !w.get_bool(other, "bCollideActors")) continue;
        const ActorShape shape = actor_shape(w, other);
        if (shapes_overlap(candidate, shape)) blocked = test_hit(other, shape.component);
    }
    w.set_vec(self, "LastSafeVerifyUnShrinkPoint", blocked ? Vec3{} : candidate.location);
    if (r) put_bool(r, !blocked || w.get_byte(self, "Physics") == 15);
}

void n_IsDoingRangeBlendSpecialMove(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    const uint8_t move = W(vm, f).get_byte(self, "SpecialMove");
    if (r) put_bool(r, move >= 20 && move <= 28);
}

void n_IsDoingComboBlendSpecialMove(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    const uint8_t move = W(vm, f).get_byte(self, "SpecialMove");
    if (r) put_bool(r, move > 12 && move < 17);
}

void n_IsDoingSpecialMove(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const uint8_t move = vm.get_byte(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (r) put_bool(r, w.get_byte(self, "SpecialMove") == move &&
                         !w.get_bool(self, "bEndingSpecialMove"));
}

// APawn::IsAliveAndWell (SUB_825746A8): the recompiled body reads the pawn's
// Health float and returns whether it is above zero (the compat matrix marks it
// a partial match; bDeleteMe is the only other test the engine interface adds,
// and a deleted pawn is not in the live actor list anyway).
// Engine.Pawn.IsValidEnemyTargetFor(const PlayerReplicationInfo PRI, bool bNoPRIisEnemy):
// `self` is the candidate enemy Pawn and `pri` is the querier's PlayerReplicationInfo.
// Follows UE3 APawn::IsValidEnemyTargetFor: reject dead/non-live pawns and self-PRI;
// when either side lacks a PRI honor bNoPRIisEnemy; otherwise compare Team refs.
bool valid_enemy_target(World& w, Object* self, Object* pri, bool no_pri_is_enemy) {
    bool valid = false;
    Class* pawn_cls = w.linker().find_class("Engine.Pawn");
    if (self && w.is_live(self) && pawn_cls && self->is_a(pawn_cls)) {
        double health = 1.0;
        if (Property* p = w.prop_of(self, "Health"); p && self->props) {
            uint8_t* a = self->props + p->offset;
            if (p->pk == PropKind::Float) {
                float v = 0.f;
                std::memcpy(&v, a, 4);
                health = v;
            } else if (p->pk == PropKind::Int) {
                int32_t v = 0;
                std::memcpy(&v, a, 4);
                health = v;
            } else if (p->pk == PropKind::Byte) {
                health = *a;
            }
        }
        if (health > 0.0) {
            Object* self_pri = obj_ref(w, self, "PlayerReplicationInfo");
            if (!self_pri) {
                if (Object* ctrl = obj_ref(w, self, "Controller"))
                    self_pri = obj_ref(w, ctrl, "PlayerReplicationInfo");
            }
            if (!pri || !self_pri) {
                valid = no_pri_is_enemy;
            } else if (self_pri == pri) {
                valid = false;
            } else {
                Object* my_team = obj_ref(w, self_pri, "Team");
                Object* other_team = obj_ref(w, pri, "Team");
                valid = (!my_team || !other_team || my_team != other_team);
            }
        }
    }
    return valid;
}

void n_IsValidEnemyTargetFor(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* pri = vm.get_object(f);
    const bool no_pri_is_enemy = vm.get_bool(f);
    vm.finish(f);
    if (r) put_bool(r, valid_enemy_target(W(vm, f), self, pri, no_pri_is_enemy));
}

void n_IsAliveAndWell(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    // AliceGame.AlicePawn.Health is an int (10000); Engine.Pawn.Health is a
    // float (100). Read the property the actor actually carries.
    double health = 0.0;
    Property* p = self ? w.prop_of(self, "Health") : nullptr;
    if (p && self->props) {
        uint8_t* a = self->props + p->offset;
        if (p->pk == PropKind::Float) {
            float v = 0.f;
            std::memcpy(&v, a, 4);
            health = v;
        } else if (p->pk == PropKind::Int) {
            int32_t v = 0;
            std::memcpy(&v, a, 4);
            health = v;
        } else if (p->pk == PropKind::Byte) {
            health = *a;
        }
    }
    if (r) put_bool(r, health > 0.0 && self && w.is_live(self));
}

// APawn::SetRemoteViewPitch (SUB_82574B50): the server stores the 8-bit
// remote view pitch used by the client's view (the recompiled body shifts the
// int right by 8).
void n_SetRemoteViewPitch(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t pitch = vm.get_int(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    set_byte(w, self, "RemoteViewPitch", uint8_t((pitch >> 8) & 0xFF));
}

// APlayerController::IsLocalPlayerController (SUB_824E2570): true when the
// controller's Player is a local player. The host creates exactly that object
// (player.h), so the flag follows Player being set.
void n_IsLocalPlayerController(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    bool local = false;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Player")) {
            Object* player = nullptr;
            if (p->pk == PropKind::Object) std::memcpy(&player, self->props + p->offset, sizeof player);
            Class* lp = vm.linker().find_class("Engine.LocalPlayer");
            local = player && (!lp || player->is_a(lp));
        }
    }
    if (r) put_bool(r, local);
}

// UGFxMovie::ActionScriptVoid (SUB_82A22678): calls an ActionScript function
// by path. No Scaleform renderer exists; the scenario's GFx movie player
// (natives_gfx.cpp) overrides this native, so this fallback drops the call.
void n_GFxActionScriptVoid(Vm& vm, Frame& f, Object*, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "GFxUI.GFxMovie.ActionScriptVoid",
             "no Scaleform renderer exists; every scenario run overrides this native with the GFx "
             "movie player (natives_gfx.cpp), which records the call — this fallback runs only "
             "without that registration and drops the call");
    (void)path;
}

// UCamera::SetViewTarget (SUB_825727C0): stores the actor the camera looks at
// and, in the engine, starts the view-target blend. No viewport or renderer
// exists here, so only ViewTarget is kept.
void n_CameraSetViewTarget(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* target = vm.get_object(f);
    uint8_t temp[256] = {0};
    Property* params = nullptr;
    vm.get_ref(f, temp, &params);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ViewTarget"))
            if (p->pk == PropKind::Object) store_reference(self, p->offset, target);
    }
    log_once(vm, "Engine.Camera.SetViewTarget",
             "no viewport or camera blend is simulated; ViewTarget is written");
}

// AAlicePlayerController::DoesAliceGameSupportSecondController
// (SUB_82AB1268): forwards to a virtual of the controller (slot 1356) that asks
// the game engine whether a second local player can join. This runtime creates
// one local player (player.h), so there is no second controller.
void n_DoesAliceGameSupportSecondController(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "AliceGame.AlicePlayerController.DoesAliceGameSupportSecondController",
             "one local player exists; no second controller is supported");
    if (r) put_bool(r, false);
}
// --- combat-path Engine natives (W1 closure batch) --------------------------
// Standard UE3 Engine natives on Alice's combat path. Each keeps the
// script-visible state the engine writes (properties, flags, return values
// computable without the missing system) and logs once, per native, what this
// runtime does not simulate (rigid-body physics, cloth, debug rendering,
// camera-anim playback, UI, AI hearing).

// AActor::AutonomousPhysics (SUB_82588C90): the rigid-body early-out, then the
// replicated-acceleration rounding (0.1f * int(10 * a)), then performPhysics.
// The host pawn tick (movement.cpp, World::tick) is what integrates the move
// here, so the native keeps the rounding only.
void n_AutonomousPhysics(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float dt = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)dt;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    if (w.get_byte(self, "Physics") == 10 && w.get_byte(self, "Role") == 3) return;  // PHYS_RigidBody, ROLE_Authority
    Vec3 acc = w.get_vec(self, "Acceleration");
    acc.x = 0.1f * float(int32_t(10.f * acc.x));
    acc.y = 0.1f * float(int32_t(10.f * acc.y));
    acc.z = 0.1f * float(int32_t(10.f * acc.z));
    w.set_vec(self, "Acceleration", acc);
    log_once(vm, "Engine.Actor.AutonomousPhysics",
             "performPhysics is not run from the native; the host pawn tick integrates the rounded "
             "Acceleration against the level collision");
}

// AActor::ComponentList (SUB_826A9138): a foreach over the actor's
// Components array, filtered by BaseClass.
void n_ComponentList(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    uint8_t* out = vm.get_ref(f, temp);
    vm.finish(f);
    const Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    int32_t next = 0;
    vm.iterate(f, [&]() {
        const auto list = component_array(self, "Components");
        while (next < list.size()) {
            Object* c = list.at(next++);
            if (!c || (base && !c->is_a(base))) continue;
            if (out) std::memcpy(out, &c, sizeof c);
            return true;
        }
        return false;
    });
}

// AActor::DrawDebugBox / DrawDebugCone / DrawDebugCylinder / DrawDebugLine: the
// debug draw natives submit geometry to the debug line batcher. Nothing renders
// here, so the geometry is dropped and nothing is drawn.
void n_DrawDebugBox(Vm& vm, Frame& f, Object*, uint8_t*) {
    Vec3 center{}, extent{};
    vm.get_struct(f, &center, sizeof center);
    vm.get_struct(f, &extent, sizeof extent);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    log_once(vm, "Engine.Actor.DrawDebugBox",
             "debug rendering draws nothing; the box is dropped");
}
void n_DrawDebugCone(Vm& vm, Frame& f, Object*, uint8_t*) {
    Vec3 origin{}, direction{};
    vm.get_struct(f, &origin, sizeof origin);
    vm.get_struct(f, &direction, sizeof direction);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_int(f);
    uint8_t color[4] = {0};
    vm.get_struct(f, color, sizeof color);
    (void)vm.get_bool(f);
    vm.finish(f);
    log_once(vm, "Engine.Actor.DrawDebugCone",
             "debug rendering draws nothing; the cone is dropped");
}
void n_DrawDebugCylinder(Vm& vm, Frame& f, Object*, uint8_t*) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    (void)vm.get_float(f);
    (void)vm.get_int(f);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    log_once(vm, "Engine.Actor.DrawDebugCylinder",
             "debug rendering draws nothing; the cylinder is dropped");
}
void n_DrawDebugLine(Vm& vm, Frame& f, Object*, uint8_t*) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    log_once(vm, "Engine.Actor.DrawDebugLine",
             "debug rendering draws nothing; the line is dropped");
}

// AActor::SetNetUpdateTime (SUB_8258BFC0): NetUpdateTime = NewUpdateTime.
void n_SetNetUpdateTime(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float t = vm.get_float(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_float(self, "NetUpdateTime", t);
}

// Removes `item` from a struct array (the SkeletalMeshComponent Attachments
// list) by its Component field.
// Find an attachment by its Component reference. With a search queue, also
// collect nested skeletal meshes for the owner's attachment walk.
bool remove_skeletal_attachment(Object* mesh, Object* component, std::vector<Object*>* pending) {
    Property* ap = class_prop(mesh, "Attachments");
    if (!ap || ap->pk != PropKind::Array || !mesh->props) return false;
    Property* inner = prop_inner(ap);
    if (!inner || inner->pk != PropKind::Struct || !inner->ref || inner->elem_size <= 0) return false;
    Property* cp = static_cast<Struct*>(inner->ref)->find_prop(names().make("Component"));
    if (!cp || (cp->pk != PropKind::Component && cp->pk != PropKind::Object)) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(mesh->props + ap->offset);
    const int32_t size = inner->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        auto* slot = static_cast<uint8_t*>(arr->data) + size_t(i) * size;
        Object* child = nullptr;
        std::memcpy(&child, slot + cp->offset, sizeof child);
        if (child == component) {
            // The cooked Attachment struct contains only fixed-size fields.
            std::memmove(slot, slot + size, size_t(arr->num - i - 1) * size);
            array_resize(*arr, arr->num - 1, size);
            return true;
        }
        if (pending && child && class_prop(child, "Attachments")) pending->push_back(child);
    }
    return false;
}

std::vector<Object*> skeletal_children(Object* component) {
    std::vector<Object*> children;
    const auto* field = class_prop(component, "Attachments");
    if (!field || field->pk != PropKind::Array || !component->props) return children;
    const auto* inner = prop_inner(field);
    auto* layout = prop_struct_type(inner);
    const auto* child = layout ? layout->find_prop(names().make("Component")) : nullptr;
    if (!child || (child->pk != PropKind::Object && child->pk != PropKind::Component)) return children;
    const auto& array = *reinterpret_cast<const ScriptArray*>(component->props + field->offset);
    const auto stride = prop_element_stride(inner);
    for (int32_t i = 0; i < array.num; ++i) {
        Object* value = nullptr;
        std::memcpy(&value, static_cast<const uint8_t*>(array.data) + size_t(i) * stride + child->offset,
                    sizeof value);
        if (value) children.push_back(value);
    }
    return children;
}

void conditional_detach_component(World& world, Object* component) {
    if (!component || !component->props) return;
    if (world.get_bool(component, "bAttached")) {
        // Clear first so a malformed attachment cycle cannot recurse back
        // into the same virtual detach. Keep the skeletal attachment records.
        world.set_bool(component, "bAttached", false);
        array_remove(world.get_object(component, "Owner"), "AllComponents", component);
        animtree_reset_component(world, component);
        if (auto* life = world.particle_life()) life->detached(component);
        if (auto* marks = world.decal_marks()) marks->detached(component);
        for (auto* child : skeletal_children(component)) conditional_detach_component(world, child);
    }
    world.set_object(component, "Owner", nullptr);
    const auto* scene = class_prop(component, "Scene");
    const auto* layout = prop_struct_type(scene);
    const auto* dummy = layout ? layout->find_prop(names().make("Dummy")) : nullptr;
    if (dummy && dummy->pk == PropKind::Int)
        std::memset(component->props + scene->offset + dummy->offset, 0, sizeof(int32_t));
}

// --- W1 enemy reach --------------------------------------------------------
// The standard Engine natives the enemy classes (AliceGameKynapsePawn family
// and their weapons/controllers) call. Behaviours follow the UE3 reference
// (Development/Src/Engine: UnPawn.cpp, UnController.cpp, UnScript.cpp,
// UnSkeletalComponent.cpp, UnPhysComponent.cpp, UnParticleComponents.cpp,
// UnSceneCapture.cpp). Parts that need a system this runtime does not have
// (navigation, rigid bodies, sockets on unloaded meshes, debug rendering,
// fluid simulation) are logged once per native, exactly as skipped.

Vec3 vec_add(const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vec_sub(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vec_scale(const Vec3& a, float s) { return Vec3{a.x * s, a.y * s, a.z * s}; }
float vec_dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float vec_size2d_sq(const Vec3& a) { return a.x * a.x + a.y * a.y; }
[[maybe_unused]] Vec3 vec_on(Object* o, const char* name) {
    Vec3 v{};
    Property* p = class_prop(o, name);
    if (p && p->pk == PropKind::Struct && o && o->props) std::memcpy(&v, o->props + p->offset, 12);
    return v;
}
// FRotationMatrix(R).TransformFVector(V) = V.x*X + V.y*Y + V.z*Z.
Vec3 rot_transform(const Rot3& r, const Vec3& v) {
    float x[3], y[3], z[3];
    rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
    return Vec3{v.x * x[0] + v.y * y[0] + v.z * z[0],
                v.x * x[1] + v.y * y[1] + v.z * z[1],
                v.x * x[2] + v.y * y[2] + v.z * z[2]};
}
Rot3 rot_add(const Rot3& a, const Rot3& b) { return Rot3{a.pitch + b.pitch, a.yaw + b.yaw, a.roll + b.roll}; }

// The collision cylinder the engine reports: CollisionComponent's
// CollisionRadius/CollisionHeight (the half height), falling back to the
// actor's own props. Shared by GetBoundingCylinder, PlayerCanSeeMe and
// ReachedDestination.
void bounding_cylinder(World& w, Object* o, float* radius, float* height) {
    *radius = 0.f;
    *height = 0.f;
    Object* comp = get_obj_ref(w, o, "CollisionComponent");
    if (!comp) comp = get_obj_ref(w, o, "CylinderComponent");
    if (comp) {
        *radius = float_on(comp, "CollisionRadius", 0.f);
        *height = float_on(comp, "CollisionHeight", 0.f);
    }
    if (*radius == 0.f && o) *radius = float_on(o, "CollisionRadius", 0.f);
    if (*height == 0.f && o) *height = float_on(o, "CollisionHeight", 0.f);
}

bool array_contains(Object* o, const char* field, Object* item) {
    Property* ap = o && o->cls ? o->cls->find_prop(names().make(field)) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !o->props) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || inner->elem_size < int32_t(sizeof(Object*))) return false;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* cur = nullptr;
        std::memcpy(&cur, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(inner->elem_size),
                    sizeof cur);
        if (cur == item) return true;
    }
    return false;
}

Object* unlink_owner_skeletal_attachment(Object* owner, Object* component) {
    std::vector<Object*> pending;
    for (const char* field : {"AllComponents", "Components"}) {
        const ScriptArray* components = object_array(owner, field);
        if (!components) continue;
        for (int32_t i = 0; i < components->num; ++i) {
            Object* mesh = object_array_at(*components, i);
            if (class_prop(mesh, "Attachments")) pending.push_back(mesh);
        }
    }
    std::set<Object*> visited;
    for (size_t i = 0; i < pending.size(); ++i) {
        Object* mesh = pending[i];
        if (visited.insert(mesh).second && remove_skeletal_attachment(mesh, component, &pending))
            return mesh;
    }
    return nullptr;
}

// UE3 uses bAttached for scene attachment and verifies direct membership in
// Owner.Components before detaching from the actor. AMR's skeletal natives
// also have an attachment path that sets a parent pointer without bAttached.
bool detach_component(World& w, Object* self) {
    if (!self || !self->props) return false;
    Object* owner = obj_ref(w, self, "Owner");
    Object* mesh = obj_ref(w, self, "AttachedToSkelComponent");
    const bool attached = bool_on(self, "bAttached");
    if (!mesh && !attached) return false;
    const bool cross_actor = mesh && owner != obj_ref(w, mesh, "Owner");
    const bool direct = attached && !cross_actor &&
                        (!owner || array_remove(owner, "Components", self));
    if (mesh) {
        remove_skeletal_attachment(mesh, self);
        // Also drops the socket record that drives the attached transform.
        w.set_skeletal_attachment(self, nullptr);
    } else if (!direct) {
        mesh = unlink_owner_skeletal_attachment(owner, self);
    }
    if (!direct && !mesh) return false;
    if (direct || (owner && owner == obj_ref(w, mesh, "Owner"))) {
        array_remove(owner, "AllComponents", self);
        w.set_object(self, "Owner", nullptr);
    }
    set_bool_on(self, "bAttached", false);
    return true;
}

void n_DetachFromAny(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (detach_component(W(vm, f), self))
        log_once(vm, "Engine.ActorComponent.DetachFromAny",
                 "attachment state is cleared; scene and physics notifications are omitted");
}

void restore_component_defaults(Vm& vm, Object* self) {
    auto* defaults = self->archetype ? self->archetype : self->cls->cdo;
    Class* component = vm.linker().find_class("Engine.ActorComponent");
    if (component && defaults && defaults->props) {
        constexpr uint64_t skip = CPF_Native | CPF_DuplicateTransient | CPF_Component;
        for (const Property* prop : self->cls->all_props) {
            if ((prop->prop_flags & skip) || !prop->outer || prop->outer->kind != ObjKind::Class ||
                !class_is_a(static_cast<const Class*>(prop->outer), component)) continue;
            const Property* source = defaults->cls ? defaults->cls->find_prop(prop->name) : nullptr;
            if (source == prop)
                prop_copy(prop, self->props + prop->offset, defaults->props + source->offset);
        }
        remember_references(self);
    }
}

// GOG 00AFCE60 -> 00D5D6B0. UpdateSlideEffect reuses the same component
// across surfaces. Release the old emitters and attachment before copying
// the archetype, including its instance parameters and activation flags.
void n_ParticleResetToDefaults(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (!self || !self->cls || !self->props || is_template_object(self)) return;
    auto& world = W(vm, f);
    if (auto* life = world.particle_life()) {
        life->deactivate(self);
        life->set_template(self, nullptr);
        life->detached(self);
    } else {
        particle_deactivate(self);
        particle_set_template(self, nullptr);
    }
    detach_component(world, self);
    // ParticleLife::attached picks up the restored template without activating it here.
    restore_component_defaults(vm, self);
}

void n_DecalResetToDefaults(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (!self || !self->cls || !self->props || is_template_object(self)) return;
    set_bool_on(self, "bHasBeenAttached", false);
    if (auto* marks = W(vm, f).decal_marks()) marks->detached(self);
    detach_component(W(vm, f), self);
    restore_component_defaults(vm, self);
    log_once(vm, "Engine.DecalComponent.ResetToDefaults",
             "component state is restored from its archetype; a mark on a wall goes (me_decal_marks.h)");
}

// Stock cameras preallocate eight instances in PostBeginPlay. Cameras that
// skip that script path grow their pool on demand up to the same limit.
constexpr int32_t kMaxActiveCameraAnims = 8;

void finish_camera_anim(World& w, Object* inst) {
    set_bool_on(inst, "bFinished", true);
    for (const char* field : {"MoveTrack", "MoveInst", "SourceAnimNode"})
        w.set_object(inst, field, nullptr);
}

void release_camera_anim(Object* camera, Object* inst) {
    if (array_remove(camera, "ActiveAnims", inst))
        array_add(camera, "FreeAnims", inst);
}

void recycle_finished_camera_anims(World& w, Object* camera, float dt) {
    ScriptArray* active = object_array(camera, "ActiveAnims");
    if (!active) return;
    for (int32_t i = active->num; i-- > 0;) {
        Object* inst = object_array_at(*active, i);
        if (!inst) {
            object_array_remove_at(*active, i);
            continue;
        }
        if (dt > 0.f && !bool_on(inst, "bFinished")) {
            Object* anim = w.get_object(inst, "CamAnim");
            const float length = w.get_float(anim, "AnimLength");
            const float rate = float_on(inst, "PlayRate", 1.f);
            float time = float_on(inst, "CurTime", 0.f) + dt * rate;
            const bool loop = bool_on(inst, "bLooping");
            if (loop && length > 0.f && time > length) time -= length;
            set_float_on(inst, "CurTime", time);
            const float blend_out = float_on(inst, "BlendOutTime", 0.f);
            if (bool_on(inst, "bBlendingOut")) {
                const float elapsed = float_on(inst, "CurBlendOutTime", 0.f) + dt;
                set_float_on(inst, "CurBlendOutTime", std::min(elapsed, blend_out));
                if (elapsed >= blend_out) finish_camera_anim(w, inst);
            }
            if (!anim || (!loop && time > length)) finish_camera_anim(w, inst);
            const float remaining = float_on(inst, "RemainingTime", 0.f);
            if (remaining > 0.f && !bool_on(inst, "bFinished")) {
                set_float_on(inst, "RemainingTime", remaining - dt);
                if (remaining <= dt) {
                    if (blend_out <= 0.f) finish_camera_anim(w, inst);
                    else {
                        set_bool_on(inst, "bBlendingOut", true);
                        set_float_on(inst, "CurBlendOutTime", 0.f);
                    }
                }
            }
        }
        if (bool_on(inst, "bFinished")) {
            finish_camera_anim(w, inst);
            release_camera_anim(camera, inst);
        }
    }
}

Object* find_active_anim_inst(World& w, Object* camera, Object* anim) {
    const ScriptArray* active = object_array(camera, "ActiveAnims");
    if (!active || !anim) return nullptr;
    for (int32_t i = 0; i < active->num; ++i) {
        Object* inst = object_array_at(*active, i);
        if (w.get_object(inst, "CamAnim") == anim) return inst;
    }
    return nullptr;
}

Object* take_camera_anim(Vm& vm, Object* camera) {
    ScriptArray* active = object_array(camera, "ActiveAnims");
    ScriptArray* free = object_array(camera, "FreeAnims");
    if (!active || !free || active->num >= kMaxActiveCameraAnims) return nullptr;
    Object* inst = nullptr;
    while (free->num > 0 && !inst) {
        inst = object_array_at(*free, free->num - 1);
        object_array_remove_at(*free, free->num - 1);
    }
    if (!inst) {
        Class* cls = vm.linker().find_class("Engine.CameraAnimInst");
        if (!cls || cls->intrinsic) return nullptr;
        inst = vm.new_object(cls, camera, names().make("CameraAnimInst"));
    }
    if (Object* defaults = inst->cls->cdo) {
        for (const char* field : {"TransientScaleModifier", "PlaySpace"}) {
            Property* prop = class_prop(inst, field);
            if (prop && defaults->props)
                prop_copy(prop, inst->props + prop->offset, defaults->props + prop->offset);
        }
    }
    finish_camera_anim(*vm.world, inst);
    array_add(camera, "ActiveAnims", inst);
    return inst;
}

// UCameraAnimInst::Play: fills the instance's play state. The random start
// offset is drawn only when bRandomStartTime is set (appFrand is evaluated in
// that branch alone), so ordinary plays leave the global RNG untouched.
void camera_anim_inst_play(Vm& vm, Object* inst, Object* anim, bool gameplay_cam, float rate,
                           float scale, float blend_in, float blend_out, bool loop,
                           bool random_start, float duration) {
    World& w = *vm.world;
    set_bool_on(inst, "bGamePlayCamera", gameplay_cam);
    // UCameraAnimInst::Play only fills the instance when the anim has a group.
    if (!anim || !w.get_object(anim, "CameraInterpGroup")) return;
    set_bool_on(inst, "bFinished", false);
    set_bool_on(inst, "bBlendingIn", true);
    set_bool_on(inst, "bBlendingOut", false);
    set_float_on(inst, "CurBlendInTime", 0.f);
    set_float_on(inst, "CurBlendOutTime", 0.f);
    const float anim_length = w.get_float(anim, "AnimLength");
    float cur_time = 0.f;
    if (random_start) {
        // The same deterministic draw FRand uses (the original uses the CRT rand).
        const float draw = float(core_natives_random_draw() >> 8) / 16777216.f;
        cur_time = draw * anim_length;
    }
    set_float_on(inst, "CurTime", cur_time);
    w.set_object(inst, "CamAnim", anim);
    set_float_on(inst, "PlayRate", rate);
    set_float_on(inst, "BasePlayScale", scale);
    set_float_on(inst, "BlendInTime", blend_in);
    set_float_on(inst, "BlendOutTime", blend_out);
    set_bool_on(inst, "bLooping", loop);
    set_float_on(inst, "RemainingTime", duration > 0.f ? duration - blend_out : 0.f);
}

// UCameraAnimInst::Update: re-parameterizes a live instance (bSingleInstance),
// preserving CurTime/bLooping/CamAnim and reversing an active blend-out.
void camera_anim_inst_update(Object* inst, float rate, float scale, float blend_in,
                             float blend_out, float duration) {
    if (bool_on(inst, "bBlendingOut")) {
        set_bool_on(inst, "bBlendingOut", false);
        set_float_on(inst, "CurBlendOutTime", 0.f);
        set_bool_on(inst, "bBlendingIn", true);
        set_float_on(inst, "CurBlendInTime", blend_in);
    }
    set_float_on(inst, "PlayRate", rate);
    set_float_on(inst, "BasePlayScale", scale);
    set_float_on(inst, "BlendInTime", blend_in);
    set_float_on(inst, "BlendOutTime", blend_out);
    set_float_on(inst, "RemainingTime", duration > 0.f ? duration - blend_out : 0.f);
    set_bool_on(inst, "bFinished", false);
}

void n_PlayCameraAnim(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* anim = vm.get_object(f);
    bool gameplay_cam = vm.get_bool(f);
    if (!vm.last_parm_given()) gameplay_cam = false;
    float rate = vm.get_float(f);
    if (!vm.last_parm_given()) rate = 1.f;
    float scale = vm.get_float(f);
    if (!vm.last_parm_given()) scale = 1.f;
    float blend_in = vm.get_float(f);
    if (!vm.last_parm_given()) blend_in = 0.f;
    float blend_out = vm.get_float(f);
    if (!vm.last_parm_given()) blend_out = 0.f;
    bool loop = vm.get_bool(f);
    if (!vm.last_parm_given()) loop = false;
    bool random_start = vm.get_bool(f);
    if (!vm.last_parm_given()) random_start = false;
    float duration = vm.get_float(f);
    if (!vm.last_parm_given()) duration = 0.f;
    bool single = vm.get_bool(f);
    if (!vm.last_parm_given()) single = false;
    vm.finish(f);
    World& w = W(vm, f);
    recycle_finished_camera_anims(w, self, 0.f);
    Object* inst = nullptr;
    if (single) inst = find_active_anim_inst(w, self, anim);
    if (inst) {
        // bSingleInstance with a live instance: Update, not Play.
        camera_anim_inst_update(inst, rate, scale, blend_in, blend_out, duration);
    } else {
        inst = take_camera_anim(vm, self);
        if (inst) {
            camera_anim_inst_play(vm, inst, anim, gameplay_cam, rate, scale, blend_in, blend_out,
                                  loop, random_start, duration);
            if (bool_on(inst, "bFinished")) release_camera_anim(self, inst);
        }
    }
    log_once(vm, "Engine.Camera.PlayCameraAnim",
             "camera-anim playback is not simulated (no interp track drives the camera); the "
             "CameraAnimInst is kept in the camera's ActiveAnims and its parameters and flags "
             "are written");
    if (r) put_object(r, inst);
}

void n_StopCameraAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* inst = vm.get_object(f);
    bool immediate = vm.get_bool(f);
    if (!vm.last_parm_given()) immediate = false;
    vm.finish(f);
    const ScriptArray* active = object_array(self, "ActiveAnims");
    if (!inst || !active) return;
    for (int32_t i = 0; i < active->num; ++i) {
        if (object_array_at(*active, i) != inst) continue;
        if (immediate || bool_on(inst, "bFinished") || float_on(inst, "BlendOutTime", 0.f) <= 0.f) {
            finish_camera_anim(W(vm, f), inst);
            release_camera_anim(self, inst);
        } else {
            set_bool_on(inst, "bBlendingOut", true);
            set_float_on(inst, "CurBlendOutTime", 0.f);
        }
        break;
    }
}

// UClothComponent::DeleteSimulator (SUB_82537518): tears down the cloth
// simulation. There is no cloth simulator; nothing script-visible changes.
void n_ClothDeleteSimulator(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.ClothComponent.DeleteSimulator",
             "there is no cloth simulator; the previous cloth simulation is not torn down because "
             "none exists");
}

// AEmitterCameraLensEffectBase::UpdateLocation (SUB_824FF038): flips the camera
// rotation's X/Y axes, scales the distance for the FOV, and moves the lens
// effect to CamLoc + X * DistAdjustedForFOV with the flipped rotation.
void n_LensUpdateLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t loc_tmp[16] = {0};
    Property* loc_prop = nullptr;
    uint8_t* cam_loc_ref = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t rot_tmp[16] = {0};
    Property* rot_prop = nullptr;
    uint8_t* cam_rot_ref = vm.get_ref(f, rot_tmp, &rot_prop);
    float fov = vm.get_float(f);
    Vec3 cam_loc{};
    Rot3 cam_rot{};
    if (cam_loc_ref) std::memcpy(&cam_loc, cam_loc_ref, sizeof cam_loc);
    if (cam_rot_ref) std::memcpy(&cam_rot, cam_rot_ref, sizeof cam_rot);
    vm.finish(f);
    (void)r;
    (void)loc_prop;
    (void)rot_prop;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    float ax[3], ay[3], az[3];
    rot_axes(cam_rot.pitch, cam_rot.yaw, cam_rot.roll, ax, ay, az);
    // FRotationMatrix M(CamRot); the particle faces +X, so flip X and Y.
    const float fx[3] = {-ax[0], -ax[1], -ax[2]};
    const float fy[3] = {-ay[0], -ay[1], -ay[2]};
    const float fz[3] = {az[0], az[1], az[2]};
    // FMatrix::Rotator() of the flipped matrix.
    const float k = 32768.f / 3.14159265358979323846f;
    const float fxz = detmath::sqrt(fx[0] * fx[0] + fx[1] * fx[1]);
    const int32_t pitch = ue_round(detmath::atan2(fx[2], fxz) * k);
    const int32_t yaw = ue_round(detmath::atan2(fx[1], fx[0]) * k);
    float sx[3], sy[3], sz[3];
    rot_axes(pitch, yaw, 0, sx, sy, sz);
    const float dot_z = fz[0] * sy[0] + fz[1] * sy[1] + fz[2] * sy[2];
    const float dot_y = fy[0] * sy[0] + fy[1] * sy[1] + fy[2] * sy[2];
    const int32_t roll = ue_round(detmath::atan2(dot_z, dot_y) * k);
    const float dist = w.get_float(self, "DistFromCamera") *
                       (detmath::tan(float(w.get_float(self, "BaseFOV") * 0.5f * kPiOver180)) /
                        detmath::tan(float(fov * 0.5f * kPiOver180)));
    Vec3 loc{cam_loc.x + ax[0] * dist, cam_loc.y + ax[1] * dist, cam_loc.z + ax[2] * dist};
    w.set_vec(self, "Location", loc);
    w.set_rot(self, "Rotation", Rot3{pitch, yaw, roll});
    log_once(vm, "Engine.EmitterCameraLensEffectBase.UpdateLocation",
             "the lens effect is moved and rotated from the camera POV; its particle system and "
             "component update are not simulated");
}

// UEngine::IsEditor (SUB_825853E0): GIsEditor. This is the game, so false.
void n_IsEditor(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}

// The stock world caches the first gravity lookup. A GravityVolume
// overrides the value, including zero, before rigid-body scaling.
void n_GetActorTargetLocation(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.get_object(f);
    vm.get_bool(f);
    vm.finish(f);
    if (result) put_vec(result, W(vm, f).get_vec(self, "Location"));
}

void n_GetKynapsePawnTargetLocation(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Object* requester = vm.get_object(f);
    vm.get_bool(f);  // Both alternate-location values use the same getter.
    vm.finish(f);
    if (!result) return;
    World& world = W(vm, f);
    auto& lk = world.linker();
    const auto* alice_class = lk.find_class("AliceGame.AlicePawn");
    Object* alice = requester;
    if (requester && requester->is_a(lk.find_class("AliceGame.AliceProjectile")))
        alice = obj_ref(world, obj_ref(world, requester, "WeaponOwner"), "Instigator");
    else if (requester && requester->is_a(lk.find_class("AliceGame.WeaponForAlice")))
        alice = obj_ref(world, requester, "Instigator");
    Object* controller = alice && alice->is_a(alice_class)
        ? obj_ref(world, alice, "Controller") : nullptr;
    if (controller && controller->is_a(lk.find_class("AliceGame.AlicePlayerController"))) {
        const auto* socket = class_prop(controller, "TargetNPCSocket");
        if (const auto* type = prop_struct_type(socket)) {
            if (const auto* location = type->find_prop(names().make("CollisionSocketLocation"))) {
                std::memcpy(result, controller->props + socket->offset + location->offset, sizeof(Vec3));
                return;
            }
        }
    }
    put_vec(result, world.get_vec(self, "Location"));
}

}  // namespace

Object* render_physical_material(World& world, Object* material) {
    const auto* interface_class = world.linker().find_class("Engine.MaterialInterface");
    const auto* instance_class = world.linker().find_class("Engine.MaterialInstance");
    std::set<Object*> visited;
    for (auto* current = material; current && current->is_a(interface_class); ) {
        const bool instance = current->is_a(instance_class);
        if (instance && (world.get_bool(current, "ReentrantFlag") || !visited.insert(current).second)) {
            auto* engine = world.game_engine();
            auto* fallback = obj_ref(world, engine, "DefaultMaterial");
            if (!fallback) {
                const auto* name = class_prop(engine, "DefaultMaterialName");
                if (name && name->pk == PropKind::Str && engine->props)
                    fallback = world.linker().find(str_get(*reinterpret_cast<const ScriptArray*>(
                        engine->props + name->offset)), "Material");
            }
            return obj_ref(world, fallback, "PhysMaterial");
        }
        if (auto* physical = obj_ref(world, current, "PhysMaterial")) return physical;
        current = instance ? obj_ref(world, current, "Parent") : nullptr;
    }
    return nullptr;
}

namespace {

void n_GetPhysMatFromStaticMesh(Vm& vm, Frame& f, Object*, uint8_t* result) {
    Object* mesh = vm.get_object(f);
    vm.finish(f);
    if (!result) return;
    World& world = W(vm, f);
    put_object(result, render_physical_material(world, static_mesh_first_material(world.linker(), mesh)));
}

void n_IsWalkingOnOrientalRock(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    uint8_t temporary[sizeof(Object*)]{};
    Property* out_prop = nullptr;
    auto* out = vm.get_ref(f, temporary, &out_prop);
    vm.finish(f);
    if (out) put_object(out, nullptr);
    auto& w = W(vm, f);
    auto* pawn = obj_ref(w, self, "MyAlicePawn");
    if (!w.is_live(pawn))
        vm.fail(&f, "IsWalkingOnOrientalRock has no live MyAlicePawn");

    constexpr uint32_t flags = 0x20DFu; // AllBlocking plus terrain (SingleLineCheck).
    const Vec3 from = w.get_vec(pawn, "Location");
    const Vec3 to{from.x, from.y, from.z - 200.f};
    ActorLineTrace policy{pawn, ActorTraceTargets::Blocking, false, false, false, flags};
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(pawn, flags);
    query.filter = filter ? &filter : nullptr;
    CollisionHit hit, actor_hit;
    const bool terrain_hit = trace_geometry(&hit, from, to, {}, nullptr, &query);
    if (actor_trace(w, pawn, from, to, {}, true, &actor_hit, &policy) &&
        (!terrain_hit || actor_hit.time <= hit.time))
        hit = actor_hit;
    if (out) put_object(out, hit.actor);

    Object* component = nullptr;
    if (hit.actor && hit.actor->is_a(w.linker().find_class("Engine.StaticMeshActor")))
        component = obj_ref(w, hit.actor, "StaticMeshComponent");
    else if (hit.actor && hit.actor->is_a(w.linker().find_class("Engine.StaticMeshCollectionActor")))
        component = hit.component;
    Object* mesh = component && component->is_a(w.linker().find_class("Engine.StaticMeshComponent"))
                       ? obj_ref(w, component, "StaticMesh") : nullptr;
    bool rock = false;
    if (mesh && mesh->is_a(w.linker().find_class("Engine.StaticMesh"))) {
        std::string name = names().str(mesh->name);
        for (char& ch : name)
            if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
        for (const char* fragment : {"orientalrock_plat", "orientalrock_rockd",
                                     "orientalrock_wall", "giantorientalrock_pillar"})
            rock |= name.find(fragment) != std::string::npos;
    }
    if (result) put_bool(result, rock);
}

void reset_projectile_knockback(World& world, Object* weapon, Object* projectile) {
    auto* config = world.get_object(weapon, "DefaultCombatGlobalConfig");
    auto* rows = world.prop_of(config, "KnockBackParas");
    auto* selected = world.prop_of(projectile, "KnockBackParameter");
    auto* layout = prop_struct_type(selected);
    auto* id = world.prop_of(projectile, "KnockBackID");
    if (!layout || !id) return;
    int32_t index = -1;
    std::memcpy(&index, projectile->props + id->offset, sizeof index);
    float scale = 0.f;
    float duration = -1.f;
    const auto* scale_prop = layout->find_prop(names().make("KnockBackScale"));
    const auto* time_prop = layout->find_prop(names().make("KnockBackTotalTime"));
    if (!scale_prop || !time_prop) return;
    auto* inner = prop_inner(rows);
    if (rows && prop_struct_type(inner) == layout) {
        const auto& array = *reinterpret_cast<const ScriptArray*>(config->props + rows->offset);
        if (array.data && index >= 0 && index < array.num) {
            const auto* row = static_cast<const uint8_t*>(array.data) + size_t(index) * inner->elem_size;
            std::memcpy(&scale, row + scale_prop->offset, sizeof scale);
            std::memcpy(&duration, row + time_prop->offset, sizeof duration);
        }
    }
    auto* dest = projectile->props + selected->offset;
    put_float(dest + scale_prop->offset, scale);
    put_float(dest + time_prop->offset, duration);
}

void reset_projectile(Vm& vm, Frame& f, Object* weapon, Object* projectile) {
    if (!projectile) return;
    World& world = W(vm, f);
    reset_attack_actor_info(world.get_object(projectile, "RangeAttackActorList"));
    const auto check_radius = world.get_float(projectile, "CheckRadius");
    if (check_radius > world.get_float(projectile, "DamageRadius"))
        world.set_float(projectile, "DamageRadius", check_radius + 20.f);
    world.set_bool(projectile, "bInExplodeDamage", false);
    world.set_float(projectile, "RadiusDamageLeftTime", world.get_float(projectile, "RadiusDamageTime"));
    reset_projectile_knockback(world, weapon, projectile);
    world.set_float(projectile, "ProjectFileAngleCurveStartValue",
                    world.get_float(weapon, "ProjectFileAngleCurveStartValue"));
    world.set_byte(projectile, "ManuallyCurveType", world.get_byte(weapon, "ManuallyCurveType"));
    world.set_float(projectile, "CustomGravityScaling", 0.f);

    Object* trace = world.get_object(projectile, "ProjTrace");
    if (!trace) return;
    world.set_float(trace, "RefSpeed", world.get_float(projectile, "Speed"));
    for (const char* tolerance : {"AngleToleranceXY", "AngleToleranceZ"})
        world.set_float(trace, tolerance, world.get_float(projectile, tolerance));

    auto* instigator = world.get_object(weapon, "Instigator");
    auto* controller = world.get_object(instigator, "Controller");
    const bool first_person = is_first_person_view(vm, controller);
    const float max_distance = world.get_float(projectile, "MaxShotDist");

    Object* target = nullptr;
    if (!first_person && instigator && instigator->is_a(vm.linker().find_class("AliceGame.AlicePawn"))) {
        target = current_attack_target_actor(world, instigator);
    } else if (!first_person && instigator && vm.find_function(instigator, names().make("GetCurrentAttackTargetActor"))) {
        if (!world.event_parms(instigator, "GetCurrentAttackTargetActor", {},
            [&](Function* fn, const uint8_t* parms) {
                if (fn->return_prop)
                    std::memcpy(&target, parms + fn->return_prop->offset, sizeof target);
            })) vm.fail(&f, "projectile target query failed");
    }
    Vec3 destination = world.get_vec(projectile, "Location");
    PlayerCameraPOV pov;
    if (first_person) {
        // EyeStaff +0x45C uses the camera cache, not control rotation, reticle
        // lock selection or the muzzle. The optional NPC correction uses
        // the actor cached by DoCrossHairLineCheck, independent of lock-on.
        if (!read_camera_cache(world.get_object(controller, "PlayerCamera"), &pov))
            vm.fail(&f, "EyeStaff first-person aim has no live CameraCache.POV");
        float direction[3]{};
        rot_to_vector(pov.rotation.pitch, pov.rotation.yaw, direction);
        destination = {pov.location.x + max_distance * direction[0],
                       pov.location.y + max_distance * direction[1],
                       pov.location.z + max_distance * direction[2]};
        npc_reticle_socket_destination(world, world.get_object(controller, "AimingReticuleTarget"),
                                      pov.location, {direction[0], direction[1], direction[2]},
                                      &destination);
    } else if (target) {
        if (!world.event_parms(target, "GetTargetLocation",
            [&](Function* fn, uint8_t* parms) { fill_first_object_parm(fn, parms, &weapon); },
            [&](Function* fn, const uint8_t* parms) {
                std::memcpy(&destination, parms + fn->return_prop->offset, sizeof destination);
            })) vm.fail(&f, "projectile target aiming point query failed");
    } else {
        const auto velocity = world.get_vec(projectile, "Velocity");
        const float squared = velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z;
        if (squared >= 1e-8f) {
            const float distance = squared == 1.f ? max_distance : max_distance / detmath::sqrt(squared);
            destination = {destination.x + velocity.x * distance, destination.y + velocity.y * distance,
                           destination.z + velocity.z * distance};
        }
    }
    world.set_object(trace, "TargetEnemyActor", target);
    world.set_vec(trace, "DestLocation", destination);

#ifdef AMR_FIGHT_DIAGNOSTICS
    if (projectile_aim_trace()) {
        const auto* state = vm.current_state_frame(controller);
        const auto control = world.get_rot(controller, "Rotation");
        read_camera_cache(world.get_object(controller, "PlayerCamera"), &pov);
        std::fprintf(stderr,
            "AIM t=%.6f %s state=%s trace=%s fps=%d control=%d,%d,%d cache=%.4f,%.4f,%.4f cache_rot=%d,%d,%d D=%.4f,%.4f,%.4f\n",
            world.time(), projectile->path().c_str(), state && state->state ? state->state->path().c_str() : "None",
            trace->path().c_str(), first_person, control.pitch, control.yaw, control.roll,
            pov.location.x, pov.location.y, pov.location.z, pov.rotation.pitch, pov.rotation.yaw, pov.rotation.roll,
            destination.x, destination.y, destination.z);
    }
#endif
    init_projectile_trace(vm, trace, weapon, projectile, max_distance);
    if (trace->is_a(vm.linker().find_class("AliceGame.PepperGrinderPrimaryProjectileTrace")))
        relocate_pepper_projectile(vm, trace, weapon, projectile);
    world.set_vec(projectile, "LastLocation", world.get_vec(projectile, "Location"));
    if (world.get_object(projectile, "RigidBall")) world.set_float(projectile, "LifeSpan", 0.f);
}

void n_ResetProjectileInitPara(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* projectile = vm.get_object(f);
    vm.finish(f);
    if (self && self->is_a(vm.linker().find_class("AliceGame.WeaponForNPC")))
        reset_npc_projectile(vm, f, self, projectile);
    else
        reset_projectile(vm, f, self, projectile);
}

void n_EyeStaffResetProjectileInitPara(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* projectile = vm.get_object(f);
    vm.finish(f);
    World& world = W(vm, f);
    if (Object* trace = world.get_object(projectile, "ProjTrace")) {
        if (trace->is_a(vm.linker().find_class("AliceGame.AliceGameProjectileTrace_MagicRandomCurve")))
            set_int_on(trace, "TraceIndex", int32_t(core_natives_projectile_rand() % 3));
        if (trace->is_a(vm.linker().find_class("AliceGame.PepperGrinderPrimaryProjectileTrace"))) {
            const auto* property = world.prop_of(self, "FireSocketArray");
            if (const auto* inner = prop_inner(property); inner && inner->pk == PropKind::Name) {
                const auto& sockets = *reinterpret_cast<const ScriptArray*>(self->props + property->offset);
                if (sockets.data && sockets.num > 0) {
                    const auto index = core_natives_projectile_rand() % uint32_t(sockets.num);
                    world.set_name(trace, "ReplacedFireSocket", static_cast<const Name*>(sockets.data)[index]);
                }
            }
        }
    }
    reset_projectile(vm, f, self, projectile);
}

// UE3 Weapon.ProjectileFire uses the physical start, then re-aims from it
// if it differs from the view ray. Preserve the virtual GetMuzzleLoc.
void n_GetPhysicalFireStartLoc(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 aim{};
    vm.get_struct(f, &aim, sizeof aim);
    vm.finish(f);
    World& world = W(vm, f);
    Vec3 muzzle{};
    if (!world.event_parms(self, "GetMuzzleLoc", {}, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) std::memcpy(&muzzle, parms + fn->return_prop->offset, sizeof muzzle);
        })) vm.fail(&f, "Weapon.GetMuzzleLoc failed");

    Object* instigator = world.get_object(self, "Instigator");
    Object* cylinder = obj_ref(world, instigator, "CylinderComponent");
    constexpr float kNearlyZero = 0.0001f;
    if (cylinder && (std::fabs(aim.x) >= kNearlyZero || std::fabs(aim.y) >= kNearlyZero ||
                     std::fabs(aim.z) >= kNearlyZero)) {
        const Vec3 loc = world.get_vec(instigator, "Location");
        const Vec3 offset = world.get_vec(cylinder, "Translation");
        const float center_x = loc.x - offset.x;
        const float center_y = loc.y - offset.y;
        const float radius = world.get_float(cylinder, "CollisionRadius");
        const auto distance = [&](Vec3 point) {
            float x = point.x - center_x;
            float y = point.y - center_y;
            return detmath::sqrt(x * x + y * y);
        };
        const float outward = distance(muzzle);
        if (outward > radius) {
            muzzle = {muzzle.x - aim.x * outward, muzzle.y - aim.y * outward,
                      muzzle.z - aim.z * outward};
            const float pulled = distance(muzzle);
            if (pulled >= radius && pulled > kNearlyZero) {
                const float correction = (pulled - radius + 2.0f) / pulled;
                muzzle.x += (center_x - muzzle.x) * correction;
                muzzle.y += (center_y - muzzle.y) * correction;
            }
        }
    }
    if (result) std::memcpy(result, &muzzle, sizeof muzzle);
}

// APawn::GetPawnViewLocation (retail 0x82575308, a native event): Location
// raised by BaseEyeHeight along world Z. The cooked AliceGame script declares
// no override, so AlicePawn and the grunts use this body.
void n_GetPawnViewLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Vec3 view = w.get_vec(self, "Location");
    view.z += w.get_float(self, "BaseEyeHeight");
    if (r) std::memcpy(r, &view, sizeof view);
}

// APawn::GetViewRotation (retail 0x825752A0, a native event): the
// controller's Rotation; without a controller, a non-authority pawn that a
// local PlayerController views uses its BlendedTargetViewRotation; otherwise
// the pawn's own Rotation. The cooked AliceGame script declares no override.
void n_GetViewRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    constexpr uint8_t kRoleAuthority = 3;
    Rot3 view = w.get_rot(self, "Rotation");
    if (Object* controller = w.get_object(self, "Controller")) {
        view = w.get_rot(controller, "Rotation");
    } else if (w.get_byte(self, "Role") < kRoleAuthority) {
        LocalPlayer* player = w.local_player();
        Object* pc = player ? player->controller() : nullptr;
        if (pc && w.get_object(pc, "ViewTarget") == self)
            view = w.get_rot(pc, "BlendedTargetViewRotation");
    }
    if (r) std::memcpy(r, &view, sizeof view);
}

// APawn::IsPlayerPawn (SUB_82575258): Controller && Controller->bIsPlayer.
void n_IsPlayerPawn(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* controller = self ? w.get_object(self, "Controller") : nullptr;
    bool is_player = false;
    if (controller && controller->props) {
        if (Property* p = class_prop(controller, "bIsPlayer"))
            is_player = p->pk == PropKind::Bool && bool_get(p, controller->props + p->offset);
    }
    if (r) put_bool(r, is_player);
}

// APawn::SetRootMotionInterpCurrentTime (SUB_82575708): stores the interpolation
// sample time; the optional skel-pose root-motion extraction is not simulated.
void n_SetRootMotionInterpCurrentTime(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float in_time = vm.get_float(f);
    (void)vm.get_float(f);  // DeltaTime
    bool update_pose = vm.get_bool(f);
    if (!vm.last_parm_given()) update_pose = false;
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_float(self, "RootMotionInterpCurrentTime", in_time);
    if (update_pose)
        log_once(vm, "Engine.Pawn.SetRootMotionInterpCurrentTime",
                 "the skel-pose root-motion extraction is not simulated; RootMotionInterpCurrentTime "
                 "is written");
}

// UPhysicsAssetInstance natives (SUB_824F2EE0 family): they all walk the
// instance's Bodies and set per-body PhysX state. This runtime has no
// articulated bodies, so there is nothing to write; GetTotalMassBelowBone sums
// zero body masses and returns 0, exactly what the engine returns when the
// asset/mesh is absent or no body participates.
void consume_bone_names(Vm& vm, Frame& f) {
    ScriptArray tmp{};
    (void)vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp));
    // get_ref deep-copies a non-empty array into tmp; free that copy.
    array_free(tmp);
}

void n_GetTotalMassBelowBone(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_name(f);
    (void)vm.get_object(f);
    (void)vm.get_object(f);
    vm.finish(f);
    log_once(vm, "Engine.PhysicsAssetInstance.GetTotalMassBelowBone",
             "there are no articulated bodies, so the mass below the bone sums to 0");
    if (r) put_float(r, 0.f);
}

void n_SetAllMotorsAngularDriveParams(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_object(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PhysicsAssetInstance.SetAllMotorsAngularDriveParams",
             "there are no motors on any body; the drive parameters are dropped");
}

void n_SetAllMotorsAngularPositionDrive(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_bool(f);
    (void)vm.get_bool(f);
    (void)vm.get_object(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PhysicsAssetInstance.SetAllMotorsAngularPositionDrive",
             "there are no motors on any body; the swing/twist drive flags are dropped");
}

void n_SetNamedBodiesFixed(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_bool(f);
    consume_bone_names(vm, f);
    (void)vm.get_object(f);
    (void)vm.get_bool(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PhysicsAssetInstance.SetNamedBodiesFixed",
             "there are no bodies to fix or unfix; the bone list is consumed and dropped");
}

void n_SetNamedRBBoneSprings(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_bool(f);
    consume_bone_names(vm, f);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_object(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PhysicsAssetInstance.SetNamedRBBoneSprings",
             "there are no bodies to spring; the bone list and spring strengths are dropped");
}

// APlayerController::GetViewTarget (SUB_825770F0): the PlayerCamera branch
// returns the camera's view target with its validity rules; otherwise the
// controller's ViewTarget, falling back to the pawn (then the controller).
Object* struct_target_field(World& w, Object* o, const char* prop_name) {
    if (!o || !o->cls || !o->props) return nullptr;
    Property* p = o->cls->find_prop(names().make(prop_name));
    if (!p || p->pk != PropKind::Struct || !p->ref) return nullptr;
    Property* t = static_cast<Struct*>(p->ref)->find_prop(names().make("Target"));
    if (!t || (t->pk != PropKind::Object && t->pk != PropKind::Component)) return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset + t->offset, sizeof v);
    return v;
}

void set_struct_target_field(Object* o, const char* prop_name, Object* value) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(prop_name));
    if (!p || p->pk != PropKind::Struct || !p->ref) return;
    Property* t = static_cast<Struct*>(p->ref)->find_prop(names().make("Target"));
    if (!t || (t->pk != PropKind::Object && t->pk != PropKind::Component)) return;
    store_reference(o, p->offset + t->offset, value);
}

void n_GetViewTarget(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* result = nullptr;
    Object* cam = self ? obj_ref(w, self, "PlayerCamera") : nullptr;
    if (cam) {
        // ACamera::GetViewTarget: the pending target first, then ViewTarget,
        // both validity-checked; the camera's owner pawn is the fallback.
        Object* pending = struct_target_field(w, cam, "PendingViewTarget");
        if (pending && w.is_live(pending)) result = pending;
        if (!result) {
            Object* vt = struct_target_field(w, cam, "ViewTarget");
            if (vt && w.is_live(vt)) result = vt;
        }
        if (!result) {
            Object* pawn = self ? obj_ref(w, self, "Pawn") : nullptr;
            result = pawn && w.is_live(pawn) ? pawn : self;
            set_struct_target_field(cam, "ViewTarget", result);
        }
        // CheckViewTarget keeps the controller's ViewTarget in sync.
        if (self && self->props) {
            if (Property* p = class_prop(self, "ViewTarget"))
                if (p->pk == PropKind::Object)
                    store_reference(self, p->offset, result);
        }
        log_once(vm, "Engine.PlayerController.GetViewTarget",
                 "the camera branch returns the camera's view target; PRI/RealViewTarget follow and "
                 "view-target blend events are not simulated");
    } else {
        Object* vt = self ? obj_ref(w, self, "ViewTarget") : nullptr;
        if (vt && w.is_live(vt)) {
            result = vt;
        } else {
            Object* pawn = self ? obj_ref(w, self, "Pawn") : nullptr;
            result = pawn && w.is_live(pawn) ? pawn : self;
            if (self && self->props) {
                if (Property* p = class_prop(self, "ViewTarget"))
                    if (p->pk == PropKind::Object)
                        store_reference(self, p->offset, result);
            }
        }
    }
    if (r) put_object(r, result);
}

// UPrimitiveComponent::AddImpulse (SUB_827AB8B8): applies the impulse to the
// named body's PhysX actor. No rigid bodies exist here.
// UPrimitiveComponent::SetCullDistance (SUB_823FBDC8): writes
// CachedMaxDrawDistance when it changes; the deferred reattach is render-only.
// UPrimitiveComponent::SetRBChannel (SUB_827AD1E0): RBChannel = Channel.
// AController's destination position is stored relative to its base.
void set_based_position(Object* o, const char* name, Object* base, const Vec3& pos) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !p->ref || !o || !o->props) return;
    Struct* s = static_cast<Struct*>(p->ref);
    uint8_t* at = o->props + p->offset;
    if (Property* b = s->find_prop(names().make("Base")))
        if (b->pk == PropKind::Object || b->pk == PropKind::Component)
            store_reference(o, p->offset + b->offset, base);
    if (Property* q = s->find_prop(names().make("Position")))
        if (q->pk == PropKind::Struct) std::memcpy(at + q->offset, &pos, 12);
}
Vec3 based_position_world(World& w, Object* o, const char* name) {
    Vec3 out{};
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !p->ref || !o || !o->props) return out;
    Struct* s = static_cast<Struct*>(p->ref);
    uint8_t* at = o->props + p->offset;
    Object* base = nullptr;
    Vec3 pos{};
    if (Property* b = s->find_prop(names().make("Base")))
        if (b->pk == PropKind::Object || b->pk == PropKind::Component)
            std::memcpy(&base, at + b->offset, sizeof base);
    if (Property* q = s->find_prop(names().make("Position")))
        if (q->pk == PropKind::Struct) std::memcpy(&pos, at + q->offset, 12);
    out = base ? vec_add(w.get_vec(base, "Location"), pos) : pos;
    return out;
}

// USkeletalMeshComponent's Attachments array (Attachment structs with a
// Component and a BoneName), the list AttachComponentToSocket appends to and
// DetachComponent removes from.
void attachments_add(Object* skel, Object* component, Name bone, const Vec3* loc, const Rot3* rot, const Vec3* scale) {
    Property* ap = class_prop(skel, "Attachments");
    if (!ap || ap->pk != PropKind::Array || !skel || !skel->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(skel->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || !inner->ref || inner->elem_size <= 0) return;
    Struct* s = static_cast<Struct*>(inner->ref);
    Property* cp = s->find_prop(names().make("Component"));
    Property* bp = s->find_prop(names().make("BoneName"));
    if (!cp) return;
    const int32_t es = inner->elem_size;
    const auto place = [&](uint8_t* e) {
        const std::pair<const char*, const void*> fields[] = {{"RelativeLocation", loc}, {"RelativeRotation", rot}, {"RelativeScale", scale}};
        for (const auto& [name, value] : fields) {
            const Property* p = value ? s->find_prop(names().make(name)) : nullptr;
            if (p && p->pk == PropKind::Struct) std::memcpy(e + p->offset, value, 12);
        }
    };
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        Object* cur = nullptr;
        std::memcpy(&cur, e + cp->offset, sizeof cur);
        if (cur == component) {
            if (bp && bp->pk == PropKind::Name) std::memcpy(e + bp->offset, &bone, sizeof bone);
            place(e);
            return;
        }
    }
    array_resize(*arr, arr->num + 1, es);
    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(es);
    std::memset(e, 0, size_t(es));
    std::memcpy(e + cp->offset, &component, sizeof component);
    note_reference(skel, component);
    if (bp && bp->pk == PropKind::Name) std::memcpy(e + bp->offset, &bone, sizeof bone);
    place(e);
}

// UParticleSystemComponent::SetVectorParameter/SetColorParameter store into the
// InstanceParameters array (FParticleSysParam: Name, ParamType, Scalar, Vector,
// Color, Actor; PSPT_Vector = 2, PSPT_Color = 3).
void psc_set_param(Object* self, Name pname, uint8_t param_type, const uint8_t* value) {
    Property* ap = class_prop(self, "InstanceParameters");
    if (!ap || ap->pk != PropKind::Array || !self || !self->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(self->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || !inner->ref || inner->elem_size <= 0) return;
    Struct* s = static_cast<Struct*>(inner->ref);
    Property* np = s->find_prop(names().make("Name"));
    Property* tp = s->find_prop(names().make("ParamType"));
    Property* vp = s->find_prop(names().make("Vector"));
    Property* cp = s->find_prop(names().make("Color"));
    if (!np || !tp) return;
    const int32_t es = inner->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        Name en{};
        std::memcpy(&en, e + np->offset, sizeof en);
        if (en == pname && e[tp->offset] == param_type) {
            if (param_type == 2 && vp && vp->pk == PropKind::Struct)
                std::memcpy(e + vp->offset, value, 12);
            if (param_type == 3 && cp && cp->pk == PropKind::Struct)
                std::memcpy(e + cp->offset, value, 4);
            return;
        }
    }
    array_resize(*arr, arr->num + 1, es);
    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(es);
    std::memset(e, 0, size_t(es));
    std::memcpy(e + np->offset, &pname, sizeof pname);
    e[tp->offset] = param_type;
    if (param_type == 2 && vp && vp->pk == PropKind::Struct) std::memcpy(e + vp->offset, value, 12);
    if (param_type == 3 && cp && cp->pk == PropKind::Struct) std::memcpy(e + cp->offset, value, 4);
}

// APawn::IsHumanControlled / IsLocallyControlled (SUB_82575118 / SUB_825751D0):
// the cooked overrides take an optional controller. Human = a PlayerController;
// local = its Player is the local player.
Object* pawn_controller(World& w, Object* self, Object* opt) {
    return opt ? opt : obj_ref(w, self, "Controller");
}
[[maybe_unused]] bool is_player_controller(Vm& vm, Object* c) {
    if (!c) return false;
    Class* pc = vm.linker().find_class("Engine.PlayerController");
    return pc && c->is_a(pc);
}
// TdPhysicsMove's native exit test is absent from the cooked Tick script.
// Run it before pawn physics so UncontrolledFall.Landed owns the impact,
// including the soft-surface exception in TdPlayerPawn.TakeFallingDamage.
void me_check_fall(Vm& vm, Object* pawn) {
    auto& w = *vm.world;
    constexpr uint8_t uncontrolled = me_uncontrolled_fall;
    const auto state = w.get_byte(pawn, "MovementState");
    if (state != uncontrolled && w.get_byte(pawn, "OldMovementState") == uncontrolled)
        me_fall_pose(w, pawn, false);  // survived a soft landing
    if (w.get_byte(pawn, "Physics") != PHYS_Falling || w.get_vec(pawn, "Velocity").z >= 0.f) return;
    if (state == uncontrolled) {
        // A genuine void has no collision to dispatch Landed. Pass the
        // damage class so Pawn.FellOutOfWorld leaves the death pose visible.
        auto* info = w.world_info();
        if (info && w.get_vec(pawn, "Location").z < w.get_float(info, "KillZ")) {
            Object* type = w.linker().find_class("Engine.KillZDamageType");
            w.event_parms(pawn, "FellOutOfWorld", [&](Function* fn, uint8_t* args) {
                auto* p = fn->find_prop(names().make("dmgType"));
                if (p && p->pk == PropKind::Class) std::memcpy(args + p->offset, &type, sizeof type);
            });
            // Tutorial PreventDeath has already moved the pawn and played
            // the impact. Only an actual death still needs it here.
            if (int_on(pawn, "Health") <= 0) me_fall_impact(vm, pawn);
        }
        return;
    }
    const float limit = w.get_float(pawn, "FallingUncontrolledHeight");
    const float drop = w.get_float(pawn, "EnterFallingHeight") - w.get_vec(pawn, "Location").z;
    if (!(limit > 0.f && drop > limit)) return;
    auto* moves = object_array(pawn, "Moves");
    if (!moves || !moves->data || state >= moves->num || uncontrolled >= moves->num ||
        !w.get_bool(object_array_at(*moves, state), "bCheckExitToUncontrolledFalling") ||
        !object_array_at(*moves, uncontrolled)) return;
    w.event_parms(pawn, "SetMove", [](Function* fn, uint8_t* args) {
        auto* next = fn->find_prop(names().make("NewMove"));
        if (next && next->pk == PropKind::Byte) args[next->offset] = uncontrolled;
    });
    if (w.get_byte(pawn, "MovementState") == uncontrolled) me_fall_pose(w, pawn, true);
}

bool me_disarm_window(World& w, Object* pc, Object* pawn) {
    // Reuse the live LOS/range selection and ask the actual AI subclass.
    // QueryDisarmState owns the attack timing and difficulty multiplier.
    Object* target = nullptr;
    const float range = float_on(pc, "CloseCombatMaxRange", 300.f);
    w.event_parms(pc, "GetMeleeTarget", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("MaxDistance"));
        if (p && p->pk == PropKind::Float) std::memcpy(args + p->offset, &range, sizeof range);
    }, [&](Function* fn, const uint8_t* args) {
        std::memcpy(&target, args + fn->return_prop->offset, sizeof target);
    }, true);
    if (!target || !w.get_object(target, "Weapon") || w.get_byte(target, "MovementState") != 17)
        return false;
    auto* ai = w.get_object(target, "Controller");
    bool open = false;
    if (ai) w.event_parms(ai, "QueryDisarmState", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Disarmer"));
        if (p && p->pk == PropKind::Object) std::memcpy(args + p->offset, &pawn, sizeof pawn);
    }, [&](Function* fn, const uint8_t* args) {
        open = args[fn->return_prop->offset] == 2;
    });
    return open;
}

void me_tick_local_pawn(Vm& vm, Object* pawn, Object* pc) {
    auto& w = *vm.world;
    // Prime compressed leaves before the missed jump. In SP00 the same
    // descent can also select the Tutorial_LW jet flyby (405340 bytes).
    if (w.frame() == 1) {
        if (auto* audio = audio_instance(vm); audio && audio->ready()) {
            for (const char* path : {"A_Bodyfalls.Faith.Death_Fall", "A_Bodyfalls.Faith.Death_Impact",
                                     "A_Ambience_Vehicles.JetPack_01"})
                if (auto* cue = vm.linker().find(path, "SoundCue")) audio->preload_cue(cue);
        }
    }
    const bool dying = int_on(pawn, "Health") <= 0 || w.get_bool(pawn, "bPlayedDeath");
    if (!dying) me_check_fall(vm, pawn);
    auto* hud = vm.me_state->hud;
    if (!hud) return;
    if (white_fades_off) {
        const bool tutorial_fall = w.get_byte(pawn, "MovementState") == me_uncontrolled_fall &&
            pawn->is_a(vm.linker().find_class("TdGame.TdTutorialPawn"));
        hud->update_death(dying || tutorial_fall, w.get_float(w.world_info(), "DeltaSeconds"),
                          tutorial_fall ? .4f : 1.f);
    } else {
        hud->set_dying(dying);
    }
    hud->set_disarm_window(!hud->state().dying && hud->state().enemy_targeted &&
                           me_disarm_window(w, pc, pawn));
}

void n_IsLocallyControlled(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* opt = vm.get_object(f);
    if (!vm.last_parm_given()) opt = nullptr;
    vm.finish(f);
    World& w = W(vm, f);
    Object* c = pawn_controller(w, self, opt);
    bool local = false;
    // PC APawn::IsLocallyControlled (00F2E010) accepts a possessed
    // pawn in standalone mode. An AI controller's Player references the
    // opposing pawn. Testing that field for LocalPlayer disables its root.
    if (vm.me_state && w.world_info() && w.get_byte(w.world_info(), "NetMode") == 0)
        local = w.get_object(self, "Controller") != nullptr;
    else if (c && c->props)
        if (Property* p = class_prop(c, "Player")) {
            Object* player = nullptr;
            if (p->pk == PropKind::Object) std::memcpy(&player, c->props + p->offset, sizeof player);
            Class* lp = vm.linker().find_class("Engine.LocalPlayer");
            local = player && (!lp || player->is_a(lp));
        }
    // TdPawn.Tick calls this once after RegenerateHealth and before physics.
    // Other callers, including TdPlayerPawn.Tick's two queries, are pure.
    if (local && vm.me_state && f.object == self && f.node && f.node->name == names().make("Tick") &&
        f.node->outer == vm.linker().find_class("TdGame.TdPawn") && w.local_player() &&
        c == w.local_player()->controller() && w.get_object(c, "Pawn") == self)
        me_tick_local_pawn(vm, self, c);
    if (r) put_bool(r, local);
}

// AActor/APawn::GetBoundingCylinder (SUB_8258AC50): the collision primitive's
// radius and half height, written to the two out parameters.
void n_GetBoundingCylinder(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t r_tmp[4] = {0};
    Property* r_prop = nullptr;
    uint8_t* out_r = vm.get_ref(f, r_tmp, &r_prop);
    uint8_t h_tmp[4] = {0};
    Property* h_prop = nullptr;
    uint8_t* out_h = vm.get_ref(f, h_tmp, &h_prop);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    float radius = 0.f, height = 0.f;
    bounding_cylinder(w, self, &radius, &height);
    if (out_r) put_float(out_r, radius);
    if (out_h) put_float(out_h, height);
}

// AActor::SetHardAttach (SUB_826B07E8) silently unbases and rebases on a change.
void n_SetHardAttach(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool v = vm.get_bool(f);
    if (!f.parm_buffer && !vm.last_parm_given()) v = bool_on(self, "bHardAttach");
    vm.finish(f);
    (void)r;
    if (!self || !self->props || v == bool_on(self, "bHardAttach")) return;
    World& world = W(vm, f);
    Object* base = world.get_object(self, "Base");
    Object* component = obj_ref(world, self, "BaseSkelComponent");
    const Name bone = world.get_name(self, "BaseBoneName");
    if (base) set_actor_base(world, self, nullptr, nullptr, Name{}, false);
    set_bool_on(self, "bHardAttach", v);
    if (base) set_actor_base(world, self, base, component, bone, false);
}

// World gravity is cached. A GravityVolume overrides it before rigid-body scaling.
void n_GetGravityZ(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = W(vm, f);
    const bool td = w.linker().profile() == GameProfile::MirrorsEdge && self &&
                    self->is_a(w.linker().find_class("TdGame.TdPawn"));
    const float gravity = td ? me_pawn_gravity_z(w, self) : actor_gravity_z(w, self);
    if (result) put_float(result, gravity);
}

// AActor::IsBasedOn: walk the Base chain looking for TestActor.
void n_IsBasedOn(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* test = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    bool found = false;
    for (Object* b = obj_ref(w, self, "Base"); b && !found; b = obj_ref(w, b, "Base"))
        if (b == test) found = true;
    if (r) put_bool(r, found);
}

void n_IsPlayerOwned(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, actor_is_player_owned(W(vm, f), self));
}

// AActor::PlayerCanSeeMe (native 532): single-player modes check the last
// render time; otherwise each player controller's TestCanSeeMe (distance,
// facing, LineOfSightTo). No renderer exists here, so LastRenderTime keeps its
// cooked value.
void n_PlayerCanSeeMe(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    bool visible = false;
    Object* wi = w.world_info();
    const uint8_t net_mode = wi ? w.get_byte(wi, "NetMode") : 0;
    Object* game = wi ? obj_ref(w, wi, "Game") : nullptr;
    int32_t players = 0, spectators = 0;
    if (game && game->props) {
        if (Property* p = class_prop(game, "NumPlayers"))
            if (p->pk == PropKind::Int) std::memcpy(&players, game->props + p->offset, 4);
        if (Property* p = class_prop(game, "NumSpectators"))
            if (p->pk == PropKind::Int) std::memcpy(&spectators, game->props + p->offset, 4);
    }
    const bool tear_off = wi && bool_on(wi, "bTearOff");
    const bool single = net_mode == 0 || net_mode == 3 ||
                        (net_mode == 2 && (tear_off || (game && players + spectators < 2)));
    if (single) {
        const float last = float_on(self, "LastRenderTime", 0.f);
        visible = w.time() - last < 1.0;
        log_once(vm, "Engine.Actor.PlayerCanSeeMe",
                 "no renderer exists, so LastRenderTime keeps its cooked default; the single-player "
                 "render-time check is used");
    } else {
        Class* pc_class = vm.linker().find_class("Engine.PlayerController");
        size_t next = 0;
        while (Object* c = w.next_actor_of_class(pc_class, &next)) {
            if (!c || !w.is_live(c) || !obj_ref(w, c, "Player")) continue;
            Object* vt = obj_ref(w, c, "ViewTarget");
            if (!vt) vt = obj_ref(w, c, "Pawn");
            if (!vt) continue;
            if (vt == self) {
                visible = true;
                break;
            }
            const Vec3 loc = w.get_vec(self, "Location");
            const Vec3 d = vec_sub(loc, w.get_vec(vt, "Location"));
            const float dist_sq = vec_dot(d, d);
            float cr = 0.f, ch = 0.f;
            bounding_cylinder(w, self, &cr, &ch);
            const float m = cr > ch ? cr : ch;
            if (dist_sq >= 100000.f * (m + 3.6f)) continue;
            bool facing = true;
            if (!obj_ref(w, c, "PlayerCamera")) {
                const Rot3 rot = w.get_rot(c, "Rotation");
                float fwd[3];
                rot_to_vector(rot.pitch, rot.yaw, fwd);
                const float dot = vec_dot(Vec3{fwd[0], fwd[1], fwd[2]}, d);
                facing = dot * dot >= 0.25f * dist_sq;
            }
            if (!facing) continue;
            Vec3 view = w.get_vec(vt, "Location");
            Object* pawn = obj_ref(w, c, "Pawn");
            if (vt == pawn) view.z += float_on(pawn, "BaseEyeHeight", 0.f);
            CollisionHit hit;
            const bool blocked = trace_geometry(&hit, loc, view, Vec3{0, 0, 0});
            if (!blocked || hit.actor == self) {
                visible = true;
                break;
            }
        }
    }
    if (r) put_bool(r, visible);
}

bool skeletal_base(Vm& vm, Object* self, Object* base, BoneXform& frame) {
    auto& w = *vm.world;
    return skeletal_base_frame(w, base, obj_ref(w, self, "BaseSkelComponent"),
                               w.get_name(self, "BaseBoneName"), frame);
}

// AActor::SetRelativeLocation / SetRelativeRotation: the world transform is
// Base->Location/Rotation composed with the new relative one; the relative
// props are stored back.
void n_SetRelativeLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 rel{};
    vm.get_struct(f, &rel, sizeof rel);
    vm.finish(f);
    World& w = W(vm, f);
    bool ok = false, skeletal = false;
    Object* base = obj_ref(w, self, "Base");
    if (self && base && w.is_live(self)) {
        BoneXform bone;
        skeletal = skeletal_base(vm, self, base, bone);
        const Vec3 world = skeletal ? xform_point(bone, rel) :
            vec_add(w.get_vec(base, "Location"), rot_transform(w.get_rot(base, "Rotation"), rel));
        w.set_vec(self, "Location", world);
        Vec3 stored = rel;
        if (!skeletal && !bool_on(self, "bHardAttach")) stored = vec_sub(world, w.get_vec(base, "Location"));
        if (Property* p = class_prop(self, "RelativeLocation"))
            if (p->pk == PropKind::Struct && self->props) std::memcpy(self->props + p->offset, &stored, 12);
        ok = true;
    }
    if (base && !skeletal)
        log_once(vm, "Engine.Actor.SetRelativeLocation",
                 "skeletal-base attachment (BaseSkelComponent bone matrices) is not simulated; the "
                 "actor-to-actor transform is computed and Location/RelativeLocation are written");
    if (r) put_bool(r, ok);
}
void n_SetRelativeRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Rot3 rel{};
    vm.get_struct(f, &rel, sizeof rel);
    vm.finish(f);
    World& w = W(vm, f);
    bool ok = false, skeletal = false;
    Object* base = obj_ref(w, self, "Base");
    if (self && base && w.is_live(self)) {
        BoneXform bone;
        skeletal = skeletal_base(vm, self, base, bone);
        const Rot3 world = skeletal ?
            rot_from_quat(quat_mul(bone.rot, quat_from_rot(rel))) : rot_add(rel, w.get_rot(base, "Rotation"));
        w.set_rot(self, "Rotation", world);
        if (Property* p = class_prop(self, "RelativeRotation"))
            if (p->pk == PropKind::Struct && self->props) std::memcpy(self->props + p->offset, &rel, sizeof rel);
        ok = true;
    }
    if (base && !skeletal)
        log_once(vm, "Engine.Actor.SetRelativeRotation",
                 "skeletal-base attachment (BaseSkelComponent bone matrices) is not simulated; the "
                 "actor-to-actor rotation is composed and Rotation/RelativeRotation are written");
    if (r) put_bool(r, ok);
}

// AActor::ReattachComponent: detach (Components, Owner, bAttached) then attach.
void n_ReattachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (!component || !self) return;
    array_remove(self, "Components", component);
    if (component->props) {
        Object* none = nullptr;
        if (Property* p = class_prop(component, "Owner"))
            if (p->pk == PropKind::Object) std::memcpy(component->props + p->offset, &none, sizeof none);
        if (Property* p = class_prop(component, "bAttached"))
            if (p->pk == PropKind::Bool) bool_set(p, component->props + p->offset, false);
    }
    ParticleLife* const life = W(vm, f).particle_life();
    if (life) life->detached(component);
    array_add(self, "Components", component);
    if (component->props) {
        if (Property* p = class_prop(component, "Owner"))
            if (p->pk == PropKind::Object) store_reference(component, p->offset, self);
        if (Property* p = class_prop(component, "bAttached"))
            if (p->pk == PropKind::Bool) bool_set(p, component->props + p->offset, true);
    }
    if (life) life->attached(component, self);
    log_once(vm, "Engine.Actor.ReattachComponent",
             "the component is detached and re-added to Components with Owner/bAttached set; the "
             "component scene and bWillReattach are not simulated");
}

// PC execPickTarget 0xadb730 -> 0xfa54d0. A pitch correction can supply
// a fallback until the first direct match, without raising the aim threshold.
void n_PickTarget(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* type = vm.get_object(f);
    uint8_t a[4]{}, d[4]{};
    auto* aim = vm.get_ref(f, a);
    auto* dist = vm.get_ref(f, d);
    Vec3 dir{}, start{};
    vm.get_struct(f, &dir, sizeof dir);
    vm.get_struct(f, &start, sizeof start);
    const float range = vm.get_float(f);
    vm.finish(f);
    World& w = W(vm, f);
    float threshold;
    std::memcpy(&threshold, aim, sizeof threshold);
    if (r) put_object(r, nullptr);
    if (threshold >= 1.f || w.get_byte(self, "Role") < 3) return;
    auto* cls = type && type->kind == ObjKind::Class ? static_cast<Class*>(type)
                                                    : w.linker().find_class("Engine.Pawn");
    if (!cls) return;
    auto* own = w.get_object(self, "Pawn");
    auto* pri = w.get_object(self, "PlayerReplicationInfo");
    const float pitch_floor = 3.f * threshold - 2.f;
    // PC FVector::Normalize (0x4250e0) leaves a nearly vertical shot's
    // horizontal projection unchanged below the squared-length tolerance.
    Vec3 horizontal{dir.x, dir.y, 0.f};
    const float xy_squared = vec_dot(horizontal, horizontal);
    if (xy_squared > 1e-8f)
        horizontal = vec_scale(horizontal, 1.f / detmath::sqrt(xy_squared));
    Object* best = nullptr;
    for (auto* controller : w.controller_list()) {
        auto* pawn = w.get_object(controller, "Pawn");
        if (!pawn || pawn == own || !w.is_live(controller) || !pawn->is_a(cls) ||
            !w.get_bool(pawn, "bProjTarget") || w.get_object(pawn, "DrivenVehicle") ||
            !valid_enemy_target(w, pawn, pri, true)) continue;
        const Vec3 center = w.get_vec(pawn, "Location");
        const Vec3 delta = vec_sub(center, start);
        const float dot = vec_dot(dir, delta);
        const float squared = vec_dot(delta, delta);
        if (!(dot > 0.f && squared < range * range)) continue;
        const float distance = detmath::sqrt(squared);
        const float inv_distance = 1.f / distance;
        const float score = dot * inv_distance;
        const bool direct = score > threshold;
        if (!direct && (best || score <= pitch_floor ||
                        vec_dot(horizontal, delta) * inv_distance <= threshold)) continue;
        Vec3 eyes = center;
        eyes.z += w.get_float(pawn, "BaseEyeHeight");
        CollisionHit hit;
        if (trace_geometry(&hit, start, direct ? eyes : center, {}) &&
            trace_geometry(&hit, start, direct ? center : eyes, {})) continue;
        if (direct) {
            threshold = score;
            std::memcpy(aim, &score, sizeof score);
        }
        std::memcpy(dist, &distance, sizeof distance);
        best = pawn;
    }
    if (r) put_object(r, best);
}

// AController::LineOfSightTo (native 514): a world trace from the view point
// (the optional chkLocation, else the view target's location plus eye height
// for the pawn) to the target's location; clear, or hitting only the target,
// means visible.
void n_LineOfSightTo(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* other = vm.get_object(f);
    uint8_t chk_tmp[12] = {0};
    Property* chk_prop = nullptr;
    uint8_t* chk = vm.get_ref(f, chk_tmp, &chk_prop);
    const bool chk_given = vm.last_parm_given();
    bool alt = vm.get_bool(f);
    if (!vm.last_parm_given()) alt = false;
    vm.finish(f);
    (void)alt;
    World& w = W(vm, f);
    bool los = false;
    if (w.linker().profile() == GameProfile::MirrorsEdge) {
        // 00FA3560: a place at the origin of the level counts as none.
        Vec3 at{};
        if (chk_given && chk) std::memcpy(&at, chk, 12);
        los = me_line_of_sight(w, self, other, at.x != 0.f || at.y != 0.f || at.z != 0.f ? &at : nullptr);
    } else if (other) {
        Vec3 view{0, 0, 0};
        if (chk_given && chk) {
            std::memcpy(&view, chk, 12);
        } else {
            Object* pawn = obj_ref(w, self, "Pawn");
            Object* vt = obj_ref(w, self, "ViewTarget");
            if (!vt) vt = pawn;
            if (!vt) vt = self;
            view = w.get_vec(vt, "Location");
            if (vt == pawn) view.z += float_on(pawn, "BaseEyeHeight", 0.f);
        }
        Vec3 target = w.get_vec(other, "Location");
        Class* pawn_cls = vm.linker().find_class("Engine.Pawn");
        const bool pawn = pawn_cls && other->is_a(pawn_cls);
        if (pawn) target.z += float_on(other, "BaseEyeHeight", 0.f);
        if (auto* geometry = pawn ? collision_world() : nullptr) {
            // The level holds no pawn: anything in the way hides this one.
            los = !geometry->ray_blocked(target, view, nullptr, self, RayPurpose::LineOfSight, other);
        } else {
            CollisionHit hit;
            const bool blocked = trace_geometry(&hit, target, view, Vec3{0, 0, 0});
            los = !blocked || hit.actor == other;
        }
        log_once(vm, "Engine.Controller.LineOfSightTo",
                 "the trace hits the level's world geometry only; actor primitives and the engine's "
                 "side-of-cylinder checks are not traced");
    }
    if (r) put_bool(r, los);
}

// AController::RouteCache_Empty (00FA93B0) releases the node pointer array.
void n_RouteCacheEmpty(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    auto* rc = self && self->props ? class_prop(self, "RouteCache") : nullptr;
    if (!rc || rc->pk != PropKind::Array || !prop_inner(rc) || prop_inner(rc)->pk != PropKind::Object)
        vm.fail(&f, "invalid controller route cache");
    array_free(*reinterpret_cast<ScriptArray*>(self->props + rc->offset));
}

// AController::CanSeeByPoints (00FA52A0): the point is within the sight radius of the pawn, inside its field of view,
// and nothing of the level is in between.
void n_CanSeeByPoints(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 view{}, target{};
    vm.get_struct(f, &view, sizeof view);
    vm.get_struct(f, &target, sizeof target);
    Rot3 rotation{};
    vm.get_struct(f, &rotation, sizeof rotation);
    vm.finish(f);
    if (World& w = W(vm, f); w.linker().profile() == GameProfile::MirrorsEdge) {
        if (r) put_bool(r, me_can_see_by_points(w, self, view, target, rotation));
        return;
    }
    auto* geometry = collision_world();
    const bool blocked = geometry && geometry->ray_blocked(target,view,nullptr,self,RayPurpose::Visibility);
    if (r) put_bool(r, !blocked);
    log_once(vm, "Engine.Controller.CanSeeByPoints",
             "the trace hits the level's world geometry only; nav-mesh fast visibility lines "
             "are not available in this runtime");
}

bool reached_destination_test(World& w, Object* self, Object* goal) {
    if (!goal || !self) return false;
    const Vec3 dir = vec_sub(w.get_vec(goal, "Location"), w.get_vec(self, "Location"));
    if (array_contains(self, "Touching", goal)) return true;
    float gr = 0.f, gh = 0.f, pr = 0.f, ph = 0.f;
    bounding_cylinder(w, goal, &gr, &gh);
    bounding_cylinder(w, self, &pr, &ph);
    const float dest_offset = float_on(self, "DestinationOffset", 0.f);
    const float up = gh + ph;
    const float down = gh + ph;
    const float threshold = gr + pr + dest_offset;
    return dir.z <= up && dir.z >= -down && vec_size2d_sq(dir) <= threshold * threshold;
}

// AController::MoveToward (native 502, latent): records MoveTarget/Focus, the
// walk flag, DesiredSpeed and DestinationPosition. The latent poll drives the
// possessed pawn toward the destination until APawn::ReachedDestination passes.
void n_MoveToward(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* goal = vm.get_object(f);
    Object* view_focus = vm.get_object(f);
    if (!vm.last_parm_given()) view_focus = nullptr;
    float dest_offset = vm.get_float(f);
    if (!vm.last_parm_given()) dest_offset = 0.f;
    bool strafe = vm.get_bool(f);
    if (!vm.last_parm_given()) strafe = false;
    bool walk = vm.get_bool(f);
    World& w = W(vm, f);
    Object* pawn = obj_ref(w, self, "Pawn");
    if (!vm.last_parm_given()) walk = pawn ? bool_on(pawn, "bIsWalking") : false;
    vm.finish(f);
    (void)r;
    if (!goal || !pawn) return;
    if (walk != bool_on(pawn, "bIsWalking")) {
        const bool sent = w.event_parms(pawn, "SetWalking", [&](Function* fn, uint8_t* p) {
            for (Property* q : fn->own_props)
                if ((q->prop_flags & CPF_Parm) && !(q->prop_flags & CPF_OutParm) &&
                    q->pk == PropKind::Bool)
                    bool_set(q, p + q->offset, walk);
        });
        if (!sent)
            if (Property* p = class_prop(pawn, "bIsWalking"))
                if (p->pk == PropKind::Bool && pawn->props) bool_set(p, pawn->props + p->offset, walk);
    }
    if (vm.me_state && pawn->is_a(w.linker().find_class("TdGame.TdBotPawn"))) {
        me_start_move_toward(vm, self, pawn, goal, view_focus, dest_offset, strafe);
        return;
    }
    if (me_is_helicopter(w, pawn)) {
        me_helicopter_move_toward(vm, self, pawn, goal, view_focus, dest_offset);
        return;
    }
    if (self && self->props) {
        if (Property* p = class_prop(self, "MoveTarget"))
            if (p->pk == PropKind::Object) store_reference(self, p->offset, goal);
        Object* focus = view_focus ? view_focus : goal;
        if (Property* p = class_prop(self, "Focus"))
            if (p->pk == PropKind::Object) store_reference(self, p->offset, focus);
    }
    if (pawn->props) {
        if (Property* p = class_prop(pawn, "bReducedSpeed"))
            if (p->pk == PropKind::Bool) bool_set(p, pawn->props + p->offset, false);
        const float max_desired = float_on(pawn, "MaxDesiredSpeed", 1.f);
        if (Property* p = class_prop(pawn, "DesiredSpeed"))
            if (p->pk == PropKind::Float) std::memcpy(pawn->props + p->offset, &max_desired, 4);
    }
    if (vm.me_state) me_note_move_gap(w, pawn->cls);
    Object* pawn_base = obj_ref(w, pawn, "Base");
    Object* goal_base = obj_ref(w, goal, "Base");
    set_based_position(self, "DestinationPosition", pawn_base == goal_base ? pawn_base : nullptr,
                       w.get_vec(goal, "Location"));
    auto& sf = vm.state_of(self);
    sf.latent_id = 0;
    sf.latent_objects = {pawn, goal};
    sf.latent = [&w, pawn, goal](float dt) mutable {
        if (!w.is_live(pawn) || !w.is_live(goal)) return true;
        if (reached_destination_test(w, pawn, goal)) {
            w.set_vec(pawn, "Acceleration", Vec3{});
            return true;
        }
        const Vec3 from = w.get_vec(pawn, "Location");
        const Vec3 to = w.get_vec(goal, "Location");
        Vec3 delta = vec_sub(to, from);
        const uint8_t physics = w.get_byte(pawn, "Physics");
        if (physics == PHYS_Walking) delta.z = 0.f;
        const float len = detmath::sqrt(vec_dot(delta, delta));
        if (len <= 0.001f) return true;
        const Vec3 dir = vec_scale(delta, 1.f / len);
        float rot_v[3] = {dir.x, dir.y, physics == PHYS_Walking ? 0.f : dir.z};
        int32_t rot_out[3] = {0, 0, 0};
        vector_to_rot(rot_v, rot_out);
        Rot3 rot = w.get_rot(pawn, "Rotation");
        rot.yaw = rot_out[1];
        if (physics != PHYS_Walking) rot.pitch = rot_out[0];
        w.set_rot(pawn, "Rotation", rot);
        if (physics == PHYS_Walking) {
            const float rate = std::max(1.f, std::fabs(w.get_float(pawn, "AccelRate")));
            w.set_vec(pawn, "Acceleration", vec_scale(dir, rate));
        } else {
            const float ground = std::fabs(w.get_float(pawn, "GroundSpeed"));
            const float air = std::fabs(w.get_float(pawn, "AirSpeed"));
            float speed = std::max(ground, air);
            if (speed <= 0.f) speed = 220.f;
            speed *= std::max(0.1f, w.get_float(pawn, "DesiredSpeed"));
            const float step = std::min(len, speed * dt);
            w.set_vec(pawn, "Location", vec_add(from, vec_scale(dir, step)));
        }
        return false;
    };
    log_once(vm, "Engine.Controller.MoveToward",
             "direct latent movement replaces navigation path following and AdjustPosition; "
             "walking pawns use acceleration, other physics modes move kinematically");
}

// AController::ActorReachable (native 520): reachability through the
// navigation graph. There is no navigation graph here.
void n_ActorReachable(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* actor = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    Object* pawn = obj_ref(w, self, "Pawn");
    if (actor && pawn)
        log_once(vm, "Engine.Controller.ActorReachable",
                 "navigation reachability is not simulated (no navigation graph); a live pawn and "
                 "goal count as directly reachable");
    if (r) put_bool(r, actor && pawn && w.is_live(actor) && w.is_live(pawn));
}

// AController::BeyondFogDistance: the base implementation returns false, and
// this runtime has no fog either, so nothing is ever beyond fog distance.
void n_BeyondFogDistance(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 vp{}, op{};
    vm.get_struct(f, &vp, sizeof vp);
    vm.get_struct(f, &op, sizeof op);
    vm.finish(f);
    (void)vp;
    (void)op;
    if (r) put_bool(r, false);
}

// AController::FindPathToward (native 517): the first path node towards the
// goal. No navigation graph is built, so no node can be returned.
void n_FindPathToward(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* actor = vm.get_object(f);
    bool weight = vm.get_bool(f);
    if (!vm.last_parm_given()) weight = false;
    int32_t max_len = vm.get_int(f);
    if (!vm.last_parm_given()) max_len = 0;
    bool partial = vm.get_bool(f);
    if (!vm.last_parm_given()) partial = true;
    vm.finish(f);
    (void)weight;
    (void)max_len;
    (void)partial;
    if (actor)
        log_once(vm, "Engine.Controller.FindPathToward",
                 "no navigation graph is built; no path node is returned (None)");
    if (r) put_object(r, nullptr);
}

// AController::GetDestinationPosition: the resolved DestinationPosition.
void n_GetDestinationPosition(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    if (r) put_vec(r, based_position_world(w, self, "DestinationPosition"));
}

// The number of the latent action that runs, zero when none does. Zero on a
// running one marks the MoveToward above, whose poll must not outlive an unload
// (Vm::invalidate_unload_caches): scripts know it as 503.
void n_InLatentExecution(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t action = vm.get_int(f);
    vm.finish(f);
    const auto* sf = vm.current_state_frame(self);
    const int32_t running = !sf || !sf->latent ? 0 : sf->latent_id ? sf->latent_id : 503;
    if (r) put_bool(r, running == action);
}

// APawn::ReachedDestination: touching the goal, or inside the threshold the
// goal's bounding cylinder plus the controller's DestinationOffset define
// (AActor::ReachedBy + APawn::ReachThresholdTest).
void n_ReachedDestination(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* goal = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (vm.me_state && self && self->is_a(w.linker().find_class("TdGame.TdBotPawn"))) {
        if (r) put_bool(r, goal && me_bot_reached_destination(w, self, goal));
        return;
    }
    if (me_is_helicopter(w, self)) {
        if (r) put_bool(r, goal && me_helicopter_reached(w, self, goal));
        return;
    }
    const bool reached = goal && self && reached_destination_test(w, self, goal);
    if (goal && self)
        log_once(vm, "Engine.Pawn.ReachedDestination",
                 "the navigation handle's ReachedDestination check is not simulated; the touching and "
                 "cylinder-threshold tests are used");
    if (r) put_bool(r, reached);
}

// APawn::SetPushesRigidBodies: the bPushesRigidBodies flag.
void n_SetPushesRigidBodies(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool push = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (self && self->props)
        if (Property* p = class_prop(self, "bPushesRigidBodies"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, push);
    log_once(vm, "Engine.Pawn.SetPushesRigidBodies",
             "no rigid bodies exist; bPushesRigidBodies is written and nothing is pushed");
}

// USkeletalMeshComponent::GetSocketByName: the socket object of the mesh. The other game does not load its mesh assets, so
// it gets None, as the engine answers without a mesh.
void n_GetSocketByName(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name socket = vm.get_name(f);
    vm.finish(f);
    World& world = W(vm, f);
    if (world.linker().profile() == GameProfile::MirrorsEdge) {
        if (r) put_object(r, self ? find_socket(world, obj_ref(world, self, "SkeletalMesh"), socket) : nullptr);
        return;
    }
    log_once(vm, "Engine.SkeletalMeshComponent.GetSocketByName",
             "skeletal mesh assets are not loaded, so no socket objects exist; returning None");
    if (r) put_object(r, nullptr);
}

// USkeletalMeshComponent::FindBodyInstanceNamed: the physics asset's body
// instance for the bone. No physics asset instance is created here.
void n_FindBodyInstanceNamed(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Name bone = vm.get_name(f);
    vm.finish(f);
    (void)bone;
    log_once(vm, "Engine.SkeletalMeshComponent.FindBodyInstanceNamed",
             "physics asset instances are not created; returning None");
    if (r) put_object(r, nullptr);
}

// USkeletalMeshComponent::SetPhysicsAsset: stores the PhysicsAsset property.
// UPrimitiveComponent rigid-body natives. Without a physics body the engine's
// calls do nothing (GetNxActor is null), so the parameters are read and the
// call is dropped; the collision-channel flags are plain properties and are
// written.
// The host has no rigid bodies. Channel and filter writes remain reflected.
void n_SetRBChannel(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t channel = vm.get_byte(f);
    vm.finish(f);
    (void)r;
    if (self && self->props)
        if (Property* p = class_prop(self, "RBChannel"))
            if (p->pk == PropKind::Byte) self->props[p->offset] = channel;
    log_once(vm, "Engine.PrimitiveComponent.SetRBChannel",
             "no physics body exists; RBChannel is written and no body channel is updated");
}
void n_SetRBCollidesWithChannel(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t channel = vm.get_byte(f);
    bool collides = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    // RBCollideWithChannels is the script mirror of the channel bitfield: the
    // bool fields in declaration order are the channel bits.
    Property* p = class_prop(self, "RBCollideWithChannels");
    if (p && p->pk == PropKind::Struct && p->ref && self && self->props) {
        Struct* s = static_cast<Struct*>(p->ref);
        int32_t idx = 0;
        for (Property* q : s->all_props) {
            if (q->pk != PropKind::Bool) continue;
            if (idx == channel) {
                bool_set(q, self->props + p->offset + q->offset, collides);
                break;
            }
            ++idx;
        }
    }
    if (!loose_old && vm.me_state) return;  // the scene reads the live mask before contact
    log_once(vm, "Engine.PrimitiveComponent.SetRBCollidesWithChannel",
             "no physics body exists; the RBCollideWithChannels bit is written and no body is updated");
}
void n_AddImpulse(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 impulse{};
    vm.get_struct(f, &impulse, sizeof impulse);
    Vec3 pos{};
    vm.get_struct(f, &pos, sizeof pos);
    if (!vm.last_parm_given()) pos = Vec3{0, 0, 0};
    Name bone = vm.get_name(f);
    if (!vm.last_parm_given()) bone = Name{};
    bool vel_change = vm.get_bool(f);
    if (!vm.last_parm_given()) vel_change = false;
    vm.finish(f);
    (void)r;
    if (vm.me_state && vm.world && vm.world->find_animtree_runtime(self)) {
        animtree_runtime(*vm.world, self)->push_body(bone, pos, impulse, vel_change);
        return;
    }
    if (vm.me_state) {
        auto& w = W(vm, f);
        const auto* prop = loose_old ? w.linker().find_class("Engine.KActor") : nullptr;
        auto* body = vm.me_state->rigid_bodies.of(w, self, prop && self->outer && self->outer->is_a(prop) ? self->outer : nullptr);
        if (body) {
            const bool middle = pos.x == 0.f && pos.y == 0.f && pos.z == 0.f;
            body->push(impulse, middle ? Vec3{body->position.x * 50.f, body->position.y * 50.f, body->position.z * 50.f} : pos, vel_change);
            vm.me_state->rigid_bodies.wake(self);
            return;
        }
    }
    log_once(vm, "Engine.PrimitiveComponent.AddImpulse",
             "no rigid body exists (the engine's GetNxActor is null); the impulse is dropped");
}
MeRigidBodies::Body* rigid_body(Vm& vm, Frame& f, Object* component) {
    return vm.me_state ? vm.me_state->rigid_bodies.of(W(vm, f), component) : nullptr;
}
// SetRBLinearVelocity and SetRBAngularVelocity. A prop at rest that gets no speed stays without a body: KActor.Reset asks
// it of every prop of the level.
bool change_speed(Vm& vm, Frame& f, Object* component, Vec3 MeRigidBodies::Body::*speed, Vec3 value, bool add) {
    if (!vm.me_state) return false;
    auto& bodies = vm.me_state->rigid_bodies;
    const bool had = bodies.find(component);
    auto* body = bodies.of(W(vm, f), component);
    if (!body) return false;
    if (!had && value.x == 0.f && value.y == 0.f && value.z == 0.f && bodies.leave(component)) return true;
    auto& now = body->*speed;
    now = add ? Vec3{now.x + value.x, now.y + value.y, now.z + value.z} : value;
    bodies.wake(component);
    return true;
}

// The parts of a figure that fell. Null while it stands: its bodies are held by the pose, and a push passes them by.
MeRagdoll* fallen(Vm& vm, Object* component) {
    if (!vm.me_state || loose_old || !component || !vm.world || !vm.world->find_animtree_runtime(component)) return nullptr;
    return animtree_runtime(*vm.world, component)->ragdoll();
}

// PrimitiveComponent.AddRadialImpulse (00D45C80), and 00D48AB0 for a mesh with a skeleton.
void n_AddRadialImpulse(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 origin{};
    vm.get_struct(f, &origin, sizeof origin);
    const float radius = vm.get_float(f), strength = vm.get_float(f);
    const uint8_t falloff = vm.get_byte(f);
    bool speed = vm.get_bool(f);
    if (!vm.last_parm_given()) speed = false;
    vm.finish(f);
    if (auto* parts = fallen(vm, self)) {
        if (!W(vm, f).get_bool(self, "bIgnoreRadialImpulse")) parts->blast(origin, radius, strength, falloff == 1, speed);
        return;
    }
    if (vm.me_state && (speed || !loose_old)) vm.me_state->rigid_bodies.blast(W(vm, f), self, nullptr, origin, radius, strength, falloff == 1, speed);
}

// StaticMeshComponent.DisableRBCollisionWithSMC (00D437E0) tells the scene that two bodies pass through each other.
// Bodies here meet the level alone.
void n_DisableRBCollisionWithSMC(Vm& vm, Frame& f, Object*, uint8_t*) {
    (void)vm.get_object(f);
    (void)vm.get_bool(f);
    vm.finish(f);
}

void n_SetRBLinearVelocity(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 vel{};
    vm.get_struct(f, &vel, sizeof vel);
    bool add = vm.get_bool(f);
    if (!vm.last_parm_given()) add = false;
    vm.finish(f);
    (void)r;
    if (auto* parts = fallen(vm, self)) return parts->set_velocity(vel, add);
    if (change_speed(vm, f, self, &MeRigidBodies::Body::velocity, {vel.x * .02f, vel.y * .02f, vel.z * .02f}, add)) return;
    log_once(vm, "Engine.PrimitiveComponent.SetRBLinearVelocity",
             "no rigid body exists; the velocity is dropped");
}

// UPrimitiveComponent::WakeRigidBody (SUB_827AA688): wakes the named body.
void n_WakeRigidBody(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    (void)vm.get_name(f);
    vm.finish(f);
    (void)r;
    if (auto* parts = fallen(vm, self)) return parts->wake();
    if (rigid_body(vm, f, self)) {
        vm.me_state->rigid_bodies.wake(self);
        return;
    }
    log_once(vm, "Engine.PrimitiveComponent.WakeRigidBody",
             "there is no rigid body; the wake (and the named bone) is dropped");
}

// A component without a PhysX actor has no body to put to sleep.
void n_PutRigidBodyToSleep(Vm& vm, Frame& f, Object* self, uint8_t*) {
    (void)vm.get_name(f);
    vm.finish(f);
    if (auto* parts = fallen(vm, self)) return parts->sleep();
    if (vm.me_state && vm.me_state->rigid_bodies.find(self)) {
        vm.me_state->rigid_bodies.sleep(W(vm, f), self);
        return;
    }
    log_once(vm, "Engine.PrimitiveComponent.PutRigidBodyToSleep",
             "no rigid body exists (the engine's GetNxActor is null)");
}

// RB_RadialImpulseComponent.FireImpulse (PC 0x00d4a100): AddRadialImpulse for every component of the collision tree in
// the radius (0x0102d620). A thrown grenade and a dropped weapon have a body already. A KAsset has one body for all its
// parts. UE3 also forwards the optional fracture event.
void n_FireRadialImpulse(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 origin{};
    vm.get_struct(f, &origin, sizeof origin);
    vm.finish(f);
    auto& w = W(vm, f);
    Object* owner = obj_ref(w, self, "Owner");
    const bool speed = w.get_bool(self, "bVelChange"), fades = w.get_byte(self, "ImpulseFalloff") == 1;
    const float wide = w.get_float(self, "ImpulseRadius"), much = w.get_float(self, "ImpulseStrength"), reach = 2.f * wide;
    const auto blow = [&](const char* name, const char* part) {
        const auto* kind = vm.me_state && (speed || !loose_old) ? w.linker().find_class(name) : nullptr;
        size_t cursor = 0;
        while (auto* actor = kind ? w.next_actor_of_class(kind, &cursor) : nullptr) {
            const Vec3 at = w.get_vec(actor, "Location"), d{at.x - origin.x, at.y - origin.y, at.z - origin.z};
            auto* component = part ? w.get_object(actor, part) : vm.me_state->rigid_bodies.part(actor);
            if (!loose_old && component && !(w.get_bool(actor, "bCollideActors") && w.get_bool(component, "CollideActors"))) continue;
            if (component && d.x * d.x + d.y * d.y + d.z * d.z < reach * reach) vm.me_state->rigid_bodies.blast(w, component, part ? actor : nullptr, origin, wide, much, fades, speed);
        }
    };
    blow("Engine.KAsset", "SkeletalMeshComponent");
    if (!loose_old)
        for (const auto& [name, part] : {std::pair<const char*, const char*>{"Engine.KActor", "StaticMeshComponent"}, {"TdGame.TdPickup", nullptr}, {"TdGame.TdProj_Grenade", nullptr}})
            blow(name, part);
    if (!loose_old && vm.me_state) {  // and those who fell, part by part
        size_t cursor = 0;
        while (auto* pawn = w.next_actor_of_class(w.pawn_class(), &cursor)) {
            auto* mesh = w.get_object(pawn, w.prop_of(pawn, "Mesh3p") ? "Mesh3p" : "Mesh");
            auto* parts = mesh && w.get_bool(pawn, "bCollideActors") && w.get_bool(mesh, "CollideActors") && !w.get_bool(mesh, "bIgnoreRadialImpulse") ? fallen(vm, mesh) : nullptr;
            if (parts) parts->blast(origin, wide, much, fades, speed);
        }
    }
    if (!owner || !w.get_bool(self, "bCauseFracture")) return;
    auto* fractured = w.linker().find_class("Engine.FracturedStaticMeshActor");
    if (!fractured) return;
    const float radius = w.get_float(self, "ImpulseRadius");
    const float strength = w.get_float(self, "ImpulseStrength");
    if (!(radius > 0.f)) return;
    for (auto* actor : overlapping_actors(w, owner, fractured, radius, &origin, false)) {
        w.event_parms(actor, "BreakOffPartsInRadius", [&](Function* fn, uint8_t* parms) {
            for (const Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                if (p->pk == PropKind::Struct && p->size() == sizeof origin)
                    std::memcpy(parms + p->offset, &origin, sizeof origin);
                if (p->pk == PropKind::Float)
                    std::memcpy(parms + p->offset, p->name == names().make("Radius") ? &radius : &strength, sizeof radius);
                if (p->pk == PropKind::Bool) bool_set(p, parms + p->offset, true);
            }
        });
    }
}

// URB_BodyInstance::EnableBoneSpring (SUB_824F4B18): stores the linear/angular
// spring flags; the PhysX spring joint to the supplied target is not created.
void n_EnableBoneSpring(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool linear = vm.get_bool(f);
    bool angular = vm.get_bool(f);
    uint8_t target[64] = {0};
    Property* target_prop = nullptr;
    (void)vm.get_ref(f, target, &target_prop);
    vm.finish(f);
    (void)r;
    if (!self || !self->props) return;
    set_bool_on(self, "bEnableBoneSpringLinear", linear);
    set_bool_on(self, "bEnableBoneSpringAngular", angular);
    log_once(vm, "Engine.RB_BodyInstance.EnableBoneSpring",
             "the spring flags are written; the PhysX bone-spring joint to the target matrix is not "
             "created");
}

void n_UILabelSetValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string text = vm.get_str(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        Property* p = class_prop(self, "DataSource");
        if (p && p->pk == PropKind::Struct && p->ref) {
            if (Property* m = static_cast<Struct*>(p->ref)->find_prop(names().make("MarkupString"))) {
                if (m->pk == PropKind::Str)
                    str_set(*reinterpret_cast<ScriptArray*>(self->props + p->offset + m->offset), text);
            }
        }
    }
    log_once(vm, "Engine.UILabel.SetValue",
             "the text is stored in the label's data-store binding; no UI renders and no data store "
             "resolves it");
}

// ATerrain::execGetLayerAlpha (SUB_824EFEB0): one alpha per terrain layer —
// the layer's alpha map sampled at Loc (ATerrain::Alpha: the byte at the
// clamped heightmap vertex divided by 255, 0 when the layer's AlphaMapIndex
// is INDEX_NONE). The alpha maps are the cooked export's native tail
// (ATerrain::Serialize writes them after Heights/InfoData), read on demand.
int32_t nearest_terrain_vertex(float coordinate, int32_t vertex_count) {
    // Clamp before converting so even invalid or extremely distant inputs
    // stay in the integer domain. UE3 appRound rounds half up.
    if (!(coordinate > 0.f)) return 0;
    const int32_t last = vertex_count - 1;
    return coordinate >= float(last) ? last : ue_round(coordinate);
}

void n_GetLayerAlpha(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    ScriptArray tmp{};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp), &out_prop);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    // The Layers array and each layer's AlphaMapIndex.
    Property* layers_prop = self && self->cls ? self->cls->find_prop(names().make("Layers")) : nullptr;
    ScriptArray* layers = layers_prop && layers_prop->pk == PropKind::Array && self && self->props
                              ? reinterpret_cast<ScriptArray*>(self->props + layers_prop->offset)
                              : nullptr;
    Property* layers_inner = layers_prop ? prop_inner(layers_prop) : nullptr;
    Struct* layer_struct = layers_inner && layers_inner->ref ? static_cast<Struct*>(layers_inner->ref) : nullptr;
    Property* ami = layer_struct ? layer_struct->find_prop(names().make("AlphaMapIndex")) : nullptr;
    const bool have_ami = ami && ami->pk == PropKind::Int && ami->elem_size == 4 && layers_inner;
    const int32_t layers_n = layers ? layers->num : 0;
    const int32_t les = layers_inner ? layers_inner->elem_size : 0;
    // The cooked alpha maps from this export's native tail.
    const auto* alpha = terrain_alpha_maps(self);
    if (self && !alpha && (!self->package || !self->package->released()))
        log_once(vm, "Engine.Terrain.GetLayerAlpha",
                 "this terrain export has no readable cooked alpha-map tail, so every layer "
                 "reports alpha 0, as ATerrain::Alpha returns without an alpha map");
    int32_t gx = 0, gy = 0;
    if (alpha) {
        const Vec3 origin = w.get_vec(self, "Location");
        const Vec3 pivot = w.get_vec(self, "PrePivot");
        const Rot3 rotation = w.get_rot(self, "Rotation");
        const Vec3 scale3d = w.get_vec(self, "DrawScale3D");
        const float scale = w.get_float(self, "DrawScale");
        const float sx = scale * scale3d.x;
        const float sy = scale * scale3d.y;
        const Vec3 delta{loc.x - origin.x, loc.y - origin.y, loc.z - origin.z};
        float x[3], y[3], z[3];
        rot_axes(rotation.pitch, rotation.yaw, rotation.roll, x, y, z);
        const float rotated_x = delta.x * x[0] + delta.y * x[1] + delta.z * x[2];
        const float rotated_y = delta.x * y[0] + delta.y * y[1] + delta.z * y[2];
        const float local_x = sx != 0.f ? rotated_x / sx + pivot.x : 0.f;
        const float local_y = sy != 0.f ? rotated_y / sy + pivot.y : 0.f;
        gx = nearest_terrain_vertex(local_x, alpha->num_vertices_x);
        gy = nearest_terrain_vertex(local_y, alpha->num_vertices_y);
    }
    if (out && out_prop && out_prop->pk == PropKind::Array) {
        Property* einner = prop_inner(out_prop);
        if (einner && einner->pk == PropKind::Float && einner->elem_size == 4) {
            auto* arr = reinterpret_cast<ScriptArray*>(out);
            array_resize(*arr, layers_n, 4);
            for (int32_t i = 0; i < layers_n; ++i) {
                float value = 0.f;
                if (have_ami && alpha && layers && layers->data && ami) {
                    int32_t idx = -1;
                    std::memcpy(&idx, static_cast<uint8_t*>(layers->data) + size_t(i) * size_t(les) +
                                         size_t(ami->offset), 4);
                    if (idx >= 0 && idx < int32_t(alpha->maps.size()))
                        value = float(alpha->maps[size_t(idx)][size_t(gy) * size_t(alpha->num_vertices_x) +
                                                              size_t(gx)]) / 255.f;
                }
                std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(i) * 4, &value, 4);
            }
        }
    }
    // get_ref deep-copies a non-empty out array into tmp; free that copy.
    array_free(tmp);

}

// UPrimitiveComponent render-flag natives: plain properties; no renderer or
// deferred reattach exists.
void n_SetCullDistance(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float d = vm.get_float(f);
    vm.finish(f);
    (void)r;
    if (!self || !self->props) return;
    if (Property* p = class_prop(self, "CachedMaxDrawDistance")) {
        if (p->pk == PropKind::Float) {
            float cur = 0.f;
            std::memcpy(&cur, self->props + p->offset, 4);
            if (cur != d) std::memcpy(self->props + p->offset, &d, 4);
        }
    }
    log_once(vm, "Engine.PrimitiveComponent.SetCullDistance",
             "CachedMaxDrawDistance is written; the deferred reattach and bounds update are not "
             "simulated");
}

void n_SetRBAngularVelocity(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 velocity{};
    vm.get_struct(f, &velocity, sizeof velocity);
    bool add = vm.get_bool(f);
    if (!vm.last_parm_given()) add = false;
    vm.finish(f);
    // Radians a second. An actor without a physics body has nothing to turn.
    change_speed(vm, f, self, &MeRigidBodies::Body::angular, velocity, add);
}

// These move the non-simulated rigid body, not the component or actor.
// Cooked breakable ApplyCheckpointRecord also restores the actor transform
// with SetLocation/SetRotation once the rigid-body calls have finished.
void n_ResolveRBState(Vm& vm, Frame& f, Object*, uint8_t*) {
    // The cooked caller has already set Physics. AMR has no separate rigid
    // body state to reconcile with that mode.
    vm.finish(f);
}

void n_ResetInput(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    auto* player = vm.world->local_player();
    if (player && player->player_input() == self) {
        // UPlayerInput::ResetInput (0x00c1aee0) first releases every pressed
        // key, so StopCrouch and the like still reach the script.
        if (vm.me_state && vm.me_state->input) vm.me_state->input->flush(*vm.world, player->controller());
        player->release_live_keys();
        player->begin_frame();
    }
    auto* p = vm.world->prop_of(self, "PressedKeys");
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (inner && inner->pk == PropKind::Name)
        array_resize(*reinterpret_cast<ScriptArray*>(self->props + p->offset), 0, sizeof(Name));
}

void n_SetRBPosition(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 position{};
    vm.get_struct(f, &position, sizeof position);
    (void)vm.get_name(f);
    vm.finish(f);
    if (vm.me_state) vm.me_state->rigid_bodies.place(W(vm, f), self, &position, nullptr);
}
void n_SetRBRotation(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Rot3 rotation{};
    vm.get_struct(f, &rotation, sizeof rotation);
    (void)vm.get_name(f);
    vm.finish(f);
    if (vm.me_state) vm.me_state->rigid_bodies.place(W(vm, f), self, nullptr, &rotation);
}

void n_SetIgnoreOwnerHidden(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool v = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    set_bool_on(self, "bIgnoreOwnerHidden", v);
    log_once(vm, "Engine.PrimitiveComponent.SetIgnoreOwnerHidden",
             "no component scene exists; bIgnoreOwnerHidden is written and no deferred reattach happens");
}
// UFluidSurfaceComponent::ApplyForce: the fluid simulation is not implemented.
void n_FluidApplyForce(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 pos{};
    vm.get_struct(f, &pos, sizeof pos);
    float strength = vm.get_float(f);
    float radius = vm.get_float(f);
    bool impulse = vm.get_bool(f);
    if (!vm.last_parm_given()) impulse = false;
    vm.finish(f);
    (void)r;
    (void)pos;
    (void)strength;
    (void)radius;
    (void)impulse;
    log_once(vm, "Engine.FluidSurfaceComponent.ApplyForce",
             "the fluid surface simulation is not implemented; the force is dropped");
}

// APawn::MAT_BeginAnimControl / MAT_FinishAnimControl: the InterpGroupList
// membership. The slot weights, root motion and anim-set updates of the
// matinee control are not simulated.
void n_MAT_BeginAnimControl(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* group = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (group) array_add(self, "InterpGroupList", group);
    log_once(vm, "Engine.Pawn.MAT_BeginAnimControl",
             "matinee anim control (slot weights, root motion, anim sets) is not simulated; the group "
             "is added to InterpGroupList");
}
void n_MAT_FinishAnimControl(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* group = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (group) array_remove(self, "InterpGroupList", group);
    log_once(vm, "Engine.Pawn.MAT_FinishAnimControl",
             "matinee anim control (slot weights, root motion, anim sets) is not simulated; the group "
             "is removed from InterpGroupList");
}

// APawn::MAT_SetMorphWeight: the morph node's weight on the mesh. Meshes are
// not loaded, so no morph node exists.
void n_MAT_SetMorphWeight(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Name node = vm.get_name(f);
    float weight = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)node;
    (void)weight;
    log_once(vm, "Engine.Pawn.MAT_SetMorphWeight",
             "morph target nodes need the mesh, which is not loaded; the weight is dropped");
}

// APlayerController::ForceSingleNetUpdateFor: a network replication request.
void n_ForceSingleNetUpdateFor(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* target = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)target;
    log_once(vm, "Engine.PlayerController.ForceSingleNetUpdateFor",
             "no network driver exists; the forced update is dropped");
}

// UEngine::GetMediumFont: the engine's font. Font assets are not loaded.
void n_GetMediumFont(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.Engine.GetMediumFont", "font assets are not loaded; returning None");
    if (r) put_object(r, nullptr);
}

// UParticleSystemComponent::SetVectorParameter / SetColorParameter.
void n_SetVectorParameter(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name pname = vm.get_name(f);
    Vec3 v{};
    vm.get_struct(f, &v, sizeof v);
    vm.finish(f);
    (void)r;
    psc_set_param(self, pname, 2, reinterpret_cast<const uint8_t*>(&v));
    log_once(vm, "Engine.ParticleSystemComponent.SetVectorParameter",
             "the parameter is stored in InstanceParameters; emitter instances are not simulated");
}
void n_SetColorParameter(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name pname = vm.get_name(f);
    uint8_t c[4] = {0, 0, 0, 0};
    vm.get_struct(f, c, 4);
    vm.finish(f);
    (void)r;
    psc_set_param(self, pname, 3, c);
    log_once(vm, "Engine.ParticleSystemComponent.SetColorParameter",
             "the parameter is stored in InstanceParameters; emitter instances are not simulated");
}

// UE3 UnStaticMesh.cpp, UStaticMeshComponent::CanBecomeDynamic. The
// predicate has no side effects; MakeDynamic is a separate script call.
void n_CanBecomeDynamic(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& world = W(vm, f);
    auto* mesh = world.get_object(self, "StaticMesh");
    const bool admits = mesh && world.get_bool(mesh, "bCanBecomeDynamic") &&
        !world.get_bool(self, "bNeverBecomeDynamic") && world.get_bool(self, "BlockRigidBody") &&
        !world.get_bool(self, "bDisableAllRigidBody");
    if (result) put_bool(result, admits);
}

// APortalTeleporter::TransformVectorDir / TransformHitLocation: without a
// sister portal (or a scene-capture portal component) the input is returned
// unchanged, exactly as the engine does; with both, the source->sister
// rotation/translation is applied (the hit location with the X mirror).
[[maybe_unused]] void n_TransformVectorDir(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 v{};
    vm.get_struct(f, &v, sizeof v);
    vm.finish(f);
    World& w = W(vm, f);
    Object* sister = obj_ref(w, self, "SisterPortal");
    Object* capture = obj_ref(w, self, "SceneCapture");
    if (!sister || !capture) {
        log_once(vm, "Engine.PortalTeleporter.TransformVectorDir",
                 "no sister portal with a scene-capture component is linked; the vector is returned "
                 "unchanged");
        if (r) put_vec(r, v);
        return;
    }
    const Rot3 sr = w.get_rot(self, "Rotation");
    const Rot3 dr = w.get_rot(sister, "Rotation");
    float sx[3], sy[3], sz[3], dx[3], dy[3], dz[3];
    rot_axes(sr.pitch, sr.yaw, sr.roll, sx, sy, sz);
    rot_axes(dr.pitch, dr.yaw, dr.roll, dx, dy, dz);
    const Vec3 local{vec_dot(Vec3{sx[0], sx[1], sx[2]}, v), vec_dot(Vec3{sy[0], sy[1], sy[2]}, v),
                     vec_dot(Vec3{sz[0], sz[1], sz[2]}, v)};
    const Vec3 out{local.x * dx[0] + local.y * dy[0] + local.z * dz[0],
                   local.x * dx[1] + local.y * dy[1] + local.z * dz[1],
                   local.x * dx[2] + local.y * dy[2] + local.z * dz[2]};
    if (r) put_vec(r, out);
}
[[maybe_unused]] void n_TransformHitLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 hit{};
    vm.get_struct(f, &hit, sizeof hit);
    vm.finish(f);
    World& w = W(vm, f);
    Object* sister = obj_ref(w, self, "SisterPortal");
    Object* capture = obj_ref(w, self, "SceneCapture");
    if (!sister || !capture) {
        log_once(vm, "Engine.PortalTeleporter.TransformHitLocation",
                 "no sister portal with a scene-capture component is linked; the location is returned "
                 "unchanged");
        if (r) put_vec(r, hit);
        return;
    }
    const Rot3 sr = w.get_rot(self, "Rotation");
    const Rot3 dr = w.get_rot(sister, "Rotation");
    float sx[3], sy[3], sz[3], dx[3], dy[3], dz[3];
    rot_axes(sr.pitch, sr.yaw, sr.roll, sx, sy, sz);
    rot_axes(dr.pitch, dr.yaw, dr.roll, dx, dy, dz);
    const Vec3 d = vec_sub(hit, w.get_vec(self, "Location"));
    Vec3 local{vec_dot(Vec3{sx[0], sx[1], sx[2]}, d), vec_dot(Vec3{sy[0], sy[1], sy[2]}, d),
               vec_dot(Vec3{sz[0], sz[1], sz[2]}, d)};
    local.x *= -1.f;
    const Vec3 out = vec_add(w.get_vec(sister, "Location"),
                             Vec3{local.x * dx[0] + local.y * dy[0] + local.z * dz[0],
                                  local.x * dx[1] + local.y * dy[1] + local.z * dz[1],
                                  local.x * dx[2] + local.y * dy[2] + local.z * dz[2]});
    if (r) put_vec(r, out);
}

#define NATIVE_CASE(path, fn) {path, fn}

}  // namespace

// 011c32e0 tests bit 7 and bits 1/2 or a clear bit 0 at descriptor +60.
// Reflected bools need not share the retail x86 storage layout.
bool me_level_on_its_way(World& w, Object* level) {
    return level && w.get_bool(level, "bShouldBeLoaded") &&
           (w.get_bool(level, "bHasLoadRequestPending") || w.get_bool(level, "bHasUnloadRequestPending") ||
            !w.get_bool(level, "bIsVisible"));
}
bool me_loading_level(World& w) {
    bool loading = false;
    if (auto* levels = object_array(w.world_info(), "StreamingLevels")) {
        for (int i = 0; i < levels->num && !loading; ++i) {
            loading = me_level_on_its_way(w, object_array_at(*levels, i));
        }
    }
    if (auto* stream = streaming_instance(); stream && !loading) {
        const auto& state = stream->state();
        for (const auto& level : state.levels()) {
            if (!level.failed && (level.pending || (state.wants_loaded(level.name) && !level.loaded) ||
                                  (state.wants_visible(level.name) && !level.visible))) {
                loading = true;
                break;
            }
        }
    }
    return loading;
}

bool actor_is_player_owned(World& w, Object* actor) {
    if (!actor) return false;
    Class* ctrl = w.linker().find_class("Engine.Controller");
    if (!ctrl) return false;

    // AController overrides IsPlayerOwned directly. For other actors the
    // top owner's GetAController determines who owns the event instigator.
    Object* controller = actor;
    if (!actor->is_a(ctrl)) {
        Object* top = actor;
        for (int depth = 0; ; ++depth) {
            Object* owner = w.get_object(top, "Owner");
            if (!owner) break;
            if (depth == 64) return false;
            top = owner;
        }
        if (top->is_a(ctrl)) {
            controller = top;
        } else {
            auto* pawn = w.pawn_class();
            if (!pawn || !top->is_a(pawn)) return false;
            controller = w.get_object(top, "Controller");
            if (!controller || !controller->is_a(ctrl)) return false;
        }
    }
    // PC 0x011f0180: TdAIController::IsPlayerOwner is always false.
    // Its Player property refers to the bot's target, not its owner.
    auto* ai = w.linker().find_class("TdGame.TdAIController");
    return !(ai && controller->is_a(ai)) && w.get_bool(controller, "bIsPlayer");
}

bool actor_find_spot(World& world, Object* actor, Vec3 extent, Vec3& destination) {
    return find_destination_spot(world, actor, extent, destination);
}

bool actor_test_spot(World& world, Object* actor, Vec3& destination) {
    auto adjusted = destination;
    if ((world.get_bool(actor, "bCollideWorld") ||
         (world.get_bool(actor, "bCollideWhenPlacing") && world.get_byte(world.world_info(), "NetMode") != 3)) &&
        !find_destination_spot(world, actor, actor_shape(world, actor).half_extent, adjusted))
        return false;
    // A test placement performs no EncroachingOn or touch callbacks.
    destination = adjusted;
    return true;
}

void skeletal_detach_socket_child(World& world, Object* parent, Object* child) {
    if (!child) return;
    std::unordered_set<Object*> visited;
    for (auto* mesh = parent; mesh && visited.insert(mesh).second;
         mesh = obj_ref(world, mesh, "ParentAnimComponent")) {
        const auto children = skeletal_children(mesh);
        if (std::find(children.begin(), children.end(), child) == children.end()) continue;
        conditional_detach_component(world, child);
        remove_skeletal_attachment(mesh, child);
        if (child->is_a(world.linker().find_class("Engine.SkeletalMeshComponent")))
            world.set_skeletal_attachment(child, nullptr);
    }
}

void detach_registered_component(World& world, Object* owner, Object* component) {
    if (component && array_remove(owner, "Components", component))
        conditional_detach_component(world, component);
}

void tick_camera_anims(World& world, Object* camera, float dt) {
    recycle_finished_camera_anims(world, camera, dt);
}

void for_each_emitter_instance_slot(
    Object* component, const std::function<void(int32_t, uint32_t, int32_t)>& kill) {
    Property* p = component && component->props ? class_prop(component, "EmitterInstances") : nullptr;
    if (!p || p->pk != PropKind::Array) return;
    Property* inner = prop_inner(p);
    const int32_t size = inner ? inner->elem_size : 0;
    if (size != int32_t(sizeof(uint32_t))) return;
    const auto* slots = reinterpret_cast<const ScriptArray*>(component->props + p->offset);
    for (int32_t i = 0; i < slots->num; ++i) {
        uint32_t instance = 0;
        std::memcpy(&instance, static_cast<const uint8_t*>(slots->data) + size_t(i) * size,
                    sizeof instance);
        if (instance) kill(i, instance, 0);
    }
}

ForceTranslucencyProxy force_translucency_proxy(bool enabled, float current, float target, float duration) {
    ForceTranslucencyProxy proxy{0.f, current, target, true};
    if (enabled) {
        if (duration > 0.0001f) proxy.rate = (target - current) / duration;
        else proxy.current = target;
    } else if (current < 0.9999f && duration > 0.0001f) {
        proxy.rate = (target - current) / duration;
    } else {
        proxy.current = 1.f;
        proxy.fade = false;
    }
    return proxy;
}

bool primitive_enable_force_translucency(World& w, Object* component, bool enabled, float alpha, float duration,
                                         int32_t sort_priority, bool camera) {
    if (!component || !w.prop_of(component, "bForceTranslucency")) return false;
    // Retail 0x823FC200 refuses a request equal to the current state or a
    // component without an attached owner, keeping its parameters. The host
    // does not maintain bAttached on spawned actors' components, so the owner
    // test is Owner alone.
    if (w.get_bool(component, "bForceTranslucency") == enabled || !w.get_object(component, "Owner")) return false;
    const float target = enabled ? alpha : 1.f;
    w.set_bool(component, "bForceTranslucency", enabled);
    w.set_bool(component, "bCameraForceTranslucency", camera && enabled);
    w.set_float(component, "ForceTranslucencyTargetAlpha", target);
    w.set_float(component, "ForceTranslucencyBlendTime", duration);
    if (enabled) set_int_on(component, "TranslucencySortPriority", sort_priority);
    // The proxy recreation (0x823F90E8) derives the signed rate from the live
    // alpha. The host has no scene proxy; it keeps the rate in
    // ForceTranslucencyBlendSpeed, which no cooked script reads.
    const auto proxy = force_translucency_proxy(enabled, w.get_float(component, "ForceTranslucencyAlpha"), target,
                                                duration);
    w.set_float(component, "ForceTranslucencyAlpha", proxy.current);
    w.set_float(component, "ForceTranslucencyBlendSpeed", proxy.rate);
    w.note_once("EnableForceTranslucency: host records component state without a translucency renderer");
    return true;
}

bool actor_animation_far_move(World& w, Object* actor, Vec3 destination) {
    return far_move_actor(w, actor, destination, true, false);
}

// Component LineCheck, before Actor.Trace's script-only override and
// fallback rules. ALC retains the primitive/triangle and component rather
// than pointers into the package. Decode just the producing body or section.
Object* component_hit_physical_material(World& world, CollisionHit& hit) {
    if (world.linker().profile() == GameProfile::MirrorsEdge) {
        me_hit_materials(world, hit);
        if (hit.producer_phys_material) return hit.producer_phys_material;
        return hit.material_interface ? render_physical_material(world, hit.material_interface) : nullptr;
    }
    if (!hit.producer_phys_material && !hit.material_interface && hit.component) {
        auto* mesh = obj_ref(world, hit.component, "StaticMesh");
        if (mesh && (hit.source == CollisionSource::Convex || hit.source == CollisionSource::Box ||
                     hit.source == CollisionSource::Sphere)) {
            // 00DBB10A: simple collision publishes BodySetup.PhysMaterial.
            auto* body = static_mesh_trace_body(world.linker(), mesh);
            if (!body) body = world.linker().find_export_child(mesh, names().make("RB_BodySetup"));
            hit.producer_phys_material = obj_ref(world, body, "PhysMaterial");
        } else if (mesh && hit.source == CollisionSource::StaticMesh) {
            const int section = static_mesh_trace_section(mesh, hit.mesh_triangle);
            if (section >= 0) {
                const auto* slots = object_array(hit.component, "Materials");
                if (slots && section < slots->num) hit.material_interface = object_array_at(*slots, section);
                if (!hit.material_interface)
                    hit.material_interface = static_mesh_trace_slot(world.linker(), mesh, size_t(section));
            }
        }
    }
    if (hit.producer_phys_material) return hit.producer_phys_material;
    return hit.material_interface ? render_physical_material(world, hit.material_interface) : nullptr;
}

Object* material_without_instances(World& w, Object* material) { return concrete_trace_material(w, material); }

Object* mesh_first_material(World& w, Object* component, const CollisionHit& hit) {
    const auto* slots = object_array(component, "Materials");
    auto* own = slots && slots->num > 0 ? object_array_at(*slots, 0) : nullptr;
    auto* mesh = own ? nullptr : obj_ref(w, component, "StaticMesh");
    if (!mesh) return own;
    if (component == hit.component) if (const auto* list = hit_materials(w, hit)) return element_material(w, component, *list, 0);
    return static_mesh_first_material(w.linker(), mesh);
}

bool actor_checked_far_move(World& w, Object* actor, Vec3 destination) {
    return far_move_actor(w, actor, destination, false, false);
}

bool pawn_revert_slide_move(World& w, Object* pawn, Vec3 start) {
    return actor_checked_far_move(w, pawn, start);
}

void pawn_set_slide_base(World& w, Object* pawn, Object* base, Vec3 floor) {
    set_pawn_floor(w, pawn, floor);
    set_actor_base(w, pawn, base, nullptr, Name{}, true);
}

bool actor_set_physics(World& w, Object* actor, uint8_t physics) {
    return actor_set_physics(w,actor,physics,nullptr,{0,0,1});
}

bool actor_set_physics(World& w, Object* actor, uint8_t physics, Object* floor_actor, Vec3 floor_normal) {
    if (!actor || !w.is_live(actor)) return false;
    if (w.linker().profile() == GameProfile::MirrorsEdge && actor->is_a(w.linker().find_class("TdGame.TdPawn"))) {
        // 012334D0: the pawn of the man in the helicopter never gets any physics.
        if (physics && actor->is_a(w.linker().find_class("TdGame.TdBotPawnNoPhysics"))) physics = PHYS_None;
        // 012B0CA0 applies these effects even when the base setter returns early.
        if (physics != PHYS_Walking) w.clear_timer(actor, names().make("SlideOffLedge"), actor);
        else if (get_byte(w, actor, "Physics", 0) != PHYS_Walking) {
            float radius, height;
            bounding_cylinder(w, actor, &radius, &height);
            w.set_float(actor, "NewFloorSmooth", w.get_vec(actor, "Location").z-height-2.f);
        }
        const auto previous = get_byte(w, actor, "Physics", 0);
        if (previous != physics) {
            if (previous == 12 || previous == 13) w.set_bool(actor, "bIsWallWalking", false);
            if (physics == PHYS_Falling) w.set_float(actor, "EnterFallingHeight", w.get_vec(actor, "Location").z);
        }
        w.set_byte(actor, "AnimLockRefCount", 0);
    }
    const uint8_t left = get_byte(w, actor, "Physics", 0);
    if (left == physics) return false;
    set_byte(w, actor, "Physics", physics);
    if (left == 10 && w.vm().me_state && !loose_old) w.vm().me_state->rigid_bodies.remove(actor);
    if (w.vm().me_state) me_note_physics_gap(w, actor, physics);
    if (w.linker().profile() == GameProfile::MirrorsEdge && actor->is_a(w.pawn_class()) &&
        !w.get_bool(actor, "bLockBase")) {
        // SetPhysics (0x00efa9e0): a movement that stands on nothing leaves its base, whatever floor was given.
        const bool stands = physics == PHYS_None || physics == PHYS_Walking || physics == 5 || physics == 8;
        if (stands && !floor_actor) pawn_find_base(w, actor);
        else if (w.get_object(actor, "Base") != (stands ? floor_actor : nullptr))
            pawn_set_slide_base(w, actor, stands ? floor_actor : nullptr, stands ? floor_normal : Vec3{0, 0, 1});
    }
    if (physics == PHYS_Slide && w.get_object(actor, "Base")) {
        w.set_vec(actor, "Floor", {0.f, 0.f, 1.f});
        set_actor_base(w, actor, nullptr, nullptr, Name{}, true);
    }
    // Shared setter's vector clear only runs on a transition to None or Rotating.
    if ((physics == 0 || physics == 5) && (retail_extent_enabled() ||
        (w.linker().profile() == GameProfile::MirrorsEdge && actor->is_a(w.linker().find_class("TdGame.TdPawn"))))) {
        w.set_vec(actor, "Velocity", {});
        w.set_vec(actor, "Acceleration", {});
    }
    if (Object* volume = get_obj_ref(w, actor, "PhysicsVolume"))
        w.event(volume, "PhysicsChangedFor", fill_first_object_parm, &actor);
    // The end of 0x00efa9e0: the body is set free and wakes (0x00d42a30), also one without any speed.
    if (physics == 10 && w.vm().me_state && !loose_old && w.linker().profile() == GameProfile::MirrorsEdge && w.is_live(actor) &&
        get_byte(w, actor, "Physics", 0) == 10) {
        // A grenade and a dropped weapon get their speed next, and wake with it.
        auto& bodies = w.vm().me_state->rigid_bodies;
        auto* component = bodies.moves(w, actor) && !bodies.drives(w, actor) ? w.get_object(actor, "CollisionComponent") : nullptr;
        if (component && bodies.of(w, component)) bodies.wake(component);
    }
    return true;
}
NativeFn alice_camera_project_native() { return n_AliceCameraProject; }

void set_mesh_material(World& world, Object* component, int32_t slot, Object* material) {
    auto* overrides = object_array(component, "Materials");
    if (!overrides || slot < 0 || slot == INT32_MAX) return;
    if (slot < overrides->num && object_array_at(*overrides, slot) == material) return;
    if (slot >= overrides->num) array_resize(*overrides, slot + 1, sizeof(Object*));
    static_cast<Object**>(overrides->data)[slot] = material;
    note_reference(component, material);
    world.set_bool(component, "bNeedsReattach", true);
    // Skeletal meshes read the array when they draw. The picture of a level was made before.
    if (auto* state = world.vm().me_state; state && component->package && component->is_a(world.linker().find_class("Engine.StaticMeshComponent")))
        state->material_params.wear(component, component->package->name() + '|' + component->path() + '|' + std::to_string(slot),
                                    material ? material->path() : "None");
}

float actor_gravity_z(World& world, Object* actor) {
    auto* info = world.world_info();
    auto* volume = world.get_object(actor, "PhysicsVolume");
    float gravity;
    if (volume && volume->is_a(world.linker().find_class("Engine.GravityVolume"))) {
        gravity = world.get_float(volume, "GravityZ");
    } else {
        gravity = world.get_float(info, "WorldGravityZ");
        if (gravity == 0.f) {
            gravity = world.get_float(info, "GlobalGravityZ");
            if (gravity == 0.f) gravity = world.get_float(info, "DefaultGravityZ");
            world.set_float(info, "WorldGravityZ", gravity);
        }
    }
    constexpr uint8_t rigid_body = 10;
    if (world.get_byte(actor, "Physics") == rigid_body)
        gravity *= world.get_float(info, "RBPhysicsGravityScaling");
    return gravity;
}

void initialize_original_materials(World& world, Object* component) {
    if (auto* snapshot = object_array(component, "OriginalMaterials"); snapshot && snapshot->num == 0)
        snapshot_skeletal_materials(world, component, false);
}

void set_material_scalar_start_time(World& world, Object* instance, Name parameter, float offset) {
    if (!instance || !instance->is_a(world.linker().find_class("Engine.MaterialInstanceTimeVarying"))) return;
    const Property* array_prop = class_prop(instance, "ScalarParameterValues");
    const auto* inner = prop_inner(array_prop);
    const auto* type = prop_struct_type(inner);
    if (!array_prop || array_prop->pk != PropKind::Array || !instance->props || !type) return;
    auto* array = reinterpret_cast<ScriptArray*>(instance->props + array_prop->offset);
    const auto* name = type->find_prop(names().make("ParameterName"));
    const auto* time = type->find_prop(names().make("StartTime"));
    if (!name || !time) return;
    const size_t stride = prop_element_stride(inner);
    int32_t index = 0;
    for (; index < array->num; ++index) {
        Name current;
        std::memcpy(&current, static_cast<const uint8_t*>(array->data) + size_t(index) * stride + name->offset,
                    sizeof current);
        if (current == parameter) break;
    }
    if (index == array->num) {
        array_resize(*array, index + 1, int32_t(stride));
        auto* added = static_cast<uint8_t*>(array->data) + size_t(index) * stride;
        std::memcpy(added + name->offset, &parameter, sizeof parameter);
        if (const auto* cycle = type->find_prop(names().make("CycleTime"))) {
            const float one_second = 1.f;
            std::memcpy(added + cycle->offset, &one_second, sizeof one_second);
        }
    }
    const float start = float(world.time()) + offset;
    std::memcpy(static_cast<uint8_t*>(array->data) + size_t(index) * stride + time->offset, &start, sizeof start);
}

void activate_particle_component(Object* component, Object* particle) {
    particle_set_template(component, particle);
    particle_activate(component, false);
}

void activate_particle_component(World& world, Object* component, Object* particle) {
    ParticleLife* life = world.particle_life();
    if (!life || !life->owns(component)) {
        activate_particle_component(component, particle);
        return;
    }
    Object* owner = world.get_object(component, "Owner");
    if (owner && world.get_bool(component, "bAttached")) life->attached(component, owner);
    life->set_template(component, particle);
    life->activate(component, false);
}

void particle_legacy_activate(Object* component, bool just_attached) {
    particle_activate(component, just_attached);
}
void particle_legacy_deactivate(Object* component) { particle_deactivate(component); }
void particle_legacy_set_template(Object* component, Object* system) {
    particle_set_template(component, system);
}

bool update_actor_base(World& w, Object* actor, Object* new_base) {
    auto* old_base = w.get_object(actor, "Base");
    if (old_base == new_base) return false;
    if (w.linker().profile() == GameProfile::MirrorsEdge) {
        if (w.get_bool(actor, "bLockBase")) return false;
        set_actor_base(w, actor, new_base, nullptr, Name{}, false);
        return true;
    }
    if (old_base) array_remove(old_base, "Attached", actor);
    w.set_object(actor, "Base", new_base);
    if (new_base) array_add(new_base, "Attached", actor);
    return true;
}

void register_checkpoint_natives(Vm& vm) {
    // Every scenario registers these, with or without storage. They stay out
    // of the script-audit native table.
    static const std::pair<const char*, NativeFn> table[] = {
        NATIVE_CASE("AliceGame.AlicePlayerController.GetGStoryMode", n_GetGStoryMode),
        NATIVE_CASE("AliceGame.AliceCheckpoint.GetAlicePlayerController", n_GetCheckpointPlayerController),
        NATIVE_CASE("AliceGame.AlicePawn.FarMoveSetLocation", n_FarMoveSetLocation),
        NATIVE_CASE("AliceGame.AliceGameInfo.HaveLastCheckpointFile", n_HaveLastCheckpointFile),
        NATIVE_CASE("Engine.PrimitiveComponent.SetActorCollision", n_ComponentSetActorCollision),
        NATIVE_CASE("Engine.PrimitiveComponent.SetTraceBlocking", n_ComponentSetTraceBlocking),
        NATIVE_CASE("Engine.KActor.ResolveRBState", n_ResolveRBState),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBPosition", n_SetRBPosition),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBRotation", n_SetRBRotation),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBAngularVelocity", n_SetRBAngularVelocity),
    };
    for (const auto& entry : table) vm.register_native(entry.first, entry.second);
}

void register_engine_actor_natives(Vm& vm, World& world) {
    const bool pc = vm.linker().profile() == GameProfile::MirrorsEdge;
    if (pc) {
        vm.register_native("TdGame.TdPawn.OkToInteract", n_OkToInteract);
        vm.register_native("TdGame.TdPlayerController.IsLoadingLevel", n_IsLoadingLevel);
        vm.register_native("Engine.Input.ResetInput", n_ResetInput);
        vm.register_native("Engine.UIRoot.GetCurrentUIController", n_GetCurrentUIController);
        vm.register_native("Engine.KActor.ResolveRBState", n_ResolveRBState);
        vm.register_native("Engine.Actor.SetHardAttach", n_SetHardAttach);
        vm.register_native("Engine.ParticleSystemComponent.ResetToDefaults", n_ParticleResetToDefaults);
        vm.register_native("Engine.CoverLink.AutoAdjustSlot", n_AutoAdjustSlot);
        vm.register_native("Engine.CoverLink.GetSlotMarker", n_GetSlotMarker);
        vm.register_native("Engine.LensFlareSource.SetTemplate", n_LensFlareSourceSetTemplate);
        vm.register_native("Engine.LensFlareComponent.SetIsActive", n_LensFlareSetIsActive);
        vm.register_native("Engine.LightEnvironmentComponent.SetEnabled", n_ComponentSetEnabled);
        vm.register_native("Engine.LightComponent.SetEnabled", n_ComponentSetEnabled);
        vm.register_native("Engine.LightComponent.SetLightProperties", n_LightSetProperties);
        vm.register_native("Engine.FogVolumeDensityComponent.SetEnabled", n_ComponentSetEnabled);
        vm.register_native("Engine.HeightFogComponent.SetEnabled", n_ComponentSetEnabled);  // 0x00fe1b90, the same
    } else {
        register_previous_ability_camera_natives(vm);
        register_weapon_melee_natives(vm);
        register_npc_projectile_natives(vm);
        register_clock_bomb_natives(vm);
        vm.register_native("AliceGame.AlicePlayerController.ShouldShowSkipUI", native_should_show_skip_ui);
    }

    if (vm.world != &world) vm.log().push_back("engine natives bound to a different World than the Vm");
    struct Entry {
        const char* path;
        NativeFn fn;
    };
    static const Entry table[] = {
        NATIVE_CASE("Engine.FractureManager.CreateFSMParts", n_CreateFSMParts),
        NATIVE_CASE("Engine.Actor.SetLocation", n_SetLocation),
        NATIVE_CASE("Engine.Actor.SetLocationNoCheck", n_SetLocationNoCheck),
        NATIVE_CASE("Engine.StaticMeshComponent.CanBecomeDynamic", n_CanBecomeDynamic),
        NATIVE_CASE("Engine.Actor.SetRotation", n_SetRotation),
        NATIVE_CASE("Engine.PortalTeleporter.TransformVectorDir", n_TransformPortalDirection),
        NATIVE_CASE("Engine.PortalTeleporter.TransformHitLocation", n_TransformPortalHit),
        NATIVE_CASE("Engine.Actor.Move", n_Move),
        NATIVE_CASE("Engine.Actor.SetPhysics", n_SetPhysics),
        NATIVE_CASE("Engine.Actor.GetGravityZ", n_GetGravityZ),
        NATIVE_CASE("Engine.Actor.SetHidden", n_SetHidden),
        NATIVE_CASE("Engine.Actor.SetOwner", n_SetOwner),
        NATIVE_CASE("Engine.Actor.SetCollision", n_SetCollision),
        NATIVE_CASE("Engine.Actor.SetCollisionSize", n_SetCollisionSize),
        NATIVE_CASE("Engine.Actor.FindSpot", n_FindSpot),
        NATIVE_CASE("Engine.Actor.SetCollisionType", n_SetCollisionType),
        NATIVE_CASE("Engine.Actor.SetTickIsDisabled", n_SetTickIsDisabled),
        NATIVE_CASE("Engine.Actor.SetBase", n_SetBase),
        NATIVE_CASE("Engine.Actor.SetDrawScale", n_SetDrawScale),
        NATIVE_CASE("Engine.Actor.SetDrawScale3D", n_SetDrawScale3D),
        NATIVE_CASE("Engine.Actor.IsInPersistentLevel", n_IsInPersistentLevel),
        NATIVE_CASE("Engine.Actor.AllActors", n_AllActors),
        NATIVE_CASE("Engine.Actor.DynamicActors", n_DynamicActors),
        NATIVE_CASE("Engine.Actor.TouchingActors", n_TouchingActors),
        NATIVE_CASE("Engine.Actor.OverlappingActors", n_OverlappingActors),
        NATIVE_CASE("Engine.Actor.CollidingActors", n_CollidingActors),
        NATIVE_CASE("Engine.Actor.VisibleCollidingActors", n_VisibleCollidingActors),
        NATIVE_CASE("Engine.WorldInfo.GetLocalPlayerPawn", n_GetLocalPlayerPawn),
        NATIVE_CASE("Engine.Pawn.IsValidEnemyTargetFor", n_IsValidEnemyTargetFor),
        NATIVE_CASE("Engine.Pawn.IsAliveAndWell", n_IsAliveAndWell),
        NATIVE_CASE("Engine.WorldInfo.AllControllers", n_AllControllers),
        NATIVE_CASE("Engine.WorldInfo.AllNavigationPoints", n_AllNavigationPoints),
        NATIVE_CASE("Engine.WorldInfo.AllPawns", n_AllPawns),
        NATIVE_CASE("Engine.NavigationPoint.GetAllNavInRadius", n_GetAllNavInRadius),
        NATIVE_CASE("Engine.WorldInfo.GetMapName", n_GetMapName),
        NATIVE_CASE("Engine.GameEngine.GetOnlineSubsystem", n_GetOnlineSubsystem),
        NATIVE_CASE("Engine.Engine.GetAudioDevice", n_GetAudioDevice),
        NATIVE_CASE("Engine.GameInfo.GetNextPlayerID", n_GetNextPlayerID),
        NATIVE_CASE("Engine.Pawn.SetAnchor", n_SetAnchor),
        NATIVE_CASE("Engine.Pawn.ClearPathStep", n_ClearPathStep),
        NATIVE_CASE("Engine.Pawn.SetDesiredRotation", n_SetDesiredRotation),
        NATIVE_CASE("Engine.Pawn.SetRemoteViewPitch", n_SetRemoteViewPitch),
        NATIVE_CASE("Engine.PhysicsAsset.DetectAABBHitGround", n_DetectAABBHitGround),
        NATIVE_CASE("AliceGame.AlicePawn.GetCurrentAttackTargetActor", n_GetCurrentAttackTargetActor),
        NATIVE_CASE("AliceGame.AlicePawn.IsShieldBlocking", n_IsShieldBlocking),
        NATIVE_CASE("AliceGame.AlicePawn.ActivateShieldBlocking", n_ActivateShieldBlocking),
        NATIVE_CASE("AliceGame.AlicePawn.EnableTranslateIK", n_EnableTranslateIK),
        NATIVE_CASE("AliceGame.AliceGamePawn.EnableCollision", n_EnableAliceCollision),
        NATIVE_CASE("AliceGame.GameBreakableActor.SetParticlesLighting", n_SetBreakableParticlesLighting),
        NATIVE_CASE("AliceGame.AliceGameKynapsePawn.EnableKynapsePawnPhysicalAssetCollision",
                    n_EnableKynapsePawnPhysicalAssetCollision),
        NATIVE_CASE("AliceGame.AlicePawn.CanUnShrinking", n_CanUnShrinking),
        NATIVE_CASE("AliceGame.AliceGamePawn.IsDoingRangeBlendSpecialMove", n_IsDoingRangeBlendSpecialMove),
        NATIVE_CASE("AliceGame.AlicePawn.EnableAirControl", n_EnableAirControl),
        NATIVE_CASE("AliceGame.AliceGamePawn.IsDoingComboBlendSpecialMove", n_IsDoingComboBlendSpecialMove),
        NATIVE_CASE("AliceGame.AliceGamePawn.IsDoingSpecialMove", n_IsDoingSpecialMove),
        NATIVE_CASE("Engine.Pawn.IsDoingASpecialMove", n_IsDoingASpecialMove),
        NATIVE_CASE("AliceGame.AliceGamePawn.IsDoingASpecialMove", n_IsDoingASpecialMove),
        NATIVE_CASE("Engine.Actor.AllOwnedComponents", n_AllOwnedComponents),
        NATIVE_CASE("Engine.PlayerController.SetViewTarget", n_SetViewTarget),
        NATIVE_CASE("Engine.PlayerController.HasClientLoadedCurrentWorld",
                    n_HasClientLoadedCurrentWorld),
        NATIVE_CASE("Engine.PlayerController.SetOnlyUseControllerTiltInput",
                    n_SetOnlyUseControllerTiltInput),
        NATIVE_CASE("Engine.PlayerController.SetUseTiltForwardAndBack",
                    n_SetUseTiltForwardAndBack),
        NATIVE_CASE("Engine.PlayerController.SetControllerTiltActive", n_SetControllerTiltActive),
        NATIVE_CASE("Engine.PlayerController.SetControllerTiltDesiredIfAvailable",
                    n_SetControllerTiltDesiredIfAvailable),
        NATIVE_CASE("Engine.PlayerController.IsControllerTiltActive", n_IsControllerTiltActive),
        NATIVE_CASE("Engine.PlayerController.IsLocalPlayerController", n_IsLocalPlayerController),
        NATIVE_CASE("Engine.Controller.IsLocalPlayerController", n_IsLocalPlayerController),
        NATIVE_CASE("Engine.Controller.SetFocalPoint", n_SetFocalPoint),
        NATIVE_CASE("Engine.Camera.SetViewTarget", n_CameraSetViewTarget),
        NATIVE_CASE("GFxUI.GFxMovie.ActionScriptVoid", n_GFxActionScriptVoid),
        NATIVE_CASE("AliceGame.AlicePlayerController.DoesAliceGameSupportSecondController",
                    n_DoesAliceGameSupportSecondController),
        NATIVE_CASE("Engine.UIInteraction.GetDataStoreClient", n_GetDataStoreClient),
        NATIVE_CASE("AliceGame.AliceGameInfo.getAliceGameEngine", n_GetAliceGameEngine),
        NATIVE_CASE("Engine.GameInfo.GetGameEngine", n_GetGameEngine),
        NATIVE_CASE("AliceGame.AlicePawn.UpdateAliceDressLoading", n_UpdateAliceDressLoading),
        NATIVE_CASE("Engine.WorldInfo.ForceGarbageCollection", n_ForceGarbageCollection),
        NATIVE_CASE("Engine.WorldInfo.NotifyMatchStarted", n_NotifyMatchStarted),
        NATIVE_CASE("Engine.WorldInfo.IsInSeamlessTravel", n_IsInSeamlessTravel),
        NATIVE_CASE("GFxUI.GFxMovie.Start", n_GFxMovieStart),
        NATIVE_CASE("Engine.PrimitiveComponent.SetTranslation", n_SetTranslation),
        NATIVE_CASE("Engine.PrimitiveComponent.SetScale", n_SetScale),
        NATIVE_CASE("Engine.PrimitiveComponent.SetAbsolute", n_SetAbsolute),
        NATIVE_CASE("Engine.PrimitiveComponent.SetDepthPriorityGroup", n_SetDepthPriorityGroup),
        NATIVE_CASE("Engine.PointLightComponent.SetTranslation", n_PointLightSetTranslation),
        NATIVE_CASE("AliceGame.AliceExplosionLight.SetTemplate", n_ExplosionLightSetTemplate),
        NATIVE_CASE("AliceGame.AliceExplosionLight.ResetLight", n_ExplosionLightReset),
        NATIVE_CASE("AliceGame.AliceParticleSystemComponent.SetFOV", n_SetParticleFov),
        NATIVE_CASE("AliceGame.AliceGameWeaponBase.GetWeaponMesh", n_GetWeaponMesh),
        NATIVE_CASE("Engine.Actor.GetTargetLocation", n_GetActorTargetLocation),
        NATIVE_CASE("AliceGame.AliceGameWeapon.ResetProjectileInitPara", n_ResetProjectileInitPara),
        NATIVE_CASE("AliceGame.EyeStaff.ResetProjectileInitPara", n_EyeStaffResetProjectileInitPara),
        NATIVE_CASE("Engine.PrimitiveComponent.SetScale3D", n_SetScale3D),
        NATIVE_CASE("Engine.Pawn.IsHumanControlled", n_IsHumanControlled),
        NATIVE_CASE("Engine.SkeletalMeshComponent.AttachComponent", n_AttachComponent),
        NATIVE_CASE("Engine.SkeletalMeshComponent.AttachComponentToSocket", n_AttachComponentToSocket),
        NATIVE_CASE("Engine.SkeletalMeshComponent.IsComponentAttached", n_IsComponentAttached),
        NATIVE_CASE("Engine.SkeletalMeshComponent.DetachComponent", n_DetachSkeletalComponent),
        NATIVE_CASE("Engine.Actor.Trace", n_Trace),
        NATIVE_CASE("Engine.Actor.FindSpot", n_FindSpot),
        NATIVE_CASE("Engine.Actor.FastTrace", n_FastTrace),
        NATIVE_CASE("Engine.Actor.TraceComponent", n_TraceComponent),
        NATIVE_CASE("Engine.Actor.TraceActors", n_TraceActors),
        NATIVE_CASE("Engine.Actor.MakeNoise", n_MakeNoise),
        NATIVE_CASE("Engine.SkeletalMeshComponent.SetParentAnimComponent",
                    n_SetParentAnimComponent),
        NATIVE_CASE("Engine.PlayerController.GetPlayerNetworkAddress", n_GetPlayerNetworkAddress),
        NATIVE_CASE("GFxUI.GFxMovie.Advance", n_GFxMovieAdvance),
        NATIVE_CASE("AliceGame.AliceGamePawn.SetMeshTranslationOffset",
                    n_SetMeshTranslationOffset),
        NATIVE_CASE("Engine.WorldInfo.GetGameSequence", n_GetGameSequence),
        NATIVE_CASE("GFxUI.GFxMovie.SetFocus", n_GFxMovieSetFocus),
        NATIVE_CASE("Engine.InventoryManager.InventoryActors", n_InventoryActors),
        NATIVE_CASE("Engine.PlayerController.ClientUpdateLevelStreamingStatus",
                    n_ClientUpdateLevelStreamingStatus),
        NATIVE_CASE("Engine.HUD.GetConfigSettings", n_HUDGetConfigSettings),
        NATIVE_CASE("AliceGame.AlicePawn.GetVorpalBlade", n_GetVorpalBlade),
        NATIVE_CASE("Engine.Actor.AttachComponent", n_ActorAttachComponent),
        NATIVE_CASE("AliceGame.AttackActorInfo.Reset", n_AttackActorInfoReset),
        NATIVE_CASE("Engine.PrimitiveComponent.SetAbsolute", n_SetAbsolute),
        NATIVE_CASE("Engine.StaticMeshComponent.CanBecomeDynamic", n_CanBecomeDynamic),
        NATIVE_CASE("Engine.PrimitiveComponent.SetLightEnvironment", n_SetLightEnvironment),
        NATIVE_CASE("Engine.PrimitiveComponent.SetShadowParent", n_SetShadowParent),
        NATIVE_CASE("Engine.SkeletalMeshComponent.SetAnimTreeTemplate", n_SetAnimTreeTemplate),
        NATIVE_CASE("Engine.SkeletalMeshComponent.AllAnimNodes", n_AllAnimNodes),
        NATIVE_CASE("AliceGame.AlicePawn.AttachToEvent", n_AttachToEvent),
        NATIVE_CASE("AliceGame.AliceGamePawn.AutoSetMaterialsForAllSkelComponents",
                    n_AutoSetMaterials),
        NATIVE_CASE("Engine.MeshComponent.SetMaterial", n_SetMaterial),
        NATIVE_CASE("AliceGame.AimSwitchActorBase.PlayDeathEffect", n_AimSwitchPlayDeathEffect),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.ClearRenderingThreadParameterMaps",
                    n_ClearRenderingThreadParameterMaps),
        NATIVE_CASE("AliceGame.AlicePlayerController.DLCGetStatus", n_DLCGetStatus),
        NATIVE_CASE("AliceGame.AlicePlayerController.GeneratingBinkVideos", n_GeneratingBinkVideos),
        NATIVE_CASE("AliceGame.AlicePlayerController.PlayBinkFile", n_PlayBinkFile),
        NATIVE_CASE("AliceGame.AlicePlayerController.PauseBinkFile", n_PauseBinkFile),
        NATIVE_CASE("AliceGame.AlicePlayerController.StopBinkFile", n_StopBinkFile),
        NATIVE_CASE("AliceGame.AlicePlayerController.IsPlayingBinkFile", n_IsPlayingBinkFile),
        NATIVE_CASE("AliceGame.AlicePawn.PlayDeathRagdoll", n_AlicePlayDeathRagdoll),
        NATIVE_CASE("AliceGame.AlicePawn.RevertDeathRagdoll", n_RevertDeathRagdoll),
        NATIVE_CASE("AliceGame.AliceGameInfo.LoadLastCheckpointFromTitleMenu",
                    n_LoadLastCheckpointFromTitleMenu),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.SetScalarStartTime", n_SetScalarStartTime),
        NATIVE_CASE("AliceGame.AlicePawn.GetUserWonderlandDress", n_GetUserWonderlandDress),
        NATIVE_CASE("AliceGame.AlicePawn.LoadWonderlandDressPackage", n_LoadWonderlandDressPackage),
        NATIVE_CASE("AliceGame.AlicePawn.IsLoadingWonderlandDressPackage", n_IsLoadingWonderlandDressPackage),
        NATIVE_CASE("AliceGame.AliceGameEngine.GetAliceKeys", n_GetAliceKeys),
        NATIVE_CASE("AliceGame.AliceGameEngine.GetAliceKeyIndex", n_GetAliceKeyIndex),
        NATIVE_CASE("Engine.FaceFXAsset.MountFaceFXAnimSet", n_MountFaceFXAnimSet),
        NATIVE_CASE("Engine.SkeletalMeshComponent.PlayFaceFXAnim", n_PlayFaceFXAnim),
        NATIVE_CASE("Engine.SkeletalMeshComponent.StopFaceFXAnim", n_StopFaceFXAnim),
        NATIVE_CASE("Engine.SkeletalMeshComponent.IsPlayingFaceFXAnim", n_IsPlayingFaceFXAnim),
        NATIVE_CASE("Engine.Actor.EnableForceTranslucency", n_EnableForceTranslucency),
        NATIVE_CASE("Engine.PrimitiveComponent.EnableForceTranslucency", n_EnableForceTranslucency),
        NATIVE_CASE("AliceGame.AlicePawn.GetCurAbilityCamera", n_GetCurAbilityCamera),
        NATIVE_CASE("AliceGame.AlicePawn.GetCurCameraPreset", n_GetCurCameraPreset),
        NATIVE_CASE("AliceGame.AlicePawn.GetActiveCameraPreset", n_GetActiveCameraPreset),
        NATIVE_CASE("AliceGame.AlicePawn.GetActiveCameraPresetNum", n_GetActiveCameraPresetNum),
        NATIVE_CASE("AliceGame.AlicePawn.SetCurCameraPreset", n_SetCurCameraPreset),
        NATIVE_CASE("AliceGame.AlicePawn.SetCurCameraPresetNull", n_SetCurCameraPresetNull),
        NATIVE_CASE("AliceGame.AlicePawn.SetCurAbilityCamera", n_SetCurAbilityCamera),
        NATIVE_CASE("AliceGame.AlicePawn.SetCurAbilityCameraNull", n_SetCurAbilityCameraNull),
        NATIVE_CASE("AliceGame.AlicePawn.GetHobbyHorse", n_GetHobbyHorse),
        NATIVE_CASE("Engine.PlayerController.ClientFlushLevelStreaming",
                    n_ClientFlushLevelStreaming),
        NATIVE_CASE("Engine.PlayerController.SetRenderSubtitles", n_SetRenderSubtitles),
        NATIVE_CASE("Engine.CheckPointManager.LoadChapter", n_LoadChapter),
        NATIVE_CASE("AliceGame.AlicePlayerController.SwitchAliceArcheTypePointer", n_SwitchAliceArcheTypePointer),
        NATIVE_CASE("AliceGame.AliceGameInfo.IsInSavingLoadingProcess", n_IsInSavingLoadingProcess),
        NATIVE_CASE("AliceGame.AliceGameInfo.SavePersistentSaveDataAndCheckPoint",
                    n_SavePersistentSaveDataAndCheckPoint),
        NATIVE_CASE("AliceGame.AliceCheckPointManager.RegisterWhenPostBeginPlay",
                    n_RegisterWhenPostBeginPlay),
        NATIVE_CASE("AliceGame.AliceCheckPointManager.UpdateRegisterWhenChange",
                    n_CheckpointUpdateRegister),
        NATIVE_CASE("AliceGame.AliceCheckPointManager.RegisterWhenApplyRecord",
                    n_CheckpointUpdateRegister),
        NATIVE_CASE("AliceGame.AliceCheckPointManager.UnRegisterWhenApplyRecord",
                    n_CheckpointUnregister),
        NATIVE_CASE("Engine.Actor.LocalPlayerControllers", n_LocalPlayerControllers),
        NATIVE_CASE("Engine.Actor.GetALocalPlayerController", n_GetALocalPlayerController),
        NATIVE_CASE("Engine.Actor.ConsoleCommand", n_ConsoleCommand),
        NATIVE_CASE("Engine.PlayerController.ConsoleCommand", n_PlayerConsoleCommand),
        NATIVE_CASE("Engine.Actor.GetLanguage", n_GetLanguage),
        NATIVE_CASE("Engine.Actor.SetForcedInitialReplicatedProperty",
                    n_SetForcedInitialReplicatedProperty),
        NATIVE_CASE("Engine.WorldInfo.IsConsoleBuild", n_IsConsoleBuild),
        NATIVE_CASE("Engine.DecalComponent.GetDecalMaterial", n_GetDecalMaterial),
        NATIVE_CASE("Engine.InterpActor.SetShadowParentOnAllAttachedComponents",
                    n_SetShadowParentOnAllAttachedComponents),
        NATIVE_CASE("Engine.PrimitiveComponent.SetBlockRigidBody", n_SetBlockRigidBody),
        NATIVE_CASE("Engine.PrimitiveComponent.SetActorCollision", n_PrimitiveSetActorCollision),
        NATIVE_CASE("Engine.PrimitiveComponent.RigidBodyIsAwake", n_RigidBodyIsAwake),
        NATIVE_CASE("Engine.SkeletalMeshComponent.SetHasPhysicsAssetInstance", n_SetHasPhysicsAssetInstance),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBPosition", n_SetRBPosition),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBRotation", n_SetRBRotation),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBAngularVelocity", n_SetRBAngularVelocity),
        NATIVE_CASE("Engine.PrimitiveComponent.SetTraceBlocking", n_ComponentSetTraceBlocking),
        NATIVE_CASE("Engine.MeshComponent.GetNumElements", n_GetNumElements),
        NATIVE_CASE("Engine.GameEffectSpeedController.QueueReset", n_QueueReset),
        NATIVE_CASE("Engine.PrimitiveComponent.SetHidden", n_SetComponentHidden),
        NATIVE_CASE("Engine.Actor.BasedActors", n_BasedActors),
        NATIVE_CASE("Engine.Actor.DetachComponent", n_DetachComponent),
        NATIVE_CASE("Engine.PrimitiveComponent.SetNotifyRigidBodyCollision",
                    n_SetNotifyRigidBodyCollision),
        NATIVE_CASE("Engine.ParticleSystemComponent.ActivateSystem", n_ParticleActivateSystem),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetActive", n_ParticleSetActive),
        NATIVE_CASE("Engine.ParticleSystemComponent.KillParticlesForced", n_ParticleKillParticlesForced),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetLODLevel", n_ParticleSetLod),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetTemplate", n_ParticleSetTemplate),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetLODLevel", n_ParticleSetLod),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetVectorParameter", n_ParticleSetVector),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetColorParameter", n_ParticleSetColor),
        NATIVE_CASE("Engine.Emitter.SetTemplate", n_EmitterSetTemplate),
        NATIVE_CASE("Engine.DecalManager.AreDynamicDecalsEnabled", n_AreDynamicDecalsEnabled),
        NATIVE_CASE("Engine.MaterialInstance.SetParent", n_MaterialInstanceSetParent),
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetParent", n_MICSetParent),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.SetParent", n_MITVSetParent),
        NATIVE_CASE("AliceGame.AlicePlayerCamera.Project", n_AliceCameraProject),
        NATIVE_CASE("AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial",
                    n_InitDuplicatedMaterial),
        NATIVE_CASE("Engine.ParticleSystemComponent.DeactivateSystem", n_ParticleDeactivateSystem),
        NATIVE_CASE("Engine.MeshComponent.GetMaterial", n_GetMaterial),
        NATIVE_CASE("Engine.StaticMeshComponent.SetStaticMesh", n_SetStaticMesh),
        NATIVE_CASE("Engine.SkeletalMeshComponent.SetPhysicsAsset", n_SetPhysicsAsset),
        NATIVE_CASE("Engine.PrimitiveComponent.InitRBPhys", n_InitRBPhys),
        NATIVE_CASE("Engine.PrimitiveComponent.EnableForceTranslucency", n_PrimitiveForceTranslucency),
        NATIVE_CASE("AliceGame.AliceGamePawn.StopAllConfigAnim", n_StopAllConfigAnim),
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetScalarParameterValue",
                    n_MICSetScalarParameterValue),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.SetScalarParameterValue",
                    n_MITVSetScalarParameterValue),
        NATIVE_CASE("Engine.MaterialInstance.SetScalarParameterValue",
                    n_MISetScalarParameterValue),
        NATIVE_CASE("Engine.DecalComponent.SetDecalMaterial", n_SetDecalMaterial),
        NATIVE_CASE("Engine.DecalComponent.ResetToDefaults", n_DecalResetToDefaults),
        NATIVE_CASE("Engine.KActor.GetKActorPhysMaterial", n_GetKActorPhysMaterial),
        NATIVE_CASE("AliceGame.AlicePhysicalMaterialProperty.GetPhysMatFromStaticMesh",
                    n_GetPhysMatFromStaticMesh),
        NATIVE_CASE("Engine.MaterialInterface.GetScalarParameterValue", n_GetScalarParameterValue),
        NATIVE_CASE("Engine.MaterialInterface.GetTextureParameterValue",
                    n_GetTextureParameterValue),
        NATIVE_CASE("Engine.MaterialInterface.GetVectorParameterValue", n_GetVectorParameterValue),
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetTextureParameterValue",
                    n_MICSetTextureParameterValue),
        NATIVE_CASE("Engine.MaterialInstance.SetTextureParameterValue",
                    n_MISetTextureParameterValue),
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetVectorParameterValue",
                    n_MICSetVectorParameterValue),
        NATIVE_CASE("Engine.MaterialInstance.SetVectorParameterValue",
                    n_MISetVectorParameterValue),
        NATIVE_CASE("Engine.Actor.AutonomousPhysics", n_AutonomousPhysics),
        NATIVE_CASE("Engine.Actor.ComponentList", n_ComponentList),
        NATIVE_CASE("Engine.Actor.DrawDebugBox", n_DrawDebugBox),
        NATIVE_CASE("Engine.Actor.DrawDebugCone", n_DrawDebugCone),
        NATIVE_CASE("Engine.Actor.DrawDebugCylinder", n_DrawDebugCylinder),
        NATIVE_CASE("Engine.Actor.DrawDebugLine", n_DrawDebugLine),
        NATIVE_CASE("Engine.Actor.IsPlayerOwned", n_IsPlayerOwned),
        NATIVE_CASE("Engine.Actor.SetNetUpdateTime", n_SetNetUpdateTime),
        NATIVE_CASE("Engine.ActorComponent.DetachFromAny", n_DetachFromAny),
        NATIVE_CASE("Engine.Camera.PlayCameraAnim", n_PlayCameraAnim),
        NATIVE_CASE("Engine.Camera.StopCameraAnim", n_StopCameraAnim),
        NATIVE_CASE("Engine.ClothComponent.DeleteSimulator", n_ClothDeleteSimulator),
        NATIVE_CASE("Engine.EmitterCameraLensEffectBase.UpdateLocation", n_LensUpdateLocation),
        NATIVE_CASE("Engine.Engine.IsEditor", n_IsEditor),
        NATIVE_CASE("Engine.Engine.IsSplitScreen", n_IsSplitScreen),
        NATIVE_CASE("Engine.Pawn.GetPawnViewLocation", n_GetPawnViewLocation),
        NATIVE_CASE("Engine.Weapon.GetPhysicalFireStartLoc", n_GetPhysicalFireStartLoc),
        NATIVE_CASE("Engine.Pawn.GetViewRotation", n_GetViewRotation),
        NATIVE_CASE("Engine.Pawn.IsPlayerPawn", n_IsPlayerPawn),
        NATIVE_CASE("Engine.Pawn.SetRootMotionInterpCurrentTime", n_SetRootMotionInterpCurrentTime),
        NATIVE_CASE("Engine.PhysicsAssetInstance.GetTotalMassBelowBone", n_GetTotalMassBelowBone),
        NATIVE_CASE("Engine.PhysicsAssetInstance.SetAllMotorsAngularDriveParams",
                    n_SetAllMotorsAngularDriveParams),
        NATIVE_CASE("Engine.PhysicsAssetInstance.SetAllMotorsAngularPositionDrive",
                    n_SetAllMotorsAngularPositionDrive),
        NATIVE_CASE("Engine.PhysicsAssetInstance.SetNamedBodiesFixed", n_SetNamedBodiesFixed),
        NATIVE_CASE("Engine.PhysicsAssetInstance.SetNamedRBBoneSprings", n_SetNamedRBBoneSprings),
        NATIVE_CASE("Engine.PlayerController.GetViewTarget", n_GetViewTarget),
        NATIVE_CASE("Engine.PrimitiveComponent.AddImpulse", n_AddImpulse),
        NATIVE_CASE("Engine.PrimitiveComponent.AddRadialImpulse", n_AddRadialImpulse),
        NATIVE_CASE("Engine.StaticMeshComponent.DisableRBCollisionWithSMC", n_DisableRBCollisionWithSMC),
        NATIVE_CASE("Engine.PrimitiveComponent.SetCullDistance", n_SetCullDistance),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBChannel", n_SetRBChannel),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBCollidesWithChannel",
                    n_SetRBCollidesWithChannel),
        NATIVE_CASE("Engine.PrimitiveComponent.WakeRigidBody", n_WakeRigidBody),
        NATIVE_CASE("Engine.PrimitiveComponent.PutRigidBodyToSleep", n_PutRigidBodyToSleep),
        NATIVE_CASE("Engine.RB_RadialImpulseComponent.FireImpulse", n_FireRadialImpulse),
        NATIVE_CASE("Engine.RB_BodyInstance.EnableBoneSpring", n_EnableBoneSpring),
        NATIVE_CASE("Engine.SkeletalMeshComponent.FindBodyInstanceNamed", n_FindBodyInstanceNamed),
        NATIVE_CASE("Engine.UILabel.SetValue", n_UILabelSetValue),
        NATIVE_CASE("Engine.Terrain.GetLayerAlpha", n_GetLayerAlpha),
        NATIVE_CASE("Engine.Pawn.IsLocallyControlled", n_IsLocallyControlled),
        NATIVE_CASE("Engine.Pawn.GetBoundingCylinder", n_GetBoundingCylinder),
        NATIVE_CASE("Engine.Actor.GetBoundingCylinder", n_GetBoundingCylinder),
        NATIVE_CASE("Engine.Actor.IsBasedOn", n_IsBasedOn),
        NATIVE_CASE("Engine.Actor.PlayerCanSeeMe", n_PlayerCanSeeMe),
        NATIVE_CASE("Engine.Actor.SetRelativeLocation", n_SetRelativeLocation),
        NATIVE_CASE("Engine.Actor.SetRelativeRotation", n_SetRelativeRotation),
        NATIVE_CASE("Engine.Actor.ReattachComponent", n_ReattachComponent),
        NATIVE_CASE("Engine.Controller.PickTarget", n_PickTarget),
        NATIVE_CASE("Engine.Controller.LineOfSightTo", n_LineOfSightTo),
        NATIVE_CASE("Engine.Controller.CanSeeByPoints", n_CanSeeByPoints),
        NATIVE_CASE("Engine.Controller.RouteCache_Empty", n_RouteCacheEmpty),
        NATIVE_CASE("Engine.Controller.MoveToward", n_MoveToward),
        NATIVE_CASE("Engine.Controller.ActorReachable", n_ActorReachable),
        NATIVE_CASE("Engine.Controller.BeyondFogDistance", n_BeyondFogDistance),
        NATIVE_CASE("Engine.Controller.FindPathToward", n_FindPathToward),
        NATIVE_CASE("Engine.Controller.GetDestinationPosition", n_GetDestinationPosition),
        NATIVE_CASE("Engine.Controller.InLatentExecution", n_InLatentExecution),
        NATIVE_CASE("Engine.Pawn.ReachedDestination", n_ReachedDestination),
        NATIVE_CASE("Engine.Pawn.SetPushesRigidBodies", n_SetPushesRigidBodies),
        NATIVE_CASE("Engine.SkeletalMeshComponent.GetSocketByName", n_GetSocketByName),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBCollidesWithChannel", n_SetRBCollidesWithChannel),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBLinearVelocity", n_SetRBLinearVelocity),
        NATIVE_CASE("Engine.PrimitiveComponent.SetIgnoreOwnerHidden", n_SetIgnoreOwnerHidden),
        NATIVE_CASE("Engine.FluidSurfaceComponent.ApplyForce", n_FluidApplyForce),
        NATIVE_CASE("Engine.Pawn.MAT_BeginAnimControl", n_MAT_BeginAnimControl),
        NATIVE_CASE("Engine.Pawn.MAT_FinishAnimControl", n_MAT_FinishAnimControl),
        NATIVE_CASE("Engine.Pawn.MAT_SetMorphWeight", n_MAT_SetMorphWeight),
        NATIVE_CASE("Engine.PlayerController.ForceSingleNetUpdateFor", n_ForceSingleNetUpdateFor),
        NATIVE_CASE("Engine.Engine.GetMediumFont", n_GetMediumFont),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetVectorParameter", n_SetVectorParameter),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetColorParameter", n_SetColorParameter),
    };
    for (const Entry& e : table)
        if (!vm.register_native(e.path, e.fn) && !pc)
            vm.log().push_back(std::string("engine native not found: ") + e.path);

    if (pc) return;  // Do not clear PC script bodies for console-only direct calls.
    // Direct host calls use reflected parameters. These cooked wrappers have
    // native-argument tokens without the end token that script callers supply.
    static const Entry direct_calls[] = {
        NATIVE_CASE("AliceGame.AliceGameKynapsePawn.EnableKynapsePawnPhysicalAssetCollision",
                    n_EnableKynapsePawnPhysicalAssetCollision),
        NATIVE_CASE("AliceGame.GameBreakableActor.IsValidDamageType", n_BreakableIsValidDamageType),
        NATIVE_CASE("AliceGame.GameBreakableActor.GetTargetLocation", n_BreakableGetTargetLocation),
        NATIVE_CASE("AliceGame.GameBreakableActor.RemoveDecals", n_BreakableRemoveDecals),
        NATIVE_CASE("AliceGame.AliceGameKynapsePawn.GetTargetLocation", n_GetKynapsePawnTargetLocation),
        NATIVE_CASE("AliceGame.AlicePhysicalMaterialProperty.GetPhysMatFromStaticMesh", n_GetPhysMatFromStaticMesh),
        NATIVE_CASE("AliceGame.AlicePlayerController.IsWalkingOnOrientalRock", n_IsWalkingOnOrientalRock),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.SetScalarStartTime", n_ScalarStartTime),
        NATIVE_CASE("AliceGame.AliceGameKynapsePawn.ChangeLockOnHighlightMaterial", n_ChangeLockOnHighlightMaterial),
        NATIVE_CASE("Engine.Actor.SetHardAttach", n_SetHardAttach),
        NATIVE_CASE("AliceGame.AlicePawn.FarMoveSetLocation", n_FarMoveSetLocation),
    };
    for (const Entry& e : direct_calls) {
        if (vm.register_native(e.path, e.fn))
            static_cast<Function*>(vm.linker().find(e.path, "Function"))->script.clear();
        else
            vm.log().push_back(std::string("engine native not found: ") + e.path);
    }
}

}  // namespace amr
