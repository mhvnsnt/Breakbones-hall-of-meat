// The ledges in front of her and under her feet. The rays of both sides get the same answers, in the order they are asked.
#include "core/actor_collision.h"
#include "core/me_parkour.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
Vec3 vector(Bench& b, const std::string& key) {
    return {b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")};
}
void keep(Bench& b, const std::string& key, const Vec3& v) {
    b.number(key + "+0") = v.x;
    b.number(key + "+4") = v.y;
    b.number(key + "+8") = v.z;
}

struct Rays final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    std::map<std::string, int> asked;
    explicit Rays(Bench& bench) : b(bench) {}
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        throw std::runtime_error("a sweep in the place of a trace");
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool,
                    SweepContact, const LineTraceQuery* query) override {
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        const uint32_t flags = policy ? policy->flags : 0;
        const bool line = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
        std::string n = "ray";
        if (b.given("wall1.hit")) n = !(flags & 8) ? "room" : line ? "lip" : "wall";  // the search of the hands: ours asks in another order
        n += std::to_string(++asked[n]);
        if (!b.given(n + ".hit")) throw std::runtime_error("more rays than the case answers");
        keep(b, n + ".start", start);
        keep(b, n + ".end", end);
        keep(b, n + ".extent", extent);
        b.loose(n + ".flags") = flags;
        if (!b.loose(n + ".hit")) return false;
        hit->time = b.number(n + ".time");
        hit->normal = vector(b, n + ".normal");
        hit->location = vector(b, n + ".location");
        if (b.objects.count("wall")) hit->actor = b.object("wall");
        if (b.objects.count("part") && b.loose("part_hit")) hit->component = b.object("part");
        return true;
    }
    const CollisionStats& stats() const override { return none; }
};

// A native of a move whose arguments are vectors to fill.
std::function<void()> filled(Bench& b, const char* name, std::vector<std::string> outs) {
    auto world = std::make_shared<Rays>(b);
    set_collision_world(world.get());
    auto* self = b.object("self");
    Function* fn = b.world.linker().find_function(self->cls, names().make(name));
    if (!fn) throw std::runtime_error(std::string("no script function ") + name);
    return [&b, world, self, fn, outs] {
        world->asked.clear();
        std::vector<uint8_t> parms(size_t(fn->props_size), 0);
        std::vector<const Property*> vectors;
        const Property* ret = nullptr;
        for (const Property* p : fn->own_props)
            if (p->prop_flags & CPF_ReturnParm) ret = p;
            else if (p->prop_flags & CPF_Parm) vectors.push_back(p);
        if (vectors.size() != outs.size() || !ret) throw std::runtime_error("unexpected arguments");
        for (size_t i = 0; i < outs.size(); ++i) {
            const Vec3 v = vector(b, outs[i]);
            std::memcpy(parms.data() + vectors[i]->offset, &v, sizeof v);
        }
        b.vm.call(self, fn, parms.data(), true);
        for (size_t i = 0; i < outs.size(); ++i) {
            Vec3 v;
            std::memcpy(&v, parms.data() + vectors[i]->offset, sizeof v);
            keep(b, outs[i], v);
        }
        b.loose("ret") = bool_get(ret, parms.data() + ret->offset);
    };
}
const pcbench::Register front("ledge_in_front", [](Bench& b) {
    return filled(b, "FindLedgeInFrontOfPlayer", {"location", "up", "normal"});
});

const pcbench::Register transfer("grab_transfer", [](Bench& b) {
    auto ask = filled(b, "CheckContextMove", {"location", "normal", "edge", "up"});
    auto* cylinder = b.world.get_object(b.object("pawn")->cls->cdo, "CylinderComponent");
    return [&b, ask, cylinder] {
        for (const char* k : {"CollisionRadius", "CollisionHeight"}) b.world.set_float(cylinder, k, b.world.get_float(b.object("round"), k));
        ask();
    };
});

const pcbench::Register under("check_ledge", [](Bench& b) {
    auto world = std::make_shared<Rays>(b);
    set_collision_world(world.get());
    return [&b, world] {
        world->asked.clear();
        auto* pawn = b.object("self");
        const Name timer = names().make("SlideOffLedge");
        b.world.clear_timer(pawn, timer, pawn);
        if (b.loose("timer")) b.world.set_timer(pawn, 1.f, false, timer, pawn);
        keep(b, "move", me_check_ledge(b.world, pawn, vector(b, "delta")));
    };
});
}  // namespace
