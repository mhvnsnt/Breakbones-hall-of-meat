// The physics of the run and the climb along a wall. Part of host_movement.cpp: a program can hold movement.cpp once.

using namespace amr;
using pcbench::Bench;

namespace {
// Gives the collisions of the case one after the other, and keeps every move and every trace that was asked.
struct CannedWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    int moves = 0, traces = 0;
    Object *actor = nullptr, *component = nullptr;  // what every contact meets
    float landing_box = 0;                          // the look under the feet of a pawn that lands has this box
    explicit CannedWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) {
        b.number(key + "+0") = v.x;
        b.number(key + "+4") = v.y;
        b.number(key + "+8") = v.z;
    }
    bool answer(const std::string& key, SweepHit* hit) {
        if (!b.has(key + ".hit") || !b.loose(key + ".hit")) return false;
        *hit = {};
        hit->time = b.number(key + ".time");
        hit->normal = {b.number(key + ".normal+0"), b.number(key + ".normal+4"), b.number(key + ".normal+8")};
        hit->actor = actor;
        hit->component = component;
        return true;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit* hit, const Vec3* delta, const LineTraceQuery*) override {
        if (delta->x == 0 && delta->y == 0 && delta->z == 0) return false;
        const std::string key = "m" + std::to_string(moves++);
        keep(key + ".delta", *delta);
        return answer(key, hit);
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool, SweepContact,
                    const LineTraceQuery* query) override {
        SweepHit unread;
        if (!hit) hit = &unread;
        if (landing_box != 0 && extent.x == landing_box) {
            *hit = {};
            hit->time = .5f;
            return true;
        }
        const std::string key = "t" + std::to_string(traces++);
        keep(key + ".start", start);
        keep(key + ".end", end);
        keep(key + ".extent", extent);
        const bool hits = answer(key, hit);
        const float toward = hit->normal.x * (end.x - start.x) + hit->normal.y * (end.y - start.y) + hit->normal.z * (end.z - start.z);
        if (hits && toward > 0) hit->normal = {-hit->normal.x, -hit->normal.y, -hit->normal.z};  // it faces the start
        if (hits) {
            hit->location = {start.x + (end.x - start.x) * hit->time, start.y + (end.y - start.y) * hit->time, start.z + (end.z - start.z) * hit->time};
            pcbench::bare_contact(*hit, extent, query);
        }
        return hits;
    }
    const CollisionStats& stats() const override { return none; }
};

std::function<void()> wall(Bench& b, uint8_t physics) {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    auto* pawn = b.object("self");
    // The script that hears it stops the pawn: what follows is the fall, another function.
    b.on_event = [&b, pawn](const std::string& name) {
        if (name != "FallingOffWall") return;
        const auto was = b.world.get_byte(pawn, "Physics");
        b.world.set_byte(pawn, "Physics", 0);
        if (was == 12 || was == 13) b.world.set_bool(pawn, "bIsWallWalking", false);
    };
    return [&b, world, pawn, physics] {
        world->moves = world->traces = 0;
        b.world.set_byte(pawn, "Physics", physics);
        TdPhysics td{b.world, pawn, pawn_shape(b.world, pawn), g_pawn_info[pawn]};
        td.wall(b.number("dt"), int(b.loose("iteration")), physics);
        b.loose("event.moves") = uint32_t(world->moves);
        b.loose("event.traces") = uint32_t(world->traces);
    };
}
const pcbench::Register run("wall_run", [](Bench& b) { return wall(b, 12); });
const pcbench::Register climb("wall_climb", [](Bench& b) { return wall(b, 13); });
const pcbench::Register ledge("ledge", [](Bench& b) {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    auto* pawn = b.object("self");
    // The script that changes the move.
    b.on_event = [&b, pawn](const std::string& name) {
        if (name == "SetMove") b.world.set_byte(pawn, "MovementState", b.world.get_byte(pawn, "MovementState") == 47 ? 1 : 47);
    };
    return [&b, world, pawn] {
        const Name slide = names().make("SlideOffLedge");
        world->moves = world->traces = 0;
        const bool runs = b.loose("runs") != 0;
        b.world.clear_timer(pawn, slide, pawn);
        if (runs) b.world.set_timer(pawn, .1f, false, slide, pawn);
        const auto left = me_check_ledge(b.world, pawn, {b.number("delta+0"), b.number("delta+4"), b.number("delta+8")}, nullptr);
        b.number("ret+0") = left.x;
        b.number("ret+4") = left.y;
        b.number("ret+8") = left.z;
        b.loose("event.traces") = uint32_t(world->traces);
        b.loose("event.timer") = !runs && b.world.is_timer_active(pawn, slide, pawn);
    };
});
const pcbench::Register slope("slope_slide", [](Bench& b) {
    auto* pawn = b.object("self");
    return [&b, pawn] {
        const auto three = [&](const std::string& key) { return Vec3{b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")}; };
        SweepHit hit;
        hit.time = b.number("hit+32");
        hit.normal = {b.number("hit+20"), b.number("hit+24"), b.number("hit+28")};
        if (b.loose("hit+44")) hit.producer_phys_material = b.object("ice");
        TdPhysics td{b.world, pawn, pawn_shape(b.world, pawn), g_pawn_info[pawn]};
        const auto left = td.slope_slide(three("delta"), hit);
        b.number("ret+0") = left.x;
        b.number("ret+4") = left.y;
        b.number("ret+8") = left.z;
    };
});
const pcbench::Register floor("valid_floor", [](Bench& b) {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    auto* pawn = b.object("self");
    return [&b, world, pawn] {
        world->moves = world->traces = 0;
        const auto three = [&](const std::string& key) { return Vec3{b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")}; };
        b.loose("ret") = me_check_valid_floor(b.world, pawn, three("direction"), three("normal"), b.loose("slide") != 0);
        b.loose("event.moves") = uint32_t(world->moves);
        b.loose("event.traces") = uint32_t(world->traces);
    };
});
std::function<void()> any_fall(Bench& b) {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    auto* pawn = b.object("self");
    // The script that hears the landing stops the pawn, and the one that hears a blow does when the case says so.
    b.on_event = [&b, pawn](const std::string& name) {
        if (name == "Landed" || (name == "HitWall" && b.loose("event.HitWall") == b.loose("leaves"))) b.world.set_byte(pawn, "Physics", 0);
    };
    return [&b, world, pawn] {
        const Name slide = names().make("SlideOffLedge");
        world->moves = world->traces = 0;
        world->actor = b.object(b.has("meets") && b.loose("meets") ? "other" : "thing");
        world->component = b.object("solid");
        b.world.set_float(b.world.linker().find_class("TdGame.TdMove_Landing")->cdo, "HardLandingHeight", b.world.get_float(b.object("landing"), "HardLandingHeight"));
        b.world.clear_timer(pawn, slide, pawn);
        TdPhysics td{b.world, pawn, pawn_shape(b.world, pawn), g_pawn_info[pawn]};
        world->landing_box = td.extent().x * .9f;
        td.fall(b.number("dt"), int(b.loose("iteration")));
        b.loose("event.moves") = uint32_t(world->moves);
        b.loose("event.traces") = uint32_t(world->traces);
        b.loose("event.timer") = b.world.is_timer_active(pawn, slide, pawn);
    };
}
const pcbench::Register drop("falling", any_fall);
const pcbench::Register guard_drop("bot_falling", any_fall);
const pcbench::Register landing("landing", [](Bench& b) {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    auto* pawn = b.object("self");
    b.on_event = [&b, pawn](const std::string& name) {
        if (b.loose("stops") == (name == "NotifyLanded" ? 1u : name == "Landed" ? 2u : 9u)) b.world.set_byte(pawn, "Physics", uint8_t(b.loose("becomes")));
    };
    // The bench answers a script that says yes or no without telling on_event.
    b.heard = [&b](const std::string& name, Object*, const Bench::Write&) {
        if (name == "NotifyLanded") b.on_event(name);
    };
    return [&b, world, pawn] {
        world->moves = world->traces = 0;
        SweepHit hit;
        hit.actor = b.object("thing");
        hit.normal = vector(b, "normal");
        auto& info = g_pawn_info[pawn];
        auto& count = *reinterpret_cast<int32_t*>(pawn->props + b.world.prop_of(pawn, "FailedLandingCount")->offset);
        info.failed_landings = count;
        TdPhysics td{b.world, pawn, pawn_shape(b.world, pawn), info};
        td.landed(hit, b.number("left"), int(b.loose("iteration")));
        count = info.failed_landings;
        b.loose("event.traces") = uint32_t(world->traces);
    };
});
const pcbench::Register find_base("find_base", [](Bench& b) {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    world->actor = b.object("crate");
    return [&b, world, pawn = b.object("self")] {
        world->moves = world->traces = 0;
        actor_set_physics(b.world, pawn, uint8_t(b.loose("to")), b.loose("given") ? b.object("thing") : nullptr, vector(b, "normal"));
        b.loose("event.traces") = uint32_t(world->traces);
    };
});
const pcbench::Register flight("flight_blows", [](Bench& b) -> std::function<void()> {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    return [&b, world, pawn = b.object("self")] {
        world->moves = world->traces = 0;
        me_fly(b.world, pawn, b.number("dt"));
        b.loose("event.moves") = uint32_t(world->moves);
        b.loose("event.traces") = uint32_t(world->traces);
    };
});
// The links of a guard. Object "spec" is the link and "goal" the node where it ends.
const pcbench::Register link("guard_link", [](Bench& b) {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    return [&b, world] {
        world->moves = world->traces = 0;
        me_prepare_bot_path(b.world, b.object("bot"), b.object("pawn"), b.object("spec"), b.object("goal"));
        if (b.has("event.traces")) b.loose("event.traces") = uint32_t(world->traces);
    };
});
const pcbench::Register from_there("reachable_from", [](Bench& b) {
    auto world = std::make_shared<CannedWorld>(b);
    set_collision_world(world.get());
    world->actor = b.object("wall");
    return [&b, world] {
        world->traces = 0;
        const auto place = [&](const std::string& key) { return Vec3{b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")}; };
        b.loose("ret") = me_bot_clear_way_from(b.world, b.object("pawn"), place("start"), place("end"));
        b.loose("event.traces") = uint32_t(world->traces);
    };
});
}  // namespace
