#pragma once

#include "vm.h"

namespace amr {
class World;
struct Object;
struct MeleeBounds;

struct NpcProjectileTraceInit {
    Vec3 destination;
    Vec3 velocity;
    Vec3 acceleration;
    float flight_time;
    float life_span;
};

// CurveToDestNoXY base finalization from the accepted world position.
NpcProjectileTraceInit npc_projectile_trace_init(Vec3 position, Vec3 velocity, Vec3 destination,
                                                 float speed, float max_distance, bool accelerate);
NpcProjectileTraceInit npc_projectile_rebound(Vec3 position, Vec3 destination, float speed,
                                             float max_range, bool always_max);
enum class ProjectileShieldLane { None, Body, Shield, Return, AbandonReturn };
ProjectileShieldLane npc_projectile_shield_lane(uint8_t shield, bool body_hit, bool return_eligible, bool source_live);
bool npc_rebound_target_admitted(bool hit_npc, bool npc, bool original, bool common_admission);
float npc_projectile_flight_time(float previous, float dt);
bool npc_projectile_direct_overlap(Vec3 last, Vec3 current, const MeleeBounds& target);
bool npc_projectile_class_admitted(bool instigator, bool hit_npc, bool npc, bool player);
int32_t npc_projectile_direct_damage(float ordinary, int32_t npc_override, bool npc);
void register_npc_projectile_natives(Vm& vm);
void reset_npc_projectile(Vm& vm, Frame& frame, Object* weapon, Object* projectile);
void tick_npc_projectile(World& world, Object* projectile, float dt);
void tick_alice_projectile(World& world, Object* projectile, float dt);
void alice_projectile_aim_switch_contacts(World& world, Object* projectile);
}  // namespace amr
