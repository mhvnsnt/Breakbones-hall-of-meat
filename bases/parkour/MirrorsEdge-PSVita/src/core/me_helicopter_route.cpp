// The way of the pursuit helicopter through the air nodes. Its script asks the common AController
// natives, and the PC gives a flying vehicle other rules there than a walking policeman: the nodes
// are cylinders in the air, the edge must hold a flyer, and the search has no detour costs.
#include "me_helicopter.h"
#include "me_navigation.h"

#include "actor_collision.h"
#include "departures.h"
#include "linker.h"
#include "me_trace.h"
#include "particle_source.h"
#include "ue_math.h"
#include "vm.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <queue>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace amr {
namespace {
constexpr int kBlocked = 10000000;
constexpr int kFly = 2;  // R_FLY of ReachSpec.reachFlags

Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(Vec3 v) { return std::sqrt(dot(v, v)); }
float planar_sq(Vec3 v) { return v.x * v.x + v.y * v.y; }
Vec3 unit(Vec3 v) {
    const float q = dot(v, v);
    return q > 1.e-8f ? Vec3{v.x / std::sqrt(q), v.y / std::sqrt(q), v.z / std::sqrt(q)} : Vec3{};
}

int number(Object* o, const char* field) { return apt::property(o, field).as<int32_t>(PropKind::Int); }
template<class T> void put(apt::Value field, T value) {
    static_assert(std::is_same_v<T, int32_t> || std::is_same_v<T, float>);
    constexpr auto kind = std::is_same_v<T, float> ? PropKind::Float : PropKind::Int;
    if (!field.data || field.property->pk != kind || field.property->elem_size != int(sizeof value))
        throw VmError{"invalid dynamic anchor field"};
    std::memcpy(const_cast<uint8_t*>(field.data), &value, sizeof value);
}
Object* start_of(Object* spec) { return apt::property(spec, "Start").object(); }
Object* end_of(Object* spec) { return apt::property(spec, "End").field("Nav").object(); }
bool is_node(Object* o) { return o && apt::is_a(o, "NavigationPoint"); }

struct Cylinder { float radius = 0.f, height = 0.f; };
Cylinder cylinder(World& w, Object* actor) {
    auto* c = w.get_object(actor, "CylinderComponent");
    return {w.get_float(c, "CollisionRadius"), w.get_float(c, "CollisionHeight")};
}

Object* spec_between(Object* from, Object* to) {
    if (!from || !to) return nullptr;
    const auto links = apt::property(from, "PathList");
    for (int i = 0, n = links.array().num; i < n; ++i)
        if (auto* spec = links.element(i).object(); spec && end_of(spec) == to) return spec;
    return nullptr;
}

ScriptArray& objects_of(World& w, Object* o, const char* field) {
    auto* p = w.prop_of(o, field);
    if (!p || p->pk != PropKind::Array || !prop_inner(p) || prop_inner(p)->pk != PropKind::Object)
        throw VmError{std::string("invalid ") + field};
    return *reinterpret_cast<ScriptArray*>(o->props + p->offset);
}
void add_object(World& w, Object* o, const char* field, Object* value) {
    auto& list = objects_of(w, o, field);
    const int at = list.num;
    array_resize(list, at + 1, sizeof(Object*));
    static_cast<Object**>(list.data)[at] = value;
    note_reference(o, value);
}
ScriptArray& route_of(World& w, Object* bot) { return objects_of(w, bot, "RouteCache"); }
void add_route(World& w, Object* bot, Object* node) { add_object(w, bot, "RouteCache", node); }

// ADynamicAnchor (00FB1EA0): a point on a path for one user, with a way to both ends.
Object* spawn_anchor(World& w, Object* bot, Object* spec, Vec3 at, Cylinder size) {
    auto* node = w.spawn(w.linker().find_class("Engine.DynamicAnchor"), nullptr, {}, at, {}, nullptr, nullptr);
    if (!node) return nullptr;
    auto *start = start_of(spec), *end = end_of(spec);
    w.set_object(node, "CurrentUser", bot);
    put(apt::property(node, "NetworkID"), number(start, "NetworkID"));
    for (auto* to : {start, end}) {
        auto* way = w.new_subobject(spec->cls, node);
        for (const char* field : {"reachFlags", "MaxLandingVelocity"}) put(apt::property(way, field), number(spec, field));
        for (const char* field : {"bAddToNavigationOctree", "bCanCutCorners", "bCheckForObstructions"})
            w.set_bool(way, field, false);
        w.set_object(way, "Start", node);
        const auto nav = apt::property(way, "End").field("Nav");
        if (!nav.data || nav.property->pk != PropKind::Object)
            throw VmError{"invalid dynamic anchor endpoint"};
        store_reference(way, int32_t(nav.data - way->props), to);
        put(apt::property(way, "Distance"), int32_t(length(minus(w.get_vec(to, "Location"), at))));
        put(apt::property(way, "CollisionRadius"), int32_t(size.radius));
        put(apt::property(way, "CollisionHeight"), int32_t(size.height));
        add_object(w, node, "PathList", way);
    }
    const auto limit = apt::property(node, "MaxPathSize");
    put(limit.field("Radius"), size.radius);
    put(limit.field("Height"), size.height);
    const auto a = cylinder(w, start), b = cylinder(w, end);
    auto* shape = w.get_object(node, "CylinderComponent");
    w.set_float(shape, "CollisionRadius", std::max(a.radius, b.radius));
    w.set_float(shape, "CollisionHeight", std::max(a.height, b.height));
    return node;
}

// The nodes and the specs that the aircraft can use.
struct Air {
    World& w;
    Object* bot;
    Object* pawn;
    Vec3 here;
    Cylinder size;

    Air(World& world, Object* controller, Object* aircraft)
        : w(world), bot(controller), pawn(aircraft), here(w.get_vec(aircraft, "Location")),
          size(cylinder(w, aircraft)) {}

    float now() const { return w.get_float(w.world_info(), "TimeSeconds"); }
    Vec3 at(Object* o) const { return w.get_vec(o, "Location"); }

    // UReachSpec::supports (00F2E610) for a flyer.
    bool holds(Object* spec) const {
        return number(spec, "CollisionRadius") >= int(size.radius) &&
               number(spec, "CollisionHeight") >= int(size.height) && !(number(spec, "reachFlags") & ~kFly) &&
               !apt::is_a(spec, "ProscribedReachSpec");
    }
    bool closed(Object* node) const {
        return w.get_bool(node, "bBlocked") || w.get_bool(node, "bBlockedForVehicles");
    }
    // The node costs of 00FB37D0: a node that is not meant for flyers is 4,000 units farther.
    int cost(Object* spec) const {
        auto* end = end_of(spec);
        if (closed(end)) return kBlocked;
        int node = number(end, "ExtraCost") + number(end, "TransientCost") + number(end, "FearCost");
        if (!w.get_bool(end, "bFlyingPreferred")) node += 4000;
        float total = float(node + number(spec, "Distance"));
        if (!w.get_bool(end, "bPreferredVehiclePath")) total *= w.get_float(pawn, "NonPreferredVehiclePathMultiplier");
        return std::clamp(int(total), 1, kBlocked);
    }

    // ANavigationPoint::GetDestination (00EAE440). The aircraft cuts the corner at a node: its
    // destination lies on the side where the next path leaves.
    Vec3 destination(Object* goal) const {
        return is_node(goal) ? me_corner_destination(w, bot, pawn, goal) : at(goal);
    }

    // AVolumePathNode::ReachedBy (00EAF5D0): inside the cylinder of the node, moved to `point`.
    bool inside(Object* node, Vec3 point) const {
        const auto volume = cylinder(w, node);
        const Vec3 d = minus(here, point);
        return std::fabs(d.z) <= volume.height && planar_sq(d) < volume.radius * volume.radius;
    }
    bool reached(Object* goal, Vec3 point) const {
        if (apt::is_a(goal, "VolumePathNode")) return inside(goal, point);
        const auto a = cylinder(w, goal);
        const Vec3 d = minus(here, point);
        const float reach = a.radius + size.radius + w.get_float(pawn, "DestinationOffset");
        return std::fabs(d.z) <= a.height + size.height && planar_sq(d) <= reach * reach;
    }

    // APawn::ValidAnchor (00FAEF10).
    Object* anchor() const {
        auto* node = w.get_object(pawn, "Anchor");
        if (!node || !w.is_live(node)) return nullptr;
        if (!w.get_bool(pawn, "bForceKeepAnchor")) {
            const auto limit = apt::property(node, "MaxPathSize");
            if (w.get_bool(node, "bBlocked") || limit.field("Radius").as<float>(PropKind::Float) < size.radius ||
                limit.field("Height").as<float>(PropKind::Float) < size.height || !reached(node, destination(node)))
                return nullptr;
        }
        w.set_float(pawn, "LastValidAnchorTime", now());
        w.set_object(pawn, "LastAnchor", node);
        return node;
    }

    bool clear(Vec3 to, Vec3 from) const {
        return !me_world_between(pawn, from, to, 0x2286);
    }
    // A free line to a near point. `known` skips the look from the eye (00F35BE0).
    bool near_and_clear(Vec3 to, bool known) const {
        if (planar_sq(minus(to, here)) > 1200.f * 1200.f) return false;
        Vec3 eye = here;
        eye.z += w.get_float(pawn, "BaseEyeHeight");
        return (known || clear(to, eye)) && clear(to, here);
    }

    // APawn::ActorReachable (00F35BE0).
    bool can_reach(Object* goal) const {
        const Vec3 to = at(goal);
        if (auto* node = anchor(); node && apt::is_a(node, "VolumePathNode")) {
            const auto volume = cylinder(w, node);
            const Vec3 d = minus(to, at(node));
            if (std::fabs(d.z) < volume.height && planar_sq(d) < volume.radius * volume.radius) return true;
        }
        if (is_node(goal)) {
            if (reached(goal, to)) {
                me_set_bot_anchor(w, pawn, goal);
                return true;
            }
            if (auto* node = anchor()) {
                auto* spec = spec_between(node, goal);
                return spec && !w.get_bool(goal, "bSpecialMove") && holds(spec) && cost(spec) < kBlocked;
            }
            if (closed(goal)) return false;
        }
        return near_and_clear(to, false);
    }

    // 00FA0820: a pawn at `here` is within the tube of a reach spec.
    bool in_tube(Object* spec) const {
        auto *start = start_of(spec), *end = end_of(spec);
        if (!start || !end) return false;
        const Vec3 a = at(start), b = at(end);
        const float radius = float(number(spec, "CollisionRadius")), height = float(number(spec, "CollisionHeight"));
        const float reach = radius + size.radius;
        if (here.x < std::min(a.x, b.x) - reach || here.x > std::max(a.x, b.x) + reach ||
            here.y < std::min(a.y, b.y) - reach || here.y > std::max(a.y, b.y) + reach) return false;
        const Vec3 dir = unit(minus(b, a));
        const float along = dot(minus(here, a), dir);
        const Vec3 on{a.x + dir.x * along, a.y + dir.y * along, a.z + dir.z * along};
        const float distance = std::max(float(number(spec, "Distance")), 1.f);
        const float first = cylinder(w, start).height, last = cylinder(w, end).height;
        const float half = first + (last - first) * along * along / (distance * distance);
        return on.z - half <= here.z + size.height && here.z - size.height <= on.z + 2.f * height - half &&
               planar_sq(minus(here, on)) <= reach * reach;
    }

    // The last search of 00FB2340 (00FB2EE8), for an aircraft between two far nodes: a new anchor on
    // a path beside it, or a far end in sight. The PC takes the first path of its octree, we take the nearest.
    Object* anchor_on_path() const {
        struct Beside { float distance; Object* spec; Vec3 on; };
        std::vector<Beside> paths;
        for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;
             node = w.get_object(node, "nextNavigationPoint")) {
            if (!w.get_bool(node, "bFlyingPreferred") || !w.is_live(node)) continue;
            const auto links = apt::property(node, "PathList");
            for (int i = 0, n = links.array().num; i < n; ++i) {
                auto* spec = links.element(i).object();
                auto* end = spec ? end_of(spec) : nullptr;
                if (!w.is_live(end) || w.get_bool(end, "bSpecialMove") || !holds(spec)) continue;
                const Vec3 a = at(node), b = at(end), dir = unit(minus(b, a));
                if (!(dot(minus(a, here), dir) < 0.f) || !(dot(minus(b, here), dir) > 0.f)) continue;
                // The octree keeps the box of the tube (00FA1520), and the search has a radius of 1,200.
                const float side = float(number(spec, "CollisionRadius")), tall = 2.f * number(spec, "CollisionHeight");
                const float low_a = a.z - cylinder(w, node).height, low_b = b.z - cylinder(w, end).height;
                const float x = std::fabs(dir.y) * side, y = std::fabs(dir.x) * side;
                const auto outside = [](float v, float low, float high) { return std::max({low - v, v - high, 0.f}); };
                const Vec3 out{outside(here.x, std::min(a.x, b.x) - x, std::max(a.x, b.x) + x),
                               outside(here.y, std::min(a.y, b.y) - y, std::max(a.y, b.y) + y),
                               outside(here.z, std::min(low_a, low_b), std::max(low_a, low_b) + tall)};
                if (dot(out, out) > 1200.f * 1200.f) continue;
                const float along = dot(minus(here, a), dir);
                const Vec3 on{a.x + dir.x * along, a.y + dir.y * along, a.z + dir.z * along};
                paths.push_back({length(minus(here, on)), spec, on});
            }
        }
        std::stable_sort(paths.begin(), paths.end(),
                         [](const Beside& a, const Beside& b) { return a.distance < b.distance; });
        for (const auto& path : paths) {
            if (near_and_clear(path.on, false)) {
                if (auto* node = spawn_anchor(w, bot, path.spec, path.on, size)) return node;
                continue;
            }
            for (auto* node : {start_of(path.spec), end_of(path.spec)})
                if (length(minus(at(node), here)) > 1200.f && clear(at(node), here) &&
                    apt::property(node, "PathList").array().num) return node;
        }
        return nullptr;
    }

    // 00FB2340. The node or the path around the aircraft, else the nearest node in sight.
    Object* find_anchor(float& distance) const {
        distance = 0.f;
        const bool slow = planar_sq(w.get_vec(pawn, "Velocity")) <= 310.f * 310.f;
        Object* best = nullptr;
        float closest = 1.e30f;
        for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;
             node = w.get_object(node, "nextNavigationPoint")) {
            // A walking path cannot hold a flyer, and its nodes are found by the second search.
            if (!w.get_bool(node, "bFlyingPreferred") || !w.is_live(node)) continue;
            const auto volume = cylinder(w, node);
            const Vec3 d = minus(here, at(node));
            if (slow && !closed(node) && !w.get_bool(node, "bDestinationOnly") &&
                std::fabs(d.x) <= volume.radius + size.radius && std::fabs(d.y) <= volume.radius + size.radius &&
                std::fabs(d.z) <= volume.height + size.height) return node;
            // Both ends of a tube must be near in height, so most paths stop here.
            const auto links = apt::property(node, "PathList");
            if (std::fabs(d.z) >= 60.f || closed(node) || !links.array().num) continue;
            const float gap = length(d);
            if (gap >= closest) continue;
            for (int i = 0, n = links.array().num; i < n; ++i) {
                auto* spec = links.element(i).object();
                if (!spec || !end_of(spec) || w.get_bool(end_of(spec), "bSpecialMove") ||
                    w.get_bool(end_of(spec), "bDestinationOnly") || !holds(spec) || !in_tube(spec) ||
                    !clear(at(node), here)) continue;
                best = node;
                closest = gap;
                break;
            }
        }
        if (!best) {
            best = me_nearby_node(w, pawn, here, true);
            if (!best) best = anchor_on_path();
            if (best) closest = length(minus(here, at(best)));
        }
        if (best) distance = closest;
        return best;
    }

    // 00FB1940. `path` runs from the anchor to the goal.
    void set_route(const std::vector<Object*>& path, float from_anchor, float weight) {
        size_t first = 0;
        if (from_anchor <= 0.f) {
            first = path.size() > 1 ? 1 : 0;
        } else if (path.size() > 1) {
            // The octree holds one spec of a pair: the one of the node that comes first in the list.
            std::unordered_map<Object*, int> order;
            int index = 0;
            for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;
                 node = w.get_object(node, "nextNavigationPoint"), ++index)
                if (w.get_bool(node, "bFlyingPreferred")) order[node] = index;
            for (size_t i = 1; i < path.size() && !first; ++i) {
                for (const auto& [node, place] : order) {
                    auto* spec = spec_between(node, path[i]);
                    if (!spec || (spec_between(path[i], node) && place > order[path[i]]) || !in_tube(spec)) continue;
                    first = i;
                    break;
                }
            }
            if (!first) {
                auto* next = path[1];
                const float near = std::max(900.f, apt::is_a(next, "VolumePathNode") ? cylinder(w, next).radius : 0.f);
                const float gap = length(minus(here, at(next)));
                if (gap < near && gap < length(minus(at(path[0]), at(next))) && near_and_clear(at(next), true))
                    first = 1;
            }
        }
        w.set_object(bot, "RouteGoal", path.back());
        w.set_float(bot, "RouteDist", weight);
        for (; first < path.size(); ++first) add_route(w, bot, path[first]);
        const auto route = apt::property(bot, "RouteCache");
        auto* spec = route.array().num > 1 ? spec_between(route.element(0).object(), route.element(1).object()) : nullptr;
        w.set_float(pawn, "NextPathRadius", spec ? float(number(spec, "CollisionRadius")) : 0.f);
    }

    // 00FB37D0 and 00FB0B30.
    Object* find_path(Object* goal) {
        w.set_bool(bot, "bPreparingMove", false);
        w.set_float(bot, "LastRouteFind", now());
        array_resize(route_of(w, bot), 0, sizeof(Object*));
        w.set_object(bot, "RouteGoal", nullptr);
        w.set_float(bot, "RouteDist", 0.f);
        w.set_float(pawn, "NextPathRadius", 0.f);
        if (w.get_float(pawn, "FindAnchorFailedTime") == now()) return nullptr;
        const Vec3 to = destination(goal);
        auto* end = is_node(goal) ? goal : w.get_object(goal, "Anchor");
        float from_anchor = 0.f;
        auto* start = anchor();
        if (!start) {
            me_set_bot_anchor(w, pawn, nullptr);
            start = find_anchor(from_anchor);
            if (!start) {
                w.set_float(pawn, "FindAnchorFailedTime", now());
                return nullptr;
            }
            me_set_bot_anchor(w, pawn, start);
        }
        if (!end || !w.is_live(end)) end = me_nearby_node(w, pawn, to, false);
        if (!end) return nullptr;
        if (end == start) {
            const Vec3 a = unit(minus(to, at(start))), b = unit(minus(here, at(start)));
            if (length(w.get_vec(pawn, "Velocity")) > 350.f || (!reached(goal, at(start)) && dot(a, b) <= .9f))
                add_route(w, bot, start);
            if (is_node(goal)) add_route(w, bot, goal);
            return first();
        }
        const int a = number(start, "NetworkID"), b = number(end, "NetworkID");
        if (a != b && a != -1 && b != -1) return nullptr;

        struct Open {
            int weight, ordinal;
            Object* node;
            bool operator<(const Open& o) const { return weight == o.weight ? ordinal > o.ordinal : weight > o.weight; }
        };
        struct Seen { int weight; Object* previous; bool done; };
        std::unordered_map<Object*, Seen> seen;
        std::priority_queue<Open> open;
        int ordinal = 0;
        const int base = int(std::lround(from_anchor));
        seen[start] = {base, nullptr, false};
        open.push({base, ordinal++, start});
        while (!open.empty()) {
            const auto top = open.top();
            open.pop();
            auto& row = seen[top.node];
            if (row.done) continue;
            row.done = true;
            if (top.node == end) break;
            const auto links = apt::property(top.node, "PathList");
            for (int i = 0, n = links.array().num; i < n; ++i) {
                auto* spec = links.element(i).object();
                auto* next = spec ? end_of(spec) : nullptr;
                if (!next || !holds(spec)) continue;
                const int step = cost(spec);
                if (step >= kBlocked) continue;
                const int weight = top.weight + step;
                const auto [old, added] = seen.try_emplace(next, Seen{weight, top.node, false});
                if (!added) {
                    if (old->second.done || weight >= old->second.weight) continue;
                    old->second = {weight, top.node, false};
                }
                open.push({weight, ordinal++, next});
            }
        }
        const auto found = seen.find(end);
        if (found == seen.end()) return nullptr;
        std::vector<Object*> path;
        for (auto* node = end; node; node = seen[node].previous) path.push_back(node);
        std::reverse(path.begin(), path.end());
        set_route(path, from_anchor, float(found->second.weight) + (is_node(goal) ? 0.f : length(minus(at(end), to))));
        return first();
    }
    Object* first() const {
        const auto route = apt::property(bot, "RouteCache");
        return route.array().num ? route.element(0).object() : nullptr;
    }

    // UReachSpec::IsOnPath (00FA0C30).
    bool on_path(Object* spec) const {
        const Vec3 a = at(start_of(spec)), b = at(end_of(spec)), dir = unit(minus(b, a));
        if (!(dot(minus(a, here), dir) < 0.f) || !(dot(minus(b, here), dir) > 0.f)) return false;
        const float along = dot(minus(here, a), dir);
        const Vec3 off = minus(here, {a.x + dir.x * along, a.y + dir.y * along, a.z + dir.z * along});
        const float reach = float(number(spec, "CollisionRadius")) + size.radius;
        return dot(off, off) <= reach * reach;
    }

    // ATdVehicle_Helicopter::moveToward (0122F8A0). It never steers. It moves the wanted position
    // along the path and drops a node of the route when the aircraft comes near.
    bool aim_along(Object* goal) {
        const Vec3 to = at(goal);
        // Lengths in 64 bits, as on the PC.
        const auto far = [](Vec3 a, Vec3 b) {
            const double x = double(a.x) - b.x, y = double(a.y) - b.y, z = double(a.z) - b.z;
            return std::sqrt((x*x + y*y) + z*z);
        };
        const float reach = std::max(700.f, float(far(w.get_vec(pawn, "Velocity"), {}) * 1.5));
        const double gap = far(here, to);
        if (w.get_object(bot, "ScriptedMoveTarget") == goal) {
            w.set_vec(pawn, "WantedPosition", to);
            return gap < reach;
        }
        auto* node = w.get_object(pawn, "Anchor");
        bool skip = gap < reach;
        if (!skip) {
            Vec3 wanted = to;
            if (node) {
                const Vec3 from = at(node);
                Vec3 dir = minus(to, from);
                const float len = float(far(to, from));
                if (const float scale = 1.f / len; len > 1.f) dir = {dir.x * scale, dir.y * scale, dir.z * scale};
                const Vec3 past = minus(here, from);
                const float along = ((past.z*dir.z + past.y*dir.y) + past.x*dir.x) + reach;
                skip = along > len;
                wanted = {from.x + dir.x * along, from.y + dir.y * along, from.z + dir.z * along};
            }
            if (!skip) w.set_vec(pawn, "WantedPosition", wanted);
        }
        if (skip) w.event(bot, "SkipPathNode");
        return skip;
    }
};

// 00FA8370. The aircraft flies in its own tick, so a poll only moves the wanted position.
bool poll_flight(World& w, Object* bot) {
    auto *pawn = w.get_object(bot, "Pawn"), *goal = w.get_object(bot, "MoveTarget");
    if (!w.is_live(pawn) || !w.is_live(goal) || w.get_float(bot, "MoveTimer") < 0.f) return true;
    if (w.get_bool(bot, "bPreparingMove")) return false;
    return Air(w, bot, pawn).aim_along(goal) || !w.get_object(bot, "MoveTarget");
}
}  // namespace

bool me_is_helicopter(World& w, Object* pawn) {
    auto* cls = w.vm().me_state ? w.linker().find_class("TdGame.TdVehicle_Helicopter") : nullptr;
    return cls && pawn && pawn->is_a(cls);
}

bool me_helicopter_reached(World& w, Object* pawn, Object* goal) {
    auto* bot = w.get_object(pawn, "Controller");
    if (!w.is_live(goal) || !w.is_live(bot)) return false;
    const Air air(w, bot, pawn);
    return air.reached(goal, air.destination(goal));
}

bool me_helicopter_can_reach(World& w, Object* pawn, Object* goal) {
    return Air(w, w.get_object(pawn, "Controller"), pawn).can_reach(goal);
}

Object* me_helicopter_find_path(World& w, Object* pawn, Object* goal) {
    return Air(w, w.get_object(pawn, "Controller"), pawn).find_path(goal);
}

// ADynamicAnchor::TickSpecial (00FB1DA0). The anchor goes when nobody stands on it or flies from it.
void me_tick_dynamic_anchor(World& w, Object* node) {
    const auto uses = [&](Object* bot) {
        auto* pawn = w.is_live(bot) ? w.get_object(bot, "Pawn") : nullptr;
        if (!pawn) return false;
        if (w.get_object(pawn, "Anchor") == node || w.get_object(bot, "MoveTarget") == node) return true;
        auto* path = w.get_object(bot, "CurrentPath");
        return path && start_of(path) == node;
    };
    if (uses(w.get_object(node, "CurrentUser"))) return;
    for (auto* bot : w.controller_list())
        if (uses(bot)) return w.set_object(node, "CurrentUser", bot);
    w.destroy(node);
}

// 00F2EE30 and AVehicle 01024020: twice the time at 60% of the ground speed, and time to turn.
float me_helicopter_move_time(World& w, Object* pawn, Vec3 way) {
    const float speed = w.get_float(pawn, "DesiredSpeed") * w.get_float(pawn, "GroundSpeed");
    const float away = float(std::sqrt(double(way.x) * way.x + double(way.y) * way.y + double(way.z) * way.z));
    const float timer = (speed > 0.f ? away * 2.f / (speed * .6f) + .5f : .5f) + 2.f;
    float nose[3];
    const auto turn = w.get_rot(pawn, "Rotation");
    rot_to_vector(turn.pitch, turn.yaw, nose);
    return way.x * nose[0] + way.y * nose[1] + way.z * nose[2] < 0.f ? timer + w.get_float(pawn, "TurnTime") : timer;
}

// AController::execMoveToward (00FA7B00) for the aircraft.
void me_helicopter_move_toward(Vm& vm, Object* bot, Object* pawn, Object* goal, Object* focus, float offset) {
    auto& w = *vm.world;
    Air air(w, bot, pawn);
    w.set_bool(pawn, "bReducedSpeed", false);
    w.set_float(pawn, "DesiredSpeed", w.get_float(pawn, "MaxDesiredSpeed"));
    w.set_object(bot, "MoveTarget", goal);
    if (!w.get_bool(bot, "bIgnoreMovementFocus")) w.set_object(bot, "Focus", focus ? focus : goal);
    w.set_float(bot, "MoveTimer", apt::is_a(goal, "Pawn") ? 1.2f : me_helicopter_move_time(w, pawn, minus(air.at(goal), air.here)));
    const Vec3 to = air.destination(goal);
    w.set_vec(bot, "Destination", to);
    w.set_vec(bot, "AdjustLoc", to);
    w.set_bool(bot, "bAdjusting", false);
    w.set_bool(bot, "bAdvancedTactics", false);
    w.set_float(pawn, "DestinationOffset", offset);
    w.set_float(pawn, "NextPathRadius", 0.f);

    auto* node = w.get_object(pawn, "Anchor");
    auto* path = is_node(goal) ? spec_between(node, goal) : nullptr;
    if (path && !air.anchor() && !air.on_path(path)) path = nullptr;
    w.set_object(bot, "CurrentPath", path);
    Object* next = nullptr;
    if (path) {
        const Vec3 dir = unit(minus(air.at(goal), air.at(node)));
        w.set_vec(bot, "CurrentPathDir", dir);
        const auto route = apt::property(bot, "RouteCache");
        if (w.get_object(bot, "RouteGoal") && w.get_object(bot, "RouteGoal") != goal)
            for (int i = 0, n = route.array().num - 1; i < n && !next; ++i)
                if (route.element(i).object() == goal) next = spec_between(goal, route.element(i + 1).object());
    }
    w.set_object(bot, "NextRoutePath", next);

    auto& sf = vm.state_of(bot);
    sf.latent_id = 503;
    sf.latent = [&w, bot](float) { return poll_flight(w, bot); };
    if (!w.get_bool(bot, "bPreparingMove")) air.aim_along(goal);
}
}  // namespace amr
