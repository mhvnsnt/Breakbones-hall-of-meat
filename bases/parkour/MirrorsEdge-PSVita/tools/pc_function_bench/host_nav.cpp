// Where a guard can walk, and the node of a place. The file is included with another name for its sweeps and rays:
// the ground of terrain.h answers them.
#include "core/actor_collision.h"
#include "core/me_trace.h"
#include "core/natives_engine.h"
#include "core/world.h"
#include "terrain.h"
#include "host.h"

namespace amr::me_trace {
template<class... Rest>
bool ground_sweep(World& w, Object* pawn, Vec3 from, Vec3 to, Vec3 size, uint32_t flags, SweepHit& hit, bool simple = true,
                  bool component = true, Rest&&... rest) {
    if (!pcbench::Ground::here()) return movement_hit(w, pawn, from, to, size, flags, hit, simple, component, std::forward<Rest>(rest)...);
    const bool found = pcbench::Ground::sweep(from, to, size, hit);
    if (found && component) component_contact(hit, from, to, size);
    const Vec3 at = found ? hit.location : to;
    auto& b = *pcbench::current;
    b.number("stands+0") = at.x, b.number("stands+4") = at.y, b.number("stands+8") = at.z;
    return found;
}
template<class... Rest>
bool ground_ray(Object* pawn, Vec3 from, Vec3 to, uint32_t flags, RayPurpose purpose, Rest&&... rest) {
    if (!pcbench::Ground::here()) return world_blocks(pawn, from, to, flags, purpose, std::forward<Rest>(rest)...);
    return pcbench::Ground::ray(from, to);
}
}
namespace amr {
// There is always room at the place: the search for a free spot is another function.
inline bool room_there(World&, Object*, Vec3&) { return true; }
inline bool end_blocked(World& w, Object*, Object*, Object* goal) { return w.get_bool(goal, "bBlocked"); }
struct NoGeometry { uint64_t next_sweep_batch() { return 0; } uint64_t next_probe_batch() { return 0; } };
inline NoGeometry* no_geometry() { static NoGeometry none; return &none; }
}
#define movement_hit ground_sweep
#define world_blocks ground_ray
#define actor_test_spot room_there
#define collision_world no_geometry
#define me_link_closed end_blocked
#include "core/me_navigation.cpp"
#undef me_link_closed
#undef collision_world
#undef actor_test_spot
#undef world_blocks
#undef movement_hit

using namespace amr;
using pcbench::Bench;

namespace {
Vec3 place(Bench& b, const std::string& key) { return {b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")}; }

void standing_size(Bench& b) {
    auto* self = b.object("self");
    b.world.set_float(b.world.get_object(self->cls->cdo, "CylinderComponent"), "CollisionHeight", b.world.get_float(b.object("tall"), "CollisionHeight"));
    b.world.set_float(b.world.get_object(self->cls->cdo, "CylinderComponent"), "CollisionRadius", b.world.get_float(b.object("tall"), "CollisionRadius"));
}

const pcbench::Register walk("reach_walk", [](Bench& b) {
    return [&b] {
        b.loose("sweeps") = b.loose("stands+0") = b.loose("stands+4") = b.loose("stands+8") = 0;
        standing_size(b);
        b.loose("ret") = ReachWalk(b.world, b.object("self"), place(b, "at"), b.loose("aimed") ? b.object("goal") : nullptr).to(place(b, "point"));
    };
});
const pcbench::Register reachable("point_reachable", [](Bench& b) {
    return [&b] {
        b.loose("sweeps") = b.loose("rays") = 0;
        standing_size(b);
        b.loose("ret") = point_reachable(b.world, b.object("self"), b.world.get_vec(b.object("self"), "Location"), place(b, "point"), b.loose("seen"));
    };
});
const pcbench::Register best("best_anchor", [](Bench& b) {
    return [&b] {
        b.loose("sweeps") = b.loose("rays") = 0;
        standing_size(b);
        me_find_bot_anchor(b.world, b.object("bot"));
    };
});
template<bool node>
std::function<void()> reaches(Bench& b) {
    return [&b] {
        b.loose("sweeps") = b.loose("rays") = 0;
        standing_size(b);
        b.loose("ret") = me_bot_actor_reachable(b.world, b.object("self"), b.object(node ? "n1" : "goal"));
    };
}
const pcbench::Register reach_pawn("reach_pawn", reaches<false>);
const pcbench::Register reach_node("reach_node", reaches<true>);
const pcbench::Register shield("shield_node", [](Bench& b) {
    return [&b] { me_update_shield_node(b.world, b.object("manager"), b.object("team")); };
});
const pcbench::Register nearby("nearby_node", [](Bench& b) {
    return [&b] {
        b.loose("sweeps") = b.loose("rays") = 0;
        standing_size(b);
        float away = 0.f;
        auto* found = me_nearby_node(b.world, b.object("self"), place(b, "at"), b.loose("start"), &away, nullptr,
                                     b.loose("aimed") ? b.object("goal") : nullptr);
        b.loose("ret") = found != nullptr;
        for (auto& [label, object] : b.objects) if (label[0] == 'n') b.loose("ret=" + label) = object == found;
        if (found) b.number("away+0") = away;
    };
});

const pcbench::Register crowd_way("crowd_path", [](Bench& b) {
    static MeNativeState state;
    return [&b] {
        auto* before = std::exchange(b.vm.me_state, &state);
        state.navigation = {};  // the nodes moved
        auto* found = me_crowd_path(b.world, place(b, "at"), b.number("distance"), b.object("n0")->cls);
        b.vm.me_state = before;
        for (auto& [label, object] : b.objects) if (label[0] == 's') b.loose("ret=" + label) = object == found;
    };
});

Vec3 vec(Bench& b, const std::string& key) { return {b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")}; }

// Gives the answer of the case and keeps what was asked.
struct AskedWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit AskedWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) {
        b.number(key + "+0") = v.x;
        b.number(key + "+4") = v.y;
        b.number(key + "+8") = v.z;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        throw std::runtime_error("a sweep in the place of a trace");
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool,
                    SweepContact, const LineTraceQuery* query) override {
        keep("trace.start", start);
        keep("trace.end", end);
        keep("trace.extent", extent);
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        b.loose("trace.flags") = policy ? policy->flags | 0x400 : 0;
        if (b.loose("hit") && hit) {
            hit->time = .5f;
            hit->location = vec(b, "contact");
        }
        return b.loose("hit");
    }
    const CollisionStats& stats() const override { return none; }
};

const pcbench::Register probe("probe_step", [](Bench& b) {
    auto world = std::make_shared<AskedWorld>(b);
    amr::set_collision_world(world.get());
    return [&b, world] {
        Vec3 pos = vec(b, "start");
        const Vec3 way = vec(b, "way");
        SweepHit hit;
        probe_step(b.world, b.object("pawn"), pos, {way.x + pos.x, way.y + pos.y, pos.z + way.z}, vec(b, "size"), hit, 0, nullptr);
        for (int k = 0; k < 3; ++k) b.number("start+" + std::to_string(4 * k)) = (&pos.x)[k];
    };
});
}  // namespace
