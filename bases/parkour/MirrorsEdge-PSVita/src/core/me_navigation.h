#pragma once

#include "me_nav_octree.h"

#include <cstdint>
#include <unordered_set>
#include <vector>

namespace amr {
// Boot experiment. Keep the unbound search and independent mover sweeps.
inline bool me_path_slow = false;
// A/B control: the walk in thought of a policeman stops at the bare contact, as before docs/engine/rule-guard-walk-contact.md.
// walk_contact_off.flag, ME_WALK_CONTACT_OFF
extern bool walk_contact_off;
// A/B control: a guard who asks the same walk twice in one condition sweeps it twice, see docs/engine/perf-walk-asked-twice.md.
// walk_twice_slow.flag, ME_WALK_TWICE_SLOW
extern bool walk_twice_slow;
extern uint64_t walk_sweeps_kept;  // test hook: the sweeps that were not made a second time
extern bool travel_slow;
// Boot experiment. Test every field of a search on each access, look at every
// mover on each of its rays and cast the ray of a way again.
extern bool search_slow;
extern bool sight_points_slow;
// Trial of its cost. The node of a place is the nearest one in sight, as before the walks of the PC.
extern bool node_walk_off;
class World;
class Vm;
class ObjectSet;
struct Object;
struct Class;
struct Vec3;
struct RouteRays;

// Is the world between two points, for the questions that asked for the nearest hit until 9f229c7f (sight_points_slow).
bool me_world_between(Object* source, Vec3 from, Vec3 to, uint32_t flags);

// Test hook: the paths that lead to another level's node, and how often their fields were searched by name.
struct CrossingCount { uint64_t paths = 0, searches = 0; };
extern CrossingCount me_crossings;

// ULevel navigation lists share the nextNavigationPoint field with the
// active world. Only splice at load boundaries, while the level is live.
void me_link_navigation(World& w, Object* level, const std::vector<Object*>& actors);
void me_unlink_navigation(World& w, const ObjectSet& removed);

void me_set_bot_anchor(World& w, Object* pawn, Object* node);
void me_find_bot_anchor(World& w, Object* controller);
bool me_can_be_anchor(World& w, Object* controller, Object* node);
bool me_place_taken(World& w, Object* controller, Vec3 place);
Object* me_nearest_anchor(World& w, Object* controller);
// `goal`: who stands at the point, when it is the end of a route.
Object* me_nearby_node(World& w, Object* pawn, Vec3 point, bool start, float* away = nullptr,
                       RouteRays* rays = nullptr, Object* goal = nullptr);
// USeqAct_CrowdSpawner, 0x00fbd450: the path nearest to `at` that leaves a node of this class.
// `near` keeps the links around one person from one tick to the next. The answer is the same without it.
struct CrowdLinks {
    uint64_t octree = 0;  // its revision
    Class* node_class = nullptr;
    Vec3 at{};
    float reach = 0.f;
    struct Link {
        NavOctree::Box box;
        Object *node, *path, *from, *to;
        int32_t from_at, to_at;  // where their locations are in their properties
    };
    std::vector<Link> links;  // in the order of the octree
};
Object* me_crowd_path(World& w, Vec3 at, float distance, Class* node_class, CrowdLinks* near = nullptr);
bool me_crowd_path_ends(World& w, Object* path, Vec3& start, Vec3& end);
// AController::LineOfSightTo from the eyes of his pawn.
bool me_controller_sees(World& w, Object* bot, Object* other);
// ANavigationPoint::IsUsableAnchorFor and its overrides.
bool me_usable_anchor(World& w, Object* pawn, Object* node);
Object* me_node_on_link(World& w, Object* pawn, const std::vector<Object*>& route);
bool me_bot_clear_way(World& w, Object* pawn, Vec3 to, RouteRays* rays = nullptr);
// The same from another place than his own.
bool me_bot_clear_way_from(World& w, Object* pawn, Vec3 from, Vec3 to, RouteRays* rays = nullptr);
bool me_inside_path_limits(World& w, Object* limits, Vec3 pos);
void register_me_path_natives(Vm& vm);
void me_start_move_toward(Vm& vm, Object* controller, Object* pawn, Object* goal,
                          Object* focus, float offset, bool strafe);
// The velocity of a guard who runs to the end of a roof or to a node of a move. `now` is WorldInfo.TimeSeconds.
Vec3 me_runner_velocity(World& w, Object* pawn, Vec3 velocity, float now, float gravity);
// One tick of a start (42, 43) or a stop (41), before the physics.
void me_tick_bot_gait(World& w, Object* pawn, Object* move, float dt);
// ANavigationPoint::GetDestination (00EAE440) of a node: the side of it where the next link of his route leaves.
Vec3 me_corner_destination(World& w, Object* bot, Object* pawn, Object* node);
// `where`: the place at the actor that he goes to, its location without it.
bool me_bot_reached_destination(World& w, Object* pawn, Object* actor, const Vec3* where = nullptr);
// The same two questions for a policeman who would stand at `at`.
bool me_bot_reached(World& w, Object* pawn, Vec3 at, Vec3 point, Object* goal);
bool me_bot_anchor_valid(World& w, Object* pawn, Vec3 at);
bool me_bot_point_reachable(World& w, Object* controller, Vec3 destination);
bool me_bot_actor_reachable(World& w, Object* pawn, Object* goal);
void me_update_shield_node(World& w, Object* manager, Object* team);
// The cost of the link from his anchor to the goal is that of a closed one.
bool me_link_closed(World& w, Object* pawn, Object* spec, Object* goal);
}  // namespace amr
