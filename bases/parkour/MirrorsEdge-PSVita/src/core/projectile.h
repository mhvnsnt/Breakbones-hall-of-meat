#pragma once

namespace amr {
class Vm;
class World;
struct Object;

void init_projectile_trace(Vm& vm, Object* trace, Object* weapon, Object* projectile, float max_distance);
void relocate_pepper_projectile(Vm& vm, Object* trace, Object* weapon, Object* projectile);
void tick_pepper_projectile(World& world, Object* projectile, float dt);
#ifdef AMR_FIGHT_DIAGNOSTICS
bool projectile_aim_trace();
#endif

}  // namespace amr
