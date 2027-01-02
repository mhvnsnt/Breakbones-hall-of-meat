// Alice Kynapse pawn visibility and attachment helpers and the three native
// AnimNotify bodies the cooked script lacks (SPEC-W1-grunt-spawn-notifies).
#pragma once

#include <cstdint>

namespace amr {
struct Object;
struct Rot3;
struct Vec3;
class Vm;
class World;

// AActor::SetHidden: a changed value writes bHidden, sets bNetDirty and marks
// the components dirty. Returns whether the value changed.
bool npc_set_actor_hidden(World& world, Object* actor, bool hidden);
// FightDead hides even when both hold-on flags veto final destruction.
bool npc_prepare_fight_dead_notification(World& world, Object* pawn);

// The shared pawn visibility helper (retail 0x82ADCAB0), reached from
// AliceAnimNotify_HidePawn and Sphinx action 42. Sets the pawn, then gives each
// live dependent NPCAttachedActors entry `pawnHidden || bHiddenBackup`.
// Entries with bHideIndependent are skipped.
void npc_set_pawn_hidden(World& world, Object* pawn, bool hidden);

// The attached-actor visibility setter (retail 0x82ADC9D8), reached from
// AliceAnimNotify_SetHideNPCAttachActor and Sphinx action 40. Resolves the live
// NPCAttachedActors[index] actor only; stores the request in bHiddenBackup even
// when the effective state does not change. Returns false when unresolved.
bool npc_set_attached_hidden(World& world, Object* pawn, int32_t index, bool hide);
// Sphinx opcode 34 selects the live equipped component without detaching it.
bool npc_set_attachment_component_hidden(World& world, Object* pawn, int32_t index, bool hide);

// AliceGameKynapsePawn.UnattachCustomComponent (retail 0x82ADCCF0): hands the
// live mesh of NPCAttachmentComponentsArray[index] to a spawned
// AliceGameDropActor. Returns false for an index outside the table or an empty
// mesh slot. `drop` overrides the spawned actor (tests inject it). Starts
// LeftRagdollTime from RagdollTime (below 0.0001 uses 2 s) and plays the
// ragdoll with the slot's physics asset.
bool npc_unattach_component(World& world, Object* pawn, int32_t index, Object* drop = nullptr);
// Sphinx opcode 6 clears one live attachment row without destroying the
// pawn or its previously spawned drop. Missing rows and meshes are no-ops.
void npc_destroy_attachment_component(World& world, Object* pawn, int32_t index);

// The ragdoll physics asset of NPCAttachmentComponentsArray[index]: the
// RagdollPhysicsAsset of the ComponentSkeletalMeshArray variant chosen at
// attachment creation (CurrentAttachmentMeshComponentIndex). Null when absent.
Object* npc_attachment_ragdoll_asset(World& world, Object* pawn, int32_t index);

// AliceGameDropActor::PlayRagdoll (retail 0x82ACAB48) on the host: PHYS_Falling,
// SkelComp, physics weight 1, actor collision without blocking, the physics
// asset, PHYS_RigidBody, then channel RBCC_DeadPawn. The host has no
// rigid-body scene, so the motor, unfix, wake, filter and (0,0,3) velocity
// calls have nothing to act on.
void npc_drop_play_ragdoll(World& world, Object* drop, Object* mesh, Object* asset);

// FadeOutUnattachedComponent (retail 0x82ADEA60): primes LeftFadeOutTime from
// FadeOutTime (below 0.0001 uses 3 s). On the FadeOutAlpha lane the drop's
// mesh gets forced translucency toward alpha 0 over that time. The material
// lane is not implemented (W1 does not use it).
void npc_fade_out_unattached(World& world, Object* pawn, int32_t index);

// TickUnattachedComponent (retail 0x82ADB730), from the pawn Tick: slots from
// the highest index to 0. A positive ragdoll timer counts down; its first
// value below 0.0001 becomes -1 and starts the fade. A positive fade timer
// then counts down in the same tick; below 0.0001 the drop gets LifeSpan 0.1
// and, for slot 0 only, the pawn gets LifeSpan 1.
void npc_tick_unattached_components(World& world, Object* pawn, float dt);
void npc_change_material(World& world, Object* pawn, Object* action);
// The EyeStaff reticle lane scores collision socket points against the
// infinite camera line and leaves the provisional destination on a miss.
bool npc_reticle_socket_destination(World& world, Object* pawn, const Vec3& origin,
                                   const Vec3& forward, Vec3* destination);
void npc_refresh_target_sockets(World& world, Object* pawn);
void npc_set_lock_highlight_material(World& world, Object* pawn, int32_t component, int32_t slot,
                                     Object* material);

// UpdateForceTranslucencyAlpha (retail 0x823F98C8), before primitive culling:
// alpha += rate * delta for a positive delta and |rate| > 0.0001, clamped to
// the target in the direction of the rate. No host renderer calls it yet.
float force_translucency_alpha(float alpha, float rate, float target, float delta);
// Culling skips a forced-translucency primitive at or below this alpha.
inline bool force_translucency_culled(float alpha) { return alpha <= 0.0001f; }

// Pawn LockTargetsSet(Index, Set) (AliceGame export 18699), the reflected
// receiver of Sphinx actions 10 and 39. Returns false when the script call
// is missing or fails.
bool npc_lock_targets_set(World& world, Object* pawn, int32_t index, bool set);

// Cooked pawn receiver for Sphinx opcode 45. The script owns the loop slots.
bool npc_toggle_loop_particle(World& world, Object* pawn, int32_t particle_id, bool enable);
// Bind and call the reflected opcode 44 event using the retail restart rule.
void register_npc_loop_sound(Vm& vm);
bool npc_toggle_loop_sound(World& world, Object* pawn, int32_t sound_id, bool enable, float fade_time);

// Pawn ToggleSkeletalControl(ControlName, bSetActived) (export 18734), the
// reflected receiver of Sphinx action 28.
bool npc_toggle_skeletal_control(World& world, Object* pawn, const char* control, bool active);

// Sphinx action 38 receiver (SPEC-sphinx-chapter-actions, KillAttachedActor):
// delivers ordinary TakeDamage for the attached actor's current HP so cooked
// death state, notifications and effects run. Returns true when dispatched.
bool npc_kill_attached_actor(World& world, Object* pawn, int32_t actor_id);

// Sphinx action 39 receiver (retail 0x82ADC778). Bounds-checks ActorID; on
// activation uses the live actor or spawns the row's archetype at the pawn
// (host has no socket transform) and records host, slot and lock socket,
// marks it awake and writes HP and FullHP only for hp > 0. Deactivation
// clears awake on an existing actor and creates nothing. Either successful
// lane calls LockTargetsSet(LockOnSocketIndex, active). Returns the actor.
Object* npc_toggle_attached_actor(World& world, Object* pawn, int32_t actor_id, bool active, int32_t hp);

// Sphinx action 19 word repack (retail 0x82B22360) on retail-numbered 32-bit
// words: a clear master (node bit 31) clears pawn bits 30..26; otherwise node
// bits 29, 28, 27, 27, 25 go to pawn bits 30, 29, 28, 27, 26.
uint32_t no_damage_effect_word(uint32_t pawn_word, uint32_t node_word);

// Applies action 19 to the pawn's five bSkipEffectWhen*Damaged bools on the
// retail word layouts (Block flags at node bits 30..26, skip flags at pawn
// bits 30..26). The literal repack gives VorpalBlade's skip the HobbyHorse
// flag, HobbyHorse's the EyeStaff flag, EyeStaff's and TeapotCannon's the
// TeapotCannon flag, and leaves NPCProject's false (node bit 25 is unused).
void npc_set_no_damage_effect(World& world, Object* pawn, bool master, bool vorpal, bool hobby_horse,
                              bool eye_staff, bool teapot, bool npc_project);

enum class AttachedAnim { Played, NoActor, BadIndex, NoNode, Rejected };

// Sphinx action 41 receiver (retail 0x82B235F8): the live
// NPCAttachedActors[actor_id] actor plays AnimationParaConfigs[anim_index] on
// its cached AnimBlendNodes[BlendNodeIndex] through the configured-slot
// player with configtype -1. Never spawns and makes no visibility, HP or
// awake check. The caller advances the cursor whatever the result.
AttachedAnim npc_play_attached_anim(World& world, Object* pawn, int32_t actor_id, int32_t anim_index);

// Retail shield setters and queries operate on independent availability and
// active bits of the authored row, not on the pawn's aggregate state bit.
void npc_set_shield_active(World& world, Object* pawn, int32_t index, bool active);
bool npc_is_shield_active(World& world, Object* pawn, int32_t index);
bool npc_can_shield(World& world, Object* pawn);

void npc_destroy_attachment_component(World& world, Object* pawn, int32_t index);
bool npc_change_health_material(World& world, Object* pawn, Object* action);

// Opcode 31 mutates all matching live rows, without play or insertion.
void npc_set_damage_animation(World& world, Object* pawn, uint8_t strength, int32_t index,
                              Rot3 rotation, bool knockback, bool physical);

// Inclusive authored interval. Singleton and inverted intervals do not draw.
int32_t npc_random_range_socket(int32_t first, int32_t last, uint32_t (*draw)());

// Dispatch the supported native animation notifies for the live mesh owner.
bool npc_native_notify(World& world, Object* owner, Object* notify);

}  // namespace amr
