#pragma once
#include "collision.h"

namespace amr {

class CollisionWorld;

// UWorld::FindSpot (GOG 0x00c14ea0): a free place for a box of the size `extent` near `at`, which it moves. false: there is
// none, and `at` is where the search stopped. `pulled_back`: a contact lies before the surface, as in Mirror's Edge.
bool find_spot(CollisionWorld& world, const Vec3& extent, bool complex, const CollisionActorFilter* filter, bool pulled_back, Vec3* at);

}  // namespace amr
