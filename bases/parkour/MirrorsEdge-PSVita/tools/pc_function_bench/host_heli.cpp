// The flight step of the helicopter. The file is included to reach its local functions.
#include "core/natives_engine.h"
#include "core/world.h"
namespace amr {
// Both sides are free to go where they want.
inline bool free_move(World& w, Object* actor, Vec3 to) { return w.set_vec(actor, "Location", to), true; }
}
#define actor_checked_far_move free_move
#include "core/me_helicopter.cpp"
#undef actor_checked_far_move
#include "core/actor_collision.h"
#include "contacts.h"
#include "host.h"

#include <memory>

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register flight("helicopter_flight", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto* heli = b.object("self");
        auto step = flight_of(w, heli);
        step.advance(b.number("dt"), [&](Vec3 to) { return to; });
        w.set_vec(heli, "Location", step.location);
        store_flight(w, heli, step);
    };
});

// The floor under it: one ray, answered from the row.
struct Floor final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit Floor(Bench& bench) : b(bench) {}
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        throw std::runtime_error("a sweep in the place of a trace");
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool,
                    SweepContact, const LineTraceQuery* query) override {
        const float asked[]{start.x, start.y, start.z, end.x, end.y, end.z, extent.x, extent.y, extent.z};
        for (int k = 0; k < 9; ++k) b.number("ray+" + std::to_string(4 * k)) = asked[k];
        b.loose("flags") = static_cast<const ActorLineTrace*>(query->context)->flags;
        if (!b.loose("hit")) return false;
        hit->time = b.number("time");
        hit->location = {b.number("floor+0"), b.number("floor+4"), b.number("floor+8")};
        hit->normal = {0.f, 0.f, 1.f};
        pcbench::bare_contact(*hit, extent, query);
        return true;
    }
    const CollisionStats& stats() const override { return none; }
};

const pcbench::Register tick("helicopter_tick", [](Bench& b) {
    auto floor = std::make_shared<Floor>(b);
    set_collision_world(floor.get());
    if (!b.world.particle_life()) b.world.enable_particle_life({});
    return [&b, floor] {
        auto& w = b.world;
        auto *heli = b.object("self"), *cloud = b.object("cloud");
        auto* given = apt::find_property(cloud->cls, "InstanceParameters");
        auto& list = *reinterpret_cast<ScriptArray*>(cloud->props + given->offset);
        list.num = 0;
        fly(w, heli, b.number("dt"));
        b.loose("event.amount") = list.num;
        if (!list.num) return;
        const auto* entry = static_cast<const uint8_t*>(list.data);
        const auto* type = prop_struct_type(prop_inner(given));
        std::memcpy(&b.number("amount"), entry + apt::find_property(type, "Scalar")->offset, 4);
        b.loose("lod") = dust_below(w, heli, b.object("player")).lod;
    };
});
}  // namespace
