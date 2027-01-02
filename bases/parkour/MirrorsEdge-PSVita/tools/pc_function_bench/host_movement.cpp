// The movement of the pawns (cases_walk.py). The class that moves them is private to the file.
#include "core/me_parkour.h"
#include "core/mover_push.h"
#include "core/natives_engine.h"
#include "contacts.h"
#include "host.h"

namespace amr {
// The case "landing" gives the free place, the far move and the random numbers. The other cases ask the real ones.
bool bench_find_spot(World& w, Object* pawn, Vec3 extent, Vec3& spot);
bool bench_far_move(World& w, Object* actor, Vec3 to);
uint32_t bench_rand();
}  // namespace amr
#define actor_find_spot bench_find_spot
#define actor_checked_far_move bench_far_move
#define core_natives_crt_rand bench_rand
#include "core/movement.cpp"
#undef actor_find_spot
#undef actor_checked_far_move
#undef core_natives_crt_rand

using namespace amr;
using pcbench::Bench;

namespace {
struct Mover {
    PawnShape shape{};
    PawnMovementInfo info{};
};
const pcbench::Register calc_velocity("calc_velocity", [](Bench& b) {
    auto* pawn = b.object("self");
    return [&b, pawn] {
        Mover m;
        TdPhysics td{b.world, pawn, m.shape, m.info};
        td.calc_velocity(b.number("dt"), b.number("limit"), b.number("friction"), b.loose("brake") != 0);
    };
});

Vec3 vector(Bench& b, const std::string& key, int from = 0) {
    return {b.number(key + "+" + std::to_string(from)), b.number(key + "+" + std::to_string(from + 4)), b.number(key + "+" + std::to_string(from + 8))};
}
void keep(Bench& b, const std::string& key, const Vec3& v, int from = 0) {
    const float at[]{v.x, v.y, v.z};
    for (int k = 0; k < 3; ++k) b.number(key + "+" + std::to_string(from + 4 * k)) = at[k];
}
// Answers by the number of the question. The same rule is `drawn` in cases_walk.py.
struct NumberedWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit NumberedWorld(Bench& bench) : b(bench) {}
    static constexpr float near[] = {0, 128, 209, 213, 265, 267};
    bool ask(SweepHit* hit, double x, double y, double z) {
        uint32_t h = b.loose("world") + ++b.loose("event.asks") * 0x9E3779B9u;
        const auto draw = [&] { h = h * 0x0019660Du + 0x3C6EF35Fu; return h >> 16; };
        draw();
        if (draw() % 8 >= b.loose("world.often")) return false;
        const uint32_t kind = draw() % 8;
        const float time = float(draw() % 65) / 64.f;
        const auto wall = "world.wall" + std::to_string(draw() % 4);
        const bool guard = draw() % 8 == 0;
        if (!hit) return true;
        *hit = {};
        hit->hit = true;
        hit->time = kind < 6 ? near[kind] / 4096.f : time;
        const auto n = vector(b, wall);
        hit->normal = 0. + n.x * x + n.y * y + n.z * z > 0. ? vmul(n, -1) : n;  // the wall looks at the one who comes
        hit->actor = b.object(guard ? "guard" : "wall");
        return true;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit* hit, const Vec3* delta, const LineTraceQuery* query) override {
        if (delta->x == 0 && delta->y == 0 && delta->z == 0) return false;
        const auto n = ++b.loose("event.moves");
        if (n <= 12) keep(b, "event.move" + std::to_string(n), *delta);
        if (!ask(hit, delta->x, delta->y, delta->z)) return false;
        if (!b.has("inside")) return true;
        // Only the case "move_actor" asks for what a move does with its contact.
        hit->start_penetrating = b.loose("inside") != 0;
        if (!query || !query->accept || query->accept(query->context, hit->actor, nullptr, hit->source)) return true;
        *hit = {};
        return false;
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
        keep(b, "event.look.start", start);
        keep(b, "event.look.end", end);
        keep(b, "event.look.extent", extent);
        return ask(hit, double(end.x) - start.x, double(end.y) - start.y, double(end.z) - start.z);
    }
    bool point_check(const Vec3&, const Vec3&, SweepHit*, bool, const CollisionActorFilter*) const override { return false; }
    const CollisionStats& stats() const override { return none; }
};
// Runs `call` in that world. `falls_at` is the number of the wall whose script lets her fall.
pcbench::Maker among_walls(std::function<void(Bench&, TdPhysics&)> call) {
    return [call](Bench& b) {
        static std::unique_ptr<NumberedWorld> world;
        world = std::make_unique<NumberedWorld>(b);
        set_collision_world(world.get());
        auto* pawn = b.object("self");
        b.world.set_bool(pawn, "bCollideActors", false);
        b.seen = [&b, pawn](const char* name) {
            const uint32_t after = b.loose("after_fall");
            if (!std::strcmp(name, "MayFall") && b.loose("may_jump")) b.world.set_bool(pawn, "bCanJump", b.loose("may_jump") == 1);
            if (!std::strcmp(name, "Falling") && after != 1) b.world.set_byte(pawn, "Physics", uint8_t(after));
        };
        b.answer = [&b, pawn](Object*, const char* name, const Bench::Write& write, const Bench::Read&) {
            const bool wall = !std::strcmp(name, "HitWall");
            if (!wall && std::strcmp(name, "SetMove")) return;
            auto* fn = b.world.linker().find_function(pawn->cls, names().make(name));
            std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
            write(fn, parms.data());
            if (!wall) {
                auto* check = fn->find_prop(names().make("bCheckCanDo"));
                b.loose("event.SetMove.NewMove") = parms[fn->find_prop(names().make("NewMove"))->offset];
                b.loose("event.SetMove.bCheckCanDo") = bool_get(check, parms.data() + check->offset);
                return;
            }
            Vec3 normal;
            std::memcpy(&normal, parms.data() + fn->find_prop(names().make("HitNormal"))->offset, sizeof normal);
            keep(b, "event.wall", normal);
            if (b.loose("event.HitWall") == b.loose("falls_at")) b.world.set_byte(pawn, "Physics", uint8_t(b.loose("falls_to")));
        };
        return [&b, call, pawn] {
            Mover m;
            m.shape.radius = 30;
            m.shape.half_height = 90;
            TdPhysics td{b.world, pawn, m.shape, m.info};
            for (const auto* key : {"asks", "moves", "HitWall"}) b.loose(std::string("event.") + key) = 0;
            call(b, td);
        };
    };
}
const pcbench::Register step_up("step_up", among_walls([](Bench& b, TdPhysics& td) {
    SweepHit h{};
    h.hit = true;
    h.time = b.number("hit+32");
    h.normal = vector(b, "hit", 20);
    h.actor = b.object("wall");
    td.step_up(vector(b, "want"), vector(b, "delta"), h);
    b.number("hit+32") = h.time;
    keep(b, "hit", h.normal, 20);
}));
const pcbench::Register move_actor("move_actor", [](Bench& b) {
    auto run = among_walls([](Bench& b, TdPhysics& td) {
        for (const auto* key : {"bumps", "Bump"}) b.loose(std::string("event.") + key) = 0;
        const auto h = td.move(vector(b, "delta"), b.loose("flags"));
        b.number("hit+32") = h.time;
        b.loose("event.actor") = !h.actor ? 0 : h.actor == b.object("wall") ? 1 : 2;
    })(b);
    // Who hears of the bump, in which order, and the normal of the last one.
    b.answer = [&b](Object* actor, const char* name, const Bench::Write& write, const Bench::Read&) {
        if (std::strcmp(name, "Bump")) return;
        auto* fn = b.world.linker().find_function(actor->cls, names().make(name));
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        write(fn, parms.data());
        Vec3 normal;
        std::memcpy(&normal, parms.data() + fn->find_prop(names().make("HitNormal"))->offset, sizeof normal);
        keep(b, "event.bump", normal);
        b.loose("event.bumps") = b.loose("event.bumps") * 4 + (actor == b.object("self") ? 1 : actor == b.object("wall") ? 2 : 3);
    };
    return run;
});
const pcbench::Register move_smooth("move_smooth", among_walls([](Bench& b, TdPhysics& td) { td.move_smooth(vector(b, "delta")); }));
// The world of a mover that comes to stand in two pawns. It answers by the number of the pawn.
struct NumberedPush final : PushSteps {
    Bench& b;
    explicit NumberedPush(Bench& bench) : b(bench) {}
    std::string of(Object* pawn) const { return pawn == b.object("she") ? "she" : "he"; }
    void told(int what, Object* pawn) {
        auto& trail = b.loose("event.trail");
        trail = trail * 31 + uint32_t(what) * 2 + (pawn == b.object("she"));
    }
    bool has(Object* pawn) const { return b.loose(of(pawn) + "_reached") && b.loose(of(pawn) + "_blocked") && !b.world.get_object(pawn, "Base"); }
    std::vector<Object*> reached(Object*) override {
        std::vector<Object*> list;
        for (const char* name : {"she", "he"})
            if (has(b.object(name))) list.push_back(b.object(name));
        return list;
    }
    bool blocked(Object*, Object* pawn) override { return has(pawn); }
    bool overlaps(Object* pawn, Object*) override {
        told(1, pawn);
        return b.loose(of(pawn) + (++b.loose("event.asked." + of(pawn)) == 1 ? "_still" : "_held"));
    }
    bool line(Object*, const Vec3& start, const Vec3& end, Vec3* normal) override {
        keep(b, "event.line.start", start);
        keep(b, "event.line.end", end);
        *normal = vector(b, "normal");
        return b.loose("met");
    }
    void moved(int what, Object* pawn, const Vec3& delta) {
        told(what, pawn);
        const auto name = "event." + of(pawn) + ".move" + std::to_string(++b.loose("event.moves." + of(pawn)));
        keep(b, name, delta);
        b.loose("event.open") = b.loose("event.open") * 2 + b.world.get_bool(b.object("self"), "bBlockActors");
        const auto at = b.world.get_vec(pawn, "Location");
        b.world.set_vec(pawn, "Location", {at.x + delta.x, at.y + delta.y, at.z + delta.z});
    }
    void move_smooth(Object* pawn, const Vec3& delta) override { moved(2, pawn, delta); }
    void move(Object* pawn, const Vec3& delta) override { moved(3, pawn, delta); }
    bool encroaching_on(Object*, Object* pawn) override {
        told(4, pawn);
        return b.loose(of(pawn) + "_no");
    }
    void ran_into(Object*, Object* pawn) override { told(5, pawn); }
    void encroached_by(Object* pawn, Object*) override { told(6, pawn); }
};
const pcbench::Register mover_push("mover_push", [](Bench& b) {
    return [&b] {
        auto* mover = b.object("self");
        for (const char* key : {"trail", "open", "asked.she", "asked.he", "moves.she", "moves.he"}) b.loose(std::string("event.") + key) = 0;
        const Vec3 from = b.world.get_vec(mover, "Location"), to = vector(b, "to");
        const Rot3 old = b.world.get_rot(mover, "Rotation");
        b.world.set_vec(mover, "Location", to);
        b.world.set_rot(mover, "Rotation", {int(b.loose("turn+0")), int(b.loose("turn+4")), int(b.loose("turn+8"))});
        NumberedPush steps(b);
        const bool no = push_reached_pawns(b.world, mover, from, old, steps);
        b.loose("ret") = no;
        // Without collision the PC leaves the new pose to its caller.
        if (!no && b.world.get_bool(mover, "bCollideActors")) return;
        b.world.set_vec(mover, "Location", from);
        b.world.set_rot(mover, "Rotation", old);
    };
});
// What is left of the tick goes to the next kind of movement. The case compares it.
const pcbench::Register walk("walk", among_walls([](Bench& b, TdPhysics& td) {
    int iteration = int(b.loose("iteration"));
    float left = 0;
    b.loose("event.goes_on") = td.walk_steps(b.number("dt"), iteration, left);
    b.number("event.left") = b.loose("event.goes_on") ? left : 0;
    b.loose("event.iteration") = b.loose("event.goes_on") ? iteration : 0;
}));
const pcbench::Register start_physics("start_physics", among_walls([](Bench& b, TdPhysics& td) { td.dispatch(b.number("dt"), int(b.loose("iteration"))); }));
const pcbench::Register perform_physics("perform_physics", [](Bench& b) {
    auto* pawn = b.object("self");
    return [&b, pawn] { me_tick_player_move(b.world, pawn, b.number("dt")); };
});
const pcbench::Register walk_acceleration("walk_acceleration", [](Bench& b) {
    auto* pawn = b.object("self");
    auto* fn = b.world.linker().find_function(pawn->cls, names().make("GetWalkAcceleration"));
    return [&b, pawn, fn] {
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        const char* given[] = {"forward", "strafe", "turn", "dt"};
        size_t n = 0;
        for (const Property* p : fn->own_props)
            if (p->prop_flags & CPF_Parm && !(p->prop_flags & CPF_ReturnParm) && n < 4) std::memcpy(parms.data() + p->offset, &b.loose(given[n++]), 4);
        b.vm.call(pawn, fn, parms.data(), true);
        Vec3 out;
        std::memcpy(&out, parms.data() + fn->return_prop->offset, sizeof out);
        keep(b, "out", out);
    };
});
const pcbench::Register set_base("set_base", [](Bench& b) {
    auto *self = b.object("self"), *wall = b.object("wall");
    auto* fn = b.world.linker().find_function(self->cls, names().make("SetBase"));
    const auto list = [&b](Object* base) -> std::vector<Object*> {
        auto* p = b.world.prop_of(base, "Attached");
        const auto& array = *reinterpret_cast<const ScriptArray*>(base->props + p->offset);
        auto* const* items = static_cast<Object* const*>(array.data);
        return {items, items + array.num};
    };
    b.seen = [&b, self, wall, list](const char* event) {
        if (std::strcmp(event, "Attach") && std::strcmp(event, "Detach")) return;
        const std::string name = std::string("event.") + event;
        b.loose(name + ".base") = b.world.get_object(self, "Base") != nullptr;
        b.number(name + ".place") = b.world.get_vec(self, "RelativeLocation").x;
        b.loose(name + ".listed") = !list(event[0] == 'A' ? wall : b.object("guard")).empty();
    };
    return [&b, self, wall, fn, list] {
        Object* old = b.world.get_object(self, "Base");
        for (const char* label : {"wall", "guard"}) {
            auto* p = b.world.prop_of(b.object(label), "Attached");
            auto& array = *reinterpret_cast<ScriptArray*>(b.object(label)->props + p->offset);
            array_resize(array, 0, sizeof(Object*));
            if (old != b.object(label) || b.world.get_bool(old, "bWorldGeometry")) continue;
            array_resize(array, 1, sizeof(Object*));
            std::memcpy(array.data, &self, sizeof self);
        }
        const bool stood = old && !list(old).empty();
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        Object* to = b.loose("new") ? wall : nullptr;
        const Vec3 floor = vector(b, "floor");
        for (const Property* p : fn->own_props) {
            if (p->name == names().make("NewBase")) std::memcpy(parms.data() + p->offset, &to, sizeof to);
            if (p->name == names().make("NewFloor")) std::memcpy(parms.data() + p->offset, &floor, sizeof floor);
        }
        b.vm.call(self, fn, parms.data(), true);
        Object* now = b.world.get_object(self, "Base");
        b.loose("event.struck") = stood && now != old && list(old).empty();
        b.loose("event.listed") = now != old && !list(wall).empty();
    };
});
const auto tied = [](Bench& b) -> std::function<void()> {
    auto *self = b.object("self"), *guard = b.object("guard");
    return [&b, self, guard] {
        auto* list = b.world.prop_of(guard, "Attached");
        array_resize(*reinterpret_cast<ScriptArray*>(guard->props + list->offset), 0, sizeof(Object*));
        const auto* fn = b.world.linker().find_function(self->cls, names().make("SetHardAttach"));
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        for (const Property* p : fn->own_props) bool_set(p, parms.data() + p->offset, b.loose("tie") != 0);
        b.vm.call(self, const_cast<Function*>(fn), parms.data(), true);
    };
};
const pcbench::Register pull("world_gravity", [](Bench& b) -> std::function<void()> { return [&b] { b.number("ret") = actor_gravity_z(b.world, b.object("who")); }; });
const pcbench::Register hard("hard_attach", tied), hard_pawn("hard_attach_pawn", tied);
}  // namespace

namespace walls {
#include "host_wall.inc"
}
namespace contact {
#include "host_contact.inc"
}

namespace amr {
bool bench_find_spot(World& w, Object* pawn, Vec3 extent, Vec3& spot) {
    auto& b = *pcbench::current;
    if (!b.has("spot.found")) return actor_find_spot(w, pawn, extent, spot);
    if (!b.loose("spot.found")) return false;
    keep(b, "event.box", extent);
    spot = vadd(spot, vector(b, "spot"));
    return true;
}
bool bench_far_move(World& w, Object* actor, Vec3 to) {
    if (pcbench::current->has("fits") && !pcbench::current->loose("fits")) return false;
    if (!pcbench::current->has("spot.found") && !pcbench::current->has("fits")) return actor_checked_far_move(w, actor, to);
    w.set_vec(actor, "Location", to);
    return true;
}
uint32_t bench_rand() {
    auto& b = *pcbench::current;
    return b.has("draw0") ? b.loose("draw" + std::to_string(b.loose("event.draws")++)) : core_natives_crt_rand();
}
}  // namespace amr
