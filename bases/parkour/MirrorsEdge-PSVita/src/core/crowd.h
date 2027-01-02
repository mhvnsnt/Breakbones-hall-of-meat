#pragma once

#include "vm.h"

namespace amr {
class World;
struct Object;

// A quality setting: without it no spawner makes people, and they take no memory.
// Read at the start: ME_CROWD=1 on the host, crowd.flag on the console. The unit tests set it.
extern bool crowd_on;
// For a trial: they walk, and nothing of the drawing is loaded or runs. ME_CROWD_WALK_ONLY=1, crowd_walk_only.flag.
extern bool crowd_walk_only;
inline bool crowd_drawn() { return crowd_on && !crowd_walk_only; }
// The walk as the PC does it: who is near and which path is the nearest are asked anew each time, and everybody makes a
// step in each tick, seen or not. ME_CROWD_SLOW=1, crowd_slow.flag.
extern bool crowd_slow;
// Asks both ways and counts. The unit tests set it.
struct CrowdCheck { bool on = false; uint64_t asked = 0, different = 0; };
extern CrowdCheck crowd_check;

// The path that a member of the crowd follows: from the node `start` to the node `end`.
// 0x00fbc500: the nearest point to `at` on it.
Vec3 crowd_point(Vec3 at, Vec3 start, Vec3 end);
// 0x00fbc610: true when he is farther than `distance`, with the way back to it; false on it, with its direction.
bool crowd_off_path(Vec3 at, Vec3 start, Vec3 end, float distance, Vec3& way);

// ACrowdAgent::performPhysics (0x00fc0240): one step of a pedestrian.
void me_tick_crowd_agent(World& w, Object* agent, float dt);

// Everybody there is, for the picture.
struct CrowdPerson {
    Object *agent, *component, *mesh, *clothes;  // the clothes are the first material of the component
    Vec3 at;
};
void me_crowd_people(World& w, std::vector<CrowdPerson>& out);
// He is in the picture. His animation runs for a second more, as on the PC.
void me_crowd_seen(World& w, Object* agent);
}
