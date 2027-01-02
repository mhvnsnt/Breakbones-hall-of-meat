#pragma once

#include "core/nav/navigation.h"

namespace amr {
class World;

namespace nav {

enum class MoveStatus { idle, planning, moving, arrived, timeout, collision_stop, route_failure };
struct MoveOptions {
    float speed = 400;                      // UE units per second
    float arrival_radius = 25;              // UE units, horizontal and vertical
    uint32_t timeout_ticks = 150;           // Counts planning ticks as well
    bool stop_on_collision = true;
};
struct MoveStep {
    MoveStatus status;
    Vec3 velocity;                          // Desired horizontal pawn velocity
};

// One per Sphinx movement agent. A new request replaces the previous one.
// The caller owns target refresh, facing intent and the collision-stop input.
class MovementPort {
public:
    void request_destination(std::weak_ptr<const Level> level, uint32_t graph, Vec3 from,
                             Vec3 destination, MoveOptions options);
    void request_distance(std::weak_ptr<const Level> level, uint32_t graph, Vec3 from,
                          Vec3 target, float meters, float world_one_meter, MoveOptions options);
    MoveStep tick(Vec3 position, float dt, bool blocked, uint32_t expansion_budget);
    void cancel();

    MoveStatus status() const { return status_; }
    const AStar& search() const { return search_; }
    const std::vector<Vec3>& route() const { return route_; }

private:
    MoveStatus status_ = MoveStatus::idle;
    MoveOptions options_;
    std::weak_ptr<const Level> level_;
    uint32_t graph_ = kInvalid, ticks_left_ = 0;
    Vec3 start_{}, destination_{};
    size_t waypoint_ = 0;
    AStar search_;
    std::vector<Vec3> route_;
};

// Provisional actuation. Existing pawn physics integrates and sweeps it.
void apply_pawn_velocity(World& world, Object* pawn, const MoveStep& step);

} // namespace nav
} // namespace amr
