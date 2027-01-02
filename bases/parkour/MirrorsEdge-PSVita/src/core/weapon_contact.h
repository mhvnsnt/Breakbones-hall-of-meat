#pragma once

#include <cstdint>
#include <vector>

#include "vm.h"

namespace amr {
struct Object;
class Vm;
class World;

struct MeleeBounds {
    Vec3 min{}, max{};
    bool valid = false;
    void include(Vec3 point);
};
bool melee_bounds_overlap(const MeleeBounds& a, const MeleeBounds& b);
MeleeBounds physics_asset_pose_bounds(World& world, Object* mesh, Object* asset);
Object* physics_asset_first_body_material(Object* asset);
bool weapon_melee_bounds(World& world, Object* mesh_owner, Object* mesh, Object* asset,
                         std::vector<MeleeBounds>& out, Object* attached_pawn = nullptr);

// The retail row result domain is shared by independent shield and body tests.
enum class ShieldTest : uint8_t { Overlap, Miss, Unavailable };
enum class MeleeLane : uint8_t { Neither, Shield, Body };
struct ShieldSelection {
    ShieldTest test = ShieldTest::Unavailable;
    int32_t row = -1;
    bool consider(ShieldTest next, int32_t index);
};
MeleeLane vorpal_primary_lane(ShieldTest shield, ShieldTest body);
bool vorpal_front_angles(Rot3 attacker, Rot3 facing, Rot3 reference, float yaw_degrees, float pitch_degrees,
                         float distance_squared);
bool vorpal_shield_fx(MeleeLane lane, uint8_t auxiliary, bool skip_bit, int32_t reaction_index);

// Returns true for the native melee notify class, which has no cooked Notify
// body to dispatch at the ordinary AnimNotify script entry point.
bool weapon_melee_notify(World& world, Object* pawn, Object* notify);
// AliceAnimNotify_ComboInputAcceptStart / ComboInputAcceptFinish /
// ComboBlendingStart (SPEC-W1-vorpal-combo-notifies): one event on the
// owner pawn's Weapon, or with bAffectDodge on its AlicePlayerController.
// Returns whether the notify was one of these.
bool alice_combo_notify(World& world, Object* owner, Object* notify);

// The prediction cone of TriggerMeleeAttackPrePawnAreaCollision / DeathCheck
// (SPEC-W1-vorpal-combo-notifies): 3D distance from the wielder, accepted
// below 0.0001 and rejected strictly above `max_distance`; the target
// vector's rotator minus the wielder's, normalised, needs |yaw| < angle.yaw
// and |pitch| < angle.pitch (exclusive; roll unused).
bool melee_prediction_cone(Vec3 wielder, Rot3 wielder_rotation, Vec3 target, float max_distance, Rot3 angle);
// TriggerMeleeAttackSlomo admission by SlomoTriggerCondition: 0 always, 1 on
// the area prediction, 2 on the WorldInfo death gate with a death
// prediction, a target and the secondary death bit clear; 3+ never.
bool melee_slomo_admitted(uint8_t condition, bool death_gate, bool area_success, bool death_success,
                          bool has_death_target, bool secondary_death);
// The three TriggerMeleeAttack* notifies on the live Alice weapon: area and
// death predictions write the weapon's PreCalc fields; an admitted slomo is
// recorded but not applied (no host game-speed controller). Returns whether
// the notify was one of these.
bool alice_melee_prediction_notify(World& world, Object* owner, Object* notify);
// AliceAnimNotify_AllowFacingTarget: copies the notify's flag to the Alice
// pawn's bAllowFacingTargetInSpeicalMove; no rotation happens here.
bool alice_allow_facing_notify(World& world, Object* owner, Object* notify);
void npc_projectile_prepare_knockback(World& world, Object* projectile, Object* target, Vec3 position);
// Exact authored AliceDummyWeapon branch for Alice's radius/slomo notifies.
Object* alice_dummy_notify_weapon(World& world, Object* pawn, Object* notify);
bool clone_radius_body_admitted(bool npc, bool clone, bool allow_clone, bool common_admission,
                                bool body_hit, bool shield_hit);
int32_t clone_radius_damage(float damage, float bonus, bool alice, bool decrease_hp_when_hit_alice);
void weapon_trigger_clone_radius(World& world, Object* weapon);
void weapon_begin_radius(World& world, Object* weapon);
void weapon_melee_tick(World& world, Object* weapon, float dt = 0.f);
void register_weapon_melee_natives(Vm& vm);
bool weapon_melee_damage(World& world, Object* weapon, Object* owner, Object* target,
                         bool npc_attack, int32_t* damage);
}  // namespace amr
