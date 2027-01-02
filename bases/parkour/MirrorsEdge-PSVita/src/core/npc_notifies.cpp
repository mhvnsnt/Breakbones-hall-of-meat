#include "npc_notifies.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "animtree.h"
#include "kismet.h"
#include "natives_engine.h"
#include "linker.h"
#include "names.h"
#include "objects.h"
#include "vm.h"
#include "props.h"
#include "world.h"
#include "weapon_contact.h"

namespace amr {
namespace {

// One element of a struct array property.
struct Row {
    const Struct* type = nullptr;
    uint8_t* data = nullptr;
    Object* owner = nullptr;  // whose property buffer holds `data`

    explicit operator bool() const { return type && data; }
    Property* field(const char* name) const { return type ? type->find_prop(names().make(name)) : nullptr; }
    Object* object(const char* name) const {
        Property* p = field(name);
        if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component)) return nullptr;
        Object* value = nullptr;
        std::memcpy(&value, data + p->offset, sizeof value);
        return value;
    }
    void set_object(const char* name, Object* value) const {
        Property* p = field(name);
        if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component)) {
            std::memcpy(data + p->offset, &value, sizeof value);
            note_reference(owner, value);
        }
    }
    float real(const char* name) const {
        Property* p = field(name);
        float value = 0;
        if (p && p->pk == PropKind::Float) std::memcpy(&value, data + p->offset, sizeof value);
        return value;
    }
    void set_real(const char* name, float value) const {
        Property* p = field(name);
        if (p && p->pk == PropKind::Float) std::memcpy(data + p->offset, &value, sizeof value);
    }
    int32_t integer(const char* name, int32_t fallback) const {
        Property* p = field(name);
        int32_t value = fallback;
        if (p && p->pk == PropKind::Int) std::memcpy(&value, data + p->offset, sizeof value);
        return value;
    }
    bool flag(const char* name) const {
        Property* p = field(name);
        return p && p->pk == PropKind::Bool && bool_get(p, data + p->offset);
    }
    void set_flag(const char* name, bool value) const {
        Property* p = field(name);
        if (p && p->pk == PropKind::Bool) bool_set(p, data + p->offset, value);
    }
    ScriptArray* array(const char* name) const {
        const auto* p = field(name);
        return p && p->pk == PropKind::Array ? reinterpret_cast<ScriptArray*>(data + p->offset) : nullptr;
    }
    template <class T>
    T value(const char* name) const {
        T value{};
        if (const auto* p = field(name); p && p->size() == sizeof(T))
            std::memcpy(&value, data + p->offset, sizeof value);
        return value;
    }
    template <class T>
    void store(const char* name, const T& value) const {
        if (const auto* p = field(name); p && p->size() == sizeof(T))
            std::memcpy(data + p->offset, &value, sizeof value);
    }
    // Element `index` of a struct-array field.
    Row element(const char* name, int32_t index) const {
        Property* p = field(name);
        if (!p || p->pk != PropKind::Array) return {};
        Property* inner = prop_inner(p);
        auto* items = reinterpret_cast<ScriptArray*>(data + p->offset);
        if (!inner || inner->pk != PropKind::Struct || !items->data || index < 0 || index >= items->num) return {};
        return {prop_struct_type(inner), static_cast<uint8_t*>(items->data) + size_t(index) * prop_element_stride(inner),
                owner};
    }
};

ScriptArray* array_of(World& world, Object* object, const char* name) {
    Property* p = object && object->props ? world.prop_of(object, name) : nullptr;
    return p && p->pk == PropKind::Array ? reinterpret_cast<ScriptArray*>(object->props + p->offset) : nullptr;
}

Row row(World& world, Object* object, const char* name, int32_t index) {
    Property* p = object && object->props ? world.prop_of(object, name) : nullptr;
    if (!p || p->pk != PropKind::Array) return {};
    Property* inner = prop_inner(p);
    auto* items = reinterpret_cast<ScriptArray*>(object->props + p->offset);
    if (!inner || inner->pk != PropKind::Struct || !items->data || index < 0 || index >= items->num) return {};
    return {prop_struct_type(inner), static_cast<uint8_t*>(items->data) + size_t(index) * prop_element_stride(inner),
            object};
}

bool object_array_remove(World& world, Object* owner, const char* name, Object* item) {
    ScriptArray* items = array_of(world, owner, name);
    if (!items || !items->data) return false;
    auto** begin = static_cast<Object**>(items->data);
    auto** end = std::remove(begin, begin + items->num, item);
    if (end == begin + items->num) return false;
    array_resize(*items, int32_t(end - begin), sizeof(Object*));
    return true;
}

void object_array_add(World& world, Object* owner, const char* name, Object* item) {
    ScriptArray* items = array_of(world, owner, name);
    if (!items) return;
    const int32_t next = items->num;
    array_resize(*items, next + 1, sizeof(Object*));
    static_cast<Object**>(items->data)[next] = item;
    note_reference(owner, item);
}

void set_component(World& world, Object* owner, const char* name, Object* component) {
    Property* p = owner && owner->props ? world.prop_of(owner, name) : nullptr;
    if (p && (p->pk == PropKind::Component || p->pk == PropKind::Object))
        store_reference(owner, p->offset, component);
}

Object* get_component(World& world, Object* owner, const char* name) {
    Property* p = owner && owner->props ? world.prop_of(owner, name) : nullptr;
    Object* component = nullptr;
    if (p && (p->pk == PropKind::Component || p->pk == PropKind::Object))
        std::memcpy(&component, owner->props + p->offset, sizeof component);
    return component;
}

int32_t int_field(World& world, Object* object, const char* name, int32_t fallback) {
    Property* p = object && object->props ? world.prop_of(object, name) : nullptr;
    if (!p || p->pk != PropKind::Int) return fallback;
    int32_t value = 0;
    std::memcpy(&value, object->props + p->offset, sizeof value);
    return value;
}

bool is_kynapse_pawn(World& world, Object* actor) {
    Class* cls = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    return actor && cls && actor->is_a(cls) && world.is_live(actor);
}

Object* exact_notify_weapon(World& world, Object* pawn, Object* notify) {
    if (!notify || !notify->props) return nullptr;
    Object* inventory = world.get_object(pawn, "InvManager");
    const auto* field = world.prop_of(notify, "WeaponClass");
    if (!inventory || !field || field->pk != PropKind::Class) return nullptr;
    Class* desired = nullptr;
    std::memcpy(&desired, notify->props + field->offset, sizeof desired);
    if (!desired) return nullptr;
    for (auto* item = world.get_object(inventory, "InventoryChain"); item;
         item = world.get_object(item, "Inventory"))
        if (item->cls == desired && world.is_live(item)) return item;
    return nullptr;
}

bool prepare_weapon(World& world, Object* pawn, Object* weapon) {
    return world.event_parms(pawn, "SetNewWeapon", [&](Function* fn, uint8_t* parms) {
        if (const auto* prop = fn->find_prop(names().make("NewWeapon")))
            put_object(parms + prop->offset, weapon);
    });
}

Object* duplicate_action_material(World& world, Object* source, bool duplicate) {
    if (!source || !duplicate) return source;
    auto* count = world.prop_of(source, "DuplicateCount");
    if (!source->props || !count || world.get_bool(source, "bDuplicate")) return nullptr;
    int32_t serial = 0;
    std::memcpy(&serial, source->props + count->offset, sizeof serial);
    if (serial == INT32_MAX) return nullptr;
    ++serial;
    std::memcpy(source->props + count->offset, &serial, sizeof serial);
    const Name name = names().make_split(names().str(source->name) + "_" + std::to_string(serial));
    auto* copy = world.new_subobject(source->cls, source->outer, source, name);
    world.set_bool(copy, "bDuplicate", true);
    return copy;
}

void set_material_table_slot(const Row& attachment, const char* table, int32_t slot, Object* material) {
    const auto mesh = attachment.element("ComponentSkeletalMeshArray",
                                        attachment.integer("CurrentAttachmentMeshComponentIndex", -1));
    const auto selection = mesh.element(table, attachment.integer("CurrentAttachmentMeshMaterialIndex", -1));
    auto* materials = selection.array("Materails");
    if (materials && slot >= 0 && slot < materials->num)
        note_reference(selection.owner, static_cast<Object**>(materials->data)[slot] = material);
}

constexpr char kLoopSoundEvent[] = "AliceGame.AliceGameKynapsePawn.ToggleLoopSound";

void n_ToggleLoopSound(Vm& vm, Frame& frame, Object* pawn, uint8_t*) {
    const bool enable = vm.get_bool(frame);
    const int32_t sound_id = vm.get_int(frame);
    const float fade_time = vm.get_float(frame);
    vm.finish(frame);
    World& world = *vm.world;

    const Row sound = row(world, pawn, "LoopSounds", sound_id);
    if (!sound) return;
    Object* component = sound.object("LoopSoundComponent");
    // The cooked event uses final calls to these exact Engine functions.
    auto call = [&](Object* receiver, const char* path, auto fill) {
        auto* fn = static_cast<Function*>(world.linker().find(path, "Function"));
        const auto native = vm.native_of(fn);
        if (!native) vm.fail(&frame, std::string("loop sound native missing: ") + path);
        std::vector<uint8_t> parms(size_t(fn->props_size));
        fill(*fn, parms.data());
        Frame call_frame;
        call_frame.node = fn;
        call_frame.object = receiver;
        call_frame.locals = parms.data();
        call_frame.parm_buffer = true;
        native(vm, call_frame, receiver, nullptr);
    };
    auto fade = [&](const char* path, const char* duration_name, float gain) {
        call(component, path, [&](Function& fn, uint8_t* parms) {
            if (const auto* duration = fn.find_prop(names().make(duration_name)))
                std::memcpy(parms + duration->offset, &fade_time, sizeof fade_time);
            if (const auto* volume = fn.find_prop(names().make("FadeVolumeLevel")))
                std::memcpy(parms + volume->offset, &gain, sizeof gain);
        });
    };
    if (!enable) {
        if (component) fade("Engine.AudioComponent.FadeOut", "FadeOutDuration", 0.f);
        return;
    }

    const Row attachment = row(world, pawn, "NPCAttachmentComponentsArray",
                               sound.integer("AttachComponentIndex", -1));
    Object* mesh = attachment.object("CurrentAttachmentMeshComponent");
    if (!mesh) mesh = get_component(world, attachment.object("CurrentDropActor"), "SkelComp");
    Object* cue = sound.object("LoopSound");
    if (!mesh || !cue) return;

    if (!component) {
        Class* audio_class = world.linker().find_class("Engine.AudioComponent");
        if (!audio_class) return;
        component = vm.new_object(audio_class, pawn, Name{});
        if (!component) return;
        sound.set_object("LoopSoundComponent", component);

        Name socket;
        if (const Property* name = sound.field("SocketName"); name && name->pk == PropKind::Name)
            std::memcpy(&socket, sound.data + name->offset, sizeof socket);
        if (socket.none()) {
            call(pawn, "Engine.Actor.AttachComponent", [&](Function& fn, uint8_t* parms) {
                if (const auto* slot = fn.find_prop(names().make("NewComponent")))
                    std::memcpy(parms + slot->offset, &component, sizeof component);
            });
        } else {
            call(mesh, "Engine.SkeletalMeshComponent.AttachComponentToSocket", [&](Function& fn, uint8_t* parms) {
                if (const auto* slot = fn.find_prop(names().make("Component")))
                    std::memcpy(parms + slot->offset, &component, sizeof component);
                if (const auto* name = fn.find_prop(names().make("SocketName")))
                    std::memcpy(parms + name->offset, &socket, sizeof socket);
            });
        }
    }

    call(component, "Engine.AudioComponent.Stop", [](Function&, uint8_t*) {});
    world.set_object(component, "SoundCue", cue);
    fade("Engine.AudioComponent.FadeIn", "FadeInDuration", 1.f);
}

}  // namespace

// Sphinx opcode 7 selects one live attachment row and applies each authored
// material lane in retail order. The action reference belongs to the level.
void npc_change_material(World& world, Object* pawn, Object* action) {
    if (!is_kynapse_pawn(world, pawn) || !action) return;
    const auto* attachments = array_of(world, pawn, "NPCAttachmentComponentsArray");
    if (!attachments || attachments->num == 0) return;
    int32_t index = int_field(world, action, "ComponentID", 0);
    if (index >= attachments->num) index = 0;
    const Row attachment = row(world, pawn, "NPCAttachmentComponentsArray", index);
    if (!attachment) return;

    Object* mesh = attachment.object("CurrentAttachmentMeshComponent");
    if (Object* drop = attachment.object("CurrentDropActor")) {
        world.set_float(drop, "DrawScale", world.get_float(pawn, "DrawScale"));
        mesh = get_component(world, drop, "SkelComp");
    }
    if (!mesh) return;
    initialize_original_materials(world, mesh);

    const auto* slots = array_of(world, action, "MatID");
    const auto* regular = array_of(world, action, "ChangeMaterial");
    if (!slots || !regular || regular->num < slots->num) return;
    const auto* highlights = array_of(world, action, "ChangeLockOnHighlightMaterial");
    const auto* deaths = array_of(world, action, "ChangeDeathMaterial");
    const auto* parameters = array_of(world, action, "TimeVaryParamName");
    const bool use_duplicate = world.get_bool(action, "UseDuplicate");
    const bool locked_on = world.get_bool(pawn, "bLockedOn");
    const auto duplicate = [&](Object* source) { return duplicate_action_material(world, source, use_duplicate); };
    const auto entry = [](const ScriptArray* list, int32_t i) {
        return list && i < list->num ? static_cast<Object* const*>(list->data)[i] : nullptr;
    };
    for (int32_t i = 0; i < slots->num; ++i) {
        const int32_t slot = static_cast<const int32_t*>(slots->data)[i];
        if (slot < 0) continue;
        if (Object* death = entry(deaths, i))
            set_material_table_slot(attachment, "DeathMaterialArray", slot, duplicate(death));
        Object* standard = duplicate(entry(regular, i));
        const auto display = [&](Object* material) {
            set_mesh_material(world, mesh, slot, material);
            if (parameters && i < parameters->num)
                set_material_scalar_start_time(world, material, static_cast<const Name*>(parameters->data)[i], 0.f);
        };
        const bool has_highlight = highlights && i < highlights->num;
        if (!locked_on || !has_highlight) display(standard);
        else if (auto* snapshot = array_of(world, mesh, "OriginalMaterials"); snapshot && slot < snapshot->num)
            note_reference(mesh, static_cast<Object**>(snapshot->data)[slot] = standard);
        if (Object* highlight = entry(highlights, i)) {
            Object* prepared = duplicate(highlight);
            set_material_table_slot(attachment, "LockOnHighlightMaterialArray", slot, prepared);
            if (locked_on) display(prepared);
        }
    }
}

void npc_set_lock_highlight_material(World& world, Object* pawn, int32_t component, int32_t slot,
                                     Object* material) {
    set_material_table_slot(row(world, pawn, "NPCAttachmentComponentsArray", component),
                            "LockOnHighlightMaterialArray", slot, material);
}

bool npc_reticle_socket_destination(World& world, Object* pawn, const Vec3& origin,
                                   const Vec3& forward, Vec3* destination) {
    if (!pawn || !pawn->props || !destination ||
        !pawn->is_a(world.linker().find_class("AliceGame.AliceGameKynapsePawn")) ||
        world.get_bool(pawn, "bLineCheckPhysMatResult")) return false;
    const auto* field = world.prop_of(pawn, "LockOnInfo");
    if (!field) return false;
    const Row info{prop_struct_type(field), pawn->props + field->offset};
    const auto* sockets = info.array("TargetSockets");
    const float norm2 = forward.x*forward.x + forward.y*forward.y + forward.z*forward.z;
    if (!sockets || !(norm2 > 0.f)) return false;
    float best = 100000.f * 100000.f;
    bool found = false;
    for (int32_t i = 0; i < sockets->num; ++i) {
        const auto row = info.element("TargetSockets", i);
        if (!row.flag("bEnable") || row.flag("bHideUI")) continue;
        const auto point = row.value<Vec3>("CollisionLocation");
        const Vec3 offset{point.x-origin.x, point.y-origin.y, point.z-origin.z};
        const float along = (offset.x*forward.x + offset.y*forward.y + offset.z*forward.z)/norm2;
        const Vec3 error{offset.x-along*forward.x, offset.y-along*forward.y, offset.z-along*forward.z};
        const float distance2 = error.x*error.x + error.y*error.y + error.z*error.z;
        if (!(distance2 < best)) continue;
        best = distance2;
        *destination = point;
        found = true;
    }
    return found;
}

void npc_refresh_target_sockets(World& world, Object* pawn) {
    const auto* field = world.prop_of(pawn, "LockOnInfo");
    if (!field || !pawn->props) return;
    const Row lock_info{prop_struct_type(field), pawn->props + field->offset};
    auto* sockets = lock_info.array("TargetSockets");
    if (!sockets || sockets->num == 0) return;
    Object* mesh = get_component(world, pawn, "Mesh");
    const auto body = row(world, pawn, "NPCAttachmentComponentsArray", 0);
    if (auto* drop = body.object("CurrentDropActor")) mesh = get_component(world, drop, "SkelComp");
    auto* tree = mesh ? animtree_runtime(world, mesh) : nullptr;
    for (int32_t i = 0; i < sockets->num; ++i) {
        const auto socket = lock_info.element("TargetSockets", i);
        const Name primary = socket.value<Name>("SocketName");
        if (!mesh || primary.none()) {
            if (const auto* enabled = socket.field("bEnable"))
                bool_set(enabled, socket.data + enabled->offset, false);
            continue;
        }
        Vec3 location = socket.value<Vec3>("LockOnLocation");
        Rot3 rotation = socket.value<Rot3>("LockOnRotation");
        if (tree && tree->socket_transform(primary, 0, &location, &rotation)) {
            socket.store("LockOnLocation", location);
            socket.store("LockOnRotation", rotation);
        }
        const Name collision = socket.value<Name>("CollisionSocketName");
        if (tree && !collision.none() && collision != primary) {
            Vec3 collision_location;
            Rot3 collision_rotation;
            if (tree->socket_transform(collision, 0, &collision_location, &collision_rotation)) {
                location = collision_location;
                rotation = collision_rotation;
            }
        }
        socket.store("CollisionLocation", location);
        socket.store("CollisionRotation", rotation);
    }
}

bool npc_set_actor_hidden(World& world, Object* actor, bool hidden) {
    if (!actor || !world.is_live(actor) || world.get_bool(actor, "bHidden") == hidden) return false;
    world.set_bool(actor, "bHidden", hidden);
    world.set_bool(actor, "bNetDirty", true);
    world.note_once("NPC visibility: components are marked dirty without a render scene");
    return true;
}

bool npc_prepare_fight_dead_notification(World& world, Object* pawn) {
    if (npc_set_actor_hidden(world, pawn, true)) {
        const auto* components = array_of(world, pawn, "AllComponents");
        for (int32_t i = 0; components && components->data && i < components->num; ++i) {
            auto* component = static_cast<Object* const*>(components->data)[i];
            if (world.get_bool(component, "bAttached"))
                world.set_bool(component, "bNeedsReattach", true);
        }
    }
    return !(world.get_bool(pawn, "bCanBeLockedOn") && world.get_bool(pawn, "bLockedOn"));
}

void npc_set_pawn_hidden(World& world, Object* pawn, bool hidden) {
    if (!pawn || !world.is_live(pawn)) return;
    npc_set_actor_hidden(world, pawn, hidden);
    const bool pawn_hidden = world.get_bool(pawn, "bHidden");
    const ScriptArray* entries = array_of(world, pawn, "NPCAttachedActors");
    for (int32_t i = 0; entries && i < entries->num; ++i) {
        Object* actor = row(world, pawn, "NPCAttachedActors", i).object("AttachedActor");
        if (!actor || !world.is_live(actor) || world.get_bool(actor, "bHideIndependent")) continue;
        npc_set_actor_hidden(world, actor, pawn_hidden || world.get_bool(actor, "bHiddenBackup"));
    }
}

bool npc_set_attached_hidden(World& world, Object* pawn, int32_t index, bool hide) {
    if (!pawn || !world.is_live(pawn)) return false;
    Object* actor = row(world, pawn, "NPCAttachedActors", index).object("AttachedActor");
    if (!actor || !world.is_live(actor)) return false;
    const bool independent = world.get_bool(actor, "bHideIndependent");
    npc_set_actor_hidden(world, actor, independent ? hide : (hide || world.get_bool(pawn, "bHidden")));
    world.set_bool(actor, "bHiddenBackup", hide);
    return true;
}

void npc_destroy_attachment_component(World& world, Object* pawn, int32_t index) {
    constexpr auto attachments = "NPCAttachmentComponentsArray";
    const Row attachment = row(world, pawn, attachments, index);
    Object* mesh = attachment.object("CurrentAttachmentMeshComponent");
    if (!mesh) return;
    attachment.set_object("CurrentDropActor", nullptr);

    switch (attachment.value<uint8_t>("NPCAttachmentComponentAttachType")) {
    case 0: // ParentAttach
        set_component(world, mesh, "ParentAnimComponent", nullptr);
        if (auto* map = array_of(world, mesh, "ParentBoneMap")) array_free(*map);
        break;
    case 1: // SocketAttach
        skeletal_detach_socket_child(world, row(world, pawn, attachments,
            attachment.integer("AttachSocketComponentIndex", -1)).object("CurrentAttachmentMeshComponent"), mesh);
        break;
    }

    const auto* weapons = array_of(world, pawn, "WeaponParas");
    for (int32_t i = 0; weapons && i < weapons->num; ++i) {
        const Row param = row(world, pawn, "WeaponParas", i);
        if (param.integer("ComponentIndex", -1) != index) continue;
        const auto* cls = param.field("WeaponClass");
        Object* config_class = nullptr;
        if (cls && cls->pk == PropKind::Class)
            std::memcpy(&config_class, param.data + cls->offset, sizeof config_class);
        if (!config_class) continue;
        Object* inventory = world.get_object(pawn, "InvManager");
        for (Object* weapon = world.get_object(inventory, "InventoryChain"); weapon;
             weapon = world.get_object(weapon, "Inventory")) {
            if (weapon->cls != config_class) continue;
            set_component(world, weapon, "Mesh", nullptr);
            break;
        }
    }
    const auto* shields = array_of(world, pawn, "ShieldComponentsArray");
    for (int32_t i = 0; shields && i < shields->num; ++i) {
        const Row shield = row(world, pawn, "ShieldComponentsArray", i);
        if (shield.integer("ComponentIndex", -1) != index) continue;
        shield.set_flag("bAvaliable", false);
        shield.set_flag("bInShield", false);
    }
    if (index == 0 && get_component(world, pawn, "Mesh") == mesh)
        set_component(world, pawn, "Mesh", nullptr);
    if (Object* light = get_component(world, mesh, "LightEnvironment")) {
        if (world.get_bool(mesh, "bAttached")) {
            set_component(world, mesh, "PreviousLightEnvironment", light);
            world.set_bool(mesh, "bNeedsReattach", true);
        }
        set_component(world, mesh, "LightEnvironment", nullptr);
    }
    detach_registered_component(world, pawn, mesh);
    attachment.set_object("CurrentAttachmentMeshComponent", nullptr);
}

bool npc_set_attachment_component_hidden(World& world, Object* pawn, int32_t index, bool hide) {
    if (!is_kynapse_pawn(world, pawn)) return false;
    auto* mesh = row(world, pawn, "NPCAttachmentComponentsArray", index)
                     .object("CurrentAttachmentMeshComponent");
    if (!mesh) return false;
    return world.event_parms(mesh, "SetHidden", [&](Function* fn, uint8_t* parms) {
        for (const auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || p->pk != PropKind::Bool) continue;
            bool_set(p, parms + p->offset, hide);
            break;
        }
    });
}

bool npc_unattach_component(World& world, Object* pawn, int32_t index, Object* drop) {
    const Row slot = row(world, pawn, "NPCAttachmentComponentsArray", index);
    Object* mesh = slot ? slot.object("CurrentAttachmentMeshComponent") : nullptr;
    if (!mesh) return false;
    if (!drop) {
        // The host has no component world pose for attached meshes, so the
        // drop starts at the pawn pose (the reference's fallback branch).
        Class* cls = world.linker().find_class("AliceGame.AliceGameDropActor");
        std::string why;
        drop = cls ? world.spawn(cls, nullptr, Name{}, world.get_vec(pawn, "Location"),
                                 world.get_rot(pawn, "Rotation"), nullptr, &why) : nullptr;
        if (!drop) return false;
    }
    Object* asset = npc_attachment_ragdoll_asset(world, pawn, index);
    slot.set_object("CurrentDropActor", drop);
    object_array_remove(world, pawn, "Components", mesh);
    object_array_remove(world, pawn, "AllComponents", mesh);
    set_component(world, mesh, "ParentAnimComponent", nullptr);
    world.set_skeletal_attachment(mesh, nullptr);
    world.set_object(mesh, "Owner", drop);
    object_array_add(world, drop, "Components", mesh);
    set_component(world, drop, "SkelComp", mesh);
    slot.set_object("CurrentAttachmentMeshComponent", nullptr);
    const float ragdoll = slot.real("RagdollTime");
    slot.set_real("LeftRagdollTime", ragdoll < 0.0001f ? 2.f : ragdoll);
    npc_drop_play_ragdoll(world, drop, mesh, asset);
    return true;
}

Object* npc_attachment_ragdoll_asset(World& world, Object* pawn, int32_t index) {
    const Row slot = row(world, pawn, "NPCAttachmentComponentsArray", index);
    if (!slot) return nullptr;
    const Row option = slot.element("ComponentSkeletalMeshArray", slot.integer("CurrentAttachmentMeshComponentIndex", -1));
    return option ? option.object("RagdollPhysicsAsset") : nullptr;
}

void npc_drop_play_ragdoll(World& world, Object* drop, Object* mesh, Object* asset) {
    if (!drop || !world.is_live(drop) || !mesh) return;
    actor_set_physics(world, drop, 2);  // PHYS_Falling
    set_component(world, drop, "SkelComp", mesh);
    world.set_float(mesh, "PhysicsWeight", 1.f);
    world.set_bool(drop, "bCollideActors", true);
    world.set_bool(drop, "bBlockActors", false);
    world.set_object(mesh, "PhysicsAsset", asset);
    actor_set_physics(world, drop, 10);  // PHYS_RigidBody
    world.set_byte(mesh, "RBChannel", 16);  // RBCC_DeadPawn
    world.note_once("PlayRagdoll: no host rigid-body scene; the drop's motors, body unfix, wake, collision "
                    "filter and (0,0,3) linear velocity are not simulated");
}

void npc_fade_out_unattached(World& world, Object* pawn, int32_t index) {
    const Row slot = row(world, pawn, "NPCAttachmentComponentsArray", index);
    if (!slot) return;
    const float authored = slot.real("FadeOutTime");
    const float fade = authored < 0.0001f ? 3.f : authored;
    slot.set_real("LeftFadeOutTime", fade);
    if (!slot.flag("FadeOutAlpha")) {
        world.note_once("FadeOutUnattachedComponent: the material fade lane is not implemented");
        return;
    }
    Object* drop = slot.object("CurrentDropActor");
    Object* mesh = drop && world.is_live(drop) ? get_component(world, drop, "SkelComp") : nullptr;
    if (!mesh) return;
    primitive_enable_force_translucency(world, mesh, true, 0.f, fade, int_field(world, mesh, "TranslucencySortPriority", 0),
                                        false);
}

void npc_tick_unattached_components(World& world, Object* pawn, float dt) {
    const ScriptArray* slots = array_of(world, pawn, "NPCAttachmentComponentsArray");
    for (int32_t i = slots ? slots->num - 1 : -1; i >= 0; --i) {
        const Row slot = row(world, pawn, "NPCAttachmentComponentsArray", i);
        if (!slot) continue;
        if (const float ragdoll = slot.real("LeftRagdollTime"); ragdoll > 0.f) {
            const float left = ragdoll - dt;
            if (left < 0.0001f) {
                slot.set_real("LeftRagdollTime", -1.f);
                npc_fade_out_unattached(world, pawn, i);
            } else {
                slot.set_real("LeftRagdollTime", left);
            }
        }
        if (const float fade = slot.real("LeftFadeOutTime"); fade > 0.f) {
            const float left = fade - dt;
            slot.set_real("LeftFadeOutTime", left);
            if (left < 0.0001f) {
                Object* drop = slot.object("CurrentDropActor");
                if (drop && world.is_live(drop)) world.set_float(drop, "LifeSpan", 0.1f);
                if (i == 0) world.set_float(pawn, "LifeSpan", 1.f);
            }
        }
    }
}

float force_translucency_alpha(float alpha, float rate, float target, float delta) {
    if (!(delta > 0.f) || std::fabs(rate) <= 0.0001f) return alpha;
    const float next = alpha + rate * delta;
    return rate < 0.f ? std::max(next, target) : std::min(next, target);
}

AttachedAnim npc_play_attached_anim(World& world, Object* pawn, int32_t actor_id, int32_t anim_index) {
    if (!pawn || !world.is_live(pawn)) return AttachedAnim::NoActor;
    Object* actor = row(world, pawn, "NPCAttachedActors", actor_id).object("AttachedActor");
    if (!actor || !world.is_live(actor)) return AttachedAnim::NoActor;
    const Row config = row(world, actor, "AnimationParaConfigs", anim_index);
    if (!config) return AttachedAnim::BadIndex;
    const Property* blend = config.field("BlendNodeIndex");
    const int32_t slot = blend ? int32_t(config.data[blend->offset]) : -1;
    const ScriptArray* nodes = array_of(world, actor, "AnimBlendNodes");
    Object* node = nullptr;
    if (nodes && nodes->data && slot >= 0 && slot < nodes->num) node = static_cast<Object**>(nodes->data)[slot];
    if (!node) return AttachedAnim::NoNode;
    AnimTreeRuntime* runtime = animtree_runtime_for_object(world, node);
    if (!runtime || !runtime->play_config_anim(actor, *config.type, config.data, -1)) return AttachedAnim::Rejected;
    return AttachedAnim::Played;
}

bool npc_lock_targets_set(World& world, Object* pawn, int32_t index, bool set) {
    if (!pawn || !world.is_live(pawn)) return false;
    return world.event_parms(pawn, "LockTargetsSet", [&](Function* fn, uint8_t* parms) {
        for (Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm)) continue;
            const std::string name = names().str(p->name);
            if (name == "Index" && p->pk == PropKind::Int) std::memcpy(parms + p->offset, &index, sizeof index);
            if (name == "Set" && p->pk == PropKind::Bool) bool_set(p, parms + p->offset, set);
        }
    });
}

bool npc_toggle_loop_particle(World& world, Object* pawn, int32_t particle_id, bool enable) {
    if (!pawn || !world.is_live(pawn)) return false;
    return world.event_parms(pawn, "ToggleLoopParticle", [&](Function* fn, uint8_t* parms) {
        if (const Property* id = fn->find_prop(names().make("ParticleID")); id && id->pk == PropKind::Int)
            std::memcpy(parms + id->offset, &particle_id, sizeof particle_id);
        if (const Property* active = fn->find_prop(names().make("bEnable")); active && active->pk == PropKind::Bool)
            bool_set(active, parms + active->offset, enable);
    });
}

void register_npc_loop_sound(Vm& vm) {
    Object* event = vm.linker().find(kLoopSoundEvent, "Function");
    if (!event || !vm.register_native(kLoopSoundEvent, n_ToggleLoopSound)) return;
    // Keep the reflected event and its ABI. The local cook's cached branch
    // skips Stop and cue assignment, which the retail contract requires.
    auto* fn = static_cast<Function*>(event);
    fn->func_flags |= FUNC_Native;
    fn->script.clear();
}

bool npc_toggle_loop_sound(World& world, Object* pawn, int32_t sound_id, bool enable, float fade_time) {
    if (!is_kynapse_pawn(world, pawn)) return true;
    return world.event_parms(pawn, "ToggleLoopSound", [&](Function* fn, uint8_t* parms) {
        if (const Property* id = fn->find_prop(names().make("SoundID")); id && id->pk == PropKind::Int)
            std::memcpy(parms + id->offset, &sound_id, sizeof sound_id);
        if (const Property* active = fn->find_prop(names().make("bEnable")); active && active->pk == PropKind::Bool)
            bool_set(active, parms + active->offset, enable);
        if (const Property* fade = fn->find_prop(names().make("FadeTime")); fade && fade->pk == PropKind::Float)
            std::memcpy(parms + fade->offset, &fade_time, sizeof fade_time);
    });
}

bool npc_toggle_skeletal_control(World& world, Object* pawn, const char* control, bool active) {
    if (!pawn || !world.is_live(pawn)) return false;
    const Name name = names().make_split(control);
    return world.event_parms(pawn, "ToggleSkeletalControl", [&](Function* fn, uint8_t* parms) {
        for (Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm)) continue;
            if (p->pk == PropKind::Name) std::memcpy(parms + p->offset, &name, sizeof name);
            if (p->pk == PropKind::Bool) bool_set(p, parms + p->offset, active);
        }
    });
}

bool npc_kill_attached_actor(World& world, Object* pawn, int32_t actor_id) {
    if (!pawn || !world.is_live(pawn)) return false;
    const Row slot = row(world, pawn, "NPCAttachedActors", actor_id);
    if (!slot) return false;
    Object* actor = slot.object("AttachedActor");
    if (!actor || !world.is_live(actor)) return false;
    int32_t hp = 0;
    if (Property* p = world.prop_of(actor, "HP"); p && p->pk == PropKind::Int)
        std::memcpy(&hp, actor->props + p->offset, sizeof hp);
    if (hp <= 0) return false;
    const Vec3 location = world.get_vec(pawn, "Location");
    Object* damage_type = world.linker().find_class("Engine.DamageType");
    return world.event_parms(actor, "TakeDamage", [&](Function* fn, uint8_t* parms) {
        auto write = [&](const char* name, const auto& value) {
            if (const auto* p = fn->find_prop(names().make(name)))
                std::memcpy(parms + p->offset, &value, sizeof value);
        };
        write("Damage", hp);
        write("DamageAmount", hp);
        write("DamageValue", hp);
        write("HitLocation", location);
        write("DamageType", damage_type);
    });
}

Object* npc_toggle_attached_actor(World& world, Object* pawn, int32_t actor_id, bool active, int32_t hp) {
    if (!pawn || !world.is_live(pawn)) return nullptr;
    const Row slot = row(world, pawn, "NPCAttachedActors", actor_id);
    if (!slot) return nullptr;
    Object* actor = slot.object("AttachedActor");
    if (actor && !world.is_live(actor)) actor = nullptr;
    if (!actor && active) {
        Object* archetype = slot.object("AttachedActorArcheType");
        std::string why;
        actor = archetype ? world.spawn(archetype->cls, pawn, Name{}, world.get_vec(pawn, "Location"),
                                        world.get_rot(pawn, "Rotation"), archetype, &why) : nullptr;
        if (!actor) return nullptr;
        slot.set_object("AttachedActor", actor);
        world.set_object(actor, "Base", pawn);
        world.set_object(actor, "HostActor", pawn);
        if (Property* p = world.prop_of(actor, "ActorID"); p && p->pk == PropKind::Int)
            std::memcpy(actor->props + p->offset, &actor_id, sizeof actor_id);
        const Property* socket = slot.field("LockOnSocketIndex");
        if (Property* p = world.prop_of(actor, "LockOnSocketIndex"); socket && p && p->pk == PropKind::Int)
            std::memcpy(actor->props + p->offset, slot.data + socket->offset, sizeof(int32_t));
        world.note_once("Sphinx: attached actor receiver uses the pawn base without a skeletal socket transform");
    }
    if (!actor) return nullptr;
    world.set_bool(actor, "bIsAwake", active);
    if (active && hp > 0) {
        for (const char* field : {"HP", "FullHP"})
            if (Property* p = world.prop_of(actor, field); p && p->pk == PropKind::Int)
                std::memcpy(actor->props + p->offset, &hp, sizeof hp);
    }
    npc_lock_targets_set(world, pawn, int_field(world, actor, "LockOnSocketIndex", -1), active);
    return actor;
}

uint32_t no_damage_effect_word(uint32_t pawn_word, uint32_t node_word) {
    constexpr uint32_t mask = 0x7C000000u;
    pawn_word &= ~mask;
    if (!(node_word >> 31 & 1u)) return pawn_word;
    auto bit = [&](int source) { return node_word >> source & 1u; };
    return pawn_word | bit(29) << 30 | bit(28) << 29 | bit(27) << 28 | bit(27) << 27 | bit(25) << 26;
}

void npc_set_no_damage_effect(World& world, Object* pawn, bool master, bool vorpal, bool hobby_horse,
                              bool eye_staff, bool teapot, bool npc_project) {
    if (!pawn || !world.is_live(pawn)) return;
    // Retail packs a class's bools MSB-first in declaration order. The node
    // word is NoDamageEffect (31), then BlockVorpalBlade..BlockNPCProject
    // (30..26); the pawn word is EnableInjuredState (31), then the five
    // bSkipEffectWhen*Damaged flags (30..26). The repack reads node bits 29,
    // 28, 27, 27 and 25, so each skip flag takes the next weapon's Block flag,
    // TeapotCannon's takes its own, and NPCProject's reads the unused bit 25.
    static const char* const skip[] = {"bSkipEffectWhenVBDamaged", "bSkipEffectWhenHHDamaged",
                                       "bSkipEffectWhenESDamaged", "bSkipEffectWhenTCDamaged",
                                       "bSkipEffectWhenNPCProjectDamaged"};
    const bool block[] = {vorpal, hobby_horse, eye_staff, teapot, npc_project};
    uint32_t node_word = uint32_t(master) << 31;
    uint32_t pawn_word = 0;
    for (int i = 0; i < 5; ++i) {
        node_word |= uint32_t(block[i]) << (30 - i);
        pawn_word |= uint32_t(world.get_bool(pawn, skip[i])) << (30 - i);
    }
    pawn_word = no_damage_effect_word(pawn_word, node_word);
    for (int i = 0; i < 5; ++i) world.set_bool(pawn, skip[i], pawn_word >> (30 - i) & 1u);
}

void npc_set_shield_active(World& world, Object* pawn, int32_t index, bool active) {
    if (!is_kynapse_pawn(world, pawn)) return;
    const Row shield = row(world, pawn, "ShieldComponentsArray", index);
    if (shield) shield.set_flag("bInShield", active && shield.flag("bAvaliable"));
}

bool npc_is_shield_active(World& world, Object* pawn, int32_t index) {
    const Row shield = row(world, pawn, "ShieldComponentsArray", index);
    return shield && shield.flag("bAvaliable") && shield.flag("bInShield");
}

bool npc_can_shield(World& world, Object* pawn) {
    if (!is_kynapse_pawn(world, pawn)) return false;
    const auto* shields = array_of(world, pawn, "ShieldComponentsArray");
    for (int32_t i = 0; shields && i < shields->num; ++i)
        if (npc_is_shield_active(world, pawn, i)) return true;
    return false;
}

bool npc_change_health_material(World& world, Object* pawn, Object* action) {
    if (!action) return false;
    const auto* slots = array_of(world,action,"MatID");
    const auto* regular = array_of(world,action,"ChangeMaterial");
    const auto* highlights = array_of(world,action,"ChangeLockOnHighlightMaterial");
    const auto* death = array_of(world,action,"ChangeDeathMaterial");
    const auto* params = array_of(world,action,"TimeVaryParamName");
    if (world.get_bool(action,"UseDuplicate") || (params && params->num)) return false;
    const auto* attachments = array_of(world,pawn,"NPCAttachmentComponentsArray");
    if (!attachments || attachments->num == 0) return true;
    const int32_t index = int_field(world,action,"ComponentID",0);
    const auto attachment = row(world,pawn,"NPCAttachmentComponentsArray",index < attachments->num ? index : 0);
    Object* mesh = attachment.object("CurrentAttachmentMeshComponent");
    if (auto* drop = attachment.object("CurrentDropActor"); world.is_live(drop)) {
        world.set_float(drop,"DrawScale",world.get_float(pawn,"DrawScale"));
        mesh = get_component(world,drop,"SkelComp");
    }
    if (!mesh || !slots || !slots->data || !regular || regular->num < slots->num) return true;
    auto* snapshot = array_of(world,mesh,"OriginalMaterials");
    const auto entry = [](const ScriptArray* a,int32_t i) -> Object* {
        return a && a->data && i >= 0 && i < a->num ? static_cast<Object* const*>(a->data)[i] : nullptr;
    };
    if (snapshot && !snapshot->num) {
        const auto* overrides = array_of(world,mesh,"Materials");
        const auto* defaults = array_of(world,world.get_object(mesh,"SkeletalMesh"),"Materials");
        const int32_t count = std::max(overrides ? overrides->num : 0, defaults ? defaults->num : 0);
        array_resize(*snapshot,count,sizeof(Object*));
        for (int32_t i=0; i<count; ++i) {
            auto* previous = entry(overrides,i);
            static_cast<Object**>(snapshot->data)[i] = previous ? previous : entry(defaults,i);
        }
        remember_references(mesh);
    }
    const auto selected_mesh = attachment.element("ComponentSkeletalMeshArray",
                                                   attachment.integer("CurrentAttachmentMeshComponentIndex",-1));
    const auto variant = attachment.integer("CurrentAttachmentMeshMaterialIndex",-1);
    const auto write_table = [&](const char* table,int32_t slot,Object* material) {
        const auto row = selected_mesh.element(table,variant);
        const auto* prop = row.field("Materails"); // cooked spelling
        if (!prop || prop->pk != PropKind::Array) return;
        auto& list = *reinterpret_cast<ScriptArray*>(row.data+prop->offset);
        if (list.data && slot < list.num)
            note_reference(row.owner, static_cast<Object**>(list.data)[slot] = material);
    };
    const bool locked = world.get_bool(pawn,"bLockedOn");
    for (int32_t i=0; i<slots->num; ++i) {
        const int32_t slot = static_cast<const int32_t*>(slots->data)[i];
        if (slot < 0) continue;
        if (auto* material = entry(death,i)) write_table("DeathMaterialArray",slot,material);
        const auto display = [&](Object* material) {
            world.event_parms(mesh,"SetMaterial",[&](Function* fn,uint8_t* parms) {
                if (const auto* p=fn->find_prop(names().make("ElementIndex"))) put_int(parms+p->offset,slot);
                if (const auto* p=fn->find_prop(names().make("Material"))) put_object(parms+p->offset,material);
            },{},true);
        };
        auto* standard = entry(regular,i);
        const bool has_highlight = highlights && i < highlights->num;
        if (!locked || !has_highlight) display(standard);
        else if (snapshot && slot < snapshot->num) note_reference(mesh,static_cast<Object**>(snapshot->data)[slot]=standard);
        if (auto* material = entry(highlights,i)) {
            write_table("LockOnHighlightMaterialArray",slot,material);
            if (locked) display(material);
        }
    }
    return true;
}

void npc_set_damage_animation(World& world, Object* pawn, uint8_t strength, int32_t index,
                              Rot3 rotation, bool knockback, bool physical) {
    if (!is_kynapse_pawn(world, pawn)) return;
    const auto* rows = array_of(world, pawn, "TakeDamageAnimArray");
    for (int32_t i = 0; rows && i < rows->num; ++i) {
        const auto reaction = row(world, pawn, "TakeDamageAnimArray", i);
        if (!reaction) continue;
        const auto* match = reaction.field("DmgStrength");
        if (!match || match->pk != PropKind::Byte || reaction.data[match->offset] != strength) continue;
        if (const auto* p = reaction.field("AnimIndex"); p && p->pk == PropKind::Int)
            put_int(reaction.data + p->offset, index);
        if (const auto* p = reaction.field("DamageRotationRate"); p && p->size() == sizeof rotation)
            std::memcpy(reaction.data + p->offset, &rotation, sizeof rotation);
        reaction.set_flag("bKnockBack", knockback);
        reaction.set_flag("bPhysicalAnim", physical);
    }
}

int32_t npc_random_range_socket(int32_t first, int32_t last, uint32_t (*draw)()) {
    const int64_t count = int64_t(last) - first + 1;
    return count > 1 ? int32_t(first + int64_t(draw() % uint64_t(count))) : first;
}

bool npc_native_notify(World& world, Object* owner, Object* notify) {
    if (!notify || !notify->cls) return false;
    const std::string cls = notify->cls->path();
    if (cls == "AliceGame.AliceAnimNotify_AliceClone") {
        if (!world.is_live(owner) || !owner->is_a(world.linker().find_class("AliceGame.AlicePawn"))) return true;
        auto* controller = world.get_object(owner, "Controller");
        if (!world.is_live(controller)) return true;
        world.event_parms(controller, "CloneAlice", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                if (p->pk == PropKind::Name) put_name(parms + p->offset, world.get_name(notify, "SocketName"));
                if (p->pk == PropKind::Float) put_float(parms + p->offset, world.get_float(notify, "InitSpeed"));
            }
        });
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_SetRootMotionMode") {
        if (!owner || !world.is_live(owner)) return true;
        // These families have matched notify clips. Other pawns keep their
        // existing locomotion adapter until its root-motion input is
        // qualified: RMM_Accel also transfers ownership of the physics tick.
        const auto qualified = [&](const char* path) {
            return owner->is_a(world.linker().find_class(path));
        };
        if (qualified("AliceGame.AliceGameDoomGrubPawn") ||
            qualified("AliceGame.AliceGameMadcapPawn") ||
            qualified("AliceGame.AliceGameEyePotPawn"))
            world.set_byte(get_component(world, owner, "Mesh"), "RootMotionMode",
                           world.get_byte(notify, "NewRMM"));
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_NPCRangeFireLauch") {
        if (!is_kynapse_pawn(world, owner)) return true;
        Object* weapon = exact_notify_weapon(world, owner, notify);
        if (!weapon || !weapon->is_a(world.linker().find_class("AliceGame.WeaponForNPC"))) return true;
        auto write_index = [&](int32_t value) {
            if (Property* field = world.prop_of(weapon, "CurrentRangeAttackSocketIndex");
                field && field->pk == PropKind::Int)
                put_int(weapon->props + field->offset, value);
        };
        write_index(int_field(world, notify, "RangeAttackSocketIndex", 0));
        if (world.get_bool(notify, "bUseRandomSocket")) {
            const int32_t first = int_field(world, notify, "RandSocketIndexStart", 0);
            const int32_t last = int_field(world, notify, "RandSocketIndexEnd", 0);
            write_index(first);
            write_index(npc_random_range_socket(first, last, core_natives_random_draw));
        }
        if (prepare_weapon(world, owner, weapon))
            world.event(weapon, "NofityNPCRangeFireLauch");
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_TriggerRadiusDamage") {
        if (!owner || !owner->is_a(world.pawn_class()) || !world.is_live(owner) ||
            !get_component(world, owner, "Mesh")) return true;
        Object* dummy = alice_dummy_notify_weapon(world, owner, notify);
        Object* weapon = dummy ? dummy : exact_notify_weapon(world, owner, notify);
        if (!weapon || !weapon->is_a(world.linker().find_class("AliceGame.AliceGameWeaponBase"))) return true;
        if (!dummy && !prepare_weapon(world, owner, weapon)) return true;
        auto set_int = [&](const char* name, int32_t value) {
            if (const auto* p = world.prop_of(weapon, name); p && p->pk == PropKind::Int)
                put_int(weapon->props + p->offset, value);
        };
        const bool activate = world.get_bool(notify, "ActivateOnWeaponHit");
        const float damage = world.get_float(notify, "RadiusDamageValue");
        world.set_bool(owner, "ActivateRumbleOnWeaponHit", activate);
        if (activate) world.set_weapon_hit_rumble_damage(owner, damage);
        world.set_bool(weapon, "bRadiusAttackCollisionTestActive", true);
        world.set_name(weapon, "RadiusAttackSocket", world.get_name(notify, "SocketName"));
        world.set_float(weapon, "RadiusDamageLength", world.get_float(notify, "RadiusDamageLength"));
        world.set_float(weapon, "RadiusDamageLeftTime", world.get_float(notify, "RadiusDamageTime"));
        world.set_float(weapon, "RadiusDamageValue", damage);
        set_int("CurrentKnockBackParamID", int_field(world, notify, "KnockBackParamConfigID", -1));
        world.set_byte(weapon, "CurrentDamageStrength", world.get_byte(notify, "DmgStrength"));
        world.set_object(weapon, "WeaponFireWaveForm", world.get_object(notify, "FFWaveform"));
        world.set_float(weapon, "RadiusDamageRetriggerTime", world.get_float(notify, "RetriggerTime"));
        set_int("RadiusDamageMaxTriggerCount", int_field(world, notify, "MaxTriggerCount", 1));
        world.event(weapon, "TriggerRadiusDamageLight");
        for (const char* flag : {"bTraceShieldAngleCheckFromSocket", "bUseRadiusZDiffCheck",
                                 "bTraceAttackLocationOnGround"})
            world.set_bool(weapon, flag, world.get_bool(notify, flag));
        for (const char* scalar : {"RadiusZDiffCheckHeight", "TraceGroundZDiff"})
            world.set_float(weapon, scalar, world.get_float(notify, scalar));
        if (weapon->is_a(world.linker().find_class("AliceGame.WeaponForNPC"))) {
            world.set_byte(weapon, "CurrentFireMode", 1);
            if (auto* modes = array_of(world, weapon, "InstantHitDamage"); modes && modes->data && modes->num > 1)
                static_cast<float*>(modes->data)[1] = damage;
            world.set_bool(weapon, "CanRadiusHitOtherNPC", world.get_bool(notify, "bNPCWeaponCanAttackOtherNPC"));
            set_int("RadiusDamageForNPCs", int_field(world, notify, "RadiusDamageForNPCs", -1));
            weapon_begin_radius(world, weapon);
        } else if (dummy) {
            weapon_begin_radius(world, dummy);
        }
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_ToggleShield") {
        npc_set_shield_active(world, owner, int_field(world, notify, "ShieldIndex", -1),
                              world.get_bool(notify, "Active"));
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_HidePawn") {
        if (!owner || !world.is_live(owner)) return true;
        const bool hide = world.get_bool(notify, "bHidePawn");
        if (is_kynapse_pawn(world, owner)) npc_set_pawn_hidden(world, owner, hide);
        else npc_set_actor_hidden(world, owner, hide);
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_SetHideNPCAttachActor") {
        if (is_kynapse_pawn(world, owner))
            npc_set_attached_hidden(world, owner, int_field(world, notify, "ActorIndex", -1), world.get_bool(notify, "bHide"));
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_UnattachNPCComponent") {
        const int32_t index = int_field(world, notify, "ComponentIndex", -1);
        if (is_kynapse_pawn(world, owner) && index >= 0) npc_unattach_component(world, owner, index);
        return true;
    }
    return false;
}

}  // namespace amr
