// Kynapse controller natives and the entity association used by the host world service.
#pragma once

#include <cstdint>
#include <unordered_set>
#include <functional>

namespace amr {

class Vm;
class World;
class ObjectSet;
struct Object;

// The middleware brain the retail accessors reach. `compatible` stands for the
// retail brain type-hierarchy check (type descriptor 0x8336C944).
struct KynapseBrain {
    bool compatible = true;
    int32_t state = 0;
    bool active = false;
    void finish_init(bool success) { if (success) state = 2; }
    // The current enemy pawn (retail brain +0x178). The Sphinx world service
    // keeps it equal to its fight target; GetLookatPawn returns it.
    Object* enemy = nullptr;
};

// Keep release ordering observable independently of the movement and mesh
// implementations. The caller has already resolved the compatible brain.
template<class StopGoto, class Translate>
bool kynapse_set_kismet_control(KynapseBrain* brain, bool hold, StopGoto stop_goto, Translate translate) {
    if (!brain || (brain->state != 2 && brain->state != 3)) return false;
    if (!hold) stop_goto();
    brain->state = hold ? 3 : 2;
    if (!hold) translate();
    return true;
}

// The middleware entity a KynapseAIController caches (+0x3F0 on Xbox 360).
// In retail the KynapseHandle creation callback copies it into the pawn's
// controller; its brain is entity +0x18 (SPEC-W1-spawn-lifecycle.md).
struct KynapseEntity {
    bool has_brain = false;
    KynapseBrain brain;
    Object* pawn = nullptr;
};

// Caches or clears the entity of a controller. The pointer returned by
// kynapse_entity stays valid until the controller's entity is cleared.
void kynapse_cache_entity(Object* controller, const KynapseEntity& entity);

// The weapon PreAttackHit virtual (+0x41C), reached from ScriptPreAttackHit
// and from the native body contact lane before it registers the contact and
// applies damage (SPEC-W1-combat-retail-followups, question 9).
void notify_shield_react(World& world, Object* controller, int32_t index, bool may_break);
void weapon_pre_attack_hit(World& world, Object* weapon, Object* pawn, int32_t count, bool shield,
                           int32_t shield_index);
// Test hook: sees every PreAttackHit dispatch.
using PreAttackHitObserver = std::function<void(Object* weapon, Object* pawn, int32_t count, bool shield,
                                                int32_t shield_index)>;
void set_pre_attack_hit_observer(PreAttackHitObserver observer);
void kynapse_clear_entity(Object* controller);
void kynapse_remove_objects(const ObjectSet& removed);
void kynapse_reset_entities();
KynapseEntity* kynapse_entity(Object* controller);

// The brain the accessors select for `controller`: the associated actor
// (Controller.Pawn) must be set, the controller must cache an entity, the
// entity must have a brain and the brain must pass the type check. Null
// otherwise (the retail missing-association path).
KynapseBrain* kynapse_controller_brain(World& world, Object* controller);

bool kynapse_damage_notification_allowed(World& world, Object* pawn, int32_t brain_state);

// Registers Kynapse.KynapseAIController.GetBrainState, SetBrainState,
// ActivateKynapseBrain and the latent commands (GoTo, Wander, Flee, Hide,
// Shoot, Follow). The latent commands consume their arguments, log once that
// they are not implemented and return false. The host also registers
// CustomNPC attachment setup and the Sphinx runtime callbacks.
void register_kynapse_natives(Vm& vm, World& world);

}  // namespace amr
