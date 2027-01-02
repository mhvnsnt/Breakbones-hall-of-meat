// What the player looks at and the size of a flare.
#include "core/actor_collision.h"
#include "core/me_fade.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

#ifndef BENCH_BEFORE_GUARD_MOVES
namespace {
// The world answers what the case says: nothing, a wall, a man or a thing that moves.
struct SeenWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit SeenWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) { for (int i = 0; i < 3; ++i) b.number(key + "+" + std::to_string(4 * i)) = (&v.x)[i]; }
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
        const auto seen = b.loose("seen");
        if (!seen) return false;
        static const char* const things[] = {"level", "man", "thing"};
        hit->time = .5f;
        hit->location = {b.number("contact+0"), b.number("contact+4"), b.number("contact+8")};
        hit->actor = b.object(things[seen - 1]);
        return true;
    }
    const CollisionStats& stats() const override { return none; }
};

const pcbench::Register ahead("look_ahead", [](Bench& b) {
    auto world = std::make_shared<SeenWorld>(b);
    set_collision_world(world.get());
    return [&b, world] {
        auto* gri = b.object("gri");
        *reinterpret_cast<Object**>(gri->props + b.world.prop_of(gri, "GameClass")->offset) = b.world.linker().find_class(b.loose("time_trial") ? "TdGame.TdSPTimeTrialGame" : "TdGame.TdSPStoryGame");
        look_ahead_slow = true;  // the PC casts the whole line each time
        me_look_ahead(b.world, b.object("hud"));
        for (const char* name : {"man", "thing"})
            b.loose(std::string("target.") + name) = b.world.get_object(b.object("hud"), "TargetingActor") == b.object(name);
    };
});
const pcbench::Register flare("flare", [](Bench& b) {
    return [&b] { me_tick_flare(b.world, b.object("flare"), b.object("camera")); };
});
}  // namespace
#endif
