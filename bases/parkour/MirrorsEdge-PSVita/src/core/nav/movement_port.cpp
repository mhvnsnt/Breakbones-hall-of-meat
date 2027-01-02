#include "core/nav/movement_port.h"

#include <algorithm>
#include <cmath>

#include "core/world.h"

namespace amr::nav {
namespace {

double horizontal_distance(Vec3 a, Vec3 b) {
    b.z = a.z;
    return distance(a, b);
}

bool arrived(Vec3 a, Vec3 b, float radius) {
    return std::abs(double(a.z) - b.z) <= radius && horizontal_distance(a, b) <= radius;
}
} // namespace

void MovementPort::request_destination(std::weak_ptr<const Level> level, uint32_t graph, Vec3 from,
                                       Vec3 destination, MoveOptions options) {
    cancel();
    level_ = std::move(level);
    graph_ = graph;
    start_ = from;
    destination_ = destination;
    options_ = options;
    ticks_left_ = options.timeout_ticks;
    const auto active = level_.lock();
    if (!active || graph_ >= active->graphs.size() || !(options.speed > 0) ||
        !std::isfinite(options.speed) || !(options.arrival_radius >= 0) ||
        !std::isfinite(options.arrival_radius)) {
        status_ = MoveStatus::route_failure;
        return;
    }
    const Graph& g = active->graphs[graph_];
    if (g.mesh >= active->meshes.size()) {
        status_ = MoveStatus::route_failure;
        return;
    }
    const Mesh& mesh = active->meshes[g.mesh];
    const uint32_t source = nearest_reachable(g, mesh, from);
    const uint32_t goal = nearest_reachable(g, mesh, destination, Endpoint::goal);
    search_.begin(g, source, goal);
    status_ = search_.status() == SearchStatus::waiting ? MoveStatus::planning : MoveStatus::route_failure;
}

void MovementPort::request_distance(std::weak_ptr<const Level> level, uint32_t graph, Vec3 from,
                                    Vec3 target, float meters, float world_one_meter,
                                    MoveOptions options) {
    const double separation = horizontal_distance(from, target);
    const double radius = double(meters) * world_one_meter;
    if (!std::isfinite(radius) || !(meters >= 0) || !(world_one_meter > 0)) {
        cancel();
        status_ = MoveStatus::route_failure;
        return;
    }
    // Provisional PreAttackDist candidate along the planar approach direction.
    // Coincident XY has a deterministic +X fallback.
    const double x = separation > 0 ? (double(from.x) - target.x) / separation : 1;
    const double y = separation > 0 ? (double(from.y) - target.y) / separation : 0;
    request_destination(std::move(level), graph, from,
                        {float(target.x + x * radius), float(target.y + y * radius), target.z},
                        options);
}

MoveStep MovementPort::tick(Vec3 position, float dt, bool blocked, uint32_t expansion_budget) {
    auto stop = [&](MoveStatus result) {
        status_ = result;
        return MoveStep{status_, {}};
    };
    if (status_ != MoveStatus::planning && status_ != MoveStatus::moving) return stop(status_);
    const auto active = level_.lock();
    if (!active) return stop(MoveStatus::route_failure);
    if (arrived(position, destination_, options_.arrival_radius)) return stop(MoveStatus::arrived);
    if (blocked && options_.stop_on_collision) return stop(MoveStatus::collision_stop);
    if (!ticks_left_) return stop(MoveStatus::timeout);
    --ticks_left_;

    if (status_ == MoveStatus::planning) {
        const Graph& g = active->graphs[graph_];
        const Mesh& mesh = active->meshes[g.mesh];
        const auto result = search_.advance(g, &mesh, expansion_budget);
        if (result == SearchStatus::waiting) return stop(MoveStatus::planning);
        if (result != SearchStatus::found) return stop(MoveStatus::route_failure);

        std::vector<Vec3> path{start_};
        for (const uint32_t node : search_.path()) path.push_back(to_unreal(g.nodes[node]));
        path.push_back(destination_);
        route_ = shortcuts(mesh, path);
        waypoint_ = 1;
        status_ = MoveStatus::moving;
    }
    while (waypoint_ + 1 < route_.size() &&
           arrived(position, route_[waypoint_], options_.arrival_radius) &&
           can_go(active->meshes[active->graphs[graph_].mesh], position, route_[waypoint_ + 1]))
        ++waypoint_;

    const Vec3 goal = route_[waypoint_];
    const double length = horizontal_distance(goal, position);
    Vec3 velocity{};
    if (length > 0 && dt > 0) {
        const double scale = std::min(double(options_.speed) / length, 1.0 / dt);
        velocity = {float((double(goal.x) - position.x) * scale),
                    float((double(goal.y) - position.y) * scale), 0};
    }
    return {status_, velocity};
}

void MovementPort::cancel() {
    status_ = MoveStatus::idle;
    level_.reset();
    search_ = {};
    route_.clear();
}

void apply_pawn_velocity(World& world, Object* pawn, const MoveStep& step) {
    Vec3 velocity = world.get_vec(pawn, "Velocity");
    velocity.x = step.velocity.x;
    velocity.y = step.velocity.y;
    world.set_vec(pawn, "Velocity", velocity);
    Vec3 acceleration = world.get_vec(pawn, "Acceleration");
    acceleration.x = acceleration.y = 0;
    world.set_vec(pawn, "Acceleration", acceleration);
}

} // namespace amr::nav
