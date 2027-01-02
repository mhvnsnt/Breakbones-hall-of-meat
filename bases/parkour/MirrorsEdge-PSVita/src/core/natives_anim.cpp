// AnimNode, AnimTree and SkeletalMeshComponent natives for the animation tree.
// Registered after natives_engine.cpp so these definitions replace the logged
// stubs (SetAnimTreeTemplate, AllAnimNodes, SetParentAnimComponent).
#include <cstring>
#include <string>
#include <vector>

#include "animtree.h"
#include "linker.h"
#include "me_matinee.h"
#include "me_world.h"
#include "props.h"
#include "world.h"

namespace amr {
namespace {

Property* prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}
Object* get_object(Object* o, const char* name) {
    Property* p = prop(o, name);
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
void set_object(Object* o, const char* name, Object* v) {
    if (Property* p = prop(o, name))
        if ((p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
            store_reference(o, p->offset, v);
}
AnimTreeRuntime* runtime(Vm& vm, Object* self) {
    if (!vm.world) return nullptr;
    return animtree_runtime_for_object(*vm.world, self);
}
const MeMatineeActor* matinee_actor(Vm& vm, Object* component) {
    const auto* cast = vm.me_state ? vm.me_state->matinee_cast : nullptr;
    return cast ? cast->find(component) : nullptr;
}
bool bone_transform(Vm& vm, Object* component, Name bone, int space, Vec3* location, Quat* rotation) {
    if (const auto* actor = matinee_actor(vm, component)) {
        BoneXform transform;
        if (!actor->bone_transform(*vm.world, bone, space, transform)) return false;
        if (location) *location = transform.pos;
        if (rotation) *rotation = transform.rot;
        return true;
    }
    auto* rt = runtime(vm, component);
    return rt && rt->bone_transform(bone, space, location, rotation);
}
void note_once(Vm& vm, const char* text) {
    if (vm.world) vm.world->note_once(text);
}

// --- AnimNode / AnimNodeSequence -------------------------------------------
void n_PlayAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool me = vm.linker().profile() == GameProfile::MirrorsEdge;
    bool loop = vm.get_bool(f);
    if (!vm.last_parm_given()) loop = !me;  // PC v536 defaults false; Alice defaults true.
    float rate = vm.get_float(f);
    const bool rate_given = vm.last_parm_given();
    if (me && !rate_given) rate = 1.0f;
    float start = vm.get_float(f);
    const bool start_given = vm.last_parm_given();
    if (me && !start_given) start = 0.0f;
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self))
        rt->play_anim(self, loop, rate, me || rate_given, start, me || start_given);
}
void n_ReplayAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->replay_anim(self);
}
void n_StopAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->stop_anim(self);
}
void n_SetAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Name seq = vm.get_name(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->set_anim(self, seq);
}
void n_SetPosition(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float t = vm.get_float(f);
    bool fire = vm.get_bool(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->set_position(self, t, fire);
}
void n_GetAnimPlaybackLength(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_float(r, runtime(vm, self) ? runtime(vm, self)->playback_length(self) : 0.0f);
}
void n_GetNormalizedPosition(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_float(r, runtime(vm, self) ? runtime(vm, self)->normalized_position(self) : 0.0f);
}
void n_GetTimeLeft(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_float(r, runtime(vm, self) ? runtime(vm, self)->time_left(self) : 0.0f);
}
void n_GetGlobalPlayRate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_float(r, runtime(vm, self) ? runtime(vm, self)->global_play_rate(self) : 0.0f);
}
// 0x00cf32a0: how the root moves on each axis, for the clip that the slot plays. Child 0 is no clip of the slot.
void n_SetRootBoneAxisOption(Vm& vm, Frame& f, Object* self, uint8_t*) {
    uint8_t axis[3];
    for (auto& option : axis) option = vm.get_byte(f);
    vm.finish(f);
    if (vm.linker().profile() != GameProfile::MirrorsEdge) return;
    const Property *index = prop(self, "CustomChildIndex"), *children = prop(self, "Children");
    if (!index || !children || children->pk != PropKind::Array) return;
    int32_t child = 0;
    std::memcpy(&child, self->props + index->offset, sizeof child);
    const auto* list = reinterpret_cast<const ScriptArray*>(self->props + children->offset);
    const auto* row = static_cast<const Property*>(children->ref);
    const auto* type = row && row->pk == PropKind::Struct ? static_cast<const Struct*>(row->ref) : nullptr;
    const Property* anim = type ? type->find_prop(names().make("Anim")) : nullptr;
    if (!anim || child <= 0 || child >= list->num) return;
    Object* clip = nullptr;
    std::memcpy(&clip, static_cast<const uint8_t*>(list->data) + size_t(child) * row->elem_size + anim->offset, sizeof clip);
    if (const Property* option = prop(clip, "RootBoneOption"); option && option->size() == sizeof axis)
        std::memcpy(clip->props + option->offset, axis, sizeof axis);
}
void n_SetRootBoneRotationOption(Vm& vm, Frame& f, Object* self, uint8_t*) {
    for (int i = 0; i < 3; ++i) vm.get_byte(f);
    vm.finish(f);
    (void)self;
}
void n_FindAnimNode(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name n = vm.get_name(f);
    vm.finish(f);
    AnimTreeRuntime* rt = runtime(vm, self);
    if (r) put_object(r, rt ? rt->find_node(n) : nullptr);
}

// --- AnimNodeBlendList / AnimNodeSlot --------------------------------------
void n_SetActiveChild(Vm& vm, Frame& f, Object* self, uint8_t*) {
    int index = vm.get_int(f);
    float blend = vm.get_float(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->set_active_child(self, index, blend);
}
void n_PlayCustomAnim(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const bool me = vm.linker().profile() == GameProfile::MirrorsEdge;
    Name anim = vm.get_name(f);
    float rate = vm.get_float(f);
    if (me && !vm.last_parm_given()) rate = 0.0f;
    float blend_in = vm.get_float(f);
    if (!vm.last_parm_given()) blend_in = 0.0f;
    float blend_out = vm.get_float(f);
    if (!vm.last_parm_given()) blend_out = 0.0f;
    bool looping = vm.get_bool(f);
    if (!vm.last_parm_given()) looping = false;
    bool override_anim = vm.get_bool(f);
    if (!vm.last_parm_given()) override_anim = false;
    float start = 0.0f;
    if (!me) {
        start = vm.get_float(f);
        if (!vm.last_parm_given()) start = 0.0f;
    }
    vm.finish(f);
    float ret = 0.0f;
    if (AnimTreeRuntime* rt = runtime(vm, self))
        ret = rt->play_custom_anim(self, anim, rate, blend_in, blend_out, looping, override_anim,
                                   start);
    if (r) put_float(r, ret);
}
void n_PlayCustomAnimByDuration(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name anim = vm.get_name(f);
    float duration = vm.get_float(f);
    for (int i = 0; i < 2; ++i) vm.get_float(f);  // BlendInTime, BlendOutTime
    bool looping = vm.get_bool(f);
    if (!vm.last_parm_given()) looping = false;
    bool override_anim = vm.get_bool(f);
    if (!vm.last_parm_given()) override_anim = false;
    vm.finish(f);
    bool ok = false;
    if (AnimTreeRuntime* rt = runtime(vm, self)) {
        float rate = duration > 0.0f ? 1.0f : 1.0f;
        float length = rt->play_custom_anim(self, anim, rate, 0.0f, 0.0f, looping, override_anim, 0.0f);
        if (length > 0.0f && duration > 0.0f)
            rt->play_custom_anim(self, anim, length / duration, 0.0f, 0.0f, looping, true, 0.0f);
        ok = true;
    }
    if (r) put_bool(r, ok);
}
void n_StopCustomAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float blend = vm.get_float(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->stop_custom_anim(self, blend);
}
void n_SetCustomAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Name anim = vm.get_name(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self))
        if (Object* seq = rt->custom_sequence(self)) rt->set_anim(seq, anim);
}
void n_GetCustomAnimNodeSeq(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    AnimTreeRuntime* rt = runtime(vm, self);
    if (r) put_object(r, rt ? rt->custom_sequence(self) : nullptr);
}
struct AnimConfigArg {
    const Struct* type;
    std::vector<uint8_t> scratch;
    uint8_t* bytes;
    AnimConfigArg(Vm& vm, Frame& frame)
        : type(static_cast<Struct*>(vm.linker().find("AliceGame.AliceGamePawn.AnimationParaConfig"))),
          scratch(size_t(type->props_size)), bytes(vm.get_ref(frame, scratch.data())) {}
    ~AnimConfigArg() { struct_destroy(type, scratch.data()); }
};

void n_PlayConfigAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    AnimConfigArg config(vm, f);
    vm.get_int(f); // The wrapper consumes the optional index. The struct selects the node.
    int config_type = vm.get_int(f);
    if (!vm.last_parm_given()) config_type = -1;
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, get_object(self, "Mesh")))
        if (!rt->play_config_anim(self, *config.type, config.bytes, config_type))
            vm.fail(&f, "PlayConfigAnim: unsupported configured animation receiver");
}
void n_GetConfiguredSequence(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    AnimTreeRuntime* rt = runtime(vm, self);
    if (r) put_object(r, rt ? rt->configured_sequence(self) : nullptr);
}
void stop_pawn_slots(Vm& vm, Frame& f, Object* self, const ScriptArray* clips) {
    const float blend = vm.get_float(f);
    const bool force_stop = vm.get_bool(f);
    vm.get_bool(f); // The pawn slot consumes the forward-only notify argument.
    const bool force_end = vm.get_bool(f);
    vm.finish(f);
    if (auto* rt = runtime(vm, get_object(self, "Mesh"));
        rt && !rt->stop_config_anim(self, clips, blend, force_stop, force_end))
        vm.fail(&f, "unsupported configured animation stop receiver");
}
void n_StopConfigAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    AnimConfigArg config(vm, f);
    Property* p = config.type->find_prop(names().make("AnimationNames"));
    stop_pawn_slots(vm, f, self, reinterpret_cast<const ScriptArray*>(config.bytes + p->offset));
}
void n_StopAllConfigAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    stop_pawn_slots(vm, f, self, nullptr);
}
void n_PlayWeaponSlotAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name name = vm.get_name(f);
    const float rate = vm.get_float(f);
    const bool loop = vm.get_bool(f);
    const float blend_in = vm.get_float(f);
    const float blend_out = vm.get_float(f);
    vm.finish(f);
    if (Object* slot = get_object(self, "SlotNode")) {
        auto* rt = runtime(vm, get_object(self, "Mesh"));
        if (!rt || !rt->play_weapon_slot(slot, name, rate, loop, blend_in, blend_out))
            vm.fail(&f, "unsupported weapon animation slot receiver");
    }
}
void n_StopWeaponSlotAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float blend = vm.get_float(f);
    vm.finish(f);
    if (Object* slot = get_object(self, "SlotNode")) {
        auto* rt = runtime(vm, get_object(self, "Mesh"));
        if (!rt || !rt->stop_configured_slot(slot, blend, false, false))
            vm.fail(&f, "unsupported weapon animation stop receiver");
    }
}
void n_GetPlayedAnimation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    AnimTreeRuntime* rt = runtime(vm, self);
    if (r) put_name(r, rt ? rt->played_animation(self) : Name{});
}
void n_SetActorAnimEndNotification(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool status = vm.get_bool(f);
    vm.finish(f);
    // The slot's own bCauseActorAnimEnd flag.
    if (Property* p = prop(self, "bCauseActorAnimEnd"))
        if (p->pk == PropKind::Bool && self->props) bool_set(p, self->props + p->offset, status);
}
void n_AddToSynchGroup(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_name(f);
    vm.finish(f);
}

// --- AnimNodeBlend ----------------------------------------------------------
void n_SetBlendTarget(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float target = vm.get_float(f);
    float blend = vm.get_float(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self); rt && !rt->set_blend(self, target, blend)) {
        int index = target >= 0.5f ? 1 : 0;
        rt->set_active_child(self, index, blend);
    }
}

// --- SkeletalMeshComponent --------------------------------------------------
void n_AllAnimNodes(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    AnimTreeRuntime* rt = runtime(vm, self);
    // UE3 initialises the tree when the component attaches, so the nodes exist
    // by PostBeginPlay (AliceGameNPCAttachedActor.CacheAnimNodes iterates them
    // there). Build the runtime on first use instead of returning nothing.
    if (rt && !rt->valid()) rt = nullptr;
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (!rt) return false;
        const std::vector<Object*>& nodes = rt->nodes();
        while (next < nodes.size()) {
            Object* node = nodes[next++];
            if (!node) continue;
            if (base && !node->is_a(base)) continue;
            if (out) std::memcpy(out, &node, sizeof node);
            return true;
        }
        return false;
    });
}
void n_FindAnimNodeComp(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name n = vm.get_name(f);
    vm.finish(f);
    AnimTreeRuntime* rt = runtime(vm, self);
    if (r) put_object(r, rt ? rt->find_node(n) : nullptr);
}
void n_FindSkelControlComp(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name n = vm.get_name(f);
    vm.finish(f);
    AnimTreeRuntime* rt = runtime(vm, self);
    if (r) put_object(r, rt ? rt->find_skel_control(n) : nullptr);
}
void n_FindAnimSequence(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name n = vm.get_name(f);
    vm.finish(f);
    AnimTreeRuntime* rt = runtime(vm, self);
    if (r) put_object(r, rt ? rt->find_sequence(n) : nullptr);
}
void n_GetBoneLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name bone = vm.get_name(f);
    int space = vm.get_int(f);
    if (!vm.last_parm_given()) space = 0;
    vm.finish(f);
    Vec3 loc{0, 0, 0};
    if (vm.linker().profile() == GameProfile::MirrorsEdge) {
        if (!bone.none()) {
            if (const auto* actor = matinee_actor(vm, self)) {
                BoneXform transform;
                if (actor->bone_transform(*vm.world, bone, space, transform)) loc = transform.pos;
            } else if (AnimTreeRuntime* rt = runtime(vm, self)) {
                int idx = -1;
                if (rt->find_bone_index(bone, &idx) && idx >= 0) {
                    if (space == 1) {
                        std::vector<BoneXform> bones;
                        if (rt->component_bones(&bones) && size_t(idx) < bones.size())
                            loc = bones[size_t(idx)].pos;
                    } else {
                        const Mat4 m = rt->bone_matrix(idx);
                        loc = {m.m[12], m.m[13], m.m[14]};
                    }
                }
            }
        }
        if (r) put_vec(r, loc);
        return;
    }
    const bool found = bone_transform(vm, self, bone, space, &loc, nullptr);
    if (!found && vm.me_state && bone == names().make("EyeJoint"))
        vm.fail(&f, "no PC eye joint transform for " + self->path());
    if (r) put_vec(r, loc);
}
void n_GetBoneQuaternion(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name bone = vm.get_name(f);
    int space = vm.get_int(f);
    if (!vm.last_parm_given()) space = 0;
    vm.finish(f);
    Quat q;
    bone_transform(vm, self, bone, space, nullptr, &q);
    if (r) std::memcpy(r, &q, sizeof q);
}
void n_GetBoneMatrix(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t index = vm.get_int(f);
    vm.finish(f);
    if (vm.linker().profile() == GameProfile::MirrorsEdge) {
        Mat4 m;  // Identity fallback (PC 0x01f734e0)
        if (AnimTreeRuntime* rt = runtime(vm, self)) m = rt->bone_matrix(index);
        if (r) std::memcpy(r, m.m, sizeof m.m);
        return;
    }
    AnimTreeRuntime* rt = runtime(vm, self);
    std::vector<BoneXform> bones;
    if (r) std::memset(r, 0, 64);
    if (!rt || !rt->component_bones(&bones) || index < 0 || size_t(index) >= bones.size()) return;
    const Mat4 m = mat4_from_xform(bones[size_t(index)]);
    if (r) std::memcpy(r, m.m, sizeof m.m);
}
void n_GetBoneName(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t index = vm.get_int(f);
    vm.finish(f);
    AnimTreeRuntime* rt = runtime(vm, self);
    Name n;
    if (rt && rt->mesh() && index >= 0 && size_t(index) < rt->mesh()->bones.size())
        n = names().make(rt->mesh()->bones[size_t(index)].name);
    if (r) put_name(r, n);
}
void n_MatchRefBone(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name bone = vm.get_name(f);
    vm.finish(f);
    if (const auto* actor = matinee_actor(vm, self)) {
        if (r) put_int(r, actor->bone_index(bone));
        return;
    }
    AnimTreeRuntime* rt = runtime(vm, self);
    int index = -1;
    if (rt && rt->mesh()) {
        const std::string want = names().str(bone);
        for (size_t i = 0; i < rt->mesh()->bones.size(); ++i)
            if (rt->mesh()->bones[i].name == want) { index = int(i); break; }
    }
    if (r) put_int(r, index);
}
void n_GetSocketWorldLocationAndRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name socket = vm.get_name(f);
    uint8_t loc_tmp[sizeof(Vec3)] = {0};
    Property* loc_prop = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t rot_tmp[sizeof(Rot3)] = {0};
    Property* rot_prop = nullptr;
    uint8_t* rot = vm.get_ref(f, rot_tmp, &rot_prop);
    int space = vm.get_int(f);
    if (!vm.last_parm_given()) space = 0;
    vm.finish(f);
    Vec3 l{0, 0, 0};
    Rot3 rr{0, 0, 0};
    bool ok = false;
    auto* owner = vm.world ? vm.world->get_object(self, "Owner") : nullptr;
    if (space == 0 && owner && owner->is_a(vm.linker().find_class("AliceGame.AliceGameEyePotPawn")))
        ok = animtree_world_socket(*vm.world, self, owner, socket, &l, &rr);
    else if (AnimTreeRuntime* rt = runtime(vm, self))
        ok = rt->socket_transform(socket, space, &l, &rr);
    if (loc) std::memcpy(loc, &l, sizeof l);
    if (rot) std::memcpy(rot, &rr, sizeof rr);
    if (r) put_bool(r, ok);
}
void n_ForceSkelUpdate(Vm& vm, Frame& f, Object*, uint8_t*) { vm.finish(f); }
void n_UpdateAnimations(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (vm.linker().profile() == GameProfile::MirrorsEdge && vm.world && self &&
        get_object(self, "Animations")) {
        if (AnimTreeRuntime* rt = runtime(vm, self)) rt->update_animations();
        return;
    }
    if (vm.me_state && vm.world && vm.world->find_animtree_runtime(self))
        animtree_runtime(*vm.world, self)->update_animations();
}

// --- tree/control -----------------------------------------------------------
void n_FindSkelControlTree(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name n = vm.get_name(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) {
        if (r) put_object(r, rt->find_skel_control(n));
    } else if (r) {
        put_object(r, nullptr);
    }
}
// --- morph nodes ------------------------------------------------------------
// The morph graph is a separate root list from the animation nodes: AnimTree
// keeps RootMorphNodes and MorphNodeBase holds only NodeName, so a weight node
// reaches its children through NodeConns[].ChildNodes. The animation runtime
// does not tick morph nodes (they drive the mesh's morph targets, which this
// renderer does not apply), so the lookup reads those script properties.

Name node_name(Object* node) {
    Name n;
    if (!node || !node->props) return n;
    if (Property* p = prop(node, "NodeName"))
        if (p->pk == PropKind::Name) std::memcpy(&n, node->props + p->offset, sizeof n);
    return n;
}

// UMorphNodeBase::GetNodes / UMorphNodeWeightBase::GetNodes (UnMorph.cpp): the
// node adds itself, then recurses into every non-null connector child, each
// object added once.
void collect_morph_nodes(Object* node, std::vector<Object*>* out) {
    if (!node || !node->props) return;
    for (Object* added : *out)
        if (added == node) return;  // AddUniqueItem
    out->push_back(node);
    Property* conns = prop(node, "NodeConns");
    if (!conns || conns->pk != PropKind::Array) return;
    Property* inner = prop_inner(conns);
    Struct* conn = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    if (!conn) return;
    Property* kids = conn->find_prop(names().make("ChildNodes"));
    if (!kids || kids->pk != PropKind::Array) return;
    const int32_t kid_stride = prop_element_stride(prop_inner(kids));
    const int32_t stride = prop_element_stride(inner);
    const auto* a = reinterpret_cast<const ScriptArray*>(node->props + conns->offset);
    if (!a || !a->data || stride <= 0 || kid_stride <= 0) return;
    for (int32_t i = 0; i < a->num; ++i) {
        const uint8_t* element = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
        const auto* child_nodes = reinterpret_cast<const ScriptArray*>(element + kids->offset);
        if (!child_nodes || !child_nodes->data) continue;
        for (int32_t j = 0; j < child_nodes->num; ++j) {
            Object* child = nullptr;
            std::memcpy(&child,
                        static_cast<const uint8_t*>(child_nodes->data) +
                            size_t(j) * size_t(kid_stride),
                        sizeof child);
            if (child) collect_morph_nodes(child, out);
        }
    }
}

// UAnimTree::FindMorphNode: None never matches, the roots are collected in
// array order (null roots skipped) and the first node whose full name -- both
// the name-table identity and the instance number -- matches wins. The tree and
// the node weights are read only.
Object* find_morph_node(Object* tree, Name wanted) {
    if (wanted.none() || !tree || !tree->props) return nullptr;
    std::vector<Object*> order;
    Property* roots = prop(tree, "RootMorphNodes");
    if (roots && roots->pk == PropKind::Array) {
        const int32_t stride = prop_element_stride(prop_inner(roots));
        const auto* a = reinterpret_cast<const ScriptArray*>(tree->props + roots->offset);
        if (a && a->data && stride > 0) {
            for (int32_t i = 0; i < a->num; ++i) {
                Object* root = nullptr;
                std::memcpy(&root,
                            static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride),
                            sizeof root);
                if (root) collect_morph_nodes(root, &order);
            }
        }
    }
    for (Object* node : order)
        if (node_name(node) == wanted) return node;
    return nullptr;
}

// USkeletalMeshComponent::FindMorphNode: the component's live animation root,
// cast to AnimTree. Script writes the weight of the node it gets, so make the
// component's own copy of the tree first. A component without an actor has no
// copy and resolves through its AnimTreeTemplate.
void n_FindMorphNodeComp(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name wanted = vm.get_name(f);
    vm.finish(f);
    if (vm.linker().profile() == GameProfile::MirrorsEdge)
        if (auto* rt = runtime(vm, self)) rt->graph_ready();
    Object* tree = get_object(self, "Animations");
    if (!tree) tree = get_object(self, "AnimTreeTemplate");
    if (Class* anim_tree = vm.linker().find_class("Engine.AnimTree"))
        if (tree && !tree->is_a(anim_tree)) tree = nullptr;
    if (r) put_object(r, find_morph_node(tree, wanted));
}

void n_FindMorphNode(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name wanted = vm.get_name(f);
    vm.finish(f);
    if (r) put_object(r, find_morph_node(self, wanted));
}

// UMorphNodeWeight::SetNodeWeight: the weight this node scales its children
// with. The retail body writes the property and nothing else.
void n_SetNodeWeight(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float weight = vm.get_float(f);
    vm.finish(f);
    if (Property* p = prop(self, "NodeWeight"))
        if (p->pk == PropKind::Float && self->props)
            std::memcpy(self->props + p->offset, &weight, sizeof weight);
    note_once(vm,
              "animtree: MorphNodeWeight.SetNodeWeight stores NodeWeight; morph targets are not "
              "applied to the pose or the rendered mesh");
}
void n_SetSkelControlActive(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->set_control_active(self, active);
}
// PC 0x012209a0: the next tick starts from where the clip has the foot.
void n_OnFootControlActive(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (Property* p = prop(self, "bResetOnActivated")) bool_set(p, self->props + p->offset, true);
}
void n_SetSkelControlStrength(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float strength = vm.get_float(f);
    float blend = vm.get_float(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->set_control_strength(self, strength, blend);
}
void n_SetLookAtAlpha(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float alpha = vm.get_float(f);
    float blend = vm.get_float(f);
    vm.finish(f);
    if (AnimTreeRuntime* rt = runtime(vm, self)) rt->set_control_strength(self, alpha, blend);
}
void n_SetTargetLocation(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 p{0, 0, 0};
    vm.get_struct(f, &p, sizeof p);
    vm.finish(f);
    if (Property* q = prop(self, "TargetLocation"))
        if (q->pk == PropKind::Struct && self->props) std::memcpy(self->props + q->offset, &p, sizeof p);
}
void n_InterpolateTargetLocation(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.get_float(f);
    vm.finish(f);
    if (Property* q = prop(self, "DesiredTargetLocation"))
        if (q->pk == PropKind::Struct && self->props) {
            Vec3 p = {0, 0, 0};
            if (Property* t = prop(self, "TargetLocation"))
                if (t->pk == PropKind::Struct) std::memcpy(&p, self->props + t->offset, sizeof p);
            std::memcpy(self->props + q->offset, &p, sizeof p);
        }
}
void n_CanLookAtPoint(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 p{0, 0, 0};
    vm.get_struct(f, &p, sizeof p);
    vm.get_bool(f);
    vm.get_bool(f);
    vm.get_bool(f);
    vm.finish(f);
    if (r) put_bool(r, true);
}
void n_MAT_SetSkelControlScale(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Name n = vm.get_name(f);
    float scale = vm.get_float(f);
    vm.finish(f);
    if (!self) return;
    // The pawn forwards to its Mesh's control of that name.
    Object* comp = get_object(self, "Mesh");
    if (!comp) comp = self;
    if (AnimTreeRuntime* rt = runtime(vm, comp))
        if (Object* control = rt->find_skel_control(n)) {
            if (Property* p = prop(control, "BoneScale"))
                if (p->pk == PropKind::Float && control->props)
                    std::memcpy(control->props + p->offset, &scale, 4);
        }
}

// --- component properties ---------------------------------------------------
void n_SetAnimTreeTemplate(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* tmpl = vm.get_object(f);
    vm.finish(f);
    if (!self) return;
    set_object(self, "AnimTreeTemplate", tmpl);
    if (Property* p = prop(self, "bAnimTreeInitialised"))
        if (p->pk == PropKind::Bool && self->props) bool_set(p, self->props + p->offset, false);
    if (!vm.world) return;
    animtree_reset_component(*vm.world, self);
    // 0x00d246d0 makes the copy of the tree at once: the spawner of a crowd looks for its nodes in the next lines.
    // Only the nodes: he gets his mesh after the tree.
    if (tmpl && vm.linker().profile() == GameProfile::MirrorsEdge)
        if (auto* tree = animtree_runtime(*vm.world, self)) animtree_find_node(*tree, {});  // the first search makes the copy
}
void n_SetSkeletalMeshAnim(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* mesh = vm.get_object(f);
    const bool me = vm.linker().profile() == GameProfile::MirrorsEdge;
    vm.get_bool(f);
    if (!me) vm.get_bool(f);
    vm.finish(f);
    // 0x00d23ff0: no model, or the one that it has, changes nothing.
    if (self && !(me && (!mesh || mesh == get_object(self, "SkeletalMesh")))) {
        set_object(self, "SkeletalMesh", mesh);
        if (vm.world) animtree_reset_component(*vm.world, self);
    }
    if (r) put_bool(r, true);
}
void n_SetParentAnimComponent(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* parent = vm.get_object(f);
    vm.finish(f);
    if (self) set_object(self, "ParentAnimComponent", parent);
}
void n_SetFakeRootMotionPara(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float scale = vm.get_float(f);
    float total = vm.get_float(f);
    int precision = vm.get_int(f);
    Vec3 rot{0, 0, 0};
    vm.get_struct(f, &rot, sizeof rot);
    vm.finish(f);
    (void)scale;
    (void)total;
    (void)precision;
    (void)rot;
    (void)self;
    note_once(vm, "animtree: SetFakeRootMotionPara stores nothing; the pawn's physics carries the "
                  "actor and the pose keeps the baked Bip01 translation");
}
void n_ActiveFakeRootMotion(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}
void n_SetFOV(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float fov = vm.get_float(f);
    vm.finish(f);
    if (Property* p = prop(self, "FOV"))
        if (p->pk == PropKind::Float && self->props) std::memcpy(self->props + p->offset, &fov, 4);
}

}  // namespace

void register_anim_natives(Vm& vm, World& world) {
    (void)world;
    struct E { const char* path; NativeFn fn; };
    static const E table[] = {
        {"Engine.AnimNode.PlayAnim", n_PlayAnim},
        {"Engine.AnimNodeBlendBase.PlayAnim", n_PlayAnim},
        {"Engine.AnimNodeSequence.PlayAnim", n_PlayAnim},
        {"Engine.AnimNode.ReplayAnim", n_ReplayAnim},
        {"Engine.AnimNodeBlendBase.ReplayAnim", n_ReplayAnim},
        {"Engine.AnimNodeSequence.ReplayAnim", n_ReplayAnim},
        {"Engine.AnimNode.StopAnim", n_StopAnim},
        {"Engine.AnimNodeBlendBase.StopAnim", n_StopAnim},
        {"Engine.AnimNodeSequence.StopAnim", n_StopAnim},
        {"Engine.AnimNodeSequence.SetAnim", n_SetAnim},
        {"Engine.AnimNodeSequence.SetPosition", n_SetPosition},
        {"Engine.AnimNodeSequence.GetAnimPlaybackLength", n_GetAnimPlaybackLength},
        {"Engine.AnimNodeSequence.GetNormalizedPosition", n_GetNormalizedPosition},
        {"Engine.AnimNodeSequence.GetTimeLeft", n_GetTimeLeft},
        {"Engine.AnimNodeSequence.GetGlobalPlayRate", n_GetGlobalPlayRate},
        {"Engine.AnimNodeSlot.SetRootBoneAxisOption", n_SetRootBoneAxisOption},
        {"Engine.AnimNodeSlot.SetRootBoneRotationOption", n_SetRootBoneRotationOption},
        {"Engine.AnimNodeSequence.SetRootBoneAxisOption", n_SetRootBoneAxisOption},
        {"Engine.AnimNodeSequence.SetRootBoneRotationOption", n_SetRootBoneRotationOption},
        {"Engine.AnimNode.FindAnimNode", n_FindAnimNode},
        {"Engine.AnimNodeBlendList.SetActiveChild", n_SetActiveChild},
        {"AliceGame.AliceGameAnimNode_BlendList.SetActiveChild", n_SetActiveChild},
        {"Engine.AnimNodeBlend.SetBlendTarget", n_SetBlendTarget},
        {"Engine.AnimNodeSlot.PlayCustomAnim", n_PlayCustomAnim},
        {"Engine.AnimNodeSlot.PlayCustomAnimByDuration", n_PlayCustomAnimByDuration},
        {"Engine.AnimNodeSlot.StopCustomAnim", n_StopCustomAnim},
        {"Engine.AnimNodeSlot.SetCustomAnim", n_SetCustomAnim},
        {"Engine.AnimNodeSlot.GetCustomAnimNodeSeq", n_GetCustomAnimNodeSeq},
        {"AliceGame.AliceGameAnimNode_BlendBase.GetCustomAnimNodeSequence", n_GetConfiguredSequence},
        {"AliceGame.AliceGamePawn.StopConfigAnim", n_StopConfigAnim},
        {"AliceGame.AliceGamePawn.StopAllConfigAnim", n_StopAllConfigAnim},
        {"AliceGame.AliceGameWeaponBase.PlayWeaponSlotAnim", n_PlayWeaponSlotAnim},
        {"AliceGame.AliceGameWeaponBase.StopWeaponSlotAnim", n_StopWeaponSlotAnim},
        {"AliceGame.AliceGamePawn.PlayConfigAnim", n_PlayConfigAnim},
        {"Engine.AnimNodeSlot.GetPlayedAnimation", n_GetPlayedAnimation},
        {"Engine.AnimNodeSlot.SetActorAnimEndNotification", n_SetActorAnimEndNotification},
        {"Engine.AnimNodeSlot.AddToSynchGroup", n_AddToSynchGroup},
        {"Engine.SkeletalMeshComponent.AllAnimNodes", n_AllAnimNodes},
        {"Engine.SkeletalMeshComponent.FindAnimNode", n_FindAnimNodeComp},
        {"Engine.SkeletalMeshComponent.FindSkelControl", n_FindSkelControlComp},
        {"Engine.SkeletalMeshComponent.FindMorphNode", n_FindMorphNodeComp},
        {"Engine.SkeletalMeshComponent.FindAnimSequence", n_FindAnimSequence},
        {"Engine.SkeletalMeshComponent.GetBoneLocation", n_GetBoneLocation},
        {"Engine.SkeletalMeshComponent.GetBoneQuaternion", n_GetBoneQuaternion},
        {"Engine.SkeletalMeshComponent.GetBoneMatrix", n_GetBoneMatrix},
        {"Engine.SkeletalMeshComponent.GetBoneName", n_GetBoneName},
        {"Engine.SkeletalMeshComponent.MatchRefBone", n_MatchRefBone},
        {"Engine.SkeletalMeshComponent.GetSocketWorldLocationAndRotation",
         n_GetSocketWorldLocationAndRotation},
        {"Engine.SkeletalMeshComponent.ForceSkelUpdate", n_ForceSkelUpdate},
        {"Engine.SkeletalMeshComponent.UpdateAnimations", n_UpdateAnimations},
        {"Engine.SkeletalMeshComponent.SetAnimTreeTemplate", n_SetAnimTreeTemplate},
        {"Engine.SkeletalMeshComponent.SetSkeletalMesh", n_SetSkeletalMeshAnim},
        {"Engine.SkeletalMeshComponent.SetParentAnimComponent", n_SetParentAnimComponent},
        {"Engine.SkeletalMeshComponent.SetFakeRootMotionPara", n_SetFakeRootMotionPara},
        {"Engine.SkeletalMeshComponent.ActiveFakeRootMotion", n_ActiveFakeRootMotion},
        {"AliceGame.AliceSkeletalMeshComponent.SetFOV", n_SetFOV},
        {"Engine.AnimTree.FindSkelControl", n_FindSkelControlTree},
        {"Engine.AnimTree.FindMorphNode", n_FindMorphNode},
        {"Engine.MorphNodeWeight.SetNodeWeight", n_SetNodeWeight},
        {"Engine.SkelControlBase.SetSkelControlActive", n_SetSkelControlActive},
        {"Engine.SkelControlBase.SetSkelControlStrength", n_SetSkelControlStrength},
        {"TdGame.TdSkelControlFootPlacement.OnSkelControlActive", n_OnFootControlActive},
        {"Engine.SkelControlLookAt.SetLookAtAlpha", n_SetLookAtAlpha},
        {"Engine.SkelControlLookAt.SetTargetLocation", n_SetTargetLocation},
        {"Engine.SkelControlLookAt.InterpolateTargetLocation", n_InterpolateTargetLocation},
        {"Engine.SkelControlLookAt.CanLookAtPoint", n_CanLookAtPoint},
        {"Engine.Pawn.MAT_SetSkelControlScale", n_MAT_SetSkelControlScale},
        {"Engine.SkeletalMeshActorMAT.MAT_SetSkelControlScale", n_MAT_SetSkelControlScale},
        {"AliceGame.AliceGamePawn.MAT_SetSkelControlScale", n_MAT_SetSkelControlScale},
    };
    for (const E& e : table) vm.register_native(e.path, e.fn);
}

}  // namespace amr
