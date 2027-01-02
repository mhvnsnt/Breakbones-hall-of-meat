#include "core/vfs.h"
#include "arrival_timing.h"
#include "me_sp01.h"
#include "field_row.h"
#include "crowd.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "activation_timing.h"
#include "step_watch.h"
#include "actor_collision.h"
#include "animtree.h"
#include "face_anim.h"
#include "audio_runtime.h"
#include "body_blob.h"
#include "decode_ahead.h"
#include "exit_step.h"
#include "kismet.h"
#include "matinee.h"
#include "me_level_factories.h"
#include "me_placement.h"
#include "ui/ui.h"
#include "me_training.h"
#include "me_weapon_tick.h"
#include "me_matinee.h"
#include "me_navigation.h"
#include "me_parkour.h"
#include "me_bot_motion.h"
#include "me_ai.h"
#include "me_voice.h"
#include "natives_engine.h"
#include "particle_life.h"
#include "particle_source.h"
#include "props.h"
#include "ue_math.h"

namespace amr::sp01 {
namespace {
// The Vita adapter's boot_packages_ms spans both boot() and prepare().
// Keep their counters local to this launch, including after a title restart.
void boot_log(const std::string& root, const std::string& line) {
#ifdef ME_VITA
    (void)root;
    if (boot_stream) std::fprintf(boot_stream, "SP01 %s\n", line.c_str());
#else
    (void)root;
    std::printf("SP01 %s\n", line.c_str());
#endif
}

StoryState& story_state(Vm& vm, Frame& f) {
    if (!vm.me_state) vm.fail(&f, "no active story session");
    return static_cast<StoryState&>(*vm.me_state);
}

Object* resolve_streamed_object(Vm& vm, const std::string& name) {
    Object* value = vm.linker().find(name);
    if (!value) {
        const size_t dot = name.find('.');
        if (Streaming* streaming = streaming_instance(); streaming && dot != std::string::npos) {
            const std::string package = name.substr(0, dot);
            if (streaming->load_asset_package(package)) value = vm.linker().find(name);
        }
    }
    return value;
}

void dynamic_load_object(Vm& vm, Frame& f, Object*, uint8_t* result) {
    const std::string name = vm.get_str(f);
    Object* want = vm.get_object(f);
    const bool may_fail = vm.get_bool(f);
    vm.finish(f);
    Object* value = resolve_streamed_object(vm, name);
    if (value && want && want->kind == ObjKind::Class && !value->is_a(static_cast<Class*>(want)))
        value = nullptr;
    if (!value)
        vm.log().push_back("DynamicLoadObject(" + name + (may_fail ? ", MayFail" : "") +
                           ") -> None after on-demand package loading");
    if (result) std::memcpy(result, &value, sizeof value);
}

// AITemplate.GetClassFromName(string): retail resolves the cooked class
// reference string through the package streamer; identical resolution to
// DynamicLoadObject except the result must be a class.
void td_template_get_class_from_name(Vm& vm, Frame& f, Object*, uint8_t* result) {
    const std::string name = vm.get_str(f);
    vm.finish(f);
    Object* value = resolve_streamed_object(vm, name);
    if (value && value->kind != ObjKind::Class) value = nullptr;
    if (result) std::memcpy(result, &value, sizeof value);
}

void empty_no_parm_native(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
}

// The PC wrapper of TdBotPawn.InitMoveObjects is a virtual forwarder to the
// implementation of TdPawn. Reuse the ported body through its registered native.
void forward_td_pawn_native(Vm& vm, Frame& f, Object* self, uint8_t* result,
                            const char* base_path) {
    Object* obj = vm.linker().find(base_path, "Function");
    auto* base_fn = obj && obj->kind == ObjKind::Function ? static_cast<Function*>(obj) : nullptr;
    if (NativeFn implementation = vm.native_of(base_fn)) {
        implementation(vm, f, self, result);
        return;
    }
    vm.fail(&f, std::string("missing base native for TdBotPawn forwarder: ") + base_path);
}

void td_bot_init_move_objects(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    forward_td_pawn_native(vm, f, self, result, "TdGame.TdPawn.InitMoveObjects");
    // The PC gives his body a physics instance when it attaches it. Ours stays empty, me_ragdoll.cpp moves the dead: the
    // scripts ask if it is there before he flinches from a shot (TdPawn.PlayPhysicsBodyImpact).
    auto& w = *vm.world;
    Object* mesh = w.get_object(self, "Mesh3p");
    if (!mesh || !w.get_bool(mesh, "bHasPhysicsAssetInstance") || w.get_object(mesh, "PhysicsAssetInstance")) return;
    if (auto* cls = vm.linker().find_class("Engine.PhysicsAssetInstance"))
        w.set_object(mesh, "PhysicsAssetInstance", vm.new_object(cls, mesh, Name{}));
}

AnimTreeRuntime* tree_of_bodies(Vm& vm, Object* instance) {
    Object* mesh = instance ? instance->outer : nullptr;
    return vm.world->find_animtree_runtime(mesh) ? animtree_runtime_for_object(*vm.world, mesh) : nullptr;
}

void set_all_bodies_fixed(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool fixed = vm.get_bool(f);
    vm.finish(f);
    if (auto* tree = tree_of_bodies(vm, self)) tree->hold_bodies(fixed);
}

// UPhysicsAssetInstance::SetNamedBodiesFixed (0x00bd8780)
void set_named_bodies_fixed(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool fixed = vm.get_bool(f);
    ScriptArray names{};
    (void)vm.get_ref(f, reinterpret_cast<uint8_t*>(&names));
    (void)vm.get_object(f);
    const bool others = vm.get_bool(f);
    const bool others_given = vm.last_parm_given();
    vm.finish(f);
    std::vector<Name> bones(names.data ? names.num : 0);
    if (!bones.empty()) std::memcpy(bones.data(), names.data, bones.size() * sizeof(Name));
    array_free(names);
    if (auto* tree = tree_of_bodies(vm, self)) tree->hold_bodies(fixed, bones, others && others_given);
}

// What else the scripts ask of that instance when he dies. The letters are the kinds of the parameters.
template<char... Kinds>
void no_bodies(Vm& vm, Frame& f, Object*, uint8_t*) {
    const auto skip = [&](char kind) {
        ScriptArray names{};
        switch (kind) {
        case 'b': (void)vm.get_bool(f); break;
        case 'f': (void)vm.get_float(f); break;
        case 'o': (void)vm.get_object(f); break;
        case 'n': (void)vm.get_ref(f, reinterpret_cast<uint8_t*>(&names)); array_free(names); break;
        }
    };
    (skip(Kinds), ...);
    vm.finish(f);
}

// ATdBotPawn::UpdateWalkingState, 01236450. A policeman walks (2) or runs (4): the speeds of the player do not count, so
// he runs from his first step and stops with the clip of a run.
void td_bot_update_walking_state(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto state = w.get_byte(self, "OverrideWalkingState");
    if (state == 6) {  // WAS_None
        const float speed = w.get_float(self, "VelocityMagnitude");
        const bool walks = w.get_bool(self, "bIsAccelerating") ? speed <= w.get_float(self, "AnimationWalkSpeed") + 100.f
                                                               : w.get_bool(self, "bIsWalking");
        state = !(speed > .1f) ? 0 : walks ? 2 : 4;
    }
    w.set_byte(self, "CurrentWalkingState", state);
}

int32_t read_int(World& w, Object* object, const char* name) {
    auto* p = w.prop_of(object, name);
    if (!p || p->pk != PropKind::Int || !object || !object->props)
        throw VmError{std::string("unexpected PC int field: ") + name};
    int32_t value = 0;
    std::memcpy(&value, object->props + p->offset, sizeof value);
    return value;
}

void write_int(World& w, Object* object, const char* name, int32_t value) {
    auto* p = w.prop_of(object, name);
    if (!p || p->pk != PropKind::Int || !object || !object->props)
        throw VmError{std::string("unexpected PC int field: ") + name};
    std::memcpy(object->props + p->offset, &value, sizeof value);
}

Property* struct_field(Struct* type, const char* name, PropKind kind) {
    auto* p = type ? type->find_prop(names().make(name)) : nullptr;
    if (!p || p->pk != kind) throw VmError{std::string("unexpected PC struct field: ") + name};
    return p;
}

// PC 0x00cf3270 reads the active child of an AnimNodeSlot and dynamic-casts
// it to AnimNodeSequence. The first child is the default pose, hence the
// strict `index > 0` test in retail.
FieldRows<2> slot_rows{{{{"Children", PropKind::Array}, {"CustomChildIndex", PropKind::Int}}}};
Object* active_slot_sequence(World& w, Object* slot) {
    if (!slot) return nullptr;
    // Most slots play nothing, and their list does not matter then.
    const auto* at = slot_rows.of(w, slot, move_test_slow);
    if (at && at[1].read<int32_t>(slot) <= 0) return nullptr;
    auto* children_prop = w.prop_of(slot, "Children");
    if (!children_prop || children_prop->pk != PropKind::Array) return nullptr;
    auto* inner = prop_inner(children_prop);
    auto* child_type = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    if (!child_type) return nullptr;
    auto* anim = struct_field(child_type, "Anim", PropKind::Object);
    const int32_t stride = prop_element_stride(inner);
    ScriptArray children{};
    std::memcpy(&children, slot->props + children_prop->offset, sizeof children);
    const int32_t index = read_int(w, slot, "CustomChildIndex");
    if (index <= 0 || index >= children.num || stride <= 0 || !children.data) return nullptr;
    Object* sequence = nullptr;
    const auto* child = static_cast<const uint8_t*>(children.data) + size_t(index) * size_t(stride);
    std::memcpy(&sequence, child + anim->offset, sizeof sequence);
    auto* sequence_class = w.linker().find_class("Engine.AnimNodeSequence");
    if (sequence && sequence_class && !sequence->is_a(sequence_class)) sequence = nullptr;
    return sequence;
}

// PC 0x0120d170 and 0x0120d1d0: the custom clip of a slot is playing and is one of two transitions. That is not the
// state of the pawn itself. The slot is the one of his full or of his upper body.
enum { WearMesh, WearMesh1p, FullBody1p, FullBody3p, UpperBody1p, UpperBody3p, WearCount };
FieldRows<WearCount> wear_rows{{{{"Mesh", PropKind::Object}, {"Mesh1p", PropKind::Object}, {"CustomFullBodyNode1p", PropKind::Object},
    {"CustomFullBodyNode3p", PropKind::Object}, {"CustomUpperBodyNode1p", PropKind::Object}, {"CustomUpperBodyNode3p", PropKind::Object}}}};
FieldRows<2> clip_rows{{{{"bPlaying", PropKind::Bool}, {"AnimSeqName", PropKind::Name}}}};
uint32_t busy_with(World& w, Object* pawn, bool full, const char* one, const char* two) {
    if (!pawn) return 0;
    const FieldView wear(wear_rows, w, pawn, move_test_slow);
    const bool first_person = wear.link(WearMesh) == wear.link(WearMesh1p);
    Object* sequence = active_slot_sequence(w, wear.link((full ? FullBody1p : UpperBody1p) + !first_person));
    const FieldView clip(clip_rows, w, sequence, move_test_slow);
    if (!sequence || !clip.flag(0)) return 0;
    const Name animation = clip.at ? clip.at[1].read<Name>(sequence) : w.get_name(sequence, "AnimSeqName");
    return animation == names().make(one) || animation == names().make(two);
}

uint32_t busy_crouching(World& w, Object* pawn) {
    return busy_with(w, pawn, true, "CrouchIntoStand", "StandIntoCrouch");
}

void td_bot_is_busy_crouching(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    const uint32_t busy = busy_crouching(*vm.world, self);
    if (result) std::memcpy(result, &busy, sizeof busy);
}

// TdAIAnimationController::IsBusyCrouching forwards to its AiPawn (the
// controller is a plain actor owning no mesh of its own).
void td_ai_anim_is_busy_crouching(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    const uint32_t busy = busy_crouching(w, w.get_object(self, "AiPawn"));
    if (result) std::memcpy(result, &busy, sizeof busy);
}

void td_ai_anim_is_busy_melee(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    if (result) put_bool(result, busy_with(w, w.get_object(self, "AiPawn"), false, "StandToMeleeStand", "StandMeleeToStand"));
}

// 0x0120cfa0
void td_ai_anim_in_melee_state(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    if (result) put_bool(result, vm.world->get_byte(self, "AnimationState") == 2);
}

// 0x011e7e70: he stands when his walk is over and his move is a walk or the turn of a standing policeman (0x2d).
void td_ai_is_moving(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(self, "myPawn");
    const auto move = w.get_byte(pawn, "MovementState");
    if (result) put_bool(result, w.get_byte(pawn, "CurrentWalkingState") != 0 || (move != 1 && move != 0x2d));
}

// 0x01232fd0
void td_bot_ignores_move_input(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    if (result) put_bool(result, vm.world->get_bool(self, "bAIIgnoreMoveInput"));
}

float average_speed(World& w, Object* pawn, float duration) {
    const int32_t count = read_int(w, pawn, "ASPollSlots");
    const int32_t cursor = read_int(w, pawn, "ASSlotPointer");
    const float window = w.get_float(pawn, "ASFilterTime");
    if (count <= 0 || count > 4096 || !(window > 0) || cursor < 0 || cursor >= count)
        throw VmError{"invalid TdPawn speed history"};
    auto values = [&](const char* key) {
        auto* p = w.prop_of(pawn, key);
        if (!p || p->pk != PropKind::Array || !prop_inner(p) || prop_inner(p)->pk != PropKind::Float)
            throw VmError{"invalid TdPawn speed array"};
        auto& a = *reinterpret_cast<ScriptArray*>(pawn->props + p->offset);
        if (a.num != count) array_resize(a, count, sizeof(float));
        if (!a.data || a.num != count) throw VmError{"cannot allocate TdPawn speed history"};
        return static_cast<float*>(a.data);
    };
    float* times = values("ASTimeData");
    float* distances = values("ASDistanceData");
    // PC 0x012ba620 sums whole slots backwards from the current cursor. The
    // duration is clamped to the filter window before choosing the slot count.
    const int slots = int(count * std::clamp(duration, 0.f, window) / window);
    float time = 0, distance = 0;
    for (int i = 0, j = cursor; i < slots; ++i, j = j ? j - 1 : count - 1) {
        time += times[j];
        distance += distances[j];
    }
    return time > 0 ? distance / time : 0;
}

int signed_yaw(int yaw) {
    const int wrapped = yaw & 65535;
    return wrapped >= 32768 ? wrapped - 65536 : wrapped;
}

// PC 0x01236220: combine yaw rate and recent average speed into a bounded [0, 1]
// cosine lean curve, guarding against zero dt or unconfigured speed divisors.
void td_bot_update_leaning(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const int32_t old_yaw = read_int(w, self, "OldYaw");
    const int32_t yaw = w.get_rot(self, "Rotation").yaw;
    write_int(w, self, "OldYaw", yaw);
    const float run_speed = w.get_float(self, "AnimationRunSpeed");
    const float max_rot = w.get_float(self, "RotationSpeedForMaxLean");
    if (!(dt > 0.f) || !(run_speed > 0.f) || !(max_rot > 0.f)) {
        w.set_float(self, "CurveSteepness", 0.f);
        return;
    }
    const float yaw_rate = float(signed_yaw(old_yaw - yaw)) / dt;
    const float sign = 0.f > yaw_rate ? -1.f : 1.f;
    float magnitude = average_speed(w, self, 0.15f);
    magnitude /= run_speed;
    magnitude /= max_rot;
    magnitude = std::fabs(magnitude * yaw_rate);
    const float curved = std::min(magnitude, 1.f);
    const float curve = (1.f - detmath::cos(curved * 1.5707963705062866f)) * sign;
    w.set_float(self, "CurveSteepness", curve);
}

// PC 0x011eb3f0: preserve the previous non-null move target in OldMoveTarget,
// then replace MoveTarget. It intentionally does not clear the old value when
// the previous target or the new target is None.
void td_ai_set_move_target(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* target = vm.get_object(f);
    vm.finish(f);
    auto& w = *vm.world;
    Object* previous = w.get_object(self, "MoveTarget");
    if (previous) w.set_object(self, "OldMoveTarget", previous);
    w.set_object(self, "MoveTarget", target);
}

void td_weapon_loi_notify(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool on = vm.get_bool(f);
    vm.finish(f);
    me_weapon_loi_notify(*vm.world, self, on);
}

// 0x012badd0: a weapon leaves the hand only when a box of 30 units beside the pawn is free of the world.
// TossWeapon leaves it at his feet otherwise.
void td_pawn_can_drop_weapon(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    const auto at = w.get_vec(self, "Location");
    const auto turn = w.get_rot(self, "Rotation");
    float x[3], y[3], z[3];
    rot_axes(turn.pitch, turn.yaw, turn.roll, x, y, z);
    const Vec3 center{at.x + x[0]*20.f + y[0]*30.f + z[0]*20.f, at.y + x[1]*20.f + y[1]*30.f + z[1]*20.f,
                      at.z + x[2]*20.f + y[2]*30.f + z[2]*20.f};
    if (result) put_bool(result, !me_box_meets_world(w, self, center, {30, 30, 30}));
}

void td_bot_set_anchor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* anchor = vm.get_object(f);
    vm.finish(f);
    me_set_bot_anchor(*vm.world, self, anchor);
}

void td_ai_set_best_anchor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    me_find_bot_anchor(*vm.world, self);
}

// 011EAF30. Somebody holds the fourth or the fifth place of the wall.
bool wide_wall(Object* master) {
    const auto clients = apt::property(master, "Clients");
    for (int i = 3; i < std::min(clients.array().num, 5); ++i)
        if (clients.element(i).object()) return true;
    return false;
}

void td_riot_is_wide(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    if (result) put_bool(result, wide_wall(self));
}

// 011E8040. The master of a wide shield wall looks for a node with the width of the wall.
void td_riot_set_best_anchor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    const bool wide = w.get_bool(self, "IAmShieldMaster") && wide_wall(self);
    Object* body = wide ? w.get_object(w.get_object(self, "myPawn"), "CylinderComponent") : nullptr;
    const float radius = body ? w.get_float(body, "CollisionRadius") : 0.f;
    if (body) w.set_float(body, "CollisionRadius", w.get_float(self, "FormationCollisionRadius"));
    me_find_bot_anchor(w, self);
    if (body) w.set_float(body, "CollisionRadius", radius);
}

// 011E7EC0. Without a node in reach the script takes over: he goes back to the nearest one while she looks away.
void td_ai_update_anchor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    if (w.get_bool(self, "scriptingActivated")) return;
    w.event(self, "SetBestAnchor");
    auto* pawn = w.get_object(self, "Pawn");
    auto* bot = w.get_object(self, "myPawn");
    if (pawn && bot && !w.get_object(pawn, "Anchor") && w.get_byte(bot, "MovementState") == 1)
        w.event(self, "NoReachableAnchor");
}

void td_ai_get_nearest_anchor(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    Object* node = me_nearest_anchor(*vm.world, self);
    if (result) std::memcpy(result, &node, sizeof node);
}

void td_ai_can_be_anchor(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Object* node = vm.get_object(f);
    vm.finish(f);
    if (result) put_bool(result, me_can_be_anchor(*vm.world, self, node));
}

// PointInside of an attack node (0123C690) and of a sniper spot (0123C7A0): a
// vertical slab around the node, cut to a ring and to a sector facing its
// rotation. The angle is the full opening, in degrees.
template<bool sniper>
void td_point_inside(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 point{};
    vm.get_struct(f, &point, sizeof point);
    vm.finish(f);
    auto& w = *vm.world;
    const auto at = w.get_vec(self, "Location");
    const float x = point.x - at.x, y = point.y - at.y, distance = detmath::sqrt(x*x + y*y);
    const float half = w.get_float(self, "AttackVolumeHeight") * .5f;
    bool inside = distance <= w.get_float(self, "AttackVolumeRadius") &&
                  (!sniper || distance >= w.get_float(self, "AttackVolumeInnerRadius")) &&
                  point.z <= at.z + half && point.z >= at.z - half;
    if (inside) {
        const auto rotation = w.get_rot(self, "Rotation");
        float facing[3];
        rot_to_vector(rotation.pitch, rotation.yaw, facing);
        const float scale = distance > 1e-4f ? 1.f / distance : 0.f;
        const float dot = std::clamp((facing[0]*x + facing[1]*y) * scale, -1.f, 1.f);
        inside = detmath::acos(dot) <=
            w.get_float(self, "AttackVolumeAngle") * (3.14159265f / 180.f) * .5f;
    }
    if (result) put_bool(result, inside);
}

// AITeam holds one controller per member. The script callback on the
// controller leaves its old team, so do not pre-assign Team here.
template<bool add>
void td_ai_team_member(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* controller = vm.get_object(f);
    vm.finish(f);
    if (!controller) return;
    auto& w = *vm.world;
    Property* members = w.prop_of(self, "Members");
    if (!members || members->pk != PropKind::Array ||
        prop_element_stride(prop_inner(members)) != sizeof(Object*))
        vm.fail(&f, "invalid AITeam.Members");
    auto& list = *reinterpret_cast<ScriptArray*>(self->props + members->offset);
    auto** values = static_cast<Object**>(list.data);
    int32_t count = 0;
    bool member = false;
    for (int32_t i = 0; i < list.num; ++i) {
        if (values[i] == controller) member = true;
        else if (!add) values[count++] = values[i];
    }
    if (add) {
        if (!w.get_object(self, "Leader")) w.set_object(self, "Leader", controller);
        if (!member) {
            const int32_t index = list.num;
            array_resize(list, index + 1, sizeof(Object*));
            static_cast<Object**>(list.data)[index] = controller;
            note_reference(self, controller);
        }
        w.call_with_object(controller, names().make("OnNewTeam"), self, "OnNewTeam");
        w.call_with_object(self, names().make("OnMemberAdded"), controller, "OnMemberAdded");
    } else {
        if (w.get_object(self, "Leader") == controller)
            w.set_object(self, "Leader", count ? values[0] : nullptr);
        if (count != list.num) array_resize(list, count, sizeof(Object*));
        w.call_with_object(self, names().make("OnMemberRemoved"), controller, "OnMemberRemoved");
    }
}

// TdAIManager.SetLastSeenLocation is a pure retail native. Its cooked callers
// (AITeam.NoticedEnemy) pass the spotted enemy pawn, and the consumer
// (TdAIController.TestLastKnownLocationVisible) reads the manager's
// LastSeenLocation vector and resets it through CheckedLastSeenLocation, so
// the native records the enemy's current position on the manager and marks
// it unchecked; the optional second parameter is not passed by any caller in
// this cook.
void td_ai_set_last_seen_location(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* enemy = vm.get_object(f);
    Vec3 place{};
    vm.get_struct(f, &place, sizeof place);
    vm.finish(f);
    me_set_last_seen(*vm.world, self, enemy, place);
}

// T#2238, 011E7E40 tests mask 0x60000. Merely having a MoveTarget
// does not imply that the controller is walking toward a node.
void td_ai_is_walking_to_node(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, vm.world && (vm.world->get_bool(self, "bIsWalkingToNode") ||
                                   vm.world->get_bool(self, "bWaitForRotation")));
}

// PC 0x01171a70, the shared ease helper: linear interpolation toward the
// target by clamp(dt*rate, 0, 1) of the remaining difference, snapping to the
// target once the squared difference falls below 1e-4.
float retail_ease(float current, float target, float dt, float rate) {
    if (!(dt != 0.f) || current == target) return current;
    const float diff = target - current;
    if (diff * diff < 0.0001f) return target;
    return current + diff * std::clamp(dt * rate, 0.f, 1.f);
}

// TdBotPawn::InterpolateSlope. The PC body derives the slope angle from the
// Floor normal pitch relative to the pawn facing (positive uphill, negative
// downhill) and eases InterpolatedSlope toward it at a rate of 5/s with the
// shared helper above. Floor is authored as a zero vector until the movement
// code first resolves a contact; retail runs the same math either way.
void td_bot_interpolate_slope(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const Vec3 floorv = w.get_vec(self, "Floor");
    const Rot3 rotation = w.get_rot(self, "Rotation");
    float forward[3];
    rot_to_vector(rotation.pitch, rotation.yaw, forward);
    int32_t floor_rot[3];
    vector_to_rot(&floorv.x, floor_rot);
    const float pitch_deg = float(floor_rot[0]) * (360.f / 65536.f);
    float angle = 90.f - pitch_deg;
    const float dot = floorv.x * forward[0] + floorv.y * forward[1] + floorv.z * forward[2];
    if (dot >= 0.f) angle = -angle;
    const float current = w.get_float(self, "InterpolatedSlope");
    w.set_float(self, "InterpolatedSlope", retail_ease(current, angle, dt, 5.f));
}

// TdFocusHandler (012397D0, 01239820, 01239A40). CurrentFocus=3
// requests the direction of movement and has no point in the world.
}  // namespace

bool has_focus(World& w, Object* handler) {
    const auto kind = w.get_byte(handler, "CurrentFocus");
    return kind == 1 || kind == 2 || kind == 4;
}

namespace {

Vec3 focus_location(World& w, Object* handler) {
    switch (w.get_byte(handler, "CurrentFocus")) {
    case 1: return w.get_vec(handler, "FocusPoint");
    case 2: return w.get_vec(w.get_object(w.get_object(handler, "myOwner"), "Player"), "FocusLocation");
    case 4: return w.get_vec(w.get_object(handler, "FocusedActor"), "Location");
    default: return {};
    }
}

void td_has_focus(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    if (result) put_bool(result, has_focus(*vm.world, self));
}

void td_focus_location(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    if (result) put_vec(result, focus_location(*vm.world, self));
}

void td_get_focus(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 unused{};
    auto* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&unused));
    vm.finish(f);
    const bool valid = has_focus(*vm.world, self);
    if (valid && out) put_vec(out, focus_location(*vm.world, self));
    if (result) put_bool(result, valid);
}

// 011F8B90 prepares both yaw tracks even when CanDoMove ultimately
// declines the turn. An unset focus uses the current pawn orientation.
void bot_turn_standing_leg_turn_angle(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(self, "PawnOwner");
    float angle = 0.f;
    if (pawn) {
        auto* bot = w.get_object(pawn, "myController");
        const int yaw = w.get_rot(pawn, "Rotation").yaw;
        const int leg = read_int(w, pawn, "LegRotation");
        write_int(w, self, "InitialPawnRotationYaw", yaw);
        write_int(w, self, "InitialLegRotationYaw", leg);
        w.set_float(self, "TimeIntoRotation", 0.f);
        const bool track = !w.get_bool(self, "bIsFocusPointSet") && w.get_object(bot, "myEnemy");
        if (track) w.set_vec(self, "FocusPoint", focus_location(w, w.get_object(bot, "PawnFocus")));
        const Vec3 point = w.get_vec(self, "FocusPoint");
        const Vec3 at = w.get_vec(pawn, "Location");
        int target = yaw;
        if (point.x || point.y || point.z)
            target = MeBotTurn::yaw_of({point.x - at.x, point.y - at.y, point.z - at.z});
        int body_delta = signed_yaw(target - yaw);
        int leg_delta = signed_yaw(target - leg);
        const bool rotate = !track || std::abs(body_delta) * (360.f / 65536.f) > 20.f;
        w.set_bool(self, "bRotatePawn", rotate);
        if (!rotate) {
            // The two branches at 011F8D74 both select -19 degrees for
            // finite deltas. Keep the signed, rounded offset in UE units.
            leg_delta = signed_yaw(leg_delta - 3459);
        } else if (std::abs(leg_delta) > 16384 && body_delta * leg_delta < 0) {
            body_delta += body_delta > 0 ? -65536 : 65536;
        }
        write_int(w, self, "DeltaRotationYaw", body_delta);
        write_int(w, self, "DeltaLegRotationYaw", leg_delta);
        angle = leg_delta * (360.f / 65536.f);
    }
    if (result) std::memcpy(result, &angle, sizeof angle);
}

// ATdAIController::IsAIBlockingPath (011EA650): the first policeman of the
// manager who stands on the straight way to pos, never the player. Script
// makes a policeman walk behind him. The time to reach him counts at the full
// speed of the gait, not at the present speed, less his own speed that way.
void td_ai_is_blocking_path(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 pos{};
    vm.get_struct(f, &pos, sizeof pos);
    const float min_time = vm.get_float(f);
    float min_dist = vm.get_float(f);
    if (!vm.last_parm_given()) min_dist = -1.f;
    vm.finish(f);
    auto& w = *vm.world;
    Object* hit = nullptr;
    auto* mine = w.get_object(self, "Pawn");
    auto* bot = w.get_object(self, "myPawn");
    auto* manager = w.get_object(self, "AIManager");
    if (mine && bot && manager) {
        if (min_dist < 0.f) min_dist = 2.f * w.get_float(w.get_object(mine, "CylinderComponent"), "CollisionRadius");
        const Vec3 start = w.get_vec(mine, "Location");
        const Vec3 way{pos.x - start.x, pos.y - start.y, pos.z - start.z};
        const float length = detmath::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
        const float speed = w.get_float(bot, w.get_bool(bot, "bIsWalking") ? "AnimationWalkSpeed" : "AnimationRunSpeed");
        const auto peers = apt::property(manager, "AIControllers");
        const int count = length != 0.f ? peers.array().num : 0;
        const Vec3 dir = count ? Vec3{way.x / length, way.y / length, way.z / length} : Vec3{};
        for (int i = 0; i < count && !hit; ++i) {
            auto* peer = peers.element(i).object();
            auto* other = peer ? w.get_object(peer, "myPawn") : nullptr;
            if (!other || other == mine || read_int(w, other, "Health") <= 0) continue;
            const Vec3 at = w.get_vec(other, "Location");
            const Vec3 rel{at.x - start.x, at.y - start.y, at.z - start.z};
            const float along = rel.x * dir.x + rel.y * dir.y + rel.z * dir.z;
            if (!(along > 0.f) || rel.x * rel.x + rel.y * rel.y + rel.z * rel.z < 1.e-8f) continue;
            if (min_time != 0.f) {
                const Vec3 v = w.get_vec(other, "Velocity");
                if (along / (speed - (v.x * dir.x + v.y * dir.y + v.z * dir.z)) > min_time) continue;
            } else if (along > length + min_dist) {
                continue;
            }
            const float x = rel.x - dir.x * along, y = rel.y - dir.y * along, z = rel.z - dir.z * along;
            if (min_dist > detmath::sqrt(x * x + y * y + z * z)) hit = other;
        }
    }
    if (result) std::memcpy(result, &hit, sizeof hit);
}

void td_bot_is_crouching(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    const uint32_t crouching = me_bot_crouches(*vm.world, self);
    if (result) std::memcpy(result, &crouching, sizeof crouching);
}

// ATdBotPawn::GetViewpointLocation (012333A0): 50 above his centre, 5 below
// it when he crouches, his eye bone in cover. Script keeps both every tick;
// what he sees and the direction to his enemy start there.
void td_bot_get_viewpoint_location(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    const bool force_crouch = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    Vec3 out = w.get_vec(self, "Location");
    if (auto* bot = w.get_object(self, "myController")) {
        if (!w.get_bool(bot, "IsInCover")) {
            out.z += force_crouch || me_bot_crouches(w, self) ? -5.f : 50.f;
        } else {
            w.event_parms(w.get_object(self, "Mesh3p"), "GetBoneLocation", [&](Function* fn, uint8_t* args) {
                const Name eye = names().make("EyeJoint");
                std::memcpy(args + fn->find_prop(names().make("BoneName"))->offset, &eye, sizeof eye);
            }, [&](Function* fn, const uint8_t* args) { std::memcpy(&out, args + fn->return_prop->offset, sizeof out); });
        }
    }
    if (result) std::memcpy(result, &out, sizeof out);
}

// ATdBotPawn::TdSetRotation (01232EE0): the end of a turn on the spot, the
// change from a walk to a run and a vault set his heading with it. The body
// (00EEF970, a move without a delta) is not enough: the direction he walks
// along follows it and his turn starts again from rest. A policeman who kept
// the old direction ran back along it and turned round again.
void td_bot_td_set_rotation(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Rot3 rotation{};
    vm.get_struct(f, &rotation, sizeof rotation);
    vm.finish(f);
    me_bot_set_rotation(*vm.world, self, rotation);
    const uint32_t applied = 1;
    if (result) std::memcpy(result, &applied, sizeof applied);
}

// ATdBotPawn::UpdateHitReaction 01236510: a policeman who is shot flinches. The aim of two nodes
// bends his body: the second goes to the side of the hit, the first follows it. The hit pushes them for the time of the
// blend in, then they die away.
void td_bot_update_hit_reaction(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const auto aim_of = [&](const char* key) {
        const auto at = apt::property(w.get_object(self, key), "Aim");
        return reinterpret_cast<float*>(const_cast<uint8_t*>(at.data));
    };
    float* const slow = aim_of("HitReactionNode");
    float* const quick = aim_of("HitReactionNode2");
    if (!slow || !quick) return;
    if (w.get_float(self, "PhysicsHitReactionBlendTimer") > 0.f) {
        const auto hit = apt::property(self, "LastPhysHitInfo");
        Vec3 place{}, push{};
        std::memcpy(&place, hit.field("HitLocation").data, sizeof place);
        std::memcpy(&push, hit.field("Momentum").data, sizeof push);
        const Rot3 turned = w.get_rot(self, "Rotation");
        // The first two axes of rot_axes, with the products in the order of the PC (004A0D70).
        const auto& m = UeMath::get();
        const float sp = m.sin_u(turned.pitch), sy = m.sin_u(turned.yaw), sr = m.sin_u(turned.roll);
        const float cp = m.cos_u(turned.pitch), cy = m.cos_u(turned.yaw), cr = m.cos_u(turned.roll);
        const float ahead[3] = {cp * cy, cp * sy, sp};
        const float side[3] = {cy * sp * sr - cr * sy, sy * sp * sr + cr * cy, -(cp * sr)};
        const auto against = [&](const float* axis) { return axis[2] * -push.z + axis[1] * -push.y + axis[0] * -push.x; };
        float to[2] = {against(side), against(ahead)};
        // A hit below his middle bends him the other way.
        if (w.get_vec(self, "Location").z > place.z - 30.f) to[1] = -to[1];
        const float scale = w.get_float(self, "PhysicsHitReactionScale");
        for (int i = 0; i < 2; ++i) {
            const char* const key = i ? "HitReactionRelay2" : "HitReactionRelay1";
            const float relay = w.get_float(self, key), next = (to[i] - relay) * (dt * 12.5f) + relay;
            w.set_float(self, key, next);
            quick[i] = scale * next;
            slow[i] += (quick[i] - slow[i]) * (dt * 6.6666665f);
        }
        w.set_float(self, "PhysicsHitReactionBlendOut", 1.f);
        return;
    }
    const float left = w.get_float(self, "PhysicsHitReactionBlendOut");
    if (!(left > 0.f)) return;
    // 01171B10 is an ease in and out, but its second half takes the power of a negative base. With a power of 3 the slow
    // node changes sides at each tick while it dies. With 1.5 the aim of the quick node is no longer a number until the
    // next hit. Nothing shows it: in AT_Cop that node (HitReaction2) follows his weapon and does not read its Aim.
    const float a = 1.f - left;
    const double base = a < .5f ? a + a : (a - 1.f) + (a - 1.f);
    const auto ease = [&](double power) { return a < .5f ? .5 * power : -.5 * power + 1.; };
    const double slows = ease(base * base * base), quicks = ease(base * std::sqrt(base));
    for (int i = 0; i < 2; ++i) {
        slow[i] = float(slow[i] - slows * slow[i]);
        quick[i] = float(quick[i] - quicks * quick[i]);
    }
    const float time = w.get_float(self, "PhysicsHitReactionBlendOutTime");
    w.set_float(self, "PhysicsHitReactionBlendOut", time > 0.f ? left - dt / time : 0.f);
}

}  // namespace

// 0120B690, advance the body and leg axes over the authored clip.
void tick_bot_turn(World& w, Object* pawn, Object* move, float dt) {
    const float elapsed = w.get_float(move, "TimeIntoRotation") + dt;
    w.set_float(move, "TimeIntoRotation", elapsed);
    const float duration = w.get_float(move, "RotationTime");
    if (!(duration > 0.f)) return;
    const float t = elapsed / duration;
    if (w.get_bool(move, "bRotatePawn")) {
        auto r = w.get_rot(pawn, "Rotation");
        r.yaw = ue_trunc(read_int(w, move, "InitialPawnRotationYaw") +
                         t * read_int(w, move, "DeltaRotationYaw"));
        w.set_rot(pawn, "Rotation", r);
    }
    write_int(w, pawn, "LegRotation", ue_trunc(read_int(w, move, "InitialLegRotationYaw") +
              t * read_int(w, move, "DeltaLegRotationYaw")));
}

// ATdBotPawn::TickSpecial 01233B30, after the pawn's own. While a clip turns the
// legs away from the body, the place of the hips inside that clip follows the
// legs. The root of the rig has its height along Y, so the turn is a pitch.
void tick_bot_legs(World& w, Object* pawn) {
    const int yaw = w.get_rot(pawn, "Rotation").yaw;
    if (auto* clip = active_slot_sequence(w, w.get_object(pawn, "CustomFullBodyNode3p"))) {
        const bool turned = w.get_bool(pawn, "bUseLegRotationHack2");
        if (turned)
            if (auto* p = w.prop_of(clip, "AdjustForLegRotationSpaceHack"); p && p->size() == 64) {
                const int leg = signed_yaw(read_int(w, pawn, "LegRotation") - yaw);
                float m[4][4]{};
                rot_axes(leg, 0, 0, m[0], m[1], m[2]);
                m[3][3] = 1.f;
                std::memcpy(clip->props + p->offset, m, sizeof m);
            }
        w.set_bool(clip, "bUseLegRotationHack2", turned);
    }
    if (!w.get_bool(pawn, "bUseLegRotation")) write_int(w, pawn, "LegRotation", yaw);
}

// 012329D0 turns the aim from the weapon towards the focus, at twice the turning
// speed of the bot. The aim nodes of his body follow it.
void turn_bot_aim(World& w, Object* bot, Object* pawn, Vec3 to) {
    perf::RootZone<perf::RootAim> root;
    auto* body = animtree_runtime(w, w.get_object(pawn, "Mesh"));
    Vec3 from{};
    if (!body || !body->bone_transform(names().make("RightWeapon"), 0, &from, nullptr)) return;
    const float way[3] = {to.x - from.x, to.y - from.y, to.z - from.z};
    int32_t want[3];
    vector_to_rot(way, want);
    const auto rate = w.get_rot(bot, "RotationRate");
    const float dt = w.get_float(pawn, "ThisTick") * 2.f;
    const auto turn = [dt](int now, int to, int speed) {
        const int step = std::abs(int(std::nearbyint(float(speed) * dt)));
        int way = int16_t(to - now);
        if (way == -32768 && (now & 65535) > (to & 65535)) way = 32768;  // 00EFAF60: half a turn goes on past zero
        return (now + std::clamp(way, -step, step)) & 65535;
    };
    const auto aim = w.get_rot(bot, "AimingRotation");
    w.set_rot(bot, "AimingRotation", {turn(aim.pitch, want[0], rate.pitch), turn(aim.yaw, want[1], rate.yaw),
                                      turn(aim.roll, 0, rate.roll)});
}

// ATdAIController's 011E8FE0, which AController::Tick (00B51950) calls last.
// An aiming bot wants to face its focus, whatever it is standing on; the
// pawn's rotation physics then turns it.
void tick_bot_focus(World& w, Object* bot, bool in_helicopter) {
    if (!w.get_object(bot, "Pawn")) return;
    auto* pawn = w.get_object(bot, "myPawn");
    if (!pawn || !w.is_live(pawn)) return;
    if (in_helicopter) {
        // ATdAI_HeliSniper 011EB420: he aims straight at her from 50 units above his centre. The helicopter turns
        // him, so he wants the rotation that he has, legs too.
        auto* her = w.get_object(bot, "Player");
        if (!her) return;
        const auto at = w.get_vec(pawn, "Location"), to = w.get_vec(her, "Location");
        const float way[3] = {to.x - at.x, to.y - at.y, to.z - (at.z + 50.f)};
        int32_t aim[3];
        vector_to_rot(way, aim);
        w.set_rot(bot, "AimingRotation", {aim[0], aim[1] & 65535, 0});
        const auto now = w.get_rot(pawn, "Rotation");
        w.set_rot(pawn, "DesiredRotation", now);
        write_int(w, pawn, "LegRotation", now.yaw);
        w.set_rot(bot, "Rotation", now);
        return;
    }
    auto* focus = w.get_object(bot, "PawnFocus");
    if (!has_focus(w, focus) || !w.get_bool(bot, "bAllowFocus")) {
        w.set_rot(pawn, "DesiredRotation", w.get_rot(pawn, "Rotation"));
    } else {
        const auto at = w.get_vec(pawn, "Location"), to = focus_location(w, focus);
        if (w.get_bool(bot, "bAllowFocusRotation") && !w.get_bool(pawn, "bIsUsingRootRotation") &&
            w.get_byte(w.get_object(pawn, "myAnimationController"), "AimState") == 1)
            w.set_rot(pawn, "DesiredRotation",
                      {0, MeBotTurn::yaw_of({to.x - at.x, to.y - at.y, to.z - at.z}) & 65535, 0});
        turn_bot_aim(w, bot, pawn, to);
    }
    w.set_rot(bot, "Rotation", w.get_rot(pawn, "Rotation"));
}

void register_bot_natives(Vm& vm) {
    register_me_ai_natives(vm);
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"TdGame.TdBotPawn.OnContentLoaded", empty_no_parm_native},
        {"TdGame.AITemplate.GetClassFromName", td_template_get_class_from_name},
        // No native AI timeline is allocated here. Let Destroyed continue
        // through the scripted manager, team and cover-controller cleanup.
        {"TdGame.TdAIController.RemoveFromTimeline", empty_no_parm_native},
        {"TdGame.TdAIController.SetBestAnchor", td_ai_set_best_anchor},
        {"TdGame.TdAI_Riot.SetBestAnchor", td_riot_set_best_anchor},
        {"TdGame.TdAI_Riot.IsWide", td_riot_is_wide},
        {"TdGame.TdAIController.GetNearestAnchor", td_ai_get_nearest_anchor},
        {"TdGame.TdAIController.CanBeAnchor", td_ai_can_be_anchor},
        {"TdGame.TdAIController.UpdateAnchor", td_ai_update_anchor},
        // 011E8010, 011E8020 and 011E8030 only return: these bots do not walk.
        {"TdGame.TdAI_HeliSniper.UpdateAnchor", empty_no_parm_native},
        {"TdGame.TdAI_Gunner.UpdateAnchor", empty_no_parm_native},
        {"TdGame.TdAI_Tutorial.UpdateAnchor", empty_no_parm_native},
        {"TdGame.TdAI_Tutorial.SetBestAnchor", empty_no_parm_native},
        {"TdGame.TdAttackPathNode.PointInside", td_point_inside<false>},
        {"TdGame.TdSniperSpot.PointInside", td_point_inside<true>},
        {"TdGame.TdAIController.SetMoveTarget", td_ai_set_move_target},
        {"TdGame.TdAIController.IsWalkingToNode", td_ai_is_walking_to_node},
        {"TdGame.TdWeapon.LOINotify", td_weapon_loi_notify},
        {"TdGame.TdPawn.CanDropWeapon", td_pawn_can_drop_weapon},
        {"TdGame.TdAIManager.GetNumberOfFriendsWithinRadius2D", me_voice_friends},
        {"TdGame.TdAIManager.SetLastSeenLocation", td_ai_set_last_seen_location},
        {"TdGame.AITeam.AddMember", td_ai_team_member<true>},
        {"TdGame.AITeam.RemoveMember", td_ai_team_member<false>},
        {"TdGame.TdBotPawn.SetAnchor", td_bot_set_anchor},
        {"TdGame.TdBotPawn.InitMoveObjects", td_bot_init_move_objects},
        {"TdGame.TdBotPawn.UpdateWalkingState", td_bot_update_walking_state},
        {"TdGame.TdBotPawn.IsBusyCrouching", td_bot_is_busy_crouching},
        {"TdGame.TdBotPawn.UpdateLeaning", td_bot_update_leaning},
        {"TdGame.TdBotPawn.InterpolateSlope", td_bot_interpolate_slope},
        {"TdGame.TdFocusHandler.HasFocus", td_has_focus},
        {"TdGame.TdFocusHandler.GetFocusLocation", td_focus_location},
        {"TdGame.TdFocusHandler.GetFocus", td_get_focus},
        {"TdGame.TdMove_BotTurnStanding.CalculateLegTurnAngle", bot_turn_standing_leg_turn_angle},
        {"TdGame.TdAIController.IsAIBlockingPath", td_ai_is_blocking_path},
        {"TdGame.TdBotPawn.IsCrouching", td_bot_is_crouching},
        {"TdGame.TdBotPawn.GetViewpointLocation", td_bot_get_viewpoint_location},
        {"TdGame.TdBotPawn.TdSetRotation", td_bot_td_set_rotation},
        {"TdGame.TdAIAnimationController.IsBusyCrouching", td_ai_anim_is_busy_crouching},
        {"TdGame.TdAIAnimationController.IsBusyMelee", td_ai_anim_is_busy_melee},
        {"TdGame.TdAIAnimationController.IsInMeleeState", td_ai_anim_in_melee_state},
        {"TdGame.TdAIController.IsMoving", td_ai_is_moving},
        {"TdGame.TdBotPawn.GetIgnoreMoveInput", td_bot_ignores_move_input},
        {"TdGame.TdBotPawn.UpdateHitReaction", td_bot_update_hit_reaction},
        {"Engine.PhysicsAssetInstance.SetAllBodiesFixed", set_all_bodies_fixed},
        {"Engine.PhysicsAssetInstance.SetNamedBodiesFixed", set_named_bodies_fixed},
        {"Engine.PhysicsAssetInstance.SetAngularDriveScale", no_bodies<'f', 'f', 'f'>},
        {"Engine.PhysicsAssetInstance.SetAllMotorsAngularDriveStrength", no_bodies<'f', 'f', 'f', 'o'>},
        {"Engine.PhysicsAssetInstance.SetNamedMotorsAngularPositionDrive", no_bodies<'b', 'b', 'n', 'o', 'b'>},
    };
    for (const auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
}

Levels parse_levels(std::istream& stream) {
    Levels levels;
    std::set<std::string> seen;
    const campaign::ChapterSpec* chapter = nullptr;
    for (std::string s; stream >> s;) {
        if (levels.empty()) chapter = campaign::chapter_for_map(s);
        const auto* disk = !chapter ? nullptr : levels.empty() ? &chapter->persistent : chapter->sublevel(s);
        if (!disk || *disk != s || !seen.insert(NameTable::lower(s)).second)
            throw std::runtime_error("invalid or duplicate chapter level: " + s);
        levels.push_back(s);
    }
    if (stream.bad() || !stream.eof() || levels.empty())
        throw std::runtime_error("expected persistent-first chapter manifest");
    // Legacy Edge callers also parse ordered subsets. boot() always
    // validates a complete restore set before opening any package.
    if (chapter == campaign::chapter_for_id("SP01a")) return levels;
    return campaign::chapter_levels(levels);
}

Levels read_levels(const std::string& file) {
    auto stream = amr::vfs::input(file);
    if (!stream) throw std::runtime_error("cannot read " + file);
    return parse_levels(stream);
}

Levels packages(const Levels& levels) {
    const auto* chapter = levels.empty() ? nullptr : campaign::chapter_for_map(levels.front());
    if (chapter && !chapter->assets.empty()) return campaign::chapter_packages(levels);
    auto names = campaign::startup_packages();
    names.insert(names.end(), levels.begin(), levels.end());
    return names;
}

void boot(MeRuntime& rt, const std::string& data, const std::string& plain,
          const Levels& levels, const std::string& language) {
    std::string why;
    auto& lk = rt.linker;
    if (!lk.packages().empty()) throw std::logic_error("expected fresh story runtime");
    const auto required = campaign::chapter_packages(levels);
    const auto& assets = campaign::chapter_for_map(levels.front())->assets;
    rt.data_root = data;
    const auto begin = activation_clock();
    const auto before = body_blob_counters();
    const auto io_before = io_counters();
    (void)take_native_export_errors();  // drop any previous runtime's leftovers
    if (!load_pc_config(data + "/game", language, &rt.config, &why)) throw std::runtime_error(why);
    const auto open_begin = activation_clock();
    for (const auto& name : required) {
        auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p && (name == "TdSharedContent" || name == "TdSpContent" ||
                   std::find(assets.begin(), assets.end(), name) != assets.end()))
            p = Package::load_file(data + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p || !p->summary().is_me()) throw std::runtime_error(name + ": expected v536/43 " + why);
        lk.add_package(std::move(p));
    }
    if (me_real_menus) add_me_menu_packages(lk, data, language);
    const auto link_begin = activation_clock();
    const bool linked = lk.link();
    const auto instantiate_begin = activation_clock();
    const auto& s = lk.stats();
    if (!lk.errors().empty()) throw std::runtime_error(lk.errors().front());
    if (!linked || lk.profile() != GameProfile::MirrorsEdge || s.imports_unresolved ||
        s.fields_failed || s.scripts_failed || s.scripts_ok != s.scripts)
        throw std::runtime_error("incomplete story link");
    auto& st = rt.instances;
    const bool built = instantiate_all(lk, &st, [&] { rt.applied = apply_config(lk, rt.config, rt.config); });
    const auto instantiated = activation_clock();
    if (!st.errors.empty()) throw std::runtime_error(st.errors.front());
    if (!built || st.failures || st.cdos != s.classes || st.tags_failed || st.size_mismatch ||
        st.unknown_props || st.bad_array_index || st.unsupported_props || st.enum_value_missing ||
        rt.applied.import_failed || rt.applied.objects_missing)
        throw std::runtime_error("incomplete story instances/config");
    for (const auto& p : lk.packages()) {
        if (!p->io_error().empty()) throw std::runtime_error(p->io_error());
        p->release_bodies();
    }
    rt.vm = std::make_unique<Vm>(lk);
    rt.vm->register_core_natives();
    const auto blobs = body_blob_delta(before);
    const auto io = io_delta(io_before);
    using std::to_string;
    // Missing/malformed stamps bypass BodyBlob::open entirely.
    const auto misses = blobs.packages == 0
        ? (package_body_blob_enabled() ? "no valid me-boot.id" : "disabled") : blobs.misses;
    boot_log(data, "amb1=" + to_string(blobs.used) + "/" + to_string(lk.packages().size()) +
                   " bodies=" + to_string(blobs.bodies) + " misses=" + misses +
                   " link_instances_ms=" + to_string((activation_clock() - begin) / 1000) +
                   " config_us=" + to_string(open_begin - begin) +
                   " open_us=" + to_string(link_begin - open_begin) +
                   " link_us=" + to_string(instantiate_begin - link_begin) +
                   " instantiate_us=" + to_string(instantiated - instantiate_begin) +
                   " reads=" + to_string(io.reads) + " disk_bytes=" + to_string(io.disk_bytes) +
                   " read_ms=" + to_string(io.read_us / 1000));
}

namespace {
ScriptArray array(Object* obj, const char* field, PropKind kind) {
    auto* p = obj && obj->cls ? obj->cls->find_prop(names().make(field)) : nullptr;
    if (!p || !obj->props || p->pk != kind || p->elem_size != sizeof(ScriptArray) ||
        (kind == PropKind::Array && prop_element_stride(prop_inner(p)) != sizeof(Object*)))
        throw std::runtime_error(std::string("bad story field: ") + field);
    ScriptArray value;
    std::memcpy(&value, obj->props + p->offset, sizeof value);
    return value;
}
}  // namespace

Object* checkpoint(World& world, const std::string& name) {
    if (name.empty()) return nullptr;
    auto* cls = world.linker().find_class("TdGame.TdCheckpoint");
    const auto key = NameTable::lower(name);
    for (auto* actor : world.actors()) {
        if (actor && actor->is_a(cls) &&
            NameTable::lower(str_get(array(actor, "CheckpointName", PropKind::Str))) == key)
            return actor;
    }
    return nullptr;
}

namespace {
void get_client(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    auto* client = story_state(vm, f).client;
    if (result) std::memcpy(result, &client, sizeof client);
}

// 00ad35b0: a store tag and optional LocalPlayer. The map store is
// global (DefaultEngine.ini GlobalDataStoreClasses), not player-local.
void find_store(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    const auto tag = vm.get_name(f);
    vm.get_object(f);
    vm.finish(f);
    auto& story = story_state(vm, f);
    Object* store = self == story.client && tag == vm.world->get_name(story.data, "Tag")
                        ? story.data : nullptr;
    if (result) std::memcpy(result, &store, sizeof store);
}

// TdSPGame.OnLevelCompleted looks up the current package in the ordered
// UIDataProvider_TdMaps list (including the training map at index zero).
void map_index(Vm& vm, Frame& f, Object*, uint8_t* result) {
    const auto filename = NameTable::lower(vm.get_str(f));
    vm.finish(f);
    const auto& files = story_state(vm, f).map_files;
    const auto found = std::find(files.begin(), files.end(), filename);
    const int32_t index = found == files.end() ? -1 : int32_t(found - files.begin());
    if (result) std::memcpy(result, &index, sizeof index);
}

// 41238: 011a0ea0 -> 012a4a90. Empty FString yields None, otherwise
// return the first world checkpoint matching ActiveCheckpoint (_wcsicmp).
void find_current(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto* found = checkpoint(*vm.world, str_get(array(self, "ActiveCheckpoint", PropKind::Str)));
    if (result) std::memcpy(result, &found, sizeof found);
}

// 00d19f40 -> 00d18f20. ShutDown disables cloth on components that never
// acquired a PhysX cloth object. Enabling it would require a real solver.
void set_cloth(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enable = vm.get_bool(f);
    vm.finish(f);
    if (enable) vm.fail(&f, "cloth simulation requires a PhysX cloth provider");
    vm.world->set_bool(self, "bEnableClothSimulation", false);
}
}  // namespace

Levels restore_levels(World& world, Object* start) {
    auto* wi = world.world_info();
    if (!wi || !start || !wi->package || start->package != wi->package)
        throw std::runtime_error("expected a persistent checkpoint");
    const auto refs = array(start, "StreamingLevels", PropKind::Array);
    std::set<Object*> wanted;
    for (int i = 0; i < refs.num; ++i) {
        auto* level = static_cast<Object**>(refs.data)[i];
        if (!level) throw std::runtime_error("invalid checkpoint level");
        wanted.insert(level);  // a set: Subway_p, Factory_p and Scraper_p name some levels twice
    }
    Levels levels{wi->package->name()};
    const auto* spec = campaign::chapter_for_map(levels.front());
    const auto all = array(wi, "StreamingLevels", PropKind::Array);
    for (int i = 0; i < all.num; ++i) {
        auto* level = static_cast<Object**>(all.data)[i];
        if (!wanted.erase(level)) continue;
        const auto name = names().str(world.get_name(level, "PackageName"));
        const auto* disk = spec ? spec->sublevel(name) : nullptr;
        if (!disk) throw std::runtime_error("unknown checkpoint level " + name);
        levels.push_back(*disk);
    }
    if (!wanted.empty()) throw std::runtime_error("checkpoint descriptor not in WorldInfo");
    return levels;
}

Session::Session(MeRuntime& runtime)
    : scene(runtime), runtime_(runtime) {}

Session::~Session() {
    // Flush legacy unseeded Pt2 additions once, outside the activation tick.
    begin_exit_step("collision receipt, a file write");
    hashes_.save_receipt();
    begin_exit_step("player and streaming");
    if (scene.world.kismet()) scene.world.kismet()->set_action_observer({});
    if (hud_)
        if (auto* audio = audio_instance(*runtime_.vm)) {
            audio->set_voice_observer({});
            audio->set_caption_observer({});
        }
    menus_.reset();
    player_.reset();
    streaming.reset();
    begin_exit_step("session members and world");
    if (runtime_.vm->me_state == &state_) runtime_.vm->me_state = nullptr;
}

namespace {
// What TdCheckpoint.OnTdCheckpoint asks before it takes the checkpoint: input 0 has the impulse, and the player is not dead.
// Before the login there is nobody to ask.
bool takes_checkpoint(World& w, Object* op, Object* target) {
    if (!w.get_bool(op, "bCallHandler")) return false;
    if (!w.local_player()) return true;
    auto* pc = w.local_player()->controller();
    bool takes = false;
    w.event_parms(target, "ShouldDoCheckpoint", [&](Function* fn, uint8_t* parms) {
        if (auto* p = fn->find_prop(names().make("PC"))) std::memcpy(parms + p->offset, &pc, sizeof pc);
    }, [&](Function* fn, const uint8_t* parms) {
        for (auto* p : fn->own_props)
            if ((p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Bool) takes = bool_get(p, parms + p->offset);
    });
    return takes;
}

bool contains(const Levels& levels, const std::string& level) {
    return std::find(levels.begin(), levels.end(), level) != levels.end();
}

struct PreparedCollision {
    std::string level;
    std::unique_ptr<CollisionGeometry> collision, volumes;
    LevelCollisionIdentity::Cost cost;

    // The cooked file holds what stands still. A blocking volume that moves (the one on the van of the convoy) is read from its level.
    void attach(MeWorld& scene, const std::vector<Object*>& level_volumes) {
        std::string error;
        if (!collision->require_solids(level, &error)) throw std::runtime_error(error);
        auto& lk = scene.world.linker();
        const auto* blocking = lk.find_class("Engine.BlockingVolume");
        std::vector<Object*> moving;
        for (auto* volume : level_volumes)
            if (volume->package && volume->package->name() == level && volume->is_a(blocking) &&
                !scene.world.get_bool(volume, "bStatic")) moving.push_back(volume);
        if (!moving.empty() && !collision->bind_moving_brushes(lk, std::move(moving), &error)) throw std::runtime_error(error);
        if (!scene.collision.adopt(level, std::move(collision)) ||
            (volumes && !scene.volumes.adopt(level, std::move(volumes))))
            throw std::runtime_error("cannot attach collision: " + level);
    }
};

struct CollisionLoad {
    std::shared_ptr<PrivateCollision> ahead;
    LevelCollisionIdentity id;
    LevelCollisionWalk walk;
    CollisionGeometry::BindCursor cursor;
    PreparedCollision result;
};

bool read_collision(const campaign::ChapterSpec& chapter, MeWorld& scene,
                    LevelCollisionSourceHashes& hashes, const std::string& level,
                    const std::string& directory, const Levels& zones, CollisionLoad& load,
                    const LevelCollisionProviders* providers = nullptr, uint64_t deadline = 0) {
    auto& lk = scene.world.linker();
    auto& id = load.id;
    auto& ahead = load.ahead;
    auto& result = load.result;
    std::string why;
    if (ahead && load.walk.phase == LevelCollisionWalk::Start)
        hashes.remember_sample(ahead->path, ahead->version, ahead->sample);
    if (load.walk.phase != LevelCollisionWalk::Done) {
        load.walk.key_only = true;
        if (!level_collision_identity(lk, level, "", &id, &why, &hashes, 3, true, providers,
                                      &load.walk, deadline))
            throw std::runtime_error(level + ": " + why);
        if (load.walk.phase != LevelCollisionWalk::Done ||
            (deadline && step_watch.mark("identity") >= deadline)) return false;
    }
    auto bind = [&](const char* suffix, PrivateCollision* prepared,
                    std::unique_ptr<CollisionGeometry>& destination, CollisionMeshList* known) {
        if (prepared && prepared->geometry && prepared->key == id.key &&
            prepared->geometry->bind_level_cooked(lk, id.sources, nullptr, &load.cursor, deadline)) {
            if (!load.cursor.done) return false;
            prepared->bound = true;
            destination = std::move(prepared->geometry);
            return true;
        }
        auto image = std::make_unique<CollisionGeometry>();
        std::string file = directory + "/" + level + suffix;
        if (!zones.empty()) {
            // The same UPK may have several ALC3s with different field roots.
            // Only probe the key when there is a choice. The final candidate
            // goes through the normal identity and payload checks directly.
            file.clear();
            for (size_t i = 0; i < zones.size(); ++i) {
                if (zones[i].empty() || !contains(chapter.providers(i), level)) continue;
                if (!file.empty() && alc3_matches_key(file, id.key)) break;
                file = zones[i] + "/collision/" + level + suffix;
            }
            if (file.empty()) throw std::runtime_error("unstaged collision " + level + suffix);
        }
        if (!image->load_level_cooked(file, lk, id.key, id.sources, &why, 3, known))
            throw std::runtime_error(file + ": " + why);
        destination = std::move(image);
        return true;
    };
    if (!result.collision) {
        if (!bind(".alc", ahead.get(), result.collision, scene.collision.meshes.get())) return false;
        result.level = level;
        result.cost = id.cost;
        if (contains(chapter.volume_levels, level)) {
            me_volume_key(id.key);
            load.cursor = {};
        }
    }
    return !contains(chapter.volume_levels, level) ||
        bind(".volumes.alc", ahead ? ahead->volumes.get() : nullptr, result.volumes, scene.volumes.meshes.get());
}

LevelCollisionIdentity::Cost adopt_collision(const campaign::ChapterSpec& chapter,
                                            MeWorld& scene, LevelCollisionSourceHashes& hashes,
                                            const std::string& level, const std::string& directory,
                                            const Levels& zones) {
    CollisionLoad load;
    read_collision(chapter, scene, hashes, level, directory, zones, load);
    std::vector<Object*> volumes;
    auto& lk = scene.world.linker();
    const auto* volume = lk.find_class("Engine.Volume");
    for (size_t i = 0; i < lk.packages().size(); ++i) {
        if (lk.packages()[i]->name() != level) continue;
        for (auto* object : lk.package_exports(i))
            if (object && !(object->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) && object->is_a(volume)) volumes.push_back(object);
    }
    load.result.attach(scene, volumes);
    return load.result.cost;
}
}  // namespace

Object* weapon_mesh(Linker& lk, const Class* bot, bool local) {
    const auto path = apt::property(bot ? bot->cdo : nullptr, "MainWeaponClass").as<ScriptArray>(PropKind::Str);
    return weapon_class_mesh(lk, path.data ? lk.find_class(str_get(path)) : nullptr, local);
}

Object* weapon_class_mesh(Linker& lk, const Class* type, bool local) {
    auto* component = apt::property(type ? type->cdo : nullptr, local ? "Mesh1p" : "Mesh3p").object();
    auto* mesh = animtree_loaded_mesh(lk, apt::property(component, "SkeletalMesh").object());
    return mesh && mesh->package && mesh->export_index >= 0 ? mesh : nullptr;
}

void template_weapons(Linker& lk, const Class* bot, std::vector<GivenWeapon>& out) {
    const auto give = [&](apt::Value value) {
        const auto text = value.as<ScriptArray>(PropKind::Str);
        if (!text.data || text.num < 2) return;
        const auto path = str_get(text);
        out.push_back({nullptr, lk.find_class(path), path, 1});
    };
    if (!bot || !bot->cdo) return;
    give(apt::property(bot->cdo, "MainWeaponClass"));
    const auto others = apt::property(bot->cdo, "OtherWeaponClasses");
    for (int i = 0; i < others.array().num; ++i) give(others.element(i));
}

// AITemplate.ShieldClass is the inventory whose Activate puts its mesh on the ShieldSocket of the man.
static Object* template_shield(Linker& lk, const Object* cdo) {
    const auto value = apt::property(cdo, "ShieldClass");
    const auto text = value.as<ScriptArray>(PropKind::Str);
    const auto* type = value.object() ? lk.find_class(value.object()->path()) : text.data && text.num > 1 ? lk.find_class(str_get(text)) : nullptr;
    return type ? weapon_class_mesh(lk, type, false) : nullptr;
}

// PC script TdBotPawn.SetupTemplate: only an officer of the patrol with one of two profiles gets the separate head that
// his template names.
BotLook template_look(Linker& lk, const Class* bot) {
    BotLook look;
    auto* cdo = bot ? bot->cdo : nullptr;
    const auto text = [&](const char* field) {
        const auto value = apt::property(cdo, field).as<ScriptArray>(PropKind::Str);
        if (value.data && value.num > 1) return str_get(value);
        const auto name = apt::property(cdo, field).as<Name>(PropKind::Name);
        return name.none() ? std::string() : names().str(name);
    };
    const auto mesh = [&](const char* field) -> Object* {
        const auto path = text(field);
        if (path.empty()) return nullptr;
        auto* found = lk.find(path, "SkeletalMesh");
        if (found && found->package && found->export_index >= 0) return found;
        // Names have no case, and a template writes some otherwise than the package of its mesh.
        const auto wanted = NameTable::lower(path);
        for (auto* o : lk.objects())
            if (o && o->package && o->export_index >= 0 && apt::is_a(o, "SkeletalMesh") && NameTable::lower(o->path()) == wanted) return o;
        look.complete = false;
        return nullptr;
    };
    look.body = mesh("SkeletalMesh");
    const auto* pawn = lk.find_class(text("PawnClass"));
    const auto* patrol = lk.find_class("TdSpContent.TdBotPawn_PatrolCop");
    const auto profile = NameTable::lower(text("ProfileName"));
    if (pawn && patrol && pawn->cdo && pawn->cdo->is_a(patrol) &&
        (profile == "patrolcoponehanded" || profile == "patrolcoponehanded-glock")) look.head = mesh("AdditionalSkeletalMesh");
    look.shield = template_shield(lk, cdo);
    if (!look.shield && (apt::property(cdo, "ShieldClass").object() || !text("ShieldClass").empty())) look.complete = false;
    return look;
}

std::vector<GivenWeapon> given_weapons(Linker& lk, size_t package) {
    std::vector<GivenWeapon> out;
    const auto* weapon = lk.find_class("TdGame.TdWeapon");
    const auto give = [&](Object* from, Object* type, int bots) {
        if (!weapon || !type || type->kind != ObjKind::Class) return;
        auto* cls = static_cast<Class*>(type);
        if (cls->cdo && cls->cdo->is_a(weapon)) out.push_back({from, cls, cls->path(), bots});
    };
    const auto give_all = [&](Object* from, const char* field, Object* owner, int bots) {
        const auto list = apt::property(owner, field);
        for (int i = 0; i < list.array().num; ++i) give(from, list.element(i).object(), bots);
    };
    for (const auto& row : me_level_factories(lk, package)) {
        const bool bot = apt::is_a(row.factory, "TdActorFactoryAI");
        const int count = bot ? std::max(1, apt::property(row.action, "SpawnCount").as<int32_t>(PropKind::Int, 1)) : 0;
        const size_t first = out.size();
        if (bot) template_weapons(lk, td_factory_template(lk, row.action, row.factory), out);
        for (size_t i = first; i < out.size(); ++i) out[i].from = row.action, out[i].bots = count;
        give_all(row.action, "InventoryList", row.factory, count);
        give(row.action, apt::property(row.factory, "InventoryClass").object(), 0);
    }
    for (auto* o : lk.package_exports(package)) {
        if (!o || !o->props || (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject))) continue;
        if (apt::is_a(o, "SeqAct_GiveInventory")) give_all(o, "InventoryList", o, 0);
        else if (apt::is_a(o, "PickupFactory")) give(o, apt::property(o, "InventoryType").object(), 0);
    }
    return out;
}

bool retain_whole = std::getenv("ME_RETAIN_WHOLE") != nullptr;

void retain_story_animations(Linker& lk, const Levels& packages, StoryTemplates* cache) {
    StoryTemplates scratch;
    StoryRetention work;
    retain_story_animations(lk, packages, cache ? *cache : scratch, work, [](const char*) { return false; });
}

bool retain_story_animations(Linker& lk, const Levels& packages, StoryTemplates& templates, StoryRetention& work,
                             const std::function<bool(const char*)>& over) {
    const auto expired = [&](const char* what) { return !retain_whole && over(what); };
    const auto* anim_set = lk.find_class("Engine.AnimSet");
    const auto* skel_mesh = lk.find_class("Engine.SkeletalMesh");
    const auto* crowd = lk.find_class("Engine.SeqAct_CrowdSpawner");
    const auto* bot = lk.find_class("TdGame.TdBotPawn");
    const auto* vehicle = lk.find_class("TdGame.TdVehicle_Helicopter");
    const auto* weapon = lk.find_class("TdGame.TdWeapon");
    const auto* ai = lk.find_class("TdGame.AITemplate");
    const auto* factory = lk.find_class("Engine.ActorFactory");
    const auto* action = lk.find_class("Engine.SeqAct_ActorFactory");
    const auto* spawn = lk.find_class("TdGame.TdActorFactoryAI");
    const auto* group = lk.find_class("Engine.InterpGroup");
    const auto* scene = lk.find_class("Engine.SeqAct_Interp");
    const auto* play = lk.find_class("TdGame.SeqAct_TdAIPlayAnimation");
    const auto* add = lk.find_class("TdGame.SeqAct_TdAddAdditionalAnimSets");
    const auto* skin = lk.find_class("Engine.SkeletalMeshComponent");
    const auto* change = lk.find_class("Engine.SeqAct_SetSkeletalMesh");
    const auto* dummy_fire = lk.find_class("TdGame.SeqAct_TdDummyWeaponFire");
    auto& template_paths = work.template_paths;
    auto& sets = work.sets;
    auto& meshes = work.meshes;
    auto& components = work.components;
    auto& roots = work.roots;
    auto& assets = work.assets;
    auto& ahead = templates.ahead;
    if (!work.listed) ahead = {};
    if (ai && !work.listed) {
        auto record_path = [&](const std::string& path) {
            if (path.empty()) return;
            auto [entry, fresh] = templates.paths.try_emplace(path);
            if (fresh) entry->second = NameTable::lower(path);
            template_paths.insert(entry->second);
        };
        // AITemplate CDOs reside in startup TdGame, while referenced bot meshes
        // and boss/cop AnimSets frequently arrive later as forced exports inside
        // streamed sublevels. Collect every template path across all loaded
        // packages first, then match directly against arriving exports.
        for (size_t i = 0; i < lk.packages().size(); ++i) {
            const auto& name = lk.packages()[i]->name();
            if (lk.package_detached(name)) continue;
            const auto& exports = lk.package_exports(i);
            auto [entry, fresh] = templates.exports.try_emplace(name);
            // Keep ordinals, never pointers into a package which can leave.
            // Rebuild on every arrival and re-read mutable template values.
            if (fresh || packages.empty() || contains(packages, name)) {
                entry->second.clear();
                for (size_t j = 0; j < exports.size(); ++j) {
                    const auto* o = exports[j];
                    if (o && o->cls && o->kind == ObjKind::Object && o->is_a(ai))
                        entry->second.push_back(j);
                }
            }
            for (size_t j : entry->second) {
                auto* o = exports.at(j);
                if (!o || !o->props || !o->cls || !o->is_a(ai)) continue;
                // As with the body, two overlapping levels can export the same weapon.
                // The class points at only one copy. Keep both views by path, so the
                // surviving copy still binds when the first package goes away.
                std::vector<GivenWeapon> guns;
                template_weapons(lk, o->cls, guns);
                for (const auto& gun : guns)
                    for (bool local : {true, false})
                        if (auto* mesh = weapon_class_mesh(lk, gun.weapon, local)) record_path(mesh->path());
                for (const auto* field : {"SkeletalMesh", "AdditionalSkeletalMesh", "AnimationSets",
                                          "ExtraFaithAnimationSet1p", "ExtraFaithAnimationSet3p"}) {
                    auto value = apt::property(o, field);
                    if (!value.data) continue;
                    if (value.property->pk == PropKind::Str) {
                        for (int k = 0; k < value.property->array_dim;
                             ++k, value.data += value.property->elem_size)
                            record_path(str_get(value.as<ScriptArray>(PropKind::Str)));
                    } else if (value.property->pk == PropKind::Array) {
                        const auto* inner = prop_inner(value.property);
                        if (!inner || inner->pk != PropKind::Str) continue;
                        const int32_t n = value.array().num;
                        for (int32_t k = 0; k < n; ++k)
                            record_path(str_get(value.element(k).as<ScriptArray>(PropKind::Str)));
                    }
                }
            }
        }
    }
    auto collect = [](Object* owner, const char* field, auto visit) {
        const auto array = apt::property(owner, field);
        const auto n = array.array().num;
        for (int32_t i = 0; i < n; ++i)
            if (auto* item = array.element(i).object()) visit(item);
    };
    auto keep_set = [&](Object* set) {
        if (set && sets.insert(set).second)
            collect(set, "Sequences", [&](Object* seq) { assets.push_back(seq); });
    };
    auto keep_mesh = [&](Object* mesh) {
        if (mesh && meshes.insert(mesh).second) assets.push_back(mesh);
    };
    // The shield is in TdGame, which gives its bytes back at startup. The man who holds it comes with a later level.
    if (ai && packages.empty() && !work.listed)
        for (const auto& [name, rows] : templates.exports)
            for (size_t i = 0; i < lk.packages().size(); ++i)
                if (lk.packages()[i]->name() == name)
                    for (const size_t row : rows) keep_mesh(template_shield(lk, lk.package_exports(i).at(row)));
    auto component = [&](Object* part) {
        for (; part && components.insert(part).second; part = part->archetype) {
            keep_mesh(apt::property(part, "SkeletalMesh").object());
            collect(part, "AnimSets", keep_set);
        }
    };
    // A later zone's TdUsed can be the first event to reference a valve.
    // Its component inherits clips from TdGame, released at startup.
    if (const auto* valve = lk.find_class("TdGame.TdValveSkeletalMeshActor"); !work.listed && valve && valve->cdo)
        component(apt::property(valve->cdo, "SkeletalMeshComponent").object());
    // A figure binds its skeleton when a scene shows it, or again after a death, long after its package was closed. A valve
    // plays its clip when she turns it.
    auto figure = [&](Object* mesh) {
        if ((mesh = animtree_loaded_mesh(lk, mesh))) work.figures.push_back(mesh);
    };
    const auto in_level = [](const Object* actor) {
        return actor && actor->outer && actor->outer->cls && same_name(names().str(actor->outer->cls->name), "Level");
    };
    auto scan = [&](Object* o) {
        if (!o || !o->props || !o->cls || o->kind != ObjKind::Object) return;
        if (skin && o->is_a(skin) && in_level(o->outer)) {
            figure(apt::property(o, "SkeletalMesh").object());
            collect(o, "AnimSets", keep_set);
        }
        // A bodyless gun still needs its third-person socket before its first shot.
        if (dummy_fire && o->is_a(dummy_fire) && !(o->flags & RF_ClassDefaultObject)) {
            for (const auto* field : o->cls->all_props) {
                if (field->pk != PropKind::Class) continue;
                auto* type = apt::property(o, names().str(field->name).c_str()).object();
                if (!type || type->kind != ObjKind::Class || !class_is_a(static_cast<Class*>(type), weapon)) continue;
                if (auto* mesh = weapon_class_mesh(lk, static_cast<Class*>(type), false)) {
                    keep_mesh(mesh);
                    work.people.push_back(mesh);
                }
            }
        }
        if (change && o->is_a(change)) figure(apt::property(o, "NewSkeletalMesh").object());
        // A guard's template names the classes of what he carries. The shield of a riot policeman is no weapon and no part
        // of his body.
        if (ai && o->is_a(ai)) for (const auto* field : o->cls->all_props) {
            if (field->pk != PropKind::Str || field->array_dim != 1) continue;
            const auto path = apt::property(o, names().str(field->name).c_str()).as<ScriptArray>(PropKind::Str);
            const auto* carried = path.data && path.num > 1 ? lk.find_class(str_get(path)) : nullptr;
            if (!carried || !carried->cdo || class_is_a(carried, weapon) || class_is_a(carried, bot)) continue;
            for (const char* part : {"Mesh1p", "Mesh3p"}) component(apt::property(carried->cdo, part).object());
        }
        // Script selects these by name, even in maps with no local bot class.
        if (o->is_a(anim_set) && same_name(names().str(o->name).substr(0, 5), "AS_AI")) keep_set(o);
        if (o->is_a(group)) collect(o, "GroupAnimSets", keep_set);
        // The weapon class is in a startup package, but its mesh can be an
        // export of the level whose bots hold it.
        if (action && spawn && o->is_a(action)) {
            auto* maker = apt::property(o, "Factory").object();
            // A weapon that lies in the level. She can take it up, so both views.
            if (auto* lying = apt::property(maker, "InventoryClass").object(); lying && lying->kind == ObjKind::Class)
                for (bool local : {true, false}) keep_mesh(weapon_class_mesh(lk, static_cast<const Class*>(lying), local));
            if (!maker || !maker->is_a(spawn)) return;
            const auto* guard = td_factory_template(lk, o, maker);
            std::vector<GivenWeapon> guns;
            template_weapons(lk, guard, guns);
            for (const auto& gun : guns)
                for (bool local : {true, false}) keep_mesh(weapon_class_mesh(lk, gun.weapon, local));
            if (!guard) return;
            keep_mesh(template_shield(lk, guard->cdo));
            for (const char* field : {"SkeletalMesh", "AdditionalSkeletalMesh"}) {
                const auto path = apt::property(guard->cdo, field).as<ScriptArray>(PropKind::Str);
                if (path.data && path.num > 1) ahead.meshes.insert(lk.find(str_get(path)));
            }
            ahead.meshes.insert(weapon_mesh(lk, guard, false));
            ahead.meshes.erase(nullptr);
            return;
        }
        if (o->is_a(scene)) ahead.scenes.push_back(o);
        if (o->is_a(play) || o->is_a(add)) {
            collect(o, "AnimationSets", keep_set);
            collect(o, "AdditionalAnimSets", keep_set);
        }
        // Match arriving AnimSet/SkeletalMesh exports directly against all
        // AITemplate string references (avoiding forced-export shadowing when
        // overlapping sublevels carry duplicate copies of the same asset).
        if (!template_paths.empty() && ((anim_set && o->is_a(anim_set)) ||
                                        (skel_mesh && o->is_a(skel_mesh)))) {
            if (template_paths.count(NameTable::lower(o->path()))) {
                if (anim_set && o->is_a(anim_set)) keep_set(o);
                else keep_mesh(o);
            }
        }
        if (crowd && o->is_a(crowd)) {
            // His box for the walk. The body and its clips only when he is drawn.
            const auto body = [&](Object* mesh) {
                animtree_keep_mesh_box(lk, mesh);
                if (!mesh || !crowd_drawn()) return;
                keep_mesh(mesh);
                work.people.push_back(mesh);
            };
            const auto kinds = apt::property(o, "RandomAgents");
            for (int i = 0; i < kinds.array().num; ++i) body(kinds.element(i).field("FlockMesh").object());
            body(apt::property(o, "FlockMesh").object());
            collect(o, "FlockMeshes", body);
            if (crowd_drawn()) collect(o, "FlockAnimSets", [&](Object* set) {
                keep_set(set);
                collect(set, "Sequences", [&](Object* seq) { work.people.push_back(seq); });
            });
            return;
        }
        if (!o->is_a(bot) && !o->is_a(vehicle) && !o->is_a(weapon) && !o->is_a(factory)) return;
        // Instanced defaults contain inherited component references. Keep the
        // existing tree walk too, for node-specific clips and attachments.
        roots.push_back(o);
        for (const auto* field : {"Mesh", "Mesh1p", "Mesh3p", "Mesh1pLowerBody"})
            component(apt::property(o, field).object());
        collect(o, "Components", component);
        for (const auto* field : {"AnimationSetCharacter1p", "AnimationSetFemale3p", "AnimationSetMale3p"})
            keep_set(apt::property(o, field).object());
    };
    if (!std::exchange(work.listed, true) && expired("templates")) return false;
    for (; work.package < lk.packages().size(); ++work.package, work.cursor = 0) {
        if (!packages.empty() && !contains(packages, lk.packages()[work.package]->name())) continue;
        const auto& exports = lk.package_exports(work.package);
        while (work.cursor < exports.size()) {
            scan(exports[work.cursor++]);
            if (work.cursor % 64 == 0 && expired("story objects")) return false;
        }
    }
    if (!work.kept) step_watch.mark("story objects");
    for (auto& i = work.face_package; i < lk.packages().size(); ++i, work.face_cursor = 0) {
        if (!packages.empty() && !contains(packages, lk.packages()[i]->name())) continue;
        if (!animtree_faces(lk).keep(lk, lk.package_exports(i), work.face_cursor, expired)) return false;
    }
    const auto by = packages.empty() ? std::string("story startup") : packages.front();
    // Play wants only the skeleton of a figure. It is small and read now, so the triangles are not kept. The body of a guard or
    // a weapon that is also a figure stays whole for the renderer.
    while (work.figured < work.figures.size()) {
        auto* mesh = work.figures[work.figured++];
        if (meshes.count(mesh)) continue;
        animtree_kept_mesh(lk, mesh);
        if (expired("figures")) return false;
    }
    // The animation cache owns decoded entries through respawn. Unload drops
    // them with their exports, so a detached package must run this pass again.
    const auto file_order = [](const Object* a, const Object* b) {
        const auto valid = [](const Object* o) {
            return o && o->package && size_t(o->export_index) < o->package->exports().size();
        };
        if (!valid(a) || !valid(b)) return valid(a) && !valid(b);
        if (a->package != b->package) return a->package->name() < b->package->name();
        return a->package->exports()[a->export_index].serial_offset < b->package->exports()[b->export_index].serial_offset;
    };
    if (packages.empty() && !work.kept) std::sort(assets.begin(), assets.end(), file_order);
    while (work.kept < assets.size()) {
        animtree_retain_native_asset(lk, assets[work.kept++], by, work.encoder);
        if (!packages.empty() && expired("clips")) return false;
    }
    // A trigger can start a street in front of the player. Its bodies and clips are decoded now, and not then.
    while (work.decoded < work.people.size()) {
        auto* item = work.people[work.decoded++];
        if (std::find(work.people.begin(), work.people.begin() + ptrdiff_t(work.decoded) - 1, item) != work.people.begin() + ptrdiff_t(work.decoded) - 1)
            continue;
        std::string why;
        if (!animtree_cached_mesh(lk, item)) animtree_cached_sequence(lk, item, why);
        if (expired("pedestrians")) return false;
    }
    // The arrival owns its linked roots through the last slice. Selection can itself exhaust a slice.
    if (!roots.empty() && !work.level_listed) {
        work.level_assets = animtree_level_assets(lk, roots, {});
        if (packages.empty()) std::sort(work.level_assets.begin(), work.level_assets.end(), file_order);
        work.level_listed = true;
        if (expired("level selection")) return false;
    }
    while (work.level_kept < work.level_assets.size()) {
        animtree_retain_native_asset(lk, work.level_assets[work.level_kept++], by, work.encoder);
        if (!packages.empty() && expired("level assets")) return false;
    }
    step_watch.mark("level assets");
    const auto failures = take_native_export_errors();
    if (!failures.empty()) throw std::runtime_error(failures.front());
    return true;
}

bool is_pt2_checkpoint(const std::string& name) {
    const auto* cp = campaign::chapter_for_map("Edge_p")->checkpoint(name);
    return cp && cp->zone == 2;
}

#ifdef __vita__
// One-shot level setup. Keep its file/error branches out of hot text and
// save instruction space for the runtime streaming paths.
[[gnu::cold]]
#endif
void Session::prepare(const Levels& manifest, const std::string& root, Levels zone_roots) {
    if (collision_world() || streaming_instance()) throw std::logic_error("active world");
    const auto& levels = campaign::chapter_levels(manifest);
    chapter_ = campaign::chapter_for_map(levels.front());
    initial_checkpoint_ = chapter_->default_checkpoint;
    if (levels != chapter_->zones.front()) {
        const auto& points = chapter_->checkpoints;
        const auto it = std::find_if(points.begin(), points.end(), [&](const auto& cp) {
            return chapter_->zones[cp.zone] == levels;
        });
        if (it == points.end()) throw std::runtime_error("zone has no story checkpoint");
        initial_checkpoint_ = it->name;
    }
    auto& w = scene.world;
    auto& vm = *runtime_.vm;
    auto& lk = runtime_.linker;
    root_ = root;
    if (!zone_roots.empty() && zone_roots.size() != chapter_->zones.size() &&
        zone_roots.size() != chapter_->provider_count())
        throw std::invalid_argument("chapter zone directory count");
    zone_roots_ = std::move(zone_roots);
    const auto begin = activation_clock();
    std::string why;
    instance_me_meshes(w);
    if (!w.adopt_levels(levels, &why)) throw std::runtime_error(why);
    if (restore_levels(w, checkpoint(w, initial_checkpoint_)) != levels)
        throw std::runtime_error("manifest disagrees with " + initial_checkpoint_);
    {
        auto stamp = amr::vfs::input(root + "/plain/me-boot.id");
        std::string pack_id;
        std::getline(stamp, pack_id);
        while (!pack_id.empty() && (pack_id.back() == '\r' || pack_id.back() == '\n'))
            pack_id.pop_back();
        if (zone_roots_.empty()) hashes_.open_me_sources(root, pack_id);
        else {
            const auto warning = hashes_.open_me_zones(zone_roots_, pack_id);
            if (!warning.empty()) boot_log(runtime_.data_root, warning);
        }
    }
    const auto collision_start = activation_clock();
    LevelCollisionIdentity::Cost total;
    for (const auto& level : levels) {
        const auto cost = adopt_collision(*chapter_, scene, hashes_, level, root + "/zone0", zone_roots_);
        total.package_bytes += cost.package_bytes;
        total.sample_bytes += cost.sample_bytes;
        total.sample_hits += cost.sample_hits;
        total.traversal_us += cost.traversal_us;
        total.key_us += cost.key_us;
        total.receipt_hits += cost.receipt_hits;
        total.package_io_us += cost.package_io_us;
        total.package_sha_us += cost.package_sha_us;
        total.pipeline_overlap_us += cost.pipeline_overlap_us;
    }
    // Publish only the complete startup set. Saving after every level
    // rewrites the growing receipt even when no new source was hashed.
    hashes_.save_receipt();
    const auto collision_end = activation_clock();
    w.capture_volume_model_bounds(w.actors());
#ifdef __vita__
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
#else
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
#endif
    // Extract parkour root tracks before retaining the one-shot native
    // bodies. Otherwise the root read consumes clips such as FallingLandRoll
    // and the pose graph cannot finish the move after package release.
    input_ = MeParkourInput(lk);
    const auto preload_start = activation_clock();
    animtree_preload(lk);
    AnimationRetentionTiming retention;
    const auto retain_start = activation_clock();
    {
        AnimationRetentionScope scope(retention);
        AnimationPack chapter, shared;
        StoryRetention work;
        const auto before = io_counters();
        if (chapter.open(root + "/plain", false)) {
            shared.open(runtime_.data_root + "/plain", true);
            work.encoder.shared = &shared;
            work.encoder.chapter = &chapter;
        }
        retain_story_animations(lk, {}, templates_, work, [](const char*) { return false; });
        using std::to_string;
        boot_log(runtime_.data_root, "anim_shared=" + to_string(shared.hits) +
                 " anim_delta=" + to_string(chapter.hits) +
                 " pack_reads=" + to_string(shared.reads + chapter.reads) +
                 " pack_seeks=" + to_string(shared.seeks + chapter.seeks) +
                 " pack_buffer=" + to_string(shared.buffer_bytes() + chapter.buffer_bytes()) +
                 " upk_reads=" + to_string(io_delta(before).reads));
    }
    templates_.ahead.scenes.clear();  // their cast is prepared below
    // Keep the root tracks before releasing package bytes, but not the
    // zipline and beam pointers that the first input tick caches from Pt1.
    if (!chapter_->input_handoff_level.empty()) pt2_input_ = std::make_unique<MeParkourInput>(input_);
    const auto retain_end = activation_clock();
    actor_collision_reset();
    actor_collision_bind(lk);
    set_collision_world(&scene.collision);
    w.register_natives();
    register_engine_actor_natives(vm, w);
    register_anim_natives(vm, w);
    register_kismet_natives(vm, w);
    register_me_pc_startup_natives(vm);
    if (!vm.register_native("Core.Object.DynamicLoadObject", dynamic_load_object))
        throw std::runtime_error("missing SP01 DynamicLoadObject declaration");
    register_me_gameplay_natives(vm);
    register_me_player_natives(vm);
    register_me_parkour_natives(w, vm);
    state_.input = &input_;
    vm.me_state = &state_;
    auto loader = [root, data_root = runtime_.data_root, spec = chapter_](
                      const std::string& requested, std::string* error) {
        const auto* disk = spec->sublevel(requested);
        const auto& name = disk ? *disk : requested;
        if (name.empty() || name.find_first_of("/\\:") != std::string::npos ||
            name.find("..") != std::string::npos) {
            if (error) *error = "invalid story package name";
            return std::unique_ptr<Package>{};
        }
        auto pkg = Package::load_file(root + "/plain/" + name + ".upk", Package::Mode::kStream, error);
        if (!pkg && !data_root.empty())
            pkg = Package::load_file(data_root + "/plain/" + name + ".upk", Package::Mode::kStream, error);
        return pkg;
    };
    streaming = register_streaming(vm, w, std::move(loader), false);
    streaming->set_stock_kismet_actions(true);
    register_audio_natives(vm, w);
    if (const auto* config = runtime_.config.file_for_config("Game")) {
        for (const auto& section : config->sections) {
            if (section.name.find(" UIDataProvider_TdMaps") == std::string::npos) continue;
            if (const auto* file = section.find("FileName"))
                state_.map_files.push_back(NameTable::lower(file->value));
        }
    }
    if (!vm.register_native("Engine.UIInteraction.GetDataStoreClient", get_client) ||
        !vm.register_native("Engine.DataStoreClient.FindDataStore", find_store) ||
        !vm.register_native("TdGame.UIDataStore_TdGameData.GetMapIndexFromFileName", map_index) ||
        !vm.register_native("TdGame.TdCheckpointManager.FindCurrentCheckpoint", find_current) ||
        !vm.register_native("Engine.SkeletalMeshComponent.SetEnableClothSimulation", set_cloth))
        throw std::runtime_error("missing SP01 native declaration");
    if (!streaming->initialize(levels, &why)) throw std::runtime_error(why);
    const auto& directory = streaming->state().levels();
    if (directory.size() != chapter_->sublevels.size())
        throw std::runtime_error("unexpected story streaming directory size");
    for (const auto& level : chapter_->sublevels)
        if (!streaming->state().find(level)) throw std::runtime_error("missing streaming level " + level);
    streaming->set_unload_groups(unload_groups());
    streaming->set_unloaded_hook([this] { levels_left(); });
    matinee_cast_ = std::make_unique<MeMatineeCast>();
    for (const auto& level : levels)
        if (!matinee_cast_->prepare_level(w, level, why)) throw std::runtime_error(why);
    state_.matinee_cast = matinee_cast_.get();
    {  // how levels come and go: all of a request together, their classes too
        unsigned units = 0;
#ifdef __vita__
        auto setting = amr::vfs::input(root + "/stream-units.txt");
        if (!(setting >> units)) units = 0;
        auto held = amr::vfs::input(root + "/stream-held-us.txt");
        if (unsigned us; held >> us) streaming->set_held_slice_time(us);
#else
        if (const char* setting = std::getenv("AMR_STREAM_UNITS"))
            units = unsigned(std::strtoul(setting, nullptr, 10));
        if (const char* setting = std::getenv("AMR_STREAM_HELD_US"))
            streaming->set_held_slice_time(unsigned(std::strtoul(setting, nullptr, 10)));
#endif
        // The display of the first chapter changes a whole zone at once, so its levels come in one tick.
        if (chapter_->id == "SP01a") units = 0;
        streaming->set_slice_units(units);
        // Same first candidate as read_collision, independent of the order
        // used to select the UPK. Other field roots use the checked fallback.
        for (size_t i = 0; units && i < zone_roots_.size(); ++i) {
            if (zone_roots_[i].empty()) continue;
            for (const auto& level : chapter_->providers(i)) {
                const auto base = zone_roots_[i] + "/collision/" + level;
                streaming->add_collision_files(level, {base + ".alc",
                    contains(chapter_->volume_levels, level) ? base + ".volumes.alc" : std::string{},
                    scene.collision.meshes, scene.volumes.meshes});
            }
        }
        streaming->set_arrival_hooks({
            [this](const Levels& batch) { prepare_arrivals(batch); },
            [this](const Levels& batch) {
                std::string error;
                // Binding animation controls writes live Matinee channels.
                // Only enumerate the cast after ticket validation and adoption.
                for (const auto& name : batch) {
                    ++cast_attempts_;
                    if (!matinee_cast_->prepare_level(scene.world, name, error)) throw std::runtime_error(error);
                }
            },
            [this](const Levels&) {
                for (size_t i = 0; i < attached_arrivals_.size(); ++i) {
                    const auto& name = attached_arrivals_[i];
                    scene.collision.drop(name);
                    scene.volumes.drop(name);
                    if (i < cast_attempts_) matinee_cast_->drop(name);
                }
                attached_arrivals_.clear();
                cast_attempts_ = 0;
                arrival_.reset();
                templates_.ahead = {};
            },
            [this](const Levels& batch, uint64_t deadline) { return prepare_arrivals(batch, deadline); },
            [this](const Levels&, uint64_t deadline) { return ask_ahead(deadline); },
            [this](bool wait) { return animtree_decoded_ahead(scene.world.linker(), wait); }
        });
    }
    release_me_packages(lk, SceneUse::Seldom);
    ask_ahead();
    streaming->set_event_sink([this](const StreamingEvent& change) { stream_changed(change); });
    w.kismet()->set_action_observer([this](Object* op, int pin) {
        // Any level can hold the end of the chapter: in Subway, Factory and Scraper it is a sublevel.
        if (op->cls->name == names().make("SeqAct_TdLevelCompleted") && pin == 0) {
            const campaign::Destination named{str_get(array(op, "NextLevelName", PropKind::Str)),
                                              str_get(array(op, "NextCheckpointName", PropKind::Str))};
            const auto& known = chapter_->completion;
            const bool same = named.map == known.map && named.checkpoint == known.checkpoint;
            if (!same && !known.map.empty()) throw std::runtime_error("unexpected story completion target");
            if (!same) end_ = named;
            // With the menus of the PC, the scripts start the next chapter themselves.
            if (!menus_) completion_ = same ? &known : &end_;
        }
        if (op->package == scene.world.world_info()->package) {
            if (op->cls->name == names().make("SeqAct_MultiLevelStreaming") ||
                op->cls->name == names().make("SeqAct_DisableLoadFromLastCheckpoint") ||
                op->cls->name == names().make("SeqAct_TdCheckpoint"))
                actions.emplace_back(op->export_index + 1, pin);
            if (op->cls->name == names().make("SeqAct_TdBlockWhileLoading")) {
                blocking_action_ = op->path();
                streaming->record_publication("stream needed f" + std::to_string(scene.world.frame()) + " " + blocking_action_);
            }
            if (op->cls->name == names().make("SeqAct_TdCheckpoint") && pin == 0) {
                auto targets = scene.world.kismet()->linked_object_values(op, "Checkpoint");
                if (targets.size() != 1 || !targets.front()) throw std::runtime_error("invalid checkpoint link");
                auto* target = targets.front();
                const auto* next = chapter_->checkpoint(str_get(array(target, "CheckpointName", PropKind::Str)));
                const auto* current = chapter_->checkpoint(active_checkpoint());
                if (next && next->can_follow(current) && takes_checkpoint(scene.world, op, target)) {
                    select_checkpoint(target);
                    if (active_checkpoint() == going_to_) going_to_.clear();
                }
                // Kismet then calls the handler of the action, OnTdCheckpoint: SetNewCheckpoint writes the furthest
                // checkpoint, with the counts of the player, into the profile. The PC opens the map at the place that
                // was asked for: the player does not reach the ones that we pass on the way there.
                if (!going_to_.empty()) scene.world.kismet()->leave_handler_out();
            }
        }
        if (op->cls->name == names().make("SeqAct_TdInElevator")) lift_holds_ = pin == 0;
        tutorial_action(op, pin);
        if (action_observer_) action_observer_(op, pin);
    });
    using std::to_string;
    boot_log(runtime_.data_root, "retain_anim_read_us=" + to_string(retention.read_us) +
             " retain_anim_compress_us=" + to_string(retention.compress_us) +
             " reads=" + to_string(retention.reads) + " compressions=" + to_string(retention.compressions));
    boot_log(runtime_.data_root, "prepare_ms=" + to_string((activation_clock() - begin) / 1000) +
             " collision_ms=" + to_string((collision_end - collision_start) / 1000) +
             " adopt_us=" + to_string(collision_start - begin) +
             " graph_us=" + to_string(total.traversal_us) +
             " key_us=" + to_string(total.key_us) +
             " bounds_input_us=" + to_string(preload_start - collision_end) +
             " preload_us=" + to_string(retain_start - preload_start) +
             " retain_us=" + to_string(retain_end - retain_start) +
             " sample_bytes=" + to_string(total.sample_bytes) +
             " sample_hits=" + to_string(total.sample_hits) +
             " receipt_hits=" + to_string(total.receipt_hits) +
             " hash_bytes=" + to_string(total.package_bytes) +
             " io_ms=" + to_string(total.package_io_us / 1000) +
             " sha_ms=" + to_string(total.package_sha_us / 1000) +
             " overlap_ms=" + to_string(total.pipeline_overlap_us / 1000));
}

void Session::stream_changed(const StreamingEvent& change) {
    changes.push_back(change);
    const auto* disk = chapter_->sublevel(change.package);
    if (!disk) throw std::runtime_error("unknown streamed story level " + change.package);
    const auto& name = *disk;
    if (!change.loaded) {
        left_.insert(change.package);
        ArrivalZone collision(ArrivalPhase::Collision);
        scene.collision.drop(name);
        scene.volumes.drop(name);
        matinee_cast_->drop(name);
        return;
    }
    if (scene.collision.level(name)) return;  // visibility change
    throw std::logic_error("unprepared story arrival " + name);
}

bool ask_ahead(World& world, StoryAhead& ahead, const std::function<bool()>& over) {
    auto& lk = world.linker();
    while (ahead.scene < ahead.scenes.size()) {
        std::vector<Matinee::SkeletalTarget> targets;
        world.kismet()->matinee()->skeletal_targets(ahead.scenes[ahead.scene++], targets);
        for (const auto& target : targets)
            if (!target.movement && target.actor->package == target.op->package)
                ahead.cast[target.actor].push_back(target.track);
        if (over()) return false;
    }
    while (!ahead.cast.empty()) {
        const auto actor = ahead.cast.begin();
        const auto& tracks = actor->second;
        animtree_decode_ahead(lk, MeMatineeCast::clips(actor->first, tracks[ahead.track], tracks), true);
        if (++ahead.track == tracks.size()) {
            ahead.cast.erase(actor);
            ahead.track = 0;
        }
        if (over()) return false;
    }
    while (!ahead.meshes.empty()) {
        animtree_decode_ahead(lk, {ahead.meshes.extract(ahead.meshes.begin()).value()}, false);
        if (over()) return false;
    }
    ahead = {};
    return true;
}

bool Session::ask_ahead(uint64_t deadline) {
    if (!sp01::ask_ahead(scene.world, templates_.ahead, [&] { return deadline && activation_clock() >= deadline; }))
        return false;
    if (const auto work = animtree_ahead_work(scene.world.linker()); work.asked)
        streaming->record_publication("decode ahead f" + std::to_string(scene.world.frame()) + " asked=" +
            std::to_string(work.asked) + " taken=" + std::to_string(work.taken) + " late=" + std::to_string(work.late) +
            " waiting_bytes=" + std::to_string(work.waiting_bytes) + " thread_us=" + std::to_string(work.thread_us));
    return true;
}

// The game already stands still for the collection of the levels that left.
void Session::levels_left() {
    ArrivalZone zone(ArrivalPhase::Dead);
    auto& w = scene.world;
    const auto start = activation_clock();
    std::vector<Object*> used{input_.checkpoint_pawn()};
    if (pt2_input_) used.push_back(pt2_input_->checkpoint_pawn());
    const auto dead = w.collect_dead_actors(used);
    const auto actors = activation_clock();
    // Only memory: in play it goes in a later tick, when the mixer has nothing
    // to do. Here the game would wait for it.
    const bool later = !unload_slow && streaming->sliced() && w.frame() > 0 && !streaming->flush_pending();
    sounds_wait_ = later ? 30 : 0;
    const size_t sounds = later ? 0 : release_sounds();
    streaming->record_publication("released f" + std::to_string(w.frame()) +
        " dead_actors=" + std::to_string(dead.actors) + " objects=" + std::to_string(dead.objects) +
        " held=" + std::to_string(dead.kept) + " cleared=" + std::to_string(dead.cleared) + " holders=" + std::to_string(w.linker().holders()) + " actors_us=" + std::to_string(actors - start) +
        " sound_bytes=" + std::to_string(sounds) + " sounds_us=" + std::to_string(activation_clock() - actors));
}

size_t Session::release_sounds() {
    // After a death the same levels return at once, with the same sounds.
    if (reloading_scripts_ || script_reload_) return 0;
    for (const auto& level : streaming->state().levels())
        if (streaming->state().wants_loaded(level.name)) left_.erase(level.package);
    return audio_release_waves(scene.world, left_);
}

// The post-transfer ticket prevents any clear or second transfer while
// these references are borrowed. Neither image enters the scene on a yield.
struct Session::ArrivalWork {
    LevelCollisionProviders providers;
    std::vector<Object*> inherited, volumes;
    std::vector<PreparedCollision> images;
    std::unique_ptr<CollisionLoad> load;
    StoryRetention retention;
    size_t package = 0, cursor = 0, prepared = 0;
    bool instanced = false, retained = false;
};

bool Session::prepare_arrivals(const Levels& levels, uint64_t deadline) {
    ArrivalZone instances(ArrivalPhase::Instantiate);
    if (!arrival_) {
        attached_arrivals_.clear();
        cast_attempts_ = 0;
        arrival_ = std::make_shared<ArrivalWork>();
    }
    auto& work = *arrival_;
    auto& w = scene.world;
    auto& lk = w.linker();
    auto& providers = work.providers;
    auto& inherited = work.inherited;
    auto& volumes = work.volumes;
    auto& images = work.images;
    auto expired = [&](const char* what) { return step_watch.mark(what) >= deadline && deadline; };
    auto* volume = lk.find_class("Engine.Volume");
    const auto first_package = work.package;
    for (auto& i = work.package; i < lk.packages().size(); ++i) {
        const auto& name = lk.packages()[i]->name();
        const bool arriving = contains(levels, name);
        // A retained field graph is not necessarily an active sublevel.
        // Core, game, assets and the persistent map remain roots throughout.
        if (!work.cursor && lk.package_has_fields(i) &&
            (arriving || !chapter_->sublevel(name) || streaming->level_loaded(name)))
            providers.push_back(name);
        if (!arriving) continue;
        if (!chapter_->sublevel(name) || scene.collision.level(name) || scene.volumes.level(name))
            throw std::runtime_error("unexpected story arrival " + name);
        const auto& exports = lk.package_exports(i);
        while (work.cursor < exports.size()) {
            auto* object = exports[work.cursor++];
            if (object && !(object->flags & (RF_ClassDefaultObject | RF_ArchetypeObject))) {
                if (object->archetype && (object->archetype->flags & RF_ArchetypeObject) &&
                    me_placed_actor(object)) inherited.push_back(object);
                if (object->is_a(volume)) volumes.push_back(object);
            }
            if (work.cursor % 64 == 0 && expired("actors")) return false;
        }
        work.cursor = 0;
    }
    // Finish the partial actor batch before starting the indivisible creation
    // of inherited components. Their slot order must survive a pause.
    if (first_package != work.package && expired("actors")) return false;
    if (!work.instanced) {
        std::sort(inherited.begin(), inherited.end(),
                  [](const Object* a, const Object* b) { return a->id < b->id; });
        instance_me_meshes(w, inherited);
        work.instanced = true;
        if (expired("meshes")) return false;
    }
    if (!work.retained) {
        // Without a deadline it stops at every point and goes on in this tick.
        const auto over = [&](const char* what) { return expired(what) || !deadline; };
        while (!retain_story_animations(lk, levels, templates_, work.retention, over))
            if (deadline) return false;
        work.retained = true;
        if (expired("retention end")) return false;
    }
    // Their actors start all in one tick. Read the particle templates before it.
    if (auto* particles = w.particle_life())
        for (auto& i = work.prepared; i < lk.packages().size(); ++i, work.cursor = 0) {
            if (!contains(levels, lk.packages()[i]->name())) continue;
            if (!particles->prepare(lk.package_exports(i), work.cursor, [&] { return expired("emitter"); })) return false;
        }
    ArrivalZone collision(ArrivalPhase::Collision);
    while (images.size() < levels.size()) {
        const auto& name = levels[images.size()];
        if (!work.load) {
            work.load = std::make_unique<CollisionLoad>();
            work.load->ahead = streaming->take_collision(name);
        }
        // Without folders per zone, the levels of the start lie in the first one.
        const char* folder = contains(chapter_->zones.front(), name) ? "/zone0" : "/zone2";
        if (!read_collision(*chapter_, scene, hashes_, name, root_ + folder, zone_roots_,
                            *work.load, &providers, deadline)) return false;
        auto prepared = std::move(work.load->ahead);
        images.push_back(std::move(work.load->result));
        work.load.reset();
        if (prepared || streaming->sliced()) {
            const auto& cost = images.back().cost;
            const bool hit = prepared && prepared->bound && (!images.back().volumes ||
                (prepared->volumes && prepared->volumes->bound));
            if (!hit || cost.package_bytes || cost.sample_bytes)
                streaming->record_publication("stream collision " + name + " slow reads geometry=" +
                    (hit ? "bound" : "fallback") + " hash_bytes=" + std::to_string(cost.package_bytes) +
                    " sample_bytes=" + std::to_string(cost.sample_bytes));
            else streaming->record_publication("stream collision " + name + " bound");
        }
        if (expired("image")) return false;
    }
    w.capture_volume_model_bounds(volumes);
    for (auto& image : images) {
        // Both destinations were empty at preflight. Record ownership before
        // attach so a failed volume insertion also undoes its collision row.
        attached_arrivals_.push_back(image.level);
        image.attach(scene, volumes);
    }
    arrival_.reset();
    step_watch.mark("attach");
    return true;
}

MeHudLiveTelemetry Session::hud_telemetry() {
    MeHudLiveTelemetry out = scene.hud_telemetry();
    out.active_checkpoint = active_checkpoint();
    return out;
}

std::string Session::active_checkpoint() const {
    return str_get(array(state_.manager, "ActiveCheckpoint", PropKind::Str));
}

void Session::select_checkpoint(Object* start) {
    auto& w = scene.world;
    if (!start || !start->is_a(w.linker().find_class("TdGame.TdCheckpoint")) ||
        start->package != w.world_info()->package) throw std::runtime_error("invalid story checkpoint");
    if (auto* graph = w.kismet()) graph->checkpoint_comes();
    auto set = [&](const char* name, const std::string& value) {
        auto* p = w.prop_of(state_.manager, name);
        if (!p || p->pk != PropKind::Str) throw std::runtime_error(name);
        str_set(*reinterpret_cast<ScriptArray*>(state_.manager->props + p->offset), value);
    };
    set("ActiveMap", start->package->name());
    set("ActiveCheckpoint", str_get(array(start, "CheckpointName", PropKind::Str)));
    auto* weight = w.prop_of(start, "CheckpointWeight");
    auto* active = w.prop_of(state_.manager, "ActiveCheckpointWeight");
    if (!weight || !active || weight->pk != PropKind::Int || active->pk != PropKind::Int)
        throw std::runtime_error("invalid checkpoint weight fields");
    std::memcpy(state_.manager->props + active->offset, start->props + weight->offset, sizeof(int32_t));
    pass_levels();
    if (checkpoint_observer_) checkpoint_observer_(active_checkpoint());
}

// A level that only earlier checkpoints have is behind the player. One that no checkpoint has can still come.
void Session::pass_levels() {
    const auto* now = chapter_->checkpoint(active_checkpoint());
    if (!streaming || !now) return;
    std::vector<uint8_t> comes(chapter_->zones.size()), was(chapter_->zones.size());
    for (const auto& cp : chapter_->checkpoints) (&cp < now ? was : comes)[cp.zone] = 1;
    streaming->set_passed([comes, was, spec = chapter_](const std::string& level) {
        bool passed = false;
        for (size_t i = 0; i < comes.size(); ++i) {
            if ((!comes[i] && !was[i]) || !contains(spec->zones[i], level)) continue;
            if (comes[i]) return false;
            passed = true;
        }
        return passed;
    });
}

void Session::tutorial_action(Object* op, int input) {
    if ((!hud_ && !menus_) || !op || !op->cls || !op->props) return;
    // With the real menus the script of the action opens its own scene.
    if (menus_ || op->cls != tutorial_messages_) return;
    me_tutorial_message_action(scene.world, *hud_, op, input);
}

MeHud& Session::enable_hud(MeHudLanguage language) {
    auto* audio = audio_instance(*runtime_.vm);
    auto* messages = runtime_.linker.find_class("TdGame.SeqAct_TdTutorialMessage");
    if (!audio || !messages || !scene.world.kismet() || hud_ || (player_ && !menus_))
        throw std::logic_error("HUD requires a prepared story before login");
    hud_ = std::make_unique<MeHud>(runtime_.config, language);
    tutorial_messages_ = messages;
    auto* client = runtime_.linker.find_class("TdGame.TdGameUISceneClient");
    auto* message = runtime_.linker.find_class("TdGame.TdUIScene_TutorialHUDMessage");
    if (!client || !message) throw std::runtime_error("missing tutorial HUD classes");
    if (!menus_) {
        state_.scene_client = runtime_.vm->new_object(client, scene.world.game_engine(), names().make("SceneClient"));
        state_.tutorial_message = runtime_.vm->new_object(message, state_.scene_client, names().make("TutorialMessage"));
        scene.world.set_object(state_.tutorial_message, "SceneClient", state_.scene_client);
    }
    state_.hud = hud_.get();
    hud_->enter_game();
    hud_->set_resume_only(true);
    hud_->observe_captions(*audio);
    return *hud_;
}

// Not the PC rule, on purpose. The PC offers no restart while the level script
// forbids it or a level loads (TdUIScene_SPPause.PostInitialize, 0129E780). With
// the loading times of the console that is a quarter of Flight. Only a lift needs
// it: it holds the player until the next level is there, and after a restart
// before that, the level script can hold the player for good.
static bool can_restart(World& w) {
    auto* controller = w.local_player()->controller();
    auto* pawn = w.get_object(controller, "Pawn");
    return !pawn || w.get_bool(pawn, "bAllowMoveChange") ||
           !w.get_bool(controller, "bDisableLoadFromLastCheckpoint");
}

MeHudAction Session::press_hud(MeHudKey key) {
    if (!hud_ || !player_) throw std::logic_error("no active story HUD");
    // The PC reads no key while it blocks on its levels.
    if ((world_held() || script_reload_ || streaming->checking_departure()) && hud_->state().menu == MeHudMenu::None)
        return MeHudAction::None;
    if (!white_fades_off && reloads_scripts()) return MeHudAction::None;
    if (me_cutscene_menu(scene.world, key, hud_->state().menu)) return MeHudAction::None;
    if (key == MeHudKey::Start && hud_->state().menu == MeHudMenu::None)
        hud_->set_checkpoint_available(!active_checkpoint().empty() && can_restart(scene.world));
    const auto action = hud_->press(key);
    if (action == MeHudAction::LastCheckpoint) {
        hud_->press(MeHudKey::Circle);
        // TdSPGame fades to white for half a second, then kills the controller: a restart is a death.
        auto& w = scene.world;
        if (!(white_fades_off ? reload_last_checkpoint()
                              : w.event(w.get_object(w.world_info(), "Game"), "RestartFromLastCheckpoint")))
            throw std::runtime_error("story checkpoint restart failed");
    }
    return action;
}

void Session::enable_menus(MeProfile* profile, const std::string& save_dir, const std::string& options) {
    if (!streaming || player_ || menus_) throw std::logic_error("menus require a prepared story before login");
    player_ = std::make_unique<LocalPlayer>(scene.world, *runtime_.vm);
    menus_ = std::make_unique<MeMenus>(scene.world, *runtime_.vm, *player_);
    std::string error;
    if (!menus_->start(profile, save_dir, error)) throw std::runtime_error("menus: " + error);
    menus_->save_memory();
    state_.scene_client = menus_->runtime().client;
    state_.tutorial_message = nullptr;  // that of our HUD, when it was there first
    menu_options_ = options;
    const std::string key = "?LoadCheckpoint=";
    const auto at = options.find(key);
    if (at != std::string::npos) going_to_ = options.substr(at + key.size(), options.find('?', at + 1) - at - key.size());
    if (!chapter_->checkpoint(going_to_)) going_to_.clear();
}

// LoadMap 0x011c6a70 sends both kinds, in the order of the events of the checkpoint. On a reload
// TdSPStoryGame.TriggerEventsOnLevelReload does the same.
static bool checkpoint_event(const Object* ev) {
    if (!ev || !ev->cls) return false;
    const auto name = ev->cls->name;
    return name == names().make("SeqEvt_TdCheckpointActivated") || name == names().make("SeqEvt_TdCheckpointLoaded");
}

GameStartup Session::start() {
    if (!streaming || (player_ && !menus_) || state_.manager) throw std::logic_error("expected a prepared story world");
    auto& w = scene.world;
    auto make = [&](const char* type, Object* owner) {
        auto* cls = w.linker().find_class(type);
        if (!cls) throw std::runtime_error(type);
        auto* object = runtime_.vm->new_object(cls, owner, cls->name);
        if (!object) throw std::runtime_error(type);
        return object;
    };
    if (menus_) {
        state_.client = menus_->runtime().stores;
        state_.data = menus_->store("TdGameData");
        state_.manager = state_.data ? w.get_object(state_.data, "CheckpointManager") : nullptr;
        if (!state_.manager) throw std::runtime_error("the menus have no checkpoint manager");
    } else {
        state_.client = make("Engine.DataStoreClient", w.game_engine());
        state_.data = make("TdGame.UIDataStore_TdGameData", state_.client);
        state_.manager = make("TdGame.TdCheckpointManager", state_.data);
        w.set_object(state_.data, "CheckpointManager", state_.manager);
        w.set_object(state_.manager, "GameData", state_.data);
    }
    auto* start = checkpoint(w, initial_checkpoint_);
    select_checkpoint(start);
    if (!player_) player_ = std::make_unique<LocalPlayer>(scene.world, *runtime_.vm);
    auto game = start_game(w, *runtime_.vm, "?Name=Player?LoadCheckpoint=" + active_checkpoint() + menu_options_, player_.get());
    if (game.error.empty()) state_.runner_vision.start(w, game.player_controller);
    if (menus_) menus_->login();
    if (game.player_start == start && game.pawn) {
        for (auto* ev : w.kismet()->events())
            if (checkpoint_event(ev) && w.get_object(ev, "Originator") == start)
                w.kismet()->activate_event(ev, start, game.pawn);
    }
    return game;
}

std::vector<Levels> Session::unload_groups() const {
    // StreamingState publishes hide/drop pairs in WorldInfo order, even
    // when the action lists its targets in a different order.
    auto groups = chapter_->unload_groups;
    for (auto& group : groups) {
        Levels ordered;
        for (const auto& level : chapter_->sublevels)
            if (contains(group, level)) ordered.push_back(level);
        group = std::move(ordered);
    }
    return groups;
}

bool Session::drop_levels(const Levels& levels, std::string& error, bool checked) {
    if (levels.empty()) return true;
    if (!checked) {
        const Linker::SharedPreflight once(scene.world.linker());
        for (const auto& level : levels)
            if (!streaming->preflight_unload(level, error)) return false;
    }
    for (const auto& level : levels) {
        if (!streaming->release_request(level)) {
            error = "could not request unload of " + level;
            return false;
        }
    }
    // One collection for the whole batch, as in the original.
    auto groups = unload_groups();
    groups.push_back(levels);
    streaming->set_unload_groups(std::move(groups));
    streaming->tick(0);
    streaming->set_unload_groups(unload_groups());
    // A field-bearing package can remain pinned even after release.
    // Never link the arriving set against a partially unloaded world.
    for (const auto& level : levels) {
        if (streaming->level_loaded(level) || scene.collision.level(level) || scene.volumes.level(level)) {
            error = "failed to unload " + level;
            return false;
        }
    }
    return true;
}

bool Session::load_levels(const Levels& levels, std::string& error) {
    bool requested = false;
    for (const auto& level : levels) {
        if (level == chapter_->persistent || streaming->level_visible(level)) continue;
        if (!streaming->request(level, true)) {
            error = "could not request " + level;
            return false;
        }
        requested = true;
    }
    if (requested) {
        error = "streaming failed";
        streaming->tick(0);
        streaming->flush_checkpoint();
        streaming->tick(0);
        if (streaming->stats().failed || streaming->stats().tags_failed) return false;
    }
    for (const auto& level : levels) {
        if (level != chapter_->persistent && !streaming->level_visible(level)) {
            error = "missing level " + level;
            return false;
        }
        if (!scene.collision.level(level)) {
            error = "missing collision " + level;
            return false;
        }
    }
    return true;
}

// The linker cannot always give a level back: others may use its classes or
// its metadata. Such a level stays, and the script reset does what it can.
bool Session::level_can_unload(const std::string& level) {
    std::string why;
    return streaming->preflight_unload(level, why);
}

// UTdGameEngine::Tick 0x011c8150 answers bReloadScriptLevels with 0x011c6360:
// it unloads every visible streaming level whose package name contains _Spt
// or _Lw, in any case, and loads it again before the game resets the rest.
bool Session::reload_script_levels(std::string& error, bool live) {
    ArrivalTick unload;
    Levels levels;
    std::string kept;
    std::optional<ArrivalZone> select(std::in_place, ArrivalPhase::Select);
    // level_can_unload has the answers of the preflight in drop_levels.
    std::optional<Linker::SharedPreflight> once(std::in_place, scene.world.linker());
    for (const auto& level : chapter_->sublevels) {
        const auto name = NameTable::lower(level);
        if ((name.find("_spt") == name.npos && name.find("_lw") == name.npos) ||
            !streaming->level_visible(level)) continue;
        // 0x011c6360 takes every visible level. There the restart comes after
        // a fade and a death, so a level that has to leave is hidden by then.
        // Here it can still be in the queue, and asking for it would keep it.
        if (!streaming->state().wants_visible(level)) continue;
        if (level_can_unload(level)) levels.push_back(level);
        else kept += " " + level;
    }
    once.reset();
    select.reset();
    if (!kept.empty()) boot_log(runtime_.data_root, "script levels kept:" + kept);
    if (levels.empty()) return true;
    if (live && streaming->sliced() && streaming->slice_time() && scene.world.frame() > 0) {
        streaming->begin_script_reload();
        auto job = std::make_unique<ScriptReload>(scene.world.linker());
        job->levels = std::move(levels);
        for (const auto& level : job->levels) {
            if (!streaming->release_request(level)) {
                error = "could not request unload of " + level;
                return false;
            }
        }
        script_reload_ = std::move(job);
        return true;
    }
    // An exchange of zones can be under way. It goes on in slices.
    const Streaming::Only only(*streaming, levels);
    const Linker::HoldNatives natives(scene.world.linker());
    reloading_scripts_ = true;
    const bool dropped = drop_levels(levels, error, true);
    reloading_scripts_ = false;
    if (!dropped) return false;
    const auto unloaded = unload.finish();
    ArrivalTick load;
    scene.world.kismet()->forget_spent_touches(levels);
    if (!load_levels(levels, error)) return false;
    const auto loaded = load.finish();
    const auto line = "script levels reloaded count=" + std::to_string(levels.size());
    const auto part = [&](const char* name, ArrivalPhase phase) {
        return std::string(" ") + name + "=" + std::to_string(unloaded[phase]);
    };
    boot_log(runtime_.data_root, line + " drop " + describe(unloaded) + part("select_us", ArrivalPhase::Select) +
             part("discard_us", ArrivalPhase::Discard) + part("dead_us", ArrivalPhase::Dead));
    boot_log(runtime_.data_root, line + " load " + describe(loaded) + " reads=" + std::to_string(loaded.card_reads) +
             " bytes=" + std::to_string(loaded.card_bytes) + " natives_held=" + std::to_string(natives.count()) +
             " natives_held_bytes=" + std::to_string(natives.bytes()));
    return true;
}

bool lift_restart_off = std::getenv("ME_LIFT_RESTART_OFF") != nullptr;

Levels Session::missing_checkpoint_levels() {
    Levels missing;
    auto& w = scene.world;
    auto* start = checkpoint(w, active_checkpoint());
    if (!start) return missing;
    for (const auto& level : restore_levels(w, start))
        if (level != chapter_->persistent && streaming->state().wants_visible(level) && !streaming->level_visible(level))
            missing.push_back(level);
    return missing;
}

// Not the PC rule, on purpose. A lift holds the player while the persistent
// level exchanges the levels around her. The restart resets the script levels,
// and the checkpoint starts the ride as if its levels were there, but that
// exchange goes on: it holds her again after the ride, with nothing left to let
// go, or takes the floor away. So it ends here. If it has not asked for all levels
// of the checkpoint yet, the world gets the set of Continue. A restart outside a
// lift keeps the exchange: nothing would start it again.
bool Session::end_lift_script(std::string& error) {
    auto& w = scene.world;
    auto* start = checkpoint(w, active_checkpoint());
    if (!start) return true;
    w.kismet()->end_persistent_work();
    const auto expected = restore_levels(w, start);
    if (std::all_of(expected.begin(), expected.end(), [&](const auto& level) {
            return level == chapter_->persistent || streaming->state().wants_visible(level);
        })) return true;
    Levels outgoing;
    for (const auto& level : chapter_->sublevels) {
        const bool loaded = streaming->level_loaded(level);
        if (!contains(expected, level) && (loaded ? level_can_unload(level) : streaming->state().wants_loaded(level)))
            outgoing.push_back(level);
    }
    boot_log(runtime_.data_root, "lift restart checkpoint=" + active_checkpoint() + " outgoing=" + std::to_string(outgoing.size()));
    if (!streaming->sliced()) return drop_levels(outgoing, error) && load_levels(expected, error);
    for (const auto& level : outgoing) streaming->release_request(level);
    for (const auto& level : expected)
        if (level != chapter_->persistent) streaming->request(level, true);
    respawn_levels_ = missing_checkpoint_levels();
    for (const auto& level : outgoing)  // one that was only on its way is gone with its request
        if (streaming->level_loaded(level)) respawn_levels_.push_back(level);
    return true;
}

bool Session::finish_checkpoint_reload(bool wait, bool live) {
    auto& w = scene.world;
    auto* info = w.world_info();
    if (!w.get_bool(info, "bReloadScriptLevels")) return false;
    if (auto* audio = audio_instance(*runtime_.vm)) audio->invalidate_captions();
    if (hud_) {
        hud_->clear_prompt();
        hud_->stop_subtitles();
        if (!white_fades_off) hud_->clear_death();
        else if (hud_->state().dying) hud_->checkpoint_blackout();
    }
    std::string error;
    if (std::exchange(lift_holds_, false) && !lift_restart_off && !script_levels_fresh_ && !end_lift_script(error)) {
        boot_log(runtime_.data_root, "lift script: " + error);
        return false;
    }
    // 0x011c6360 first finishes every pending level. The player only needs the
    // levels of the checkpoint: the world waits for those, still flagged.
    if (!script_levels_fresh_ && streaming->sliced()) {
        if (respawn_levels_.empty()) respawn_levels_ = missing_checkpoint_levels();
        if (!respawn_levels_.empty()) {
            if (wait) return true;
            const auto late = std::exchange(respawn_levels_, {});
            const Streaming::Only only(*streaming, late);
            if (!load_levels(late, error)) {  // the wait gave up: all at once
                boot_log(runtime_.data_root, "checkpoint levels: " + error);
                return false;
            }
        }
    }
    w.set_bool(info, "bReloadScriptLevels", false);
    if (!script_levels_fresh_ && !reload_script_levels(error, live)) {
        boot_log(runtime_.data_root, "script level reload: " + error);
        return false;
    }
    return script_reload_ || notify_checkpoint_reload();
}

// Keep the game clock stopped across both barriers. The second request
// must not overtake any clear, including the last dependency walk.
bool Session::step_script_reload() {
    auto& job = *script_reload_;
    const auto start = activation_clock();
    const auto fail = [&](const std::string& why) {
        boot_log(runtime_.data_root, "script level reload: " + why);
        return false;
    };
    if (job.steps == 60 * 30) return fail("script levels did not settle");
    {
        const Streaming::Only only(*streaming, job.levels, job.loading);
        if (streaming->reload_for_room()) streaming->grant_reload();
        streaming->flush_step();
    }
    ++job.steps;
    job.peak_us = std::max(job.peak_us, activation_clock() - start);
    if (streaming->stats().failed || streaming->stats().tags_failed || streaming->aborted() ||
        streaming->any_failed(job.levels))
        return fail("streaming failed");
    for (const auto& level : job.levels) {
        if (!job.loading) {
            if (streaming->state().wants_loaded(level)) return fail("unload revoked " + level);
            if (streaming->level_loaded(level)) return true;
            if (scene.collision.level(level) || scene.volumes.level(level)) return fail("still attached " + level);
        } else {
            if (!streaming->state().wants_visible(level)) return fail("load revoked " + level);
            if (!streaming->level_visible(level)) return true;
            if (!scene.collision.level(level)) return fail("missing collision " + level);
        }
    }
    if (!job.loading) {
        scene.world.kismet()->forget_spent_touches(job.levels);
        for (const auto& level : job.levels)
            if (!streaming->request(level, true)) return fail("could not request " + level);
        job.loading = true;
        return true;
    }
    const auto count = job.levels.size(), natives = job.natives.count();
    const auto steps = job.steps;
    const auto peak = job.peak_us;
    script_reload_.reset();
    if (!notify_checkpoint_reload()) return false;
    boot_log(runtime_.data_root, "script levels reloaded count=" + std::to_string(count) +
        " slices=" + std::to_string(steps) + " peak_us=" + std::to_string(std::max(peak, activation_clock() - start)) +
        " natives_held=" + std::to_string(natives));
    return true;
}

bool Session::notify_checkpoint_reload() {
    auto& w = scene.world;
    auto* game = w.get_object(w.world_info(), "Game");
    w.kismet()->end_arrivals();
    if (!w.event(game, "OnScriptLevelsReloaded")) return false;
    // Resetting a live controller calls PawnDied, which schedules another
    // ResetLevel. The replacement pawn has already been possessed here.
    w.clear_timer(game, names().make("ResetLevel"), game);
    return w.is_live(w.get_object(player_->controller(), "Pawn"));
}

namespace {
// Without an intro tick, start() has armed output links in the persistent
// sequence. These bits are the pending activations: Kismet only queues
// delayed inputs when it consumes them on the first sequence tick.
void clear_checkpoint_impulses(World& w) {
    for (auto* ev : w.kismet()->events()) {
        if (!ev || ev->package != w.world_info()->package || !checkpoint_event(ev)) continue;
        auto* links = w.prop_of(ev, "OutputLinks");
        auto* inner = links && links->pk == PropKind::Array ? prop_inner(links) : nullptr;
        auto* row = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
        auto* impulse = struct_field(row, "bHasImpulse", PropKind::Bool);
        const int stride = prop_element_stride(inner);
        if (!ev->props || links->elem_size != sizeof(ScriptArray) || stride <= 0 ||
            impulse->offset < 0 || impulse->offset + impulse->elem_size > stride)
            throw std::runtime_error("invalid checkpoint output layout");
        ScriptArray outputs{};
        std::memcpy(&outputs, ev->props + links->offset, sizeof outputs);
        if (outputs.num < 0 || (outputs.num && !outputs.data))
            throw std::runtime_error("invalid checkpoint outputs");
        auto* data = static_cast<uint8_t*>(outputs.data);
        for (int i = 0; i < outputs.num; ++i)
            bool_set(impulse, data + size_t(i) * stride + impulse->offset, false);
    }
}
}  // namespace

// Continue starts from the normal post-intro world. Apply the persistent
// checkpoint's streaming set before ResetLevel possesses the replacement pawn.
bool Session::resume_checkpoint(const std::string& name, std::string& error) {
    if (!player_ || (!chapter_->intro_event.empty() && active_checkpoint() != chapter_->playable_checkpoint)) {
        error = "Continue requires playable startup";
        return false;
    }
    if (name.empty()) return true;
    const auto* cp = chapter_->checkpoint(name);
    if (!cp) {
        error = "Unknown story checkpoint";
        return false;
    }
    going_to_.clear();
    if (cp->name == active_checkpoint() ||
        (!chapter_->intro_event.empty() && cp->name == chapter_->default_checkpoint)) return true;
    auto& w = scene.world;
    auto* target = checkpoint(w, cp->name);
    const auto& expected = chapter_->zones[cp->zone];
    const bool handoff = !chapter_->handoff_manifest.empty() &&
                         cp->zone != chapter_->checkpoint(chapter_->playable_checkpoint)->zone;
    if (!target || restore_levels(w, target) != expected ||
        (handoff && read_levels(root_ + "/" + chapter_->handoff_manifest) != expected)) {
        error = "Unsupported story checkpoint levels";
        return false;
    }
    // The PC opens the map again here. A reload after a death stays in its world and keeps the time.
    w.restart_clock();
    streaming->settle_for_restore();
    Levels outgoing;
    for (const auto& level : chapter_->sublevels)
        if (!contains(expected, level) && streaming->level_loaded(level)) outgoing.push_back(level);
    if (!drop_levels(outgoing, error) || !load_levels(expected, error)) {
        error = "Story checkpoint: " + error;
        return false;
    }
    if (chapter_->intro_event.empty()) clear_checkpoint_impulses(w);
    select_checkpoint(target);
    script_levels_fresh_ = true;
    w.kismet()->leave_new_levels_out(true);
    const bool reset = reload_last_checkpoint();
    w.kismet()->leave_new_levels_out(false);
    script_levels_fresh_ = false;
    if (!reset || active_checkpoint() != cp->name) {
        error = "Story checkpoint reload failed";
        return false;
    }
    me_restart_start_fade(w);
    error.clear();
    return true;
}

bool Session::reloads_scripts() {
    return scene.world.get_bool(scene.world.world_info(), "bReloadScriptLevels");
}

bool Session::reload_last_checkpoint() {
    if (!player_ || active_checkpoint().empty()) return false;
    auto& w = scene.world;
    return w.event(w.get_object(w.world_info(), "Game"), "ResetLevel") && finish_checkpoint_reload();
}

bool Session::advance_to_playable_start(std::string& error) {
    if (player_ && chapter_->intro_event.empty()) return true;
    auto& w = scene.world;
    PadSample pad;
    pad.dt = 1.f / 60;
    if (!player_ || active_checkpoint() != chapter_->default_checkpoint || !tick(pad) ||
        !w.kismet()->send_remote(names().make(chapter_->intro_event), w.get_object(player_->controller(), "Pawn"))) {
        error = "cannot finish story intro";
        return false;
    }
    for (int i = 0; i < 120; ++i) {
        if (!tick(pad) || streaming->stats().failed || streaming->stats().tags_failed) break;
        if (active_checkpoint() != chapter_->playable_checkpoint || scene.collision.level(chapter_->intro_level)) continue;
        w.restart_clock();
        script_levels_fresh_ = true;
        const bool reset = reload_last_checkpoint();
        script_levels_fresh_ = false;
        if (!reset) break;
        me_restart_start_fade(w);
        return true;
    }
    error = w.event_errors().empty() ? "failed to reach " + chapter_->playable_checkpoint
                                     : w.event_errors().begin()->first;
    return false;
}

bool Session::route_waiting() {
    if (awaits_levels()) return true;
    return streaming && streaming->sliced() && streaming->slice_time() && !white_fades_off &&
           !script_levels_fresh_ && scene.world.frame() > 0 && reloads_scripts();
}

bool Session::awaits_levels() const {
    if (!streaming) return false;
    if (script_reload_ || streaming->checking_departure()) return true;
    if (streaming->flush_pending() && !streaming->settled()) return true;
    if (!streaming->waits_for_room().empty() || streaming->reload_for_room()) return true;
    return std::any_of(respawn_levels_.begin(), respawn_levels_.end(), [&](const auto& level) {
        const auto& state = streaming->state();
        return state.wants_loaded(level) ? state.wants_visible(level) && !state.is_visible(level) : state.is_loaded(level);
    });
}

// UGameEngine::Tick 0x00ecde90 flushes the levels that script waits for between
// two world ticks. The PC blocks there, so no game time passes: neither script
// nor the player can tell how long it took. The console needs seconds. It gives
// each frame one slice and leaves the world as it is. The menu waits too. The
// sounds play on, as on the PC.
bool Session::hold_for_levels(float dt) {
    constexpr int limit = 60 * 30;  // about a minute, then play goes on without the levels
    auto& w = scene.world;
    const bool flush = streaming && streaming->flush_pending();
    // A level with no room in the display: the world waits until those that leave have left.
    const bool room = streaming && !streaming->waits_for_room().empty();
    const bool reload = streaming && streaming->reload_for_room();
    const bool wanted = flush || room || reload || !respawn_levels_.empty();
    // No wait to start or finish. In particular, keep checking an existing
    // wait after its last request disappears so the HUD and timer are reset.
    if (!wanted && !hold_.since) return false;
    const bool done = !awaits_levels();
    if (!hold_.since) {
        auto* pawn = w.get_object(player_->controller(), "Pawn");
        const Vec3 at = w.is_live(pawn) ? w.get_vec(pawn, "Location") : Vec3{};
        char where[96];
        std::snprintf(where, sizeof where, " at=%.0f,%.0f,%.0f frame=%d", double(at.x), double(at.y),
                      double(at.z), w.frame());
        hold_.since = activation_clock();
        hold_.place = (!flush ? room ? "room" : reload ? "reload" : "respawn" : blocking_action_.empty() ? "script" : blocking_action_) +
                      " checkpoint=" + active_checkpoint() + where;
        std::string missing;
        for (const auto& level : streaming->state().levels())
            if (streaming->state().wants_visible(level.name) && !level.visible) missing += " " + level.package;
        boot_log(runtime_.data_root, "level wait begins " + hold_.place + " missing=" + missing);
    }
    if (hold_.since && (done || hold_.ticks == limit)) {
        boot_log(runtime_.data_root, "level wait ends " + hold_.place + " ticks=" + std::to_string(hold_.ticks) +
                 " ms=" + std::to_string((activation_clock() - hold_.since) / 1000) + (done ? "" : " GAVE UP"));
        if (flush) {
            streaming->end_flush();
            blocking_action_.clear();
        }
        respawn_levels_.clear();
        if (hud_) hud_->set_loading(false);
        hold_ = {};
    }
    if (!hold_.since) return false;
    hold_.active = true;
    ++hold_.ticks;
    if (hud_) hud_->set_loading(true);
    constexpr int shown = 2;  // pictures until the loading picture is on the screen
    if (reload && hold_.ticks > shown) streaming->grant_reload();
    if (flush || !reload) {
        perf::RootZone<perf::RootStreaming> root;
        std::optional<Streaming::Only> only;
        if (!flush && !room) only.emplace(*streaming, respawn_levels_);
        streaming->flush_step();
    }
    perf::RootZone<perf::RootAudio> audio;
    if (respawn_levels_.empty() && !reload) audio_play_on(dt);
    else audio_tick(dt, true);  // a restart keeps them still
    return true;
}

bool Session::tick(const PadSample& pad) {
    if (streaming && streaming->aborted()) return false;
    streaming_held_ = false;
    if (sounds_wait_ && (!--sounds_wait_ || audio_output_rests(scene.world))) {
        sounds_wait_ = 0;
        release_sounds();
    }
    if (!player_ || scene.world.local_player() != player_.get()) throw std::logic_error("no active player");
    const auto first_change = changes.size();
    ArrivalTick tick;
    const auto step = [&] {
        streaming_held_ = true;
        const bool restarting = bool(script_reload_);
        {
            perf::RootZone<perf::RootStreaming> root;
            if (script_reload_) {
                if (!step_script_reload()) return false;
            } else streaming->tick(scene.world.frame());
        }
        if (changes.size() > first_change) streaming->record_arrival(changes.back().frame, tick.finish());
        perf::RootZone<perf::RootAudio> audio;
        if (restarting) audio_tick(pad.dt, true);
        else audio_play_on(pad.dt);
        return true;
    };
    if (script_reload_ || streaming->checking_departure()) return step();
    const bool respawns = !respawn_levels_.empty();
    // UTdGameEngine::Tick 0x011c8150 reloads before the world tick. The frame of the
    // death is out by then, all white, and stays there for as long as this takes.
    if (!white_fades_off && !respawns && reloads_scripts() && !finish_checkpoint_reload(true, true)) return false;
    if (script_reload_) return step();
    if (hold_for_levels(pad.dt)) {
        if (changes.size() > first_change) streaming->record_arrival(changes.back().frame, tick.finish());
        return true;
    }
    // Also when nothing was left to wait for: no tick of play between a death and the new start.
    if ((respawns || (!white_fades_off && reloads_scripts())) && !finish_checkpoint_reload(false, true)) return false;
    if (script_reload_) return step();
    if (!menus_) me_tick_load_indicator(scene.world);
    if (pt2_input_ && !scene.collision.level(chapter_->input_handoff_level)) {
        pt2_input_->take_keys(input_);
        input_ = std::move(*pt2_input_);
        pt2_input_.reset();
    }
    const bool active = input_.tick(scene, pad);
    if (white_fades_off && !streaming->checking_departure() && reloads_scripts() && !finish_checkpoint_reload(true, true)) return false;
    if (changes.size() > first_change)
        streaming->record_arrival(changes.back().frame, tick.finish());
    return active;
}

bool Session::player_view(PlayerCameraPOV& view, std::string& error) const {
    auto& w = scene.world;
    const bool strict = w.vm().strict();
    if (strict && !w.event_errors().empty()) error = w.event_errors().begin()->first;
    else if (strict && !w.vm().missing_natives().empty()) error = "missing " + *w.vm().missing_natives().begin();
    else if (auto failures = take_native_export_errors(); !failures.empty()) error = failures.front();
    else if (!player_ || w.local_player() != player_.get() || !player_->camera_pov(&view) ||
             !std::isfinite(near_clip()) || near_clip() <= 0) error = "invalid story camera";
    else return true;
    return false;
}
}  // namespace amr::sp01

void amr::me_bot_set_rotation(World& w, Object* pawn, Rot3 rotation) {
    const auto& math = UeMath::get();
    const float flat = math.cos_u(rotation.pitch);
    w.set_vec(pawn, "DirectionOfMovement", {flat * math.cos_u(rotation.yaw), flat * math.sin_u(rotation.yaw), math.sin_u(rotation.pitch)});
    sp01::write_int(w, pawn, "CurrentRotationSpeed", 0);
    w.set_rot(pawn, "Rotation", rotation);
}

bool amr::me_bot_busy_crouching(World& w, Object* pawn) { return sp01::busy_crouching(w, pawn) != 0; }

// 01232F80: the state script keeps in the animation controller, or either
// direction of the crouch transition.
bool amr::me_bot_crouches(World& w, Object* pawn) {
    return me_bot_crouch_state(w, pawn) || sp01::busy_crouching(w, pawn);
}
bool amr::me_bot_crouch_state(World& w, Object* pawn) {
    auto* animation = w.get_object(pawn, "myAnimationController");
    return animation && w.get_byte(animation, "AnimationState") == 1;
}
