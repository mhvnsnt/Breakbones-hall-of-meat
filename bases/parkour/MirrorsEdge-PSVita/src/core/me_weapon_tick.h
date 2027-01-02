#pragma once

namespace amr {

class World;
struct Object;

// ATdWeapon::TickSpecial 0x0120c990: the red of a gun fades, and the bullets that hit a wall arrive.
void me_tick_weapon(World& w, Object* weapon, float dt);
// ATdWeapon::LOINotify 0x0120c630: the gun turns red, the signal to disarm its owner, or back.
void me_weapon_loi_notify(World& w, Object* weapon, bool on);
// How red the mesh of the weapon is drawn, 0 to 1: LOI_Strength of its materials on the PC.
float me_weapon_red(World& w, Object* weapon);

}  // namespace amr
