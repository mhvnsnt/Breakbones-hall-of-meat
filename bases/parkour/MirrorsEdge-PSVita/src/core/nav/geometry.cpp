#include "core/nav/navigation.h"
#include "core/detmath.h"

#include <algorithm>
#include <cmath>

namespace amr::nav {
namespace {

double orient(Vec3 a, Vec3 b, Vec3 p) {
    return (double(b.x) - a.x) * (double(p.z) - a.z) -
           (double(b.z) - a.z) * (double(p.x) - a.x);
}

bool opposite(double a, double b) { return (a < 0 && b > 0) || (a > 0 && b < 0); }

bool on_edge(Segment edge, Vec3 p) {
    return p.x >= std::min(edge.a.x, edge.b.x) && p.x <= std::max(edge.a.x, edge.b.x) &&
           p.z >= std::min(edge.a.z, edge.b.z) && p.z <= std::max(edge.a.z, edge.b.z);
}

bool boundary(Segment edge, Vec3 p, bool& inside) {
    const double side = orient(edge.a, edge.b, p);
    if (side == 0 && on_edge(edge, p)) return true;
    if ((edge.a.z > p.z) != (edge.b.z > p.z) &&
        ((side > 0) == (edge.b.z > edge.a.z))) inside = !inside;
    return false;
}

// Cell floors can contain several contours (including holes). Treat portals
// as boundary segments when finding the containing floor.
bool contains(const Mesh& mesh, const Floor& f, Vec3 p) {
    if (!(p.y >= f.low && p.y <= f.high)) return false;
    bool inside = false;
    for (uint32_t i = f.obstacle_begin; i < f.obstacle_end; ++i)
        if (boundary(mesh.obstacles[i], p, inside)) return false;
    bool on_portal = false;
    for (uint32_t i = f.portal_begin; i < f.portal_end; ++i)
        on_portal |= boundary(mesh.portals[i].segment, p, inside);
    return inside || on_portal;
}

double time_on_segment(Vec3 a, Vec3 b, Vec3 p) {
    const double dx = double(b.x) - a.x, dz = double(b.z) - a.z;
    return std::abs(dx) >= std::abs(dz) ? (double(p.x) - a.x) / dx : (double(p.z) - a.z) / dz;
}

// Find the first intersection with a boundary after the floor entry. Portal
// endpoints count as wall contacts when they coincide with an obstacle.
double hit(Vec3 a, Vec3 b, Segment edge, double entry) {
    const double a_side = orient(edge.a, edge.b, a), b_side = orient(edge.a, edge.b, b);
    const double u = orient(a, b, edge.a), v = orient(a, b, edge.b);
    constexpr double miss = 2.0;
    if (a_side == 0 && b_side == 0 && u == 0 && v == 0) {
        const double x = time_on_segment(a, b, edge.a);
        const double y = time_on_segment(a, b, edge.b);
        const double t = std::max(std::min(x, y), entry);
        return std::min(std::max(x, y), 1.0) > entry && t <= 1 ? t : miss;
    }
    if (!opposite(u, v) && u != 0 && v != 0) return miss;
    if (a_side == b_side) {
        if (u != 0 || !on_edge({a, b}, edge.a)) return miss;
        const double t = time_on_segment(a, b, edge.a);
        return t > entry ? t : miss;
    }
    const double t = a_side / (a_side - b_side);
    return t > entry && t <= 1 ? t : miss;
}

bool walk(const Mesh& mesh, uint32_t current, Vec3 from, Vec3 to) {
    const bool vertical = from.x == to.x && from.z == to.z;
    if (vertical)
        return std::abs(double(to.y) - from.y) <= 128.0 && contains(mesh, mesh.floors[current], to);

    // Every successful crossing advances along the segment. Bound iterations
    // by the number of serialized portals, including possible floor re-entry.
    double entry = 0;
    for (size_t step = 0; step <= mesh.portals.size(); ++step) {
        const Floor& floor = mesh.floors[current];
        double wall = 2, next = 2;
        uint32_t destination = kInvalid;
        for (uint32_t i = floor.obstacle_begin; i < floor.obstacle_end; ++i)
            wall = std::min(wall, hit(from, to, mesh.obstacles[i], entry));
        for (uint32_t i = floor.portal_begin; i < floor.portal_end; ++i) {
            const Portal& portal = mesh.portals[i];
            const double t = hit(from, to, portal.segment, entry);
            if (t <= entry || t >= next) continue;
            next = t;
            destination = portal.floor;
        }
        if (wall <= 1 && wall <= next) return false;
        if (next >= 1) return contains(mesh, floor, to);

        const double altitude = from.y + (double(to.y) - from.y) * next;
        const Floor& adjacent = mesh.floors[destination];
        if (altitude < std::max(floor.low, adjacent.low) ||
            altitude > std::min(floor.high, adjacent.high)) return false;
        current = destination;
        // Reversed portal twins use the same XY geometry and intersection.
        // Allow minor rounding at the same seam without counting it again.
        entry = next + 1.e-10;
    }
    return false;
}

double squared_distance(Vec3 a, Vec3 b) {
    const double x = double(a.x) - b.x, y = double(a.y) - b.y, z = double(a.z) - b.z;
    return (x * x + y * y) + z * z;
}

} // namespace

bool crosses_obstacle(const Mesh& mesh, Vec3 a, Vec3 b) {
    const double height = (double(a.y) + b.y) * 0.5;
    for (const Floor& f : mesh.floors) {
        if (height < double(f.low) - 250.0 || height > double(f.high) + 250.0) continue;
        for (uint32_t i = f.obstacle_begin; i < f.obstacle_end; ++i) {
            const Segment s = mesh.obstacles[i];
            if (opposite(orient(s.a, s.b, a), orient(s.a, s.b, b)) &&
                opposite(orient(a, b, s.a), orient(a, b, s.b))) return true;
        }
    }
    return false;
}

bool can_go(const Mesh& mesh, Vec3 from, Vec3 to) {
    const Vec3 a = to_kynapse(from), b = to_kynapse(to);
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z) ||
        !std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.z)) return false;
    for (uint32_t i = 0; i < mesh.floors.size(); ++i)
        if (contains(mesh, mesh.floors[i], a) && walk(mesh, i, a, b)) return true;
    return false;
}

uint32_t nearest_reachable(const Graph& graph, const Mesh& mesh, Vec3 from, Endpoint endpoint) {
    const Vec3 origin = to_kynapse(from);
    double best = INFINITY;
    uint32_t node = kInvalid;
    for (uint32_t i = 0; i < graph.nodes.size(); ++i) {
        const double d = squared_distance(origin, graph.nodes[i]);
        if (d >= best) continue;
        const Vec3 node_position = to_unreal(graph.nodes[i]);
        const bool reachable = endpoint == Endpoint::start ? can_go(mesh, from, node_position) :
                                                            can_go(mesh, node_position, from);
        if (reachable) {
            best = d;
            node = i;
        }
    }
    return node;
}

double distance(Vec3 a, Vec3 b) { return detmath::sqrt(squared_distance(a, b)); }

std::vector<Vec3> shortcuts(const Mesh& mesh, const std::vector<Vec3>& route) {
    std::vector<Vec3> result;
    if (route.empty()) return result;
    result.push_back(route.front());
    for (size_t first = 0, last = route.size() - 1; first < last;) {
        size_t next = last;
        while (next > first + 1 && !can_go(mesh, route[first], route[next])) --next;
        result.push_back(route[next]);
        first = next;
    }
    return result;
}

} // namespace amr::nav
