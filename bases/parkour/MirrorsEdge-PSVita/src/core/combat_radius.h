#pragma once

#include <optional>

#include "weapon_contact.h"

namespace amr {
class World;

struct CombatSphere { Vec3 center; float radius; };
struct RadiusRay { Vec3 start, end; uint32_t flags; };
struct WeaponRadiusTick { bool query; float left; bool reset; };
enum class ProjectilePass { None, Range, RangeOnce, Radius };
struct ProjectileRadiusTick { ProjectilePass pass; bool continuation; float left; };
struct ProjectileExplosion { bool continuation; float left; };

RadiusRay radius_surface_ray(Vec3 saved_origin);
inline bool radius_surface_effect_admitted(bool actor, bool material) { return actor && material; }
WeaponRadiusTick weapon_radius_tick_plan(float left, float dt);
ProjectileRadiusTick projectile_radius_tick_plan(bool instigator, bool exploding, bool continuation,
                                                 float left, float dt);
ProjectileExplosion projectile_explosion_plan(bool ordinary_wall, bool pepper, bool target_pawn,
                                              bool no_radius_on_pawn, float time);
CombatSphere projectile_query_sphere(bool area, Vec3 last, Vec3 current, float check, float radius);
bool combat_sphere_overlaps(CombatSphere sphere, const MeleeBounds& bounds);
bool combat_tracker_admits(std::optional<int32_t> remaining, float cooldown);
bool weapon_radius_target_admitted(bool valid, bool owner, bool npc, bool player, bool allow_npc,
                                    std::optional<int32_t> melee_remaining, std::optional<int32_t> radius_remaining,
                                    float cooldown, bool z_check, float delta_z, float extent_z, float tolerance);
int32_t radius_damage_packet(float ordinary, int32_t npc_override, bool npc);
bool projectile_contact_admitted(bool valid, bool ignored, bool owner, bool npc, bool player,
                                 bool allow_npc, bool tracker_admits, bool overlap);
Vec3 combat_safe_normal(Vec3 v);
float combat_bottom_height(float pawn_z, std::optional<float> cylinder_z, float height);

// Use the live component transform (cylinders aren't attached to skeletal sockets).
Vec3 collision_component_origin(World& world, Object* actor, Object* component);
bool combat_pawn_geometry(World& world, Object* pawn, uint8_t mode, std::vector<MeleeBounds>& out);
}
