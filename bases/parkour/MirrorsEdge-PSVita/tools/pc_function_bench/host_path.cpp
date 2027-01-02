// The cost of a link for a guard. The file is included, and not only linked, to reach its local functions: the library's
// copy is then never taken.
#include "core/actor_collision.h"
#include "core/me_navigation.h"
#include "core/me_trace.h"
#include "contacts.h"
#include "terrain.h"

// The floor under him is answered by the case.
namespace amr::me_trace {
template<class... Rest>
bool given_floor(World&, Object*, Vec3 from, Vec3 to, Vec3 size, uint32_t flags, SweepHit& hit, bool simple = true,
                 bool component = true, Rest&&...) {
    if (pcbench::Ground::here()) {
        const bool found = pcbench::Ground::sweep(from, to, size, hit);
        if (found && component) component_contact(hit, from, to, size);
        return found;
    }
    auto& b = *pcbench::current;
    const float at[] = {from.x, from.y, from.z, to.x, to.y, to.z, size.x, size.y, size.z};
    for (int k = 0; k < 9; ++k) b.number("ray+" + std::to_string(4 * k)) = at[k];
    b.loose("flags") = flags;
    hit.normal.z = b.loose("wall") ? b.number("slope") : 0.f;
    hit.location.z = b.number("floor");
    if (b.loose("wall") && b.loose("floor") & 1) {  // a mesh: the rule of `slope_ray` in cases.py
        const uint32_t half = 0x3F000001;
        std::memcpy(&hit.time, &half, sizeof half);
        amr::LineTraceQuery query;
        query.simple_box = simple && !(flags & 0x20100u);
        query.simple_line = component && !(flags & 0x20100u);
        pcbench::bare_contact(hit, size, &query);
        if (component) component_contact(hit, from, to, size);
    }
    return b.loose("wall") != 0;
}
}
#include "core/me_navigation.h"
#include "host.h"
// What the rules of a route ask of the map. Three kinds of cases answer it themselves: the search of a whole route (bot_path),
// the nodes that he lets go ("anchored" is the record), and the route that a search leaves ("ways" is the rule of the clear ways).
namespace amr {
Object* noted_nearby(World& w, Object* pawn, Vec3 point, bool start, float* away = nullptr, RouteRays* rays = nullptr, Object* goal = nullptr);
Object* noted_on_link(World& w, Object* pawn, const std::vector<Object*>& route);
bool noted_clear_way(World& w, Object* pawn, Vec3 to, RouteRays* rays = nullptr);
bool noted_sight(World& w, Object* bot, Object* other);
void noted_anchor(World& w, Object* pawn, Object* node);
}
#include "core/natives_engine.h"
#include "core/player.h"
namespace amr {
// Where she looks from, and whether there is a place for him on the node.
inline PlayerCameraPOV given_view(World&, Object*) {
    auto& b = *pcbench::current;
    PlayerCameraPOV view;
    view.location = {b.number("eye+0"), b.number("eye+4"), b.number("eye+8")};
    view.rotation = {int32_t(b.loose("look+0")), int32_t(b.loose("look+4")), int32_t(b.loose("look+8"))};
    return view;
}
inline bool given_spot(World&, Object*, Vec3& at) {
    auto& b = *pcbench::current;
    if (!b.loose("fits")) return false;
    at.z += b.number("lift");
    return true;
}
}
#define me_player_view given_view
#define actor_test_spot given_spot
#define movement_hit given_floor
#define me_nearby_node noted_nearby
#define me_node_on_link noted_on_link
#define me_bot_clear_way noted_clear_way
#define me_controller_sees noted_sight
#define me_set_bot_anchor noted_anchor
#include "core/me_path.cpp"
#undef me_player_view
#undef actor_test_spot
#undef movement_hit
#undef me_nearby_node
#undef me_node_on_link
#undef me_bot_clear_way
#undef me_controller_sees
#undef me_set_bot_anchor

namespace {
bool route_case = false, real_nodes = false;  // `real_nodes`: only the search of the nodes is the real one
int step_of(const std::function<bool(amr::Object*)>& is) {
    for (int k = 0; k < 3; ++k) if (is(pcbench::current->object("node" + std::to_string(k)))) return k;
    throw std::runtime_error("not a node of the route");
}
amr::Object* numbered(const std::string& key) {
    const int n = int(pcbench::current->loose(key));
    return n < 0 ? nullptr : pcbench::current->object("n" + std::to_string(n));
}
}
amr::Object* amr::noted_nearby(World& w, Object* pawn, Vec3 point, bool start, float* away, RouteRays* rays, Object* goal) {
    if (!route_case || real_nodes) return me_nearby_node(w, pawn, point, start, away, rays, goal);
    const std::string side = start ? "near" : "far";
    pcbench::current->event(side);
    auto* node = numbered(side);
    if (away) *away = node ? pcbench::current->number(side + "_away") : 0.f;
    return node;
}
amr::Object* amr::noted_on_link(World& w, Object* pawn, const std::vector<Object*>& route) {
    return route_case || pcbench::current->has("ways") ? nullptr : me_node_on_link(w, pawn, route);
}
bool amr::noted_clear_way(World& w, Object* pawn, Vec3 to, RouteRays* rays) {
    auto& b = *pcbench::current;
    if (route_case) return false;
    if (b.has("ways")) {
        uint32_t at[3];
        std::memcpy(at, &to, sizeof at);
        return ((at[0] ^ at[1] ^ at[2] ^ b.loose("ways")) * 2654435761u >> 13 & 3) != 0;
    }
    if (!b.has("clear0")) return me_bot_clear_way(w, pawn, to, rays);
    return b.loose("clear" + std::to_string(step_of([&](Object* o) { const Vec3 at = w.get_vec(o, "Location"); return at.x == to.x && at.y == to.y && at.z == to.z; })));
}
bool amr::noted_sight(World& w, Object* bot, Object* other) {
    if (!route_case) return me_controller_sees(w, bot, other);
    pcbench::current->event("sight");
    return pcbench::current->loose("seen") != 0;
}
void amr::noted_anchor(World& w, Object* pawn, Object* node) {
    auto& b = *pcbench::current;
    if (b.has("ways")) return w.set_object(pawn, "Anchor", node);
    if (!b.has("anchored")) return me_set_bot_anchor(w, pawn, node);
    auto& past = b.loose("anchored");
    past = 4 * past + 1 + step_of([&](Object* o) { return o == node; });
}

using pcbench::Bench;
using namespace amr;

namespace {
const pcbench::Register cost("path_cost", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        Object *spec = b.object("spec"), *pawn = b.object("pawn"), *bot = b.object("bot"), *from = b.object("from"), *to = b.object("to");
        const Travel travel(w, bot, pawn, w.get_object(pawn, "Anchor"), w.get_object(bot, "MoveGoal"), w.get_vec(to, "Location"));
        const NodeFields named(nullptr);
        Leaving leaving{w.get_object(from, "previousPath"), from, named, named, false};
        b.loose("ret") = uint32_t(travel.cost(spec, path::SpecFields(nullptr), leaving, to, named));
    };
});
const pcbench::Register arrived("reached", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *goal = b.loose("aimed") ? b.object("goal") : nullptr;
        w.set_float(standing_shape(w, self->cls), "CollisionHeight", w.get_float(b.object("tall"), "CollisionHeight"));
        w.set_float(standing_shape(w, w.linker().find_class("Engine.NavigationPoint")), "CollisionRadius", w.get_float(b.object("broad"), "CollisionRadius"));
        b.loose("ret") = reached(w, self, {b.number("point+0"), b.number("point+4"), b.number("point+8")}, goal);
    };
});
// The route has its `count` nodes again before each row.
template<class Run>
auto on_route(Bench& b, Run run) {
    return [&b, run] {
        auto& route = object_array(b.world, b.object("bot"), "RouteCache");
        const int count = int(b.loose("count"));
        array_resize(route, count, sizeof(Object*));
        for (int k = 0; k < count; ++k) static_cast<Object**>(route.data)[k] = b.object("node" + std::to_string(k));
        b.loose("anchored") = 0;
        run(b, b.world, b.object("bot"), b.object("self"));
        b.loose("dropped") = count - route.num;
    };
}
const pcbench::Register first("first_of_route", [](Bench& b) {
    return on_route(b, [](Bench& b, World& w, Object* bot, Object*) {
        const auto* node = route_node(w, bot, 0);
        for (const char* name : {"node0", "node1", "node2"}) b.loose(std::string("ret=") + name) = node == b.object(name);
    });
});
const pcbench::Register skip("skip_node", [](Bench& b) {
    return on_route(b, [](Bench& b, World& w, Object* bot, Object* self) { b.loose("ret") = can_skip_node(w, bot, self, b.loose("marked")); });
});
const pcbench::Register drop("drop_node", [](Bench& b) {
    return on_route(b, [](Bench&, World& w, Object* bot, Object* self) { drop_node(w, bot, self); });
});
const pcbench::Register next_node("next_node", [](Bench& b) {
    return on_route(b, [](Bench& b, World& w, Object* bot, Object* self) {
        const Vec3 point{b.number("point+0"), b.number("point+4"), b.number("point+8")};
        b.loose("ret") = pass_node(w, bot, self, w.get_vec(self, "Location"), point, b.number("away"));
    });
});
const pcbench::Register landed("landed_nodes", [](Bench& b) {
    return on_route(b, [](Bench&, World& w, Object* bot, Object* self) { drop_landed_nodes(w, bot, self); });
});
const pcbench::Register unseen("runs_unseen", [](Bench& b) {
    return on_route(b, [](Bench& b, World& w, Object* bot, Object* self) { b.loose("ret") = runs_unseen(w, bot, self); });
});
const pcbench::Register orders("move_orders", [](Bench& b) {
    return on_route(b, [](Bench& b, World& w, Object* bot, Object* self) {
        b.loose("ret") = walk_toward(w, bot, self, {b.number("point+0"), b.number("point+4"), b.number("point+8")}, b.object("node0"));
    });
});
const pcbench::Register under("under_the_place", [](Bench& b) {
    return [&b] {
        b.loose("ret") = !out_of_reach(b.world, b.object("self"), {b.number("delta+0"), b.number("delta+4"), b.number("delta+8")}, b.loose("aimed") ? b.object("goal") : nullptr);
    };
});
const pcbench::Register anchor("valid_anchor", [](Bench& b) {
    return [&b] { b.loose("ret") = valid_anchor(b.world, b.object("self")); };
});

// The moves of the policemen (guard_moves.py).
Vec3 vector(Bench& b, const std::string& key) { return {b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")}; }

const pcbench::Register turn("turn_running", [](Bench& b) {
    return [&b] { b.loose("ret") = turn_running(b.world, b.object("bot"), b.object("pawn"), vector(b, "point"), b.number("away")); };
});
// The end of the step: his body, his speed, and whether the next node of the route is asked for.
const pcbench::Register goes_on("walk_on", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *bot = b.object("bot"), *pawn = b.object("self");
        const auto at = w.get_vec(pawn, "Location"), point = vector(b, "point");
        const float away = distance(at, point), yaw = float(int32_t(b.loose("aim"))) * (3.14159265358979f / 32768.f);
        const int legs = integer(w, pawn, "LegRotation");
        b.loose("event.first") = b.loose("event.pass") = !keeps_heading(w, bot, pawn);
        b.loose("event.first") = b.loose("event.first") && w.get_bool(bot, "bFirstMoveTowards");
        steer(w, bot, pawn, {(point.x - at.x) / away, (point.y - at.y) / away, 0.f}, {std::cos(yaw), std::sin(yaw), 0.f}, w.get_float(pawn, "ThisTick"));
        set_int(w, pawn, "LegRotation", legs);  // on the PC his legs follow in TickSpecial, case bot_legs
    };
});
// What the scripts answer him before he starts or stops, move by move, and the point they are given.
void carried(Bench& b) {
    b.answer = [&b](Object* self, const char* name, const auto& in, const auto& out) {
        const std::string script = name;
        auto* fn = b.world.linker().find_function(self->cls, names().make(name));
        if (!fn) throw std::runtime_error("no script function " + script);
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        if (in) in(fn, parms.data());
        const uint8_t* first = parms.data() + fn->own_props.front()->offset;
        if (script == "SetFocusPoint" || script == "SetMoveDestination")
            for (int k = 0; k < 12; k += 4) std::memcpy(&b.loose("to." + script + "+" + std::to_string(k)), first + k, 4);
        if (!fn->return_prop || !out) return;
        const uint32_t said = b.loose(script == "CanDoMove" ? "may." + std::to_string(*first) : "may.stop");
        bool_set(fn->return_prop, parms.data() + fn->return_prop->offset, said != 0);
        out(fn, parms.data());
    };
}
const pcbench::Register starts("start_moving", [](Bench& b) {
    carried(b);
    return [&b] {
        b.world.set_float(b.world.world_info(), "TimeSeconds", b.world.get_float(b.object("level"), "TimeSeconds"));
        b.loose("ret") = start_moving(b.world, b.object("bot"), b.object("pawn"), vector(b, "delta"), b.number("away"));
    };
});
const pcbench::Register stops("stop_moving", [](Bench& b) {
    carried(b);
    return [&b] { b.loose("ret") = stop_moving(b.world, b.object("bot"), b.object("pawn"), vector(b, "delta"), b.number("away")); };
});
const pcbench::Register colleague("colleague_stands", [](Bench& b) {
    return [&b] { b.loose("ret") = me_place_taken(b.world, b.object("self"), vector(b, "point")); };
});
const pcbench::Register forced("forced_to_walk", [](Bench& b) {
    return [&b] { b.loose("ret") = forced_to_walk(b.world, b.object("bot"), int(b.loose("i"))); };
});
const pcbench::Register lining("line_up", [](Bench& b) {
    return [&b] { line_up(b.world, b.object("bot"), b.object("pawn"), vector(b, "delta"), b.number("away")); };
});
const pcbench::Register passed("passed_move_node", [](Bench& b) {
    return [&b] { b.loose("ret") = passed_move_node(b.world, b.object("pawn"), b.object("node"), vector(b, "next")); };
});
const pcbench::Register facing("facing_wanted", [](Bench& b) {
    return [&b] { b.loose("ret") = facing_wanted(b.world, b.object("pawn")); };
});
Vec3 aim_of(Vec3 (*f)(World&, Object*, Object*, Vec3, Vec3, float), Bench& b) {
    return f(b.world, b.object("bot"), b.object("pawn"), b.world.get_vec(b.object("pawn"), "Location"), vector(b, "point"), b.number("away"));
}
// Before me/guard-moves the kind of the goal counted. None is a free point.
Vec3 aim_of(Vec3 (*f)(World&, Object*, Object*, Vec3, Vec3, Object*), Bench& b) {
    return f(b.world, b.object("bot"), b.object("pawn"), b.world.get_vec(b.object("pawn"), "Location"), vector(b, "point"), nullptr);
}
const pcbench::Register aim("path_aim", [](Bench& b) {
    return [&b] { b.world.set_vec(b.object("pawn"), "aimPos", aim_of(&path_aim, b)); };
});
// The whole step of a policeman. Only what it asks of the scripts is kept: his fields are put back.
const pcbench::Register step("step_scripts", [](Bench& b) {
    return [&b] {
        std::vector<std::pair<Object*, std::vector<uint8_t>>> kept;
        for (auto* o : {b.object("pawn"), b.object("bot")}) kept.push_back({o, {o->props, o->props + o->cls->props_size}});
        b.loose("ret") = walk_toward(b.world, b.object("bot"), b.object("pawn"), vector(b, "point"), nullptr);
        for (auto& [o, props] : kept) std::memcpy(o->props, props.data(), props.size());
    };
});
const pcbench::Register falls("link_falls", [](Bench& b) {
    return [&b] { b.loose("ret") = falls_down(b.object("link")); };
});
void tell(Bench& b, const Takeoff& t) {
    b.number("ret") = t.speed;
    b.number("place+0") = t.at.x;
    b.number("place+4") = t.at.y;
    b.number("place+8") = t.at.z;
}
const pcbench::Register edge("link_speed", [](Bench& b) {
    return [&b] { tell(b, off_the_edge(b.world, b.object("link"), b.number("gravity"))); };
});
const pcbench::Register should("should_force_speed", [](Bench& b) {
    return [&b] { b.loose("ret") = takeoff(b.world, b.object("bot"), b.object("self"), b.number("gravity")).has_value(); };
});
const pcbench::Register takes_off("forced_speed", [](Bench& b) {
    return [&b] { tell(b, takeoff(b.world, b.object("bot"), b.object("self"), b.number("gravity")).value()); };
});
// The end of 0x01233C10, as calc_velocity asks for it.
void leap_speed(World& w, Object* pawn) {
    auto* info = w.world_info();
    w.set_vec(pawn, "Velocity", me_runner_velocity(w, pawn, w.get_vec(pawn, "Velocity"), w.get_float(info, "TimeSeconds"), actor_gravity_z(w, info)));
}
const pcbench::Register leap("bot_leap", [](Bench& b) {
    return [&b] { leap_speed(b.world, b.object("pawn")); };
});
const pcbench::Register timeout("move_timeout", [](Bench& b) {
    return [&b] {
        const Vec3 way = vector(b, "way");
        b.world.set_float(b.object("bot"), "MoveTimer", move_timeout(b.world, b.object("bot"), b.object("pawn"), way));
    };
});
// 0 no route, 1 a route, 2 and more one node alone. The end of a route, its length, and the nodes it comes through.
const pcbench::Register way_there("bot_path", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *bot = b.object("bot"), *goal = b.loose("free") == 1 ? nullptr : b.object(b.loose("free") ? "n5" : "goal");
        const std::vector<uint8_t> kept(bot->props, bot->props + bot->cls->props_size);  // the caller, on the PC, writes there
        route_case = true;
        w.set_object(bot, "RouteGoal", nullptr);
        auto* first = find_path(w, bot, goal, vector(b, "point"), int(b.loose("limit")));
        route_case = false;
        auto* end = w.get_object(bot, "RouteGoal");
        const auto index = [&](Object* o) { for (int n = 0; n < 6; ++n) if (o == b.object("n" + std::to_string(n))) return n; return -2; };
        const auto held = [&](const char* who, const char* field) { auto* o = w.get_object(b.object(who), field); return o ? uint32_t(index(o) + 1) & 0xFF : 0u; };
        b.loose("stand") = held("pawn", "Anchor");
        b.loose("last") = held("pawn", "LastAnchor");
        if (!b.loose("free")) b.loose("prey_last") = held("goal", "LastAnchor");
        for (int n = 0; n < 6; ++n) {
            auto* o = w.get_object(b.object("n" + std::to_string(n)), "AnchoredPawn");
            if (!n) b.loose("held") = 0;
            b.loose("held") |= uint32_t(!o ? 0 : o == b.object("corpse") ? 1 : o == b.object("pawn") ? 2 : 3) << 4 * n;
        }
        b.loose("found") = !first ? 0 : end ? 1 : 2 + index(first);
        const float length = w.get_float(bot, "RouteDist");
        array_resize(object_array(w, bot, "RouteCache"), 0, sizeof(Object*));
        std::memcpy(bot->props, kept.data(), kept.size());
        for (int n = 0; n < 6; ++n) w.set_object(b.object("n" + std::to_string(n)), "nextOrdered", nullptr);
        if (!first || !end) return;
        b.number("long") = length;
        uint32_t through = 0;
        int at = 0;
        for (auto* p = end; p && at < 8; p = w.get_object(p, "previousPath")) through |= uint32_t(index(p) + 1) << 4 * at++;
        b.loose("through") = through;
        w.set_float(b.object("pawn"), "NextPathRadius", 0.f);  // set on the PC by the function that cuts the route
    };
});
// The search of a route with the real search of the nearest nodes: four nodes, n0 to n3 (cases_joined.py).
const pcbench::Register far_goal("far_goal", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *bot = b.object("bot"), *self = b.object("self"), *cylinder = w.get_object(self->cls->cdo, "CylinderComponent");
        for (const char* key : {"CollisionHeight", "CollisionRadius"}) w.set_float(cylinder, key, w.get_float(b.object("tall"), key));
        const std::vector<uint8_t> kept(bot->props, bot->props + bot->cls->props_size);
        b.loose("sweeps") = b.loose("rays") = 0;
        route_case = real_nodes = true;
        w.set_object(bot, "RouteGoal", nullptr);
        auto* first = find_path(w, bot, b.loose("aimed") ? b.object("goal") : nullptr, vector(b, "point"), int(b.loose("limit")));
        route_case = real_nodes = false;
        auto* end = w.get_object(bot, "RouteGoal");
        const auto index = [&](Object* o) { for (int n = 0; n < 4; ++n) if (o == b.object("n" + std::to_string(n))) return n; return -2; };
        const auto held = [&](const char* who, const char* field) { auto* o = w.get_object(b.object(who), field); return o ? uint32_t(index(o) + 1) & 0xFF : 0u; };
        b.loose("stand") = held("self", "Anchor");
        b.loose("last") = held("self", "LastAnchor");
        b.loose("prey_last") = held("goal", "LastAnchor");
        b.loose("found") = !first ? 0 : end ? 1 : 2 + index(first);
        const float length = w.get_float(bot, "RouteDist");
        array_resize(object_array(w, bot, "RouteCache"), 0, sizeof(Object*));
        std::memcpy(bot->props, kept.data(), kept.size());
        w.set_float(self, "NextPathRadius", 0.f);  // set on the PC by the function that cuts the route
        for (int n = 0; n < 4; ++n) w.set_object(b.object("n" + std::to_string(n)), "nextOrdered", nullptr);
        if (!first || !end) return;
        b.number("long") = length;
        uint32_t through = 0;
        int at = 0;
        for (auto* p = end; p && at < 8; p = w.get_object(p, "previousPath")) through |= uint32_t(index(p) + 1) << 4 * at++;
        b.loose("through") = through;
    };
});
const pcbench::Register corner("node_destination", [](Bench& b) {
    return [&b] {
        const Vec3 at = destination(b.world, b.object("bot"), b.object("pawn"), b.object("self"));
        b.number("out+0") = at.x;
        b.number("out+4") = at.y;
        b.number("out+8") = at.z;
    };
});
const pcbench::Register leg("take_leg", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *pawn = b.object("pawn"), *goal = b.object("node0");
        start_move<true>(b.vm, self, pawn, goal, w.get_vec(goal, "Location"), nullptr, b.number("offset"), false);
        b.vm.state_of(self).latent = nullptr;
    };
});
const pcbench::Register route("set_route", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *pawn = b.object("pawn");
        auto& cache = object_array(w, self, "RouteCache");
        const auto whole = cache;
        cache.num = 0;
        RouteRays rays(w.get_vec(pawn, "Location"));
        set_route(w, self, pawn, b.object("node3"), b.number("start_away"), b.number("end_away"), rays);
        b.loose("count") = uint32_t(cache.num);
        for (int n = 0; n < 4; ++n) {
            uint32_t who = 9;
            for (uint32_t k = 0; n < cache.num && k < 4; ++k)
                if (static_cast<Object**>(cache.data)[n] == b.object("node" + std::to_string(k))) who = k;
            b.loose("way" + std::to_string(n)) = who;
        }
        if (cache.data != whole.data) throw std::runtime_error("the route has moved");
        cache.num = whole.num;
    };
});
// As the script asks: through the native, with its offset.
const pcbench::Register walks("forced_walk_native", [](Bench& b) {
    auto* bot = b.object("bot");
    auto* fn = b.world.linker().find_function(bot->cls, names().make("IsForcedToWalkToNextNode"));
    if (!fn || !fn->return_prop) throw std::runtime_error("no IsForcedToWalkToNextNode");
    return [&b, bot, fn] {
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        std::memcpy(parms.data() + fn->own_props.front()->offset, &b.loose("offset"), 4);
        b.vm.call(bot, fn, parms.data(), true);
        b.loose("ret") = bool_get(fn->return_prop, parms.data() + fn->return_prop->offset);
    };
});
const pcbench::Register left("points_left", [](Bench& b) {
    auto* bot = b.object("self");
    auto* fn = b.world.linker().find_function(bot->cls, names().make("PointsLeftInPath"));
    if (!fn || !fn->return_prop) throw std::runtime_error("no PointsLeftInPath");
    return [&b, bot, fn] {
        array_resize(object_array(b.world, bot, "RouteCache"), int(b.loose("route+548")), sizeof(Object*));
        b.world.set_object(bot, "MoveGoal", b.loose("route+1268") ? b.object("goal") : nullptr);
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        b.vm.call(bot, fn, parms.data(), true);
        std::memcpy(&b.loose("ret"), parms.data() + fn->return_prop->offset, 4);
        b.world.set_object(bot, "MoveGoal", nullptr);  // both fields were the input
        array_resize(object_array(b.world, bot, "RouteCache"), 0, sizeof(Object*));
    };
});
}  // namespace
