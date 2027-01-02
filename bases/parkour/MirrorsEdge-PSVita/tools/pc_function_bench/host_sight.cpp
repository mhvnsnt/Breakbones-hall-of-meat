// What a guard sees. The rays are answered by the case: the file is included with another name for the call,
// and a random draw is one half.
#include "core/actor_collision.h"
#include "core/me_trace.h"
#include "core/vm.h"
#include "core/world.h"

namespace amr::me_trace {
bool answered_ray(Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit, const Object* target = nullptr);
}
namespace amr {
inline uint32_t half_draw() { return 0x80000000u; }
bool answered_between(Object* source, Vec3 from, Vec3 to, uint32_t flags);
}
#define core_natives_random_draw half_draw
#define world_ray answered_ray
#define me_world_between answered_between
// The script behind an event does not run.
#define call_with_object(object, name, argument, text) event(object, text)
#include "core/me_ai.cpp"
#undef call_with_object
#undef world_ray
#undef me_world_between
#undef core_natives_random_draw
namespace amr { bool me_world_between(Object* source, Vec3 from, Vec3 to, uint32_t flags); }
#include "core/me_world.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
Bench* bench = nullptr;
Object* asked_by = nullptr;

const pcbench::Register sight("sight", [](Bench& b) {
    bench = &b;
    return [&b] {
        b.loose("rays") = 0;
        auto &w = b.world;
        const Vec3 from{b.number("from+0"), b.number("from+4"), b.number("from+8")};
        b.loose("ret") = can_see_player(w, b.object("self"), b.object("manager"), b.object("player"), from);
    };
});
void look(Bench& b, bool from_a_place) {
    b.loose("rays") = 0;
    const Vec3 from{b.number("from+0"), b.number("from+4"), b.number("from+8")};
    b.loose("ret") = me_line_of_sight(b.world, b.object("self"), b.object("player"), from_a_place ? &from : nullptr);
}
const pcbench::Register pilot("pilot_sight", [](Bench& b) { bench = &b; return [&b] { look(b, false); }; });
const pcbench::Register placed("sight_from_a_place", [](Bench& b) { bench = &b; return [&b] { look(b, true); }; });
const pcbench::Register taser("taser_spot", [](Bench& b) {
    bench = &b;
    return [&b] {
        b.loose("rays") = 0;
        Object* spot = nullptr;
        b.loose("ret") = find_taser_spot(b.world, b.object("manager"), b.object("bot"), {b.number("from+0"), b.number("from+4"), b.number("from+8")},
                                         int(b.loose("network")), b.number("range"), b.number("high"), spot);
        for (const char* n : {"near", "far", "jump", "start"}) b.loose("found_" + std::string(n)) = spot == b.object(n);
    };
});
const pcbench::Register line("line_of_sight", [](Bench& b) {
    bench = &b;
    return [&b] {
        b.loose("rays") = 0;
        const Vec3 from{b.number("from+0"), b.number("from+4"), b.number("from+8")};
        b.loose("ret") = me_line_of_sight(b.world, b.object("self"), b.object("other"), b.loose("given") ? &from : nullptr);
    };
});
const pcbench::Register points("see_by_points", [](Bench& b) {
    bench = &b;
    return [&b] {
        b.loose("rays") = 0;
        asked_by = nullptr;
        b.loose("ret") = me_can_see_by_points(b.world, b.object("self"), {b.number("from+0"), b.number("from+4"), b.number("from+8")},
                                              {b.number("to+0"), b.number("to+4"), b.number("to+8")},
                                              {int(b.loose("look+0")), int(b.loose("look+4")), int(b.loose("look+8"))});
        b.loose("by_pawn") = asked_by == b.object("pawn");
    };
});
// A level that is one volume, always in the way. It stops the rays that its query accepts.
struct OneVolume final : CollisionWorld {
    Object* volume = nullptr;
    CollisionStats none;
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override { return false; }
    bool line_trace(const Vec3& start, const Vec3&, const Vec3&, SweepHit* hit, const Object*, float, bool, SweepContact, const LineTraceQuery* query) override {
        if (query && !query->accepts(volume, nullptr, CollisionSource::Brush)) return false;
        if (hit) hit->actor = volume, hit->location = start;
        return true;
    }
    const CollisionStats& stats() const override { return none; }
};
// The native of the script, with that level.
const pcbench::Register past("see_past_a_volume", [](Bench& b) {
    auto level = std::make_shared<OneVolume>();
    level->volume = b.object("volume");
    auto* self = b.object("self");
    auto* ask = b.world.linker().find_function(self->cls, names().make("CanSeeByPoints"));
    if (!ask) throw std::runtime_error("no script function CanSeeByPoints");
    return [&b, level, self, ask] {
        std::vector<uint8_t> parms(size_t(ask->props_size), 0);
        const char* given[] = {"from", "to", "look"};
        int n = 0;
        const Property* ret = nullptr;
        for (const auto* p : ask->own_props) {
            if (p->prop_flags & CPF_ReturnParm) { ret = p; continue; }
            if (!(p->prop_flags & CPF_Parm) || n == 3) continue;
            for (int k = 0; k < 12; k += 4) std::memcpy(parms.data() + p->offset + k, &b.loose(given[n] + std::string("+") + std::to_string(k)), 4);
            ++n;
        }
        auto* before = collision_world();
        set_collision_world(level.get());
        b.vm.call(self, ask, parms.data(), true);
        set_collision_world(before);
        b.loose("seen") = bool_get(ret, parms.data() + ret->offset);
    };
});
const pcbench::Register tick("bot_sight", [](Bench& b) {
    bench = &b;
    return [&b] {
        b.loose("rays") = 0;
        for (int k = 0; k < 4; ++k) b.loose("wall" + std::to_string(k)) = b.loose("wall");
        me_tick_bot_sight(b.world, b.object("self"));
    };
});
// The script of SeePlayer runs on neither side: both do Enemy = Seen.
const pcbench::Register pilots("pilot_tick", [](Bench& b) {
    bench = &b;
    return [&b] {
        b.loose("rays") = b.loose("event.SeePlayer") = 0;
        for (int k = 0; k < 8; ++k) b.loose("wall" + std::to_string(k)) = !b.loose("seen");
        me_tick_pilot_sight(b.world, b.object("self"));
        if (b.loose("event.SeePlayer")) b.world.set_object(b.object("self"), "Enemy", b.object("player"));
    };
});
const pcbench::Register last("last_seen", [](Bench& b) {
    bench = &b;
    return [&b] {
        b.loose("rays") = 0;
        me_set_last_seen(b.world, b.object("self"), b.loose("known") ? b.object("enemy") : nullptr,
                         {b.number("place+0"), b.number("place+4"), b.number("place+8")});
    };
});
const pcbench::Register manager("manager_tick", [](Bench& b) {
    static MeNativeState state;
    b.vm.me_state = &state;
    return [&b] {
        state.bot_turn_delay = b.number("@020563f4");
        me_tick_ai_manager(b.world, b.object("self"), b.number("dt"));
        b.number("@020563f4") = state.bot_turn_delay;
    };
});
}  // namespace

bool amr::me_trace::answered_ray(Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit, const Object*) {
    if (!bench) return world_ray(source, from, to, flags, hit);  // a native of a script, in the level that is there
    asked_by = source;
    const auto n = std::to_string(bench->loose("rays")++);
    const float at[] = {from.x, from.y, from.z, to.x, to.y, to.z};
    for (int k = 0; k < 6; ++k) bench->number("ray" + n + "+" + std::to_string(4 * k)) = at[k];
    bench->loose("flags") = flags;
    hit.location = {bench->number("floor+0"), bench->number("floor+4"), bench->number("floor+8")};
    if (bench->given("met")) {  // what the ray meets: nothing, a wall or her
        const auto met = bench->loose("met");
        if (met) hit.actor = bench->object(met == 1 ? "wall" : "player");
        return met != 0;
    }
    return bench->loose("wall" + n) != 0;
}

// The same ray, for a caller that asks yes or no only.
bool amr::answered_between(Object* source, Vec3 from, Vec3 to, uint32_t flags) {
    if (!bench) return me_world_between(source, from, to, flags);
    SweepHit hit;
    return me_trace::answered_ray(source, from, to, flags, hit);
}
