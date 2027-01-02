#pragma once

#include "world.h"

namespace amr {
class Vm;

// ATdAIController::GetCombatDistance (0x011e7e60).
float me_bot_combat_distance(World& w, Object* controller);

// ACoverLink. `slot` out of range gives the place of the link, as on the PC.
Vec3 me_cover_slot_location(World& w, Object* link, int slot, bool use_offset = false);
Rot3 me_cover_slot_rotation(World& w, Object* link, int slot, bool use_offset = false);
bool me_cover_claim_valid(World& w, Object* link, Object* controller, int slot);

// UTdCover, one object for each policeman.
bool me_cover_valid(World& w, Object* cover, Object* link, int slot, bool fire);
int me_cover_quality(World& w, Object* cover, Object* link, int slot);
Object* me_closest_cover(World& w, Object* cover, int& slot);

// How often a place was looked for, and how many slots that looked at.
struct CoverCount { uint64_t searches = 0, slots = 0, qualities = 0; };
extern CoverCount me_cover_count;

void register_me_cover_natives(Vm& vm);
}  // namespace amr
