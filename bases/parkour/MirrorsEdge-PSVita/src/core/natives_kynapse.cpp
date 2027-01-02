// Kynapse controller natives (natives_kynapse.h). Behaviour comes from
// exchange/specs/SPEC-kynapse.md and SPEC-W1-spawn-lifecycle.md: retail
// ActivateKynapseBrain, SetBrainState (forwarding to 0x822717A0) and
// GetBrainState check the controller's associated actor (+0x22C) and cached
// middleware entity (+0x3F0), the entity's brain (+0x18) and the brain type;
// the state is brain +0x140 and the activation flag brain +0xC8. Here the
// associated actor is Controller.Pawn and the cached entity is the table
// below, keyed by controller (docs/KNOWN_DIVERGENCES.md).
#include "natives_kynapse.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <unordered_map>

#include "animtree.h"
#include "linker.h"
#include "names.h"
#include "objects.h"
#include "npc_notifies.h"
#include "vm.h"
#include "world.h"
#include "core/sphinx/world_service.h"
#include "core/sphinx/fight.h"

namespace amr {
namespace {

std::unordered_map<Object*, KynapseEntity>& entities() {
    static std::unordered_map<Object*, KynapseEntity> table;
    return table;
}

void log_once(Vm& vm, const char* native, const char* what) {
    static std::set<std::string> seen;
    if (!seen.insert(native).second) return;
    vm.log().push_back(std::string(native) + ": " + what);
}

// An object, component or class reference by property name (null otherwise).
Object* ref_of(World& world, Object* o, const char* name) {
    Property* p = world.prop_of(o, name);
    if (!p || !o->props ||
        (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class))
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

World* world_of(Vm& vm, Frame& f) {
    if (!vm.world) vm.fail(&f, "Kynapse native called without a World");
    return vm.world;
}

void n_GetBrainState(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    KynapseBrain* brain = kynapse_controller_brain(*world_of(vm, f), self);
    if (!brain)
        log_once(vm, "Kynapse.KynapseAIController.GetBrainState",
                 "no Kynapse entity or brain is associated; returns -1 "
                 "as the retail missing-association path does");
    if (r) put_int(r, brain ? brain->state : -1);
}

void n_SetBrainState(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const int32_t value = vm.get_int(f);
    vm.finish(f);
    KynapseBrain* brain = kynapse_controller_brain(*world_of(vm, f), self);
    if (brain) {
        brain->state = value;  // copied as is, no range check
        return;
    }
    log_once(vm, "Kynapse.KynapseAIController.SetBrainState",
             "no Kynapse entity or brain is associated; the state is not stored, as on the "
             "retail missing-association path");
}

void n_ActivateKynapseBrain(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool activate = vm.get_bool(f);
    vm.finish(f);
    KynapseBrain* brain = kynapse_controller_brain(*world_of(vm, f), self);
    if (brain) {
        brain->active = activate;
        return;
    }
    log_once(vm, "Kynapse.KynapseAIController.ActivateKynapseBrain",
             "no Kynapse entity or brain is associated; nothing is activated, as on the "
             "retail missing-association path");
}

void n_ConfigSphinxAgent(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* action = vm.get_object(f);
    vm.finish(f);
    World& world = *world_of(vm, f);
    if (auto* service = world.sphinx_service(); service && kynapse_controller_brain(world, self))
        service->configure(world.get_object(self, "Pawn"), action);
}

void n_NotifyKismetControll(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool set = vm.get_bool(f);
    vm.finish(f);
    World& world = *world_of(vm, f);
    auto* pawn = world.get_object(self, "Pawn");
    kynapse_set_kismet_control(kynapse_controller_brain(world, self), set, [&] {
        if (auto* service = world.sphinx_service()) service->release_scripted_go_to(pawn);
    }, [&] {
        world.set_byte(ref_of(world, pawn, "Mesh"), "RootMotionMode", 0); // RMM_Translate
    });
}

void n_KynapseTakeDamager(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.get_object(f);
    Vec3 ignored{};
    vm.get_struct(f, &ignored, sizeof ignored);
    const int32_t damage = vm.get_int(f);
    Object* damage_class = vm.get_object(f);
    vm.get_struct(f, &ignored, sizeof ignored);
    vm.finish(f);
    if (!self->is_a(vm.linker().find_class("AliceGame.AliceGameKynapseAIController"))) return;
    World& world = *world_of(vm, f);
    if (auto* service = world.sphinx_service(); service && kynapse_controller_brain(world, self)) {
        Object* pawn = world.get_object(self, "Pawn");
        const auto* compatible = vm.linker().find_class("AliceGame.AliceGameKynapsePawn");
        const uint8_t strength = pawn && pawn->is_a(compatible) ? world.get_byte(pawn, "CurrentDmgStrength") : 0;
        service->queue_damage(pawn, damage, damage_class, strength);
    }
}

void n_NotifyEventBeLockOn(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    World& world = *world_of(vm, f);
    if (auto* service = world.sphinx_service(); service && kynapse_controller_brain(world, self))
        service->queue_subcondition(world.get_object(self, "Pawn"), {0, {}, 0, 0});
}

void n_SphinxSubConditionNotify(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* action = vm.get_object(f);
    vm.finish(f);
    auto& world = *world_of(vm, f);
    const Name name = world.get_name(action, "EventName");
    if (auto* service = world.sphinx_service();
        service && !name.none() && kynapse_controller_brain(world, self))
        service->queue_subcondition(world.get_object(self, "Pawn"), {2, names().str(name), 0, 0});
}

void queue_named_condition(World& world, Object* controller, const char* kind,
                           int32_t actor_id, int32_t previous = 0, int32_t current = 0) {
    auto* service = world.sphinx_service();
    if (!service || !kynapse_controller_brain(world, controller)) return;
    const auto tag = names().make(kind);
    // Resolve against the cooked condition enum instead of a separate list of
    // case numbers. These notifications are infrequent (attachment damage).
    for (auto* object : world.linker().objects()) {
        if (!object || object->kind != ObjKind::Enum) continue;
        const auto& values = static_cast<Enum*>(object)->values;
        const auto found = std::find(values.begin(), values.end(), tag);
        if (found == values.end()) continue;
        service->queue_subcondition(world.get_object(controller, "Pawn"),
            {uint8_t(found - values.begin()), kind, actor_id, previous, current});
        return;
    }
}

void n_NotifyAttachedActorDamage(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto id = vm.get_int(f);
    const auto previous = vm.get_int(f);
    const auto current = vm.get_int(f);
    vm.get_object(f);  // Damage class is not a predicate of these attachment rows.
    vm.finish(f);
    auto& w = *world_of(vm, f);
    queue_named_condition(w, self, "e_SMACT_DetectNPCAttachedActorDamage", id);
    queue_named_condition(w, self, "e_SMACT_DetectNPCAttachedActorDamagePercent", id, previous, current);
}

void n_NotifyAttachedActorDead(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto id = vm.get_int(f);
    vm.finish(f);
    queue_named_condition(*world_of(vm, f), self, "e_SMACT_DetectNPCAttachedActorDead", id);
}

void n_ToggleNotifyTeammateFight(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool notify = vm.get_bool(f);
    vm.finish(f);
    auto& world = *world_of(vm, f);
    if (kynapse_controller_brain(world, self))
        world.set_bool(world.get_object(self, "Pawn"), "bNotifyTeammateToFight", notify);
}

void n_RegisterSphinxEvent(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const uint8_t type = vm.get_byte(f);
    const int32_t first = vm.get_int(f);
    const int32_t second = vm.get_int(f);
    vm.finish(f);
    World& world = *world_of(vm, f);
    if (auto* service = world.sphinx_service(); service && kynapse_controller_brain(world, self))
        service->queue_subcondition(world.get_object(self, "Pawn"), {type, {}, first, second});
}

// Retail 0x82B1B7B8: the controller submits permission as payload rather
// than treating it as a condition for allocating the event.
void n_NotifyShieldReact(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const int32_t index = vm.get_int(f);
    const bool may_break = vm.get_bool(f);
    vm.finish(f);
    notify_shield_react(*world_of(vm, f), self, index, may_break);
}

void n_NotifyNPCLandedFromFalling(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    World& world = *world_of(vm, f);
    if (auto* service = world.sphinx_service(); service && kynapse_controller_brain(world, self))
        service->queue_subcondition(world.get_object(self, "Pawn"), {sphinx::kNpcLandedFromFalling, {}});
}

void n_KynapsePawnDied(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.get_object(f);
    vm.finish(f);
    World& world = *world_of(vm, f);
    if (auto* service = world.sphinx_service(); service && kynapse_controller_brain(world, self))
        service->queue_death(world.get_object(self, "Pawn"));
}

// SPEC-W1-grunt-head-look-strikeback: the getter needs the possessed pawn,
// the entity and a Sphinx brain, and returns the brain's current enemy, None
// included. It reads no distance, visibility or team and writes nothing.
void n_GetLookatPawn(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    const KynapseBrain* brain = kynapse_controller_brain(*world_of(vm, f), self);
    Object* enemy = brain ? brain->enemy : nullptr;
    if (result) put_object(result, enemy);
}

PreAttackHitObserver& pre_attack_hit_observer() {
    static PreAttackHitObserver observer;
    return observer;
}

// AliceGameWeaponBase.ScriptPreAttackHit (0x82A8E468) calls the weapon's
// PreAttackHit virtual (+0x41C), as the native contact lanes do.
void n_ScriptPreAttackHit(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* pawn = vm.get_object(f);
    const int32_t count = vm.get_int(f);
    const bool shield = vm.get_bool(f);
    const int32_t shield_index = vm.get_int(f);
    vm.finish(f);
    weapon_pre_attack_hit(*world_of(vm, f), self, pawn, count, shield, shield_index);
}

void n_ForceDetechFromAlice(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    World& world = *world_of(vm, f);
    auto* service = world.sphinx_service();
    const bool detached = service && kynapse_controller_brain(world, world.get_object(self, "Controller")) &&
                          service->force_detach_from_alice(self);
    if (result) put_bool(result, detached);
}

void n_SphinxAnimEnd(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* node = vm.get_object(f);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    vm.finish(f);
    if (auto* service = world_of(vm, f)->sphinx_service()) service->animation_ended(self, node);
}

void n_WakeUpNPCAttachedActor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool active = vm.get_bool(f);
    const int32_t actor_index = vm.get_int(f);
    const int32_t hp = vm.get_int(f);
    const bool has_hp = vm.last_parm_given();
    vm.finish(f);
    npc_toggle_attached_actor(*world_of(vm, f), self, actor_index, active, has_hp ? hp : -1);
}

void n_InitKynapseEntity(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (auto* service = world_of(vm, f)->sphinx_service()) service->init_handle(self);
}

void n_AddKynapseEntity(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (auto* service = world_of(vm, f)->sphinx_service()) service->add_handle(self);
}

// Latent commands: SPEC-kynapse.md describes the start of each action (state
// frame LatentAction 2000..2006 and the controller's saved target), but the
// poll handlers and the brain query below them are open. They are not
// implemented: the arguments are consumed, the call returns false and nothing
// is written.
void n_KynapseGoTo(Vm& vm, Frame& f, Object*, uint8_t* r) {
    float dest[3] = {0, 0, 0};
    vm.get_struct(f, dest, sizeof dest);
    vm.finish(f);
    log_once(vm, "Kynapse.KynapseAIController.KynapseGoTo",
             "latent Kynapse movement is not implemented; returns false and starts no action");
    if (r) put_bool(r, false);
}

void duration_command(Vm& vm, Frame& f, uint8_t* r, const char* path) {
    (void)vm.get_float(f);
    vm.finish(f);
    log_once(vm, path, "latent Kynapse command is not implemented; returns false and starts no "
                       "action");
    if (r) put_bool(r, false);
}

void target_command(Vm& vm, Frame& f, uint8_t* r, const char* path) {
    (void)vm.get_object(f);
    (void)vm.get_float(f);
    vm.finish(f);
    log_once(vm, path, "latent Kynapse command is not implemented; returns false and starts no "
                       "action");
    if (r) put_bool(r, false);
}

void n_KynapseWander(Vm& vm, Frame& f, Object*, uint8_t* r) {
    duration_command(vm, f, r, "Kynapse.KynapseAIController.KynapseWander");
}
void n_KynapseFlee(Vm& vm, Frame& f, Object*, uint8_t* r) {
    duration_command(vm, f, r, "Kynapse.KynapseAIController.KynapseFlee");
}
void n_KynapseHide(Vm& vm, Frame& f, Object*, uint8_t* r) {
    duration_command(vm, f, r, "Kynapse.KynapseAIController.KynapseHide");
}
void n_KynapseShoot(Vm& vm, Frame& f, Object*, uint8_t* r) {
    target_command(vm, f, r, "Kynapse.KynapseAIController.KynapseShoot");
}
void n_KynapseFollow(Vm& vm, Frame& f, Object*, uint8_t* r) {
    target_command(vm, f, r, "Kynapse.KynapseAIController.KynapseFollow");
}

struct AttachmentFields {
    const Struct* type;
    uint8_t* data;

    uint8_t* field(const char* name) const {
        return data + type->find_prop(names().make(name))->offset;
    }

    template<class T> T get(const char* name) const {
        T value;
        std::memcpy(&value, field(name), sizeof value);
        return value;
    }

    template<class T> void set(const char* name, T value) const {
        std::memcpy(field(name), &value, sizeof value);
    }
};

struct AttachmentRows {
    const Property* inner;
    ScriptArray& array;

    AttachmentFields at(int32_t index) const {
        return {prop_struct_type(inner), static_cast<uint8_t*>(array.data) +
                                         size_t(index) * prop_element_stride(inner)};
    }
};

AttachmentRows rows(const AttachmentFields& item, const char* name) {
    const Property* p = item.type->find_prop(names().make(name));
    return {prop_inner(p), *reinterpret_cast<ScriptArray*>(item.data + p->offset)};
}

void set_component(World& world, Object* owner, const char* name, Object* component) {
    const Property* field = world.prop_of(owner, name);
    if (field && field->pk == PropKind::Component)
        store_reference(owner, field->offset, component);
}

void n_CustomNPC(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    World& world = *world_of(vm, f);
    Object* mesh = ref_of(world, pawn, "Mesh");
    if (!mesh) return;
    Object* previous_head = ref_of(world, pawn, "HeadComponent");
    set_component(world, pawn, "HeadComponent", nullptr);

    const AttachmentRows attachments = rows({pawn->cls, pawn->props}, "NPCAttachmentComponentsArray");
    Class* component_class = vm.linker().find_class("Engine.SkeletalMeshComponent");
    int selected_count = 0;
    for (int32_t i = 0; i < attachments.array.num; ++i) {
        const auto row = attachments.at(i);
        const int32_t chance = row.get<int32_t>("ComponentChance");
        if (int32_t(core_natives_random_draw() % 100) >= chance) continue;
        const auto candidates = rows(row, "ComponentSkeletalMeshArray");
        if (candidates.array.num <= 0) continue;
        int32_t index = int32_t(core_natives_random_draw() % uint32_t(candidates.array.num));
        const int32_t exclusive = row.get<int32_t>("ExclusiveArrayIndex");
        if (exclusive >= 0 && exclusive < i) {
            const int32_t previous = attachments.at(exclusive).get<int32_t>(
                "CurrentAttachmentMeshComponentIndex");
            std::vector<int32_t> matches;
            for (int32_t j = 0; j < candidates.array.num; ++j)
                if (candidates.at(j).get<int32_t>("ExclusiveSubArrayIndex") == previous)
                    matches.push_back(j);
            if (matches.empty()) continue;
            index = matches[size_t(index) % matches.size()];
        }
        const auto candidate = candidates.at(index);
        Object* skeletal_mesh = candidate.get<Object*>("ComponentSkeletalMesh");
        if (!skeletal_mesh) continue;

        const auto kind = row.get<uint8_t>("NPCAttachmentComponentType");
        const auto attach = row.get<uint8_t>("NPCAttachmentComponentAttachType");
        constexpr uint8_t Body = 1;
        constexpr uint8_t Head = 2;
        constexpr uint8_t ParentAttach = 0;
        constexpr uint8_t SocketAttach = 1;
        Object* component = kind == Body ? mesh : vm.new_object(component_class, pawn, Name{});
        if (!component) vm.fail(&f, "CustomNPC: failed to create skeletal mesh component");
        row.set("CurrentAttachmentMeshComponent", component);
        note_reference(pawn, component);
        row.set("CurrentAttachmentMeshComponentIndex", index);
        world.set_object(component, "SkeletalMesh", skeletal_mesh);

        const auto alternatives = rows(candidate, "MaterialArray");
        int32_t material_index = -1;
        if (alternatives.array.num > 0) {
            material_index = int32_t(core_natives_random_draw() % uint32_t(alternatives.array.num));
            const auto materials = rows(alternatives.at(material_index), "Materails");
            const Property* storage = world.prop_of(component, "Materials");
            if (storage && storage->pk == PropKind::Array) {
                auto& dest = *reinterpret_cast<ScriptArray*>(component->props + storage->offset);
                if (materials.array.num > dest.num)
                    array_resize(dest, materials.array.num, sizeof(Object*));
                if (materials.array.num > 0)
                    std::memcpy(dest.data, materials.array.data,
                                size_t(materials.array.num) * sizeof(Object*));
                remember_references(component);
            }
        }
        row.set("CurrentAttachmentMeshMaterialIndex", material_index);
        const float scale = row.get<float>("ScaleValue");
        if (scale > .0001f) world.set_float(component, "Scale", scale);

        if (kind != Body) {
            if (kind == Head) set_component(world, pawn, "HeadComponent", component);
            if (attach == ParentAttach) set_component(world, component, "ParentAnimComponent", mesh);
            if (attach == SocketAttach) {
                const int32_t socket_row = row.get<int32_t>("AttachSocketComponentIndex");
                Object* parent = socket_row >= 0 && socket_row < i
                    ? attachments.at(socket_row).get<Object*>("CurrentAttachmentMeshComponent") : nullptr;
                if (parent) {
                    const auto socket = row.get<Name>("AttachSocketName");
                    world.event_parms(parent, "AttachComponentToSocket", [&](Function* fn, uint8_t* parms) {
                        for (const Property* p : fn->own_props) {
                            if (!(p->prop_flags & CPF_Parm)) continue;
                            if (p->pk == PropKind::Name) put_name(parms + p->offset, socket);
                            if (p->pk == PropKind::Component || p->pk == PropKind::Object)
                                put_object(parms + p->offset, component);
                        }
                    }, {}, true);
                }
            }
            set_component(world, component, "LightEnvironment", ref_of(world, mesh, "LightEnvironment"));
            world.set_bool(component, "BlockZeroExtent", false);
            world.set_bool(component, "BlockNonZeroExtent", false);
            world.set_object(component, "Owner", pawn);
            world.set_bool(component, "bAttached", true);
            const Property* field = world.prop_of(pawn, "Components");
            if (!field || field->pk != PropKind::Array)
                vm.fail(&f, "CustomNPC: pawn has no Components array");
            auto& components = *reinterpret_cast<ScriptArray*>(pawn->props + field->offset);
            const int32_t next = components.num;
            array_resize(components, next + 1, sizeof(Object*));
            static_cast<Object**>(components.data)[next] = component;
            note_reference(pawn, component);
            const Property* hidden = row.type->find_prop(names().make("bHiddenComponent"));
            world.set_bool(component, "HiddenGame", bool_get(hidden, row.data + hidden->offset));
        }
        ++selected_count;
    }
    if (ref_of(world, pawn, "HeadComponent") != previous_head)
        animtree_reset_component(world, mesh);
    world.set_bool(mesh, "bHasPhysicsAssetInstance", true);
    vm.log().push_back("CustomNPC: " + pawn->path() + " selected " +
                       std::to_string(selected_count) + " skeletal mesh attachments");
}

}  // namespace

void kynapse_cache_entity(Object* controller, const KynapseEntity& entity) {
    if (controller) entities()[controller] = entity;
}

void kynapse_clear_entity(Object* controller) { entities().erase(controller); }

void kynapse_remove_objects(const ObjectSet& removed) {
    auto& table = entities();
    for (auto it = table.begin(); it != table.end(); ) {
        if (removed.count(it->first) || removed.count(it->second.pawn)) it = table.erase(it);
        else ++it;
    }
}

void kynapse_reset_entities() { entities().clear(); }

KynapseEntity* kynapse_entity(Object* controller) {
    auto it = entities().find(controller);
    return it == entities().end() ? nullptr : &it->second;
}

KynapseBrain* kynapse_controller_brain(World& world, Object* controller) {
    if (!controller || !controller->props) return nullptr;
    Object* pawn = ref_of(world, controller, "Pawn");
    if (!pawn) return nullptr;
    KynapseEntity* entity = kynapse_entity(controller);
    if (!entity || !entity->has_brain || !entity->brain.compatible || (entity->pawn && entity->pawn != pawn)) return nullptr;
    return &entity->brain;
}

bool kynapse_damage_notification_allowed(World& world, Object* pawn, int32_t brain_state) {
    if (brain_state == 3) {
        // SeqEvent_AITakeDamage derives from SequenceEvent. The host keeps
        // those event instances in the originator's GeneratedEvents array.
        const Property* events = world.prop_of(pawn, "GeneratedEvents");
        if (!events || !pawn->props) return false;
        const auto* entries = reinterpret_cast<const ScriptArray*>(pawn->props + events->offset);
        const Class* damage_event = world.linker().find_class("Engine.SeqEvent_AITakeDamage");
        const auto* items = static_cast<Object* const*>(entries->data);
        bool interruptible = false;
        for (int32_t i = 0; items && i < entries->num; ++i) {
            if (items[i] && items[i]->is_a(damage_event)) {
                interruptible = true;
                break;
            }
        }
        if (!interruptible) return false;
    }
    return !world.get_bool(world.world_info(), "bNPCBlindOn");
}

void notify_shield_react(World& world, Object* controller, int32_t index, bool may_break) {
    Object* pawn = world.get_object(controller, "Pawn");
    if (auto* service = world.sphinx_service();
        service && kynapse_controller_brain(world, controller) && npc_can_shield(world, pawn))
        service->queue_shield_react(pawn, index, may_break);
}

void set_pre_attack_hit_observer(PreAttackHitObserver observer) { pre_attack_hit_observer() = std::move(observer); }

void weapon_pre_attack_hit(World& world, Object* weapon, Object* pawn, int32_t count, bool shield, int32_t shield_index) {
    if (auto& observer = pre_attack_hit_observer()) observer(weapon, pawn, count, shield, shield_index);
    // The WeaponForAlice family body (0x82AFD408) needs the hit pawn and its
    // Alice Kynapse controller, then runs one Sphinx combat-row update per
    // positive repetition with the weapon type, world time and shield data.
    // It is separate from the type-4 damage notification.
    auto* family = world.linker().find_class("AliceGame.WeaponForAlice");
    auto* controller_class = world.linker().find_class("AliceGame.AliceGameKynapseAIController");
    if (!weapon || !family || !weapon->is_a(family) || !pawn || !world.is_live(pawn)) return;
    Object* controller = world.get_object(pawn, "Controller");
    if (!controller || !controller_class || !controller->is_a(controller_class)) return;
    auto* service = world.sphinx_service();
    const int32_t type = world.get_byte(weapon, "WeaponTypeEnum");
    for (int32_t i = 0; i < count; ++i)
        if (service && kynapse_controller_brain(world, controller))
            service->pre_attack_hit(pawn, type, shield, shield_index);
}

void register_kynapse_natives(Vm& vm, World& world) {
    if (vm.world != &world) vm.log().push_back("Kynapse natives bound to a different World than the Vm");
    register_npc_loop_sound(vm);
    struct Entry {
        const char* path;
        NativeFn fn;
    };
    static const Entry table[] = {
        {"AliceGame.AliceGameKynapseAIController.ConfigSphinxAgent", n_ConfigSphinxAgent},
        {"AliceGame.AliceGameKynapseAIController.NotifyKismetControll", n_NotifyKismetControll},
        {"AliceGame.AliceGameKynapseAIController.KynapseTakeDamager", n_KynapseTakeDamager},
        {"AliceGame.AlicePlayerController.KynapseTakeDamager", n_KynapseTakeDamager},
        {"AliceGame.AliceGameKynapseAIController.NotifyEventBeLockOn", n_NotifyEventBeLockOn},
        {"AliceGame.AliceGameKynapseAIController.RegisterSphinxEvent", n_RegisterSphinxEvent},
        {"AliceGame.AliceGameKynapseAIController.SphinxSubConditionNotify", n_SphinxSubConditionNotify},
        {"AliceGame.AliceGameKynapseAIController.ToggleNotifyTeammateFight", n_ToggleNotifyTeammateFight},
        {"AliceGame.AliceGameKynapseAIController.NotifyAttachedActorDamage", n_NotifyAttachedActorDamage},
        {"AliceGame.AliceGameKynapseAIController.NotifyAttachedActorDead", n_NotifyAttachedActorDead},
        {"AliceGame.AliceGameKynapseAIController.NotifyNPCLandedFromFalling", n_NotifyNPCLandedFromFalling},
        {"AliceGame.AliceGameKynapseAIController.KynapsePawnDied", n_KynapsePawnDied},
        {"AliceGame.AliceGameKynapseAIController.NotifyShieldReact", n_NotifyShieldReact},
        {"AliceGame.AliceGameKynapseAIController.GetLookatPawn", n_GetLookatPawn},
        {"AliceGame.AliceGameWeaponBase.ScriptPreAttackHit", n_ScriptPreAttackHit},
        {"AliceGame.AliceGameKynapsePawn.ForceDetechFromAlice", n_ForceDetechFromAlice},
        {"AliceGame.AliceGameKynapsePawn.SphinxAnimEnd", n_SphinxAnimEnd},
        {"AliceGame.AliceGameKynapsePawn.WakeUpNPCAttachedActor", n_WakeUpNPCAttachedActor},
        {"Kynapse.KynapseHandle.InitKynapseEntity", n_InitKynapseEntity},
        {"Kynapse.KynapseHandle.AddKynapseEntity", n_AddKynapseEntity},
        {"Kynapse.KynapseAIController.GetBrainState", n_GetBrainState},
        {"Kynapse.KynapseAIController.SetBrainState", n_SetBrainState},
        {"Kynapse.KynapseAIController.ActivateKynapseBrain", n_ActivateKynapseBrain},
        {"Kynapse.KynapseAIController.KynapseGoTo", n_KynapseGoTo},
        {"Kynapse.KynapseAIController.KynapseWander", n_KynapseWander},
        {"Kynapse.KynapseAIController.KynapseFlee", n_KynapseFlee},
        {"Kynapse.KynapseAIController.KynapseHide", n_KynapseHide},
        {"Kynapse.KynapseAIController.KynapseShoot", n_KynapseShoot},
        {"Kynapse.KynapseAIController.KynapseFollow", n_KynapseFollow},
        {"AliceGame.AliceGameKynapsePawn.CustomNPC", n_CustomNPC},
    };
    for (const Entry& e : table)
        if (!vm.register_native(e.path, e.fn))
            vm.log().push_back(std::string("Kynapse native not found: ") + e.path);
}

}  // namespace amr
