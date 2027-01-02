// The moves of the player. The file is included, not linked, to reach its local functions.
#include "host_slots.h"
#define animtree_runtime_for_object pcbench::SlotTree::find
#include "core/me_parkour.cpp"
#undef animtree_runtime_for_object

#include "core/actor_collision.h"
#include "core/ue_math.h"
#include "contacts.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
Vec3 vector(Bench& b, const std::string& key) {
    return {b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")};
}

// Gives the answer of the case and keeps what was asked.
struct AskedWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    int asked = 0;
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
                    SweepContact contact, const LineTraceQuery* query) override {
        if (++asked != 1) throw std::runtime_error("more than one trace");
        keep("trace.start", start);
        keep("trace.end", end);
        keep("trace.extent", extent);
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        b.loose("trace.flags") = policy ? policy->flags : 0;
        b.loose("trace.any_contact") = contact == SweepContact::Any;
        if (b.loose("hit") && hit) {
            hit->time = .5f;
            if (b.given("ground")) hit->location = {start.x, start.y, b.number("ground")};
        }
        return b.loose("hit");
    }
    const CollisionStats& stats() const override { return none; }
};

std::function<void()> movement_trace(Bench& b, bool wrong) {
    auto world = std::make_shared<AskedWorld>(b);
    set_collision_world(world.get());
    return [&b, world, wrong] {
        world->asked = 0;
        const Vec3 end = vector(b, "end"), start = vector(b, "start");
        const bool up = start.x == end.x && start.y == end.y && end.z > start.z;
        const float r = b.number("radius") * (wrong && up ? .70710678f : 1.f), h = b.number("height");
        b.loose("ret") = me_movement_trace_for_blocking(b.world, b.object("pawn"), end, start, {r, r, h});
    };
}
const pcbench::Register trace("trace_for_blocking", [](Bench& b) { return movement_trace(b, false); });
// For the self test: the smaller box that our function once asked on the way up.
const pcbench::Register narrow("trace_for_blocking~narrow", [](Bench& b) { return movement_trace(b, true); });

const pcbench::Register between("trace_between_actors", [](Bench& b) {
    auto world = std::make_shared<AskedWorld>(b);
    set_collision_world(world.get());
    return [&b, world] {
        world->asked = 0;
        SweepHit hit{};
        b.loose("ret") = trace_fixed_world(b.world, b.object("pawn"), vector(b, "end"), vector(b, "start"), hit);
    };
});
const pcbench::Register fixed_world("fixed_world", [](Bench& b) {
    return [&b] {
        const FixedWorldTrace fixed{b.world, b.object("pawn")};
        b.loose("ret") = FixedWorldTrace::accepts(static_cast<const ActorLineTrace*>(&fixed), b.object("self"), b.object("mesh"),
                                                  CollisionSource::StaticMesh);
    };
});

const pcbench::Register speed("average_speed", [](Bench& b) {
    return [&b] { b.number("ret") = SpeedSamples(b.world, b.object("self")).average(b.number("duration")); };
});

const pcbench::Register timer("move_timer", [](Bench& b) {
    return [&b] { tick_move_timer(b.world, b.object("self"), b.number("dt")); };
});

const pcbench::Register melee("melee_turn", [](Bench& b) {
    return [&b] { tick_bot_melee(b.world, b.object("pawn"), b.object("self"), b.number("dt")); };
});
const pcbench::Register fall("falling_bot", [](Bench& b) {
    auto world = std::make_shared<AskedWorld>(b);
    set_collision_world(world.get());
    return [&b, world] {
        world->asked = 0;
        tick_bot_fall(b.world, b.object("pawn"), b.object("self"));
    };
});
// The ground that the look for a soft landing finds, or none.
struct SoftGround final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit SoftGround(Bench& bench) : b(bench) {}
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        throw std::runtime_error("a sweep in the place of a trace");
    }
    bool line_trace(const Vec3&, const Vec3&, const Vec3&, SweepHit* hit, const Object*, float, bool, SweepContact,
                    const LineTraceQuery*) override {
        if (!b.loose("hit")) return false;
        *hit = {true, .5f, {0, 0, b.number("hit_z")}, {0, 0, 1}};
        hit->producer_phys_material = b.object("ground");
        return true;
    }
    const CollisionStats& stats() const override { return none; }
};
// Keeps the move that is asked for.
void keep_moves(Bench& b) {
    b.answer = [&b](Object* object, const char* name, const Bench::Write& write, const Bench::Read&) {
        if (std::strcmp(name, "SetMove")) return;
        auto* fn = b.world.linker().find_function(object->cls, names().make(name));
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        write(fn, parms.data());
        b.loose("asked") = parms[fn->find_prop(names().make("NewMove"))->offset];
    };
}
const pcbench::Register physics_move("physics_move", [](Bench& b) {
    auto world = std::make_shared<SoftGround>(b);
    set_collision_world(world.get());
    keep_moves(b);
    return [&b, world] { physics_pre_move(b.world, b.object("pawn"), b.object("self"), b.number("dt")); };
});

// The arithmetic of the engine (ue_math.h).
const pcbench::Register sines("sine_table", [](Bench& b) {
    std::vector<float*> out;
    for (int i = 0; i < UeMath::kAngles; ++i) out.push_back(&b.number("table+" + std::to_string(4 * i)));
    return [out] { for (int i = 0; i < UeMath::kAngles; ++i) *out[size_t(i)] = UeMath::get().sin_tab[i]; };
});
const pcbench::Register angles("vector_to_rot", [](Bench& b) {
    return [&b] {
        const Vec3 v = vector(b, "v");
        int32_t rot[3];
        vector_to_rot(&v.x, rot);
        for (int k = 0; k < 3; ++k) b.loose("rot+" + std::to_string(4 * k)) = uint32_t(rot[k]);
    };
});
}  // namespace
#include "host_td_moves.inc"
