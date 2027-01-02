#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

#include "../../tools/hull_watch.h"
#include "core/actor_collision.h"
#include "core/kismet.h"
#include "core/me_parkour.h"
#include "core/me_sp01.h"
#include "core/mover_push.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "me_opening_locks.h"
#include "test.h"

using namespace amr;

namespace {
struct TestScene {
    CollisionWorld* previous = collision_world();
    GeometryCollisionWorld scene;
    void use() {
        scene.geometry.finalize();
        set_collision_world(&scene);
    }
    ~TestScene() { set_collision_world(previous); }
};

// "PC" below is a recording of the retail game made with tools/pc_oracle: the
// name is <tape> <segment>. A walking pawn there stands up to 3.15 above its
// floor, because each floor check may lift it by 2.15.
//
// The playtest logged pawn centres and intermittent pad samples. Start on
// the approach and let real input acquire support. Several old Z samples
// are underneath the upper surface of the corresponding PC collision hull.
struct Walk {
    MeWorld& session;
    World& w;
    Vm& vm;
    GameStartup game;
    float dt;

    Vec3 pos() const { return w.get_vec(game.pawn, "Location"); }
    Vec3 velocity() const { return w.get_vec(game.pawn, "Velocity"); }
    const PawnMovementInfo& info() const { return pawn_movement_info(game.pawn); }
    bool walking() const { return w.get_byte(game.pawn, "Physics") == PHYS_Walking && info().on_floor; }

    void tick(int lx = 128, int ly = 0, uint32_t buttons = 0) {
        PadSample pad{};
        pad.dt = dt;
        pad.lx = lx;
        pad.ly = ly;
        pad.buttons = buttons;
        if (!session.tick_pad(pad)) throw std::runtime_error("SP00 walking replay paused");
    }

    void start(Vec3 above, float degrees) {
        const Rot3 rot{0, int(std::lround(degrees * (65536.f / 360.f))), 0};
        auto place = [&](Vec3 p) {
            w.set_vec(game.pawn, "Location", p);
            w.set_vec(game.pawn, "Velocity", {});
            w.set_vec(game.pawn, "Acceleration", {});
            w.set_rot(game.pawn, "Rotation", rot);
            w.set_rot(game.pawn, "DesiredRotation", rot);
            w.set_rot(game.player_controller, "Rotation", rot);
        };
        place(above);
        if (!place_pawn_on_floor(w, game.pawn)) throw std::runtime_error("missing SP00 approach floor");
        const Vec3 anchor = pos();
        for (int i = 0; i < 3; ++i) tick(128, 128);
        place(anchor);
        CHECK_EQ(w.get_byte(game.player_controller, "bIgnoreMoveInput"), 0);
        CHECK_EQ(w.get_byte(game.pawn, "MovementState"), 1);
        CHECK(walking());
    }
};

template<class Replay>
void on_sp00(Replay replay, int hz = 30) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) {
        data = std::getenv("ME_SIM_PERF_PACK");
        alc = std::getenv("ME_SIM_PERF_ALC");
    }
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("SP00 needs both the package and collision directories");
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 walking boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    Walk r{session, w, *runtime.vm, session.start(), 1.f / hz};
    if (!r.game.error.empty() || !r.game.pawn || !r.game.player_controller)
        throw std::runtime_error("SP00 walking startup " + r.game.error);
    me_keep_tutorial_input(w);
    for (int i = 0; i < 30; ++i) r.tick(128, 128);
    replay(r);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

// The rules of the retail game were on in the chapters only: the start of a chapter set them, and the tutorial has its own.
// Each MeWorld sets them now and gives back what was there.
TEST(me_walking_sp00_the_tutorial_has_the_rules_of_the_chapters) {
    const bool before = retail_extent_enabled();
    set_retail_extent(false);
    on_sp00([](Walk& r) {
        CHECK(retail_extent_enabled());
        // The delay before the picture comes back on the first reset of a lesson: Kismet sets it to .1 s.
        const std::string sequence = "Tutorial_p.TheWorld.PersistentLevel.Main_Sequence.";
        auto* set = r.w.linker().find(sequence + "SeqAct_SetFloat_0");
        auto* delay = r.w.linker().find(sequence + "SeqVar_Float_1");
        if (!set || !delay || !r.w.kismet()) throw std::runtime_error("missing SP00 delay");
        CHECK(r.w.get_float(delay, "FloatValue") == 0.f);
        CHECK(r.w.kismet()->activate_input(set, 0));
        for (int i = 0; i < 2; ++i) r.tick(128, 128);
        CHECK(r.w.get_float(delay, "FloatValue") == .1f);
    });
    CHECK(!retail_extent_enabled());
    set_retail_extent(before);
}

// A native HitWall can move a door without executing a script instruction.
// Observe the IDs passed to collision on both sides of that same contact.
TEST(me_walking_refreshes_mover_batch_after_native_hit_wall) {
    on_sp00([](Walk& r) {
        r.start({-4813, -7926, 5890}, 0);
        auto& w = r.w;
        auto* pawn = r.game.pawn;
        auto* door = r.vm.new_object(w.linker().find_class("Engine.InterpActor"), nullptr,
                                     names().make("WalkingDoor"));
        auto* fn = w.vm().find_function(pawn, names().make("HitWall"));
        if (!door || !fn) throw std::runtime_error("missing walking contact fixture");
        struct DoorWorld : GeometryCollisionWorld {
            World& w;
            Object* door;
            CollisionWorld* previous = collision_world();
            std::vector<uint64_t> before, after;
            DoorWorld(World& w, Object* door) : w(w), door(door) {}
            ~DoorWorld() { set_collision_world(previous); }
            bool sweep_cylinder(const Vec3& start, const Vec3& end, float radius, float height,
                                SweepHit* hit, const Vec3* delta, const LineTraceQuery* query) override {
                if (query && query->td_move_extent) {
                    auto& calls = w.get_vec(door, "Location").z > 7000 ? after : before;
                    calls.push_back(query->sweep_batch);
                }
                return GeometryCollisionWorld::sweep_cylinder(start, end, radius, height, hit, delta, query);
            }
        } scene(w, door);
        const Vec3 p = r.pos();
        w.set_vec(door, "Location", p);
        w.set_bool(door, "bCollideActors", true);
        w.set_bool(door, "bBlockActors", true);
        scene.geometry.add_box({p.x, p.y, p.z - 97}, {500, 500, 5});
        scene.geometry.add_box({p.x + 37, p.y, p.z}, {5, 500, 500}, door, nullptr, CollisionSource::Box);
        scene.geometry.finalize();
        set_collision_world(&scene);
        const auto flags = fn->func_flags;
        const auto callback = fn->native_fn;
        const auto* owner = fn->native_owner;
        fn->func_flags |= FUNC_Native;
        fn->native_owner = &w.vm();
        fn->native_fn = [](Vm&, Frame&, Object*, uint8_t*) {
            auto* scene = static_cast<DoorWorld*>(collision_world());
            scene->w.set_vec(scene->door, "Location", {0, 0, 8000});
            scene->w.set_bool(scene->door, "bCollideActors", false);
        };
        w.set_vec(pawn, "Velocity", {300, 0, 0});
        w.set_vec(pawn, "Acceleration", {500, 0, 0});
        tick_pawn(w, pawn, r.dt, 1);
        fn->func_flags = flags;
        fn->native_fn = callback;
        fn->native_owner = owner;
        CHECK(r.info().wall_hits > 0);
        CHECK(scene.before.size() >= 2 && !scene.after.empty());
        if (scene.before.size() < 2 || scene.after.empty()) return;
        // The bump of the door runs script too, so the moves after it are another batch.
        CHECK(scene.before.front() != 0 && scene.before.back() != 0 && scene.before.front() != scene.before.back());
        CHECK(scene.after.front() != 0 && scene.after.front() != scene.before.back());
    });
}

TEST(me_walking_sp00_planks_ramp_and_open_edge) {
    for (int hz : {30, 60}) on_sp00([&](Walk& r) {
        // Different starting phases used to stop at either end of the
        // same piece of litter near the plank (playtest frame 3798).
        for (auto start : {Vec3{-4813, -7926, 5890}, Vec3{-2700, -7924.5f, 5880}}) {
            r.start(start, 0);
            for (int i = 0; i < 5 * hz && r.pos().x < -1970; ++i) r.tick();
            CHECK(r.pos().x >= -1970);
            CHECK(r.velocity().x > 500);
            CHECK(r.walking());
        }

        // No jump. The sloping launch ramp must carry the runner all the
        // way to its lip and then lose support over the actual gap.
        r.start({-2120, -7886, 5890}, 0);
        float approach = 0;
        int uphill = 0;
        for (int i = 0; i < 3 * hz && r.pos().x < -810; ++i) {
            r.tick();
            if (r.pos().x < -1150) approach = r.velocity().x;
            if (r.pos().x > -1060 && r.pos().x < -940 && r.walking()) {
                CHECK(r.velocity().x > .95f * approach);
                CHECK(r.info().floor_normal.z > .95f && r.info().floor_normal.z < .999f);
                ++uphill;
            }
        }
        CHECK(uphill >= 3);
        CHECK(r.pos().x >= -810 && !r.info().on_floor);
        CHECK_EQ(r.w.get_byte(r.game.pawn, "Physics"), PHYS_Falling);
        CHECK(r.velocity().z < 0);
    }, hz);
}

// The barge door that is kicked open in the tutorial, with her in the way of the leaf.
TEST(me_walking_sp00_a_door_that_opens_pushes_her) {
    on_sp00([](Walk& r) {
        auto& w = r.w;
        const std::string level = "Tutorial_p.TheWorld.PersistentLevel.";
        auto* door = w.linker().find(level + "InterpActor_4");
        auto* open = w.linker().find(level + "Main_Sequence.Prefabs.SPT_OnewayDoor_Seq.SeqAct_Interp_0");
        if (!door || !open || !w.kismet()) throw std::runtime_error("missing SP00 door");
        auto* part = w.get_object(door, "CollisionComponent");
        auto& scene = *collision_world();
        Vec3 low, high;
        CHECK(scene.component_box(part, &low, &high));
        const Vec3 hinge = w.get_vec(door, "Location");
        const int shut = w.get_rot(door, "Rotation").yaw;
        r.start({low.x - 37, (low.y + high.y) * .5f, low.z + 100}, 0);
        const Vec3 before = r.pos();
        const auto inside = [&] {
            const auto shape = actor_shape(w, r.game.pawn);
            return scene.overlaps_component(part, shape.location, shape.half_extent);
        };
        CHECK(!inside());
        // The body of the leaf answers, as in a move. A small box in its middle touches none of its faces.
        CHECK(scene.overlaps_component(part, {(low.x + high.x) * .5f, (low.y + high.y) * .5f, (low.z + high.z) * .5f}, {.5f, .5f, .5f}));
        // The automatic player looks at the world through a watch. It has to give the same answers.
        if (auto* level = dynamic_cast<LevelCollisionWorld*>(&scene)) {
            const Vec3 middle{(low.x + high.x) * .5f, (low.y + high.y) * .5f, (low.z + high.z) * .5f};
            HullWatch watch(*level);
            const CollisionWorld& seen = watch;
            Vec3 a, b;
            CHECK_EQ(seen.component_sweeps(), scene.component_sweeps());
            CHECK(seen.component_box(part, &a, &b) && a.x == low.x && b.z == high.z);
            CHECK(seen.overlaps_component(part, middle, {.5f, .5f, .5f}));
        } else CHECK(false);
        CHECK(w.kismet()->activate_input(open, 0));
        for (int i = 0; i < 24; ++i) {
            r.tick(128, 128);
            CHECK(!inside());
        }
        // The leaf turned by more than a quarter and took her round the hinge.
        CHECK(shut - w.get_rot(door, "Rotation").yaw > 16384);
        CHECK(before.y < hinge.y - 40 && r.pos().y > hinge.y + 40);
        CHECK_NEAR(r.pos().z, before.z, 4.f);
        // It rests now, so a jump off it gets no speed.
        const Vec3 speed = w.get_vec(door, "Velocity");
        CHECK(speed.x == 0 && speed.y == 0 && speed.z == 0);
    });
}

// What the PC does with a mover that cannot push her any further (0x00c12f50 and InterpActor.EncroachingOn).
// With bStopOnEncroach the mover stays where it is. Any other goes on through her, and none hurts her. With
// bNoEncroachCheck nobody is asked and nobody is moved. The pushes are sweeps, so she never enters the wall.
TEST(me_walking_sp00_a_mover_that_cannot_push_her_further) {
    enum Kind { Stops, GoesOn, AsksNobody };
    for (Kind kind : {Stops, GoesOn, AsksNobody}) on_sp00([&](Walk& r) {
        auto& w = r.w;
        auto* door = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.InterpActor_4");
        if (!door) throw std::runtime_error("missing SP00 door");
        auto* part = w.get_object(door, "CollisionComponent");
        auto& scene = *collision_world();
        // A flat wall of a hall, 60 units behind her.
        constexpr float kWall = -8443;
        r.start({-1530, kWall + 60, 5910}, 0);
        const Vec3 before = r.pos();
        w.set_bool(door, "bStopOnEncroach", kind == Stops);
        w.set_bool(door, "bNoEncroachCheck", kind == AsksNobody);
        // The leaf stands across her way out, 40 units from her, and closes on the wall.
        const Rot3 turn{0, w.get_rot(door, "Rotation").yaw + 16384, 0};
        w.set_rot(door, "Rotation", turn);
        auto put = [&](Vec3 at) { w.set_vec(door, "Location", at); actor_refresh_collision_components(door); };
        Vec3 at = w.get_vec(door, "Location"), low, high;
        put(at);
        CHECK(scene.component_box(part, &low, &high));
        at = {at.x + before.x - (low.x + high.x) * .5f, at.y + before.y + 70 - low.y, at.z + before.z - 90 - low.z};
        put(at);
        const float start = at.y;
        const float health = w.get_float(r.game.pawn, "Health");
        w.set_vec(door, "Velocity", {0, -180, 0});
        const auto inside = [&] {
            const auto shape = actor_shape(w, r.game.pawn);
            return scene.overlaps_component(part, shape.location, shape.half_extent);
        };
        CHECK(!inside());
        bool caught = false;
        int stopped = 0;
        for (int i = 0; i < 30; ++i) {
            const Vec3 old = at;
            at.y -= 6;
            put(at);
            if (mover_check_encroachment(w, door, old, turn)) {
                put(at = old);
                ++stopped;
            }
            caught |= inside();
            r.tick(128, 128);
            CHECK(r.pos().y > kWall + 30);
            // A leaf that goes on covers her middle. The line that looks for its side then starts inside the hull, and
            // the PC pushes her against that line, so also up and along the wall.
            if (kind == GoesOn && caught) continue;
            CHECK(r.pos().y < before.y + .5f && std::fabs(r.pos().x - before.x) < .5f);
            CHECK_NEAR(r.pos().z, before.z, 3.2f);  // each floor check may lift her by 2.15
        }
        std::printf("    kind %d: the leaf came %.0f, stopped %d times, she went from %.1f to %.1f before the wall, caught %d\n", int(kind),
                    double(start - at.y), stopped, double(before.y - kWall), double(r.pos().y - kWall), caught);
        CHECK(w.get_float(r.game.pawn, "Health") == health);
        CHECK_EQ(w.get_byte(r.game.pawn, "MovementState"), 1);
        const float came = start - at.y, from_wall = r.pos().y - kWall;
        // InterpActor.EncroachingOn answers with bStopOnEncroach: the leaf waits with her between it and the wall.
        if (kind == Stops) CHECK(came == 78 && stopped == 17 && !caught && from_wall < 30.2f);
        // Without it the leaf goes on through her. She is let go on its other side.
        if (kind == GoesOn) CHECK(came == 180 && !stopped && caught && !inside() && from_wall > 50);
        if (kind == AsksNobody) CHECK(came == 180 && !stopped && caught && !inside() && from_wall == before.y - kWall);
    });
}

// MoveActor (0x00c12494): a player whose box begins inside a hull is first put one unit off, against her move and up. Then the
// move goes on from there. Here the leaf of a door reaches .3 into her box, and she walks at it.
TEST(me_walking_sp00_a_box_that_begins_in_a_hull_comes_out) {
    struct Switch { ~Switch() { me_no_hull_push = false; } } back;
    for (const bool off : {false, true}) on_sp00([&](Walk& r) {
        me_no_hull_push = off;
        auto& w = r.w;
        auto* door = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.InterpActor_4");
        if (!door) throw std::runtime_error("missing SP00 door");
        auto* part = w.get_object(door, "CollisionComponent");
        auto& scene = *collision_world();
        r.start({-1530, -8383, 5910}, 90);  // in a hall, a wall far behind
        const Vec3 before = r.pos();
        w.set_rot(door, "Rotation", {0, w.get_rot(door, "Rotation").yaw + 16384, 0});
        Vec3 at = w.get_vec(door, "Location"), low, high;
        w.set_vec(door, "Location", at);
        actor_refresh_collision_components(door);
        CHECK(scene.component_box(part, &low, &high));
        const auto inside = [&] {
            const auto shape = actor_shape(w, r.game.pawn);
            return scene.overlaps_component(part, shape.location, shape.half_extent);
        };
        at = {at.x + before.x - (low.x + high.x) * .5f, at.y + before.y + 40 - low.y, at.z + before.z - 90 - low.z};
        const auto put = [&] { w.set_vec(door, "Location", at); actor_refresh_collision_components(door); };
        for (put(); !inside() && at.y > before.y - 40; put()) at.y -= .0625f;
        at.y -= .3f;
        put();
        CHECK(inside());
        int stuck = 0;
        for (int i = 0; i < 12; ++i) {
            r.tick(128, 0);
            stuck += inside();
        }
        const Vec3 now = r.pos();
        std::printf("    push %s: %d of 12 ticks inside, moved %.3f %.3f %.3f\n", off ? "off" : "on", stuck, double(now.x - before.x),
                    double(now.y - before.y), double(now.z - before.z));
        CHECK_EQ(stuck, off ? 12 : 0);
    });
}

// The pull-up at C12 of the training, recorded in the real game at 30 Hz with the same views (tick 0 is the press of jump).
struct PullUp { int tick; Vec3 at; };
void pulls_up_as_on_the_pc(const PullUp* first, const PullUp* last) {
    on_sp00([&](Walk& r) {
        auto& w = r.w;
        const auto move = [&] { return int(w.get_byte(r.game.pawn, "MovementState")); };
        r.start({-7400, -3169, 4800}, 0);  // on the roof, then in the air before the edge
        const auto view = [&](int yaw) { w.set_rot(r.game.player_controller, "Rotation", {0, yaw, 0}); };
        w.set_vec(r.game.pawn, "Location", {-7506, -3169, 4625});
        w.set_vec(r.game.pawn, "Velocity", {});
        actor_set_physics(w, r.game.pawn, 2);
        w.event_parms(r.game.pawn, "SetMove", [&](Function* fn, uint8_t* args) { args[fn->find_prop(names().make("NewMove"))->offset] = 2; });
        w.set_vec(r.game.pawn, "Location", {-7506, -3169, 4625});
        w.set_vec(r.game.pawn, "Velocity", {});
        for (int i = 0; i < 40 && move() != 3; ++i) view(0), r.tick(128, 0);
        for (int i = 0; i < 20; ++i) view(0), r.tick(128, 128);
        CHECK_EQ(move(), 3);
        const Vec3 hang = r.pos();
        CHECK(std::fabs(hang.x + 7503) < .01f && std::fabs(hang.y + 3169) < .01f && std::fabs(hang.z - 4612.2f) < .01f);
        // She looks to her left while the clip carries her.
        constexpr int views[] = {0, 0, 0, 0, 0, 0, 0, -886, -1772, -2658, -3544, -3807, -4026, -4209, -4362, -4489, -4594, -4681, -4681,
                                 -4681, -4681, -4681, -4757, -4757, -4757, -4837, -4837, -4920, -4920, -5003, -5003, -5003, -5079};
        constexpr int count = int(sizeof views / sizeof *views);
        float worst = 0;
        for (int i = 0; first != last; ++i) {
            view(views[std::min(i, count - 1)]);
            r.tick(128, 2, i < 14 ? MeL1 : 0);
            if (i != first->tick) continue;
            const Vec3 now = r.pos(), want = first++->at;
            const float off = std::max({std::fabs(now.x - want.x), std::fabs(now.y - want.y), std::fabs(now.z - want.z)});
            std::printf("    tick %d: %.3f %.3f %.3f move %d, on the PC %.3f %.3f %.3f\n", i, double(now.x), double(now.y), double(now.z),
                        move(), double(want.x), double(want.y), double(want.z));
            CHECK_EQ(move(), i < 60 ? 10 : 1);
            CHECK(off < .1f);
            worst = std::max(worst, off);
        }
        std::printf("    at most %.4f from the PC\n", double(worst));
    });
}

// The clip carries her straight at the wall although she looks away: the script has the mesh follow her legs, which face it.
TEST(me_parkour_sp00_a_pull_up_goes_straight_at_the_wall_as_on_the_pc) {
    constexpr PullUp pc[] = {{1, {-7503.04199f, -3169, 4627.00781f}}, {8, {-7503.25098f, -3169, 4712.51416f}},
                             {16, {-7505.86133f, -3169, 4715.69238f}}, {24, {-7502.30566f, -3169, 4712.896f}},
                             {30, {-7490.875f, -3169, 4742.1167f}}, {36, {-7476.05078f, -3169, 4769.36816f}}, {41, {-7462.40283f, -3169, 4780.68115f}}};
    pulls_up_as_on_the_pc(std::begin(pc), std::end(pc));
}

// Then the script turns collision on. She is 16 units deep in the roof, and MoveActor (0x00c12494) looks for a free place:
// on the roof, in the same tick. The clip goes on from there, along her body. Before, she stood still in the air for 18 ticks.
TEST(me_parkour_sp00_a_pull_up_comes_out_of_the_roof_as_on_the_pc) {
    constexpr PullUp pc[] = {{41, {-7462.40283f, -3169, 4780.68115f}}, {42, {-7462.90088f, -3169, 4797}}, {43, {-7460.45361f, -3170.2959f, 4798.7959f}},
                             {48, {-7448.52686f, -3176.6123f, 4805.82324f}}, {54, {-7435.84131f, -3183.33032f, 4809.52686f}},
                             {59, {-7433.34326f, -3184.65308f, 4811.625f}}, {60, {-7431.06934f, -3185.85718f, 4812.36572f}}};
    pulls_up_as_on_the_pc(std::begin(pc), std::end(pc));
}

// The last leg of a vault is as long as the timer of the move. A frame that left a little of that time
// gave her a tick with no way to go, and the script then turned her whole speed down the wall.
TEST(me_walking_sp00_a_vault_keeps_its_speed_at_any_frame) {
    struct Step {
        Step() { me_fall_step = 1.f / 60; }
        ~Step() { me_fall_step = 0.f; me_vault_keeps_speed = true; }
    } console;
    // The seeds of the frames that are up to 2 ms longer or shorter than the mean.
    struct { float ms; unsigned seed; } frames[]{{16.6667f, 0}, {33.3333f, 0}, {33.1f, 0}, {33.367f, 0}, {28, 0}, {40, 0},
                                                 {52, 0}, {33.367f, 1}, {33.367f, 2}, {33.367f, 3}, {33.367f, 4},
                                                 {25, 5}, {25, 6}, {16.683f, 7}, {16.683f, 8}};
    auto run = [&](float ms, unsigned seed) { on_sp00([&](Walk& r) {
        unsigned random = seed;
        r.start({2782.2f, -7899, 5900}, 90);
        bool vaulted = false;
        Vec3 after{};
        float leg = 0;  // forward in the last leg
        for (float t = 0; t < 3; t += r.dt) {
            r.dt = ms * .001f;
            if (random) {
                random = random * 1103515245u + 12345u;
                r.dt += (float((random >> 16) % 4001) - 2000.f) * 1.e-6f;
            }
            // L at the rail: at 60 Hz she does not vault by herself.
            r.tick(128, 0, r.pos().y > -7660 ? MeL1 : 0);
            const int move = r.w.get_byte(r.game.pawn, "MovementState");
            if (vaulted && move != 9) { after = r.velocity(); break; }
            if (move == 9 && !vaulted && me_vault_keeps_speed) {
                auto* vault = me_current_move(r.w, r.game.pawn);
                const float timer = r.w.get_float(vault, "Timer");
                const auto part = [&](float left) { r.w.set_float(vault, "Timer", left); return me_fall_part(r.w, r.game.pawn, .016f); };
                CHECK(part(.3f) == .016f && part(.007f) == .007f && part(.01601f) == .01601f);
                CHECK(part(0) == .016f && part(1.e-6f) == .016f);  // no timer, or no time in which she could move
                // Other moves with a place and a timer keep their whole step: a climb here.
                auto* climb = me_move_at(r.w, r.game.pawn, 6);
                CHECK(climb != nullptr);
                r.w.set_byte(r.game.pawn, "MovementState", 6);
                r.w.set_bool(climb, "bUsePreciseLocation", true);
                r.w.set_float(climb, "Timer", .007f);
                CHECK(me_fall_part(r.w, r.game.pawn, .016f) == .016f);
                r.w.set_bool(climb, "bUsePreciseLocation", false);
                r.w.set_float(climb, "Timer", 0);
                r.w.set_byte(r.game.pawn, "MovementState", 9);
                r.w.set_float(vault, "Timer", timer);
            }
            vaulted |= move == 9;
            leg = std::max(leg, r.velocity().y);
        }
        CHECK(vaulted);
        std::printf("    frames of %.2f ms, seed %u: %.1f in the leg, then %.1f forward and %.1f down\n",
                    double(ms), seed, double(leg), double(after.y), double(after.z));
        if (!me_vault_keeps_speed) {
            CHECK(leg > 400 && after.y < 10);
            return;
        }
        // At 60 Hz the leg ends with 573 forward and 453 down: 573 / 731 is .78, and gravity follows.
        CHECK(leg > 400 && after.y > .68f * leg && after.y < .85f * leg);
    }); };
    for (const auto& f : frames) run(f.ms, f.seed);
    me_vault_keeps_speed = false;  // the PC at 30 Hz, me_pc_oracle_sp00_rail_flat
    run(33.3333f, 0);
}

TEST(me_walking_sp00_checkpoint_entry_after_offset_slide) {
    on_sp00([](Walk& r) {
        auto* cp = r.w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdTutorialCheckpoint_4");
        auto* volume = cp ? r.w.get_object(cp, "TouchVolume") : nullptr;
        if (!volume) throw std::runtime_error("missing SP00 rail checkpoint volume");
        // The model bounds overlap the right-hand exit from the pipe.
        // The cooked brush starts further ahead, on approach to the rail.
        const auto bounds = actor_shape(r.w, volume);
        for (auto outside : {Vec3{1347, -7817, 5850}, Vec3{2766, -7829, 5850}}) {
            r.w.set_vec(r.game.pawn, "Location", outside);
            CHECK(shapes_overlap(bounds, actor_shape(r.w, r.game.pawn)));
            CHECK(!volume_encompasses(r.w, volume, r.game.pawn));
        }
        r.w.set_vec(r.game.pawn, "Location", {2772, -7720, 5875});
        CHECK(volume_encompasses(r.w, volume, r.game.pawn));
        r.w.set_vec(r.game.pawn, "Location", {2785, -7443, 5912});
        CHECK(volume_encompasses(r.w, volume, r.game.pawn));
    });
}

TEST(me_walking_sp00_stairs_in_both_directions) {
    on_sp00([](Walk& r) {
        // The narrow opening is between two real railings.
        r.start({2989.5f, -7900, 5880}, 90);
        const float roof = r.pos().z;
        float highest = roof;
        bool on_stairs = false;
        for (int i = 0; i < 50 && r.pos().y < -7300; ++i) {
            r.tick();
            highest = std::max(highest, r.pos().z);
            on_stairs |= r.walking() && r.info().floor_normal.z < .9f;
        }
        // PC sp00_stairs forward: up to 5904.831 from 5850.
        CHECK_NEAR(highest - roof, 54.831f, .1f);
        CHECK(on_stairs && r.walking() && r.pos().y >= -7300 && r.pos().z < roof - 80);

        r.start({2989.5f, -7355, 5800}, -90);
        for (int i = 0; i < 40 && r.pos().y > -7720; ++i) r.tick();
        CHECK(r.walking() && r.pos().y <= -7720);
        // PC sp00_stairs reverse, last tick: 5853.150.
        CHECK_NEAR(r.pos().z, 5853.15f, .1f);

        // Frames 4198 and 4339. Exercise the recorded forward and partial
        // sticks with the logged view angle, including the raised plank.
        r.start({2989.5f, -7700, 5890}, 100.42f);
        for (int i = 0; i < 35 && r.pos().y < -7340; ++i) r.tick(103, 0);
        CHECK(r.walking() && r.pos().y >= -7340);
        r.start({2989.6f, -7610, 5910}, 100.42f);
        for (int i = 0; i < 35 && r.pos().y < -7490; ++i) r.tick(132, 68);
        CHECK(r.walking() && r.pos().y >= -7490);

        // The archived centres were 48 units inside the roof, with the
        // footprint spanning a second roof and the side of the stairway.
        // Restore the old pose directly to exercise a start in overlap.
        for (int stick : {103, 132}) {
            const float x = stick == 103 ? 2989.5f : 2989.6f;
            r.start({x, -7545.3f, 5920}, 100.42f);
            CHECK_NEAR(r.pos().z, 5882.f, .1f);
            r.w.set_vec(r.game.pawn, "Location", {x, -7545.3f, 5834});
            for (int i = 0; i < 22; ++i) r.tick(stick, stick == 103 ? 0 : 68);
            CHECK(r.walking() && r.pos().y > -7490.f);
        }

        // Cross the diagonal plank off centre in both directions. An
        // in-plane triangle edge used to act as a wall on its top face.
        for (int side : {1, -1}) {
            if (side > 0) r.start({2955.657f, -7811.867f, 5980}, 93.635f);
            else r.start({2974.638f, -7355, 5810}, -89.016f);
            const float target = side > 0 ? -7470.f : -7640.f;
            bool hit_wall = false;
            for (int i = 0; i < 40 && (target - r.pos().y) * side > 0; ++i) {
                r.tick();
                hit_wall |= r.info().wall_hits > 0;
            }
            CHECK(!hit_wall);
            CHECK((r.pos().y - target) * side >= 0);
            if (side < 0) {
                // In reverse the outer corner supports the box until
                // the bare roof underneath is more than one step down.
                CHECK(!r.walking() && r.velocity().z < 0);
                CHECK_EQ(r.w.get_byte(r.game.pawn, "Physics"), PHYS_Falling);
                for (int i = 0; i < 10 && !r.walking(); ++i) {
                    r.tick();
                    CHECK(!r.info().wall_hits);
                }
                // PC sp00_stairs offcentre, tick 29: lands at 5852.740.
                CHECK_NEAR(r.pos().z, 5852.74f, .05f);
            }
            CHECK(r.walking());
        }
    });
}

TEST(me_walking_sp00_plank_edge_and_railings) {
    on_sp00([](Walk& r) {
        // The last corner of a sloping plank supports the box. Losing it for a tick can trigger VaultOver on the
        // nearby railing even with no jump input.
        r.start({2814.336f, -7770, 5900}, 90);
        r.w.set_vec(r.game.pawn, "Location", {2814.336f, -7623.661f, 5874.436f});
        r.tick(128, 128);
        CHECK(r.walking());
        // PC sp00_walk_cases bevel_idle_raw: one lift of 2.15 to 5876.586,
        // on a level floor. The .9133 bevel is not what the PC finds there.
        CHECK_NEAR(r.info().floor_normal.z, 1.f, .001f);
        CHECK_NEAR(r.pos().z, 5876.586f, .01f);

        // In the other direction, a supported box must be able to
        // keep moving up the bevel without bumping the plank's end.
        r.start({2974.638f, -7355, 5810}, -89.016f);
        r.w.set_vec(r.game.pawn, "Location", {2977.018f, -7496.059f, 5900.875f});
        r.w.set_vec(r.game.pawn, "Velocity", {8.19f, -485.325f, 0});
        r.tick();
        CHECK(r.walking() && !r.info().wall_hits);
        CHECK(r.pos().y < -7502.f && r.info().floor_normal.z > .999f);
        // PC sp00_walk_cases bevel_up_raw, tick 0: 5902.431.
        CHECK_NEAR(r.pos().z, 5902.43f, .05f);

        // The partial stick crosses the bevel again on the way down.
        // Its steep end face is in the way of the lower stair tread.
        r.start({2973.999f, -7495.389f, 5930}, 100.42f);
        const auto top = r.pos();
        CHECK_NEAR(top.z, 5900.78f, .05f);
        r.w.set_vec(r.game.pawn, "Velocity", {-37.78f, 146.99f, 0});
        // The full footprint still rests on the plank for several ticks.
        for (int i = 0; i < 12 && r.pos().z > top.z - 20.f; ++i) {
            r.tick(132, 68);
            CHECK(r.walking() && !r.info().wall_hits);
        }
        CHECK(r.walking() && r.pos().y > top.y);
        CHECK_NEAR(r.info().floor_normal.z, .833f, .001f);
        CHECK(top.z - r.pos().z > 20.f && top.z - r.pos().z <= 35.f);

        // A narrow roof cap under another plank ends during the slide.
        // The first blocking contact is the adjacent stair, still in reach.
        r.start({2911.5f, -7501.5f, 5930}, 90);
        const auto cap = r.pos();
        CHECK_NEAR(cap.z, 5903.107f, .05f);
        r.w.set_vec(r.game.pawn, "Velocity", {0, 60.f, 0});
        for (int i = 0; i < 12 && r.pos().z > cap.z - 20.f; ++i) {
            r.tick();
            CHECK(r.walking() && !r.info().wall_hits);
        }
        CHECK(r.walking() && r.pos().y > cap.y);
        CHECK_NEAR(r.info().floor_normal.z, .833f, .001f);
        CHECK(cap.z - r.pos().z > 20.f && cap.z - r.pos().z <= 35.f);

        for (float x : {2814.336f, 2820.f, 3014.f, 3060.f}) {
            r.start({x, -7770, 5900}, 90);
            for (int i = 0; i < 34; ++i) r.tick();
            CHECK(r.walking() && r.info().wall_hits > 0);
            // PC sp00_walk_cases rail_a_rest to rail_d_rest, tick 33: every
            // lane stops between -7562.10 and -7562.31.
            CHECK_NEAR(r.pos().y, -7562.2f, 1.f);
            CHECK(r.info().last_wall_normal.y < -.9f);
            for (int i = 0; i < 18; ++i) r.tick(128, 255);
            CHECK(r.pos().y < -7600);
        }

        // At this speed the box leaves the plank more than one step above
        // the roof. PC sp00_walk_cases plank_drop_raw: 5889.150 after two
        // ticks, then it falls. (An older expectation had it step down.)
        r.start({2957.7f, -7595.54f, 5920}, -90);
        CHECK(r.pos().z - 5850.f > 37.f);
        r.w.set_vec(r.game.pawn, "Velocity", {0, -440.f, 0});
        for (int i = 0; i < 2; ++i) {
            r.tick();
            CHECK(r.walking() && !r.info().wall_hits);
        }
        CHECK_NEAR(r.pos().z, 5889.15f, .1f);
        r.tick();
        CHECK(!r.walking() && !r.info().wall_hits);
        CHECK_EQ(r.w.get_byte(r.game.pawn, "Physics"), PHYS_Falling);
        CHECK_NEAR(r.pos().z, 5889.15f, .1f);
    });
}

TEST(me_walking_sp00_sloped_roof) {
    on_sp00([](Walk& r) {
        // Challenge 5 restart, looking along the authored spawn yaw.
        // Cross the old snag with the gradual sprint acceleration.
        r.start({2221.7f, -3884.2f, 5086}, -19443 * (360.f / 65536.f));
        for (int i = 0; i < 45; ++i) r.tick();
        CHECK(r.walking() && r.pos().y < -4450 && r.velocity().y < -500);

        // Frames 4889, 5042 and 5143 meet the same sloping roof from
        // different directions. Its 0.853 normal is walkable on the PC.
        r.start({2995, -4748, 4880}, 180);
        for (int i = 0; i < 40 && r.pos().x > 2500; ++i) r.tick(111);
        CHECK(r.pos().x <= 2500 && r.walking());
        r.start({1788.8f, -4890, 4850}, 90);
        const float low = r.pos().z;
        for (int i = 0; i < 28 && r.pos().y < -4600; ++i) r.tick(114);
        CHECK(r.pos().y >= -4600 && r.pos().z > low + 100 && r.walking());
        r.start({1840.1f, -4650, 4880}, -90);
        for (int i = 0; i < 26 && r.pos().y > -4870; ++i) r.tick(110);
        CHECK(r.pos().y <= -4870 && r.pos().z < low + 10 && r.walking());

        // 5042 and the extra log sample at 5203 are airborne. Verify
        // actual launches and landings in both directions.
        for (int side : {1, -1}) {
            r.start(side > 0 ? Vec3{1788.8f, -4776.3f, 4850} : Vec3{1840.1f, -4768.9f, 4850}, 90 * side);
            const auto start = r.pos();
            const int landings = r.info().landings;
            for (int i = 0; i < 45; ++i) {
                r.tick(side > 0 ? 114 : 110, 0, i < 6 ? MeL1 : 0);
                if (i == 5) CHECK(r.pos().z > start.z + 60 && r.velocity().z > 0);
            }
            CHECK(r.info().landings > landings && r.walking());
            CHECK((r.pos().y - start.y) * side > 120);
        }

        // 5621 was a release beside the roof, with no walkable surface
        // at the recorded height. Do not invent a floor or step through
        // the adjacent wall. The pawn must continue down past the seam.
        // PC sp00_walk_cases seam_raw agrees: pushed out of the wall to
        // y -4991, falling at z 4058 on tick 17.
        r.w.set_vec(r.game.pawn, "Location", {2649.3f, -4977.2f, 4314});
        r.w.set_vec(r.game.pawn, "Velocity", {-2.8f, 0, 0});
        r.w.set_rot(r.game.player_controller, "Rotation", {0, 32768, 0});
        for (int i = 0; i < 18; ++i) r.tick(122);
        CHECK_EQ(r.w.get_byte(r.game.pawn, "Physics"), PHYS_Falling);
        CHECK(r.pos().z < 4250 && r.velocity().z < 0);
    });
}

TEST(me_walking_sp00_actor_candidates_follow_collision_changes) {
    on_sp00([](Walk& r) {
        auto& world = r.w;
        auto* pawn = r.game.pawn;
        auto* component = world.get_object(pawn, "CollisionComponent");
        CHECK(component);
        auto contains = [&](bool sweep) {
            const auto& actors = world.motion_candidates(sweep);
            return std::find(actors.begin(), actors.end(), pawn) != actors.end();
        };
        world.set_bool(pawn, "bCollideActors", true);
        CHECK(contains(false) && contains(true));
        world.set_bool(pawn, "bWorldGeometry", true);
        CHECK(contains(false) && !contains(true));
        world.set_bool(pawn, "bWorldGeometry", false);
        CHECK(contains(true));
        world.set_bool(pawn, "bCollideActors", false);
        CHECK(!contains(false) && !contains(true));
        world.set_bool(pawn, "bCollideActors", true);
        CHECK(contains(false) && contains(true));
        // Swapping the primary component can remove both candidates
        // without changing either actor flag.
        Object* mesh = nullptr;
        auto* mesh_class = world.linker().find_class("Engine.StaticMeshComponent");
        for (auto* a : world.actors()) {
            auto* c = world.get_object(a, "CollisionComponent");
            if (mesh_class && c && c->is_a(mesh_class)) { mesh = c; break; }
        }
        CHECK(mesh);
        if (!mesh) return;
        world.set_object(pawn, "CollisionComponent", mesh);
        CHECK(!contains(false) && !contains(true));
        world.set_object(pawn, "CollisionComponent", component);
        CHECK(contains(false) && contains(true));
    });
}

TEST(me_walking_sp00_stationary_floor_invalidation) {
    on_sp00([](Walk& r) {
        auto* pawn = r.game.pawn;
        r.start({-2120, -7886, 5890}, 0);
        auto* base = r.w.get_object(pawn, "Base");
        CHECK(base);
        if (!base) return;
        const auto start = r.pos();
        const auto origin = r.w.get_vec(base, "Location");
        const auto offset = r.w.get_vec(pawn, "RelativeLocation");
        CHECK_EQ(offset.x, start.x - origin.x);
        CHECK_EQ(offset.y, start.y - origin.y);
        CHECK_EQ(offset.z, start.z - origin.z);
        r.w.set_bool(pawn, "bJustTeleported", true);
        // A pose inside the roof is lifted once, by 2.15, and then kept.
        // PC sp00_walk_cases sunk_raw: 5825 to 5827.150 for all 40 ticks.
        r.w.set_vec(pawn, "Location", {start.x, start.y, start.z - 25.f});
        for (int i = 0; i < 16; ++i) tick_pawn(r.w, pawn, r.dt);
        CHECK_NEAR(r.pos().z, start.z - 25.f + 2.15f, .1f);
        CHECK(!r.w.get_bool(pawn, "bJustTeleported"));
        CHECK(r.walking());
        // Keep the pawn and base fixed. A forced recheck must discover
        // removal of the floor, even when both sticks remain neutral.
        // PC sp00_box_steps gone_idle and gone_forced do the same.
        TestScene empty;
        empty.use();
        r.w.set_bool(pawn, "bForceFloorCheck", false);
        tick_pawn(r.w, pawn, r.dt);
        CHECK(r.walking());
        r.w.set_bool(pawn, "bForceFloorCheck", true);
        tick_pawn(r.w, pawn, r.dt);
        CHECK_EQ(r.w.get_byte(pawn, "Physics"), PHYS_Falling);
        CHECK(!r.w.get_object(pawn, "Base"));
        CHECK(!r.w.get_bool(pawn, "bForceFloorCheck"));
    });
}

TEST(me_walking_sp00_step_limits_and_headroom) {
    on_sp00([](Walk& r) {
        // Isolate the height and clearance boundaries with the same live
        // pawn, physics and shape as the level replays.
        auto* pawn = r.game.pawn;
        const auto shape = actor_shape(r.w, pawn).half_extent;
        const float step = r.w.get_float(pawn, "MaxStepHeight");
        CHECK_NEAR(shape.x, 30, .01);
        CHECK_NEAR(shape.z, 90, .01);
        CHECK_NEAR(step, 35, .01);
        // The boxes of tapes/sp00_box_steps.tape, at the same place: the PC
        // run moved the level's own BlockingVolumes. Their brush contacts,
        // their actors and even the rounding at this height matter.
        constexpr float ground = 20000.f;
        auto add_volume = [&](TestScene& test, const char* name, Vec3 lo, Vec3 hi) {
            auto* volume = r.w.linker().find((std::string("Tutorial_p.TheWorld.PersistentLevel.") + name).c_str());
            if (!volume) throw std::runtime_error("missing SP00 blocking volume");
            test.scene.geometry.add_box({(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2},
                {(hi.x - lo.x) / 2, (hi.y - lo.y) / 2, (hi.z - lo.z) / 2}, volume, nullptr, CollisionSource::Brush);
        };
        auto add_floor = [&](TestScene& test) { add_volume(test, "BlockingVolume_12", {-700, -1539, ground - 570}, {848, 1539, ground}); };
        // The recorder's `put`: a teleport that forgets the old floor.
        auto put = [&](Vec3 at, Vec3 velocity) {
            pawn_set_slide_base(r.w, pawn, nullptr, {0, 0, 1});
            r.w.set_vec(pawn, "Floor", {0, 0, 1});
            r.w.set_bool(pawn, "bJustTeleported", true);
            r.w.set_vec(pawn, "Location", at);
            r.w.set_vec(pawn, "Velocity", velocity);
            r.w.set_vec(pawn, "Acceleration", {});
        };
        auto cross = [&](float height, float clearance, bool pass, float z) {
            TestScene test;
            add_floor(test);
            add_volume(test, "BlockingVolume_11", {0, -589, ground + height - 602}, {1549, 589, ground + height});
            if (clearance > 0) {
                const float ceiling = ground + 2 * shape.z + clearance;
                add_volume(test, "BlockingVolume_18", {-130, -388, ceiling}, {190, 388, ceiling + 40});
            }
            test.use();
            put({-80, 0, ground + shape.z}, {450, 0, 0});
            for (int i = 0; i < 12; ++i) {
                r.w.set_vec(pawn, "Acceleration", {1200, 0, 0});
                tick_pawn(r.w, pawn, r.dt);
            }
            CHECK(r.walking());
            CHECK(pass ? r.pos().x > 60 : r.pos().x < -20);
            CHECK_NEAR(r.pos().z - ground, z, .15f);
        };
        // PC sp00_box_steps, last tick of step35_phys, step36_phys,
        // step40_phys, step42_phys, low15_phys and low25_phys, less the
        // ground's 20000. The lifted pawn clears steps of up to 40.
        cross(step, 0, true, 127.9f);
        cross(step + 1, 0, true, 128.9f);
        cross(40, 0, true, 133.15f);
        cross(42, 0, false, 93.045f);
        cross(15, 20, true, 107.9f);
        cross(25, 20, false, 91.f);

        // A restored overlap may only be lifted through clear space.
        // The recovery never grants the same rise on a normal approach.
        // PC sp00_box_steps step48_phys.
        cross(48, 0, false, 93.045f);
        for (bool ceiling : {false, true}) {
            TestScene test;
            add_floor(test);
            const float start = ground + shape.z - 48.f;
            const float headroom = 6.f;
            const float low = start + shape.z + headroom;
            if (ceiling) add_volume(test, "BlockingVolume_18", {-430, -388, low}, {-110, 388, low + 40});
            test.use();
            put({-300, 0, start}, {});
            // PC sp00_box_steps deep_phys and deep_low: one lift of
            // 2.15 in 23 ticks, with or without the ceiling.
            for (int i = 0; i < 23; ++i) {
                const float before = r.pos().z;
                tick_pawn(r.w, pawn, r.dt);
                CHECK(r.pos().z - before <= 2.151f);
            }
            CHECK_NEAR(r.pos().z, start + 2.15f, .01f);
        }
    });
}

TEST(me_walking_sp00_edge_support_and_escape) {
    on_sp00([](Walk& r) {
        auto* pawn = r.game.pawn;
        // A pending check must inspect the current floor. Simulate a
        // recovery onto the solid approach before the deadline.
        r.start({-2120, -7886, 5890}, 0);
        const auto timer = names().make("SlideOffLedge");
        r.w.set_timer(pawn, .01f, false, timer, pawn);
        const auto roof = r.pos();
        r.tick(128, 128);
        CHECK(r.walking() && !r.w.is_timer_active(pawn, timer, pawn));
        CHECK_NEAR(r.pos().x, roof.x, .01f);
        CHECK_NEAR(r.pos().z, roof.z, .01f);

        const auto shape = actor_shape(r.w, pawn).half_extent;
        // A narrow cap needs both a clear path off the edge and no
        // neighbouring support within stepping distance.
        enum Neighbour { Open, Tread, Wall, SecondRail };
        auto check = [&](float width, float x, Neighbour neighbour, bool leave) {
            TestScene test;
            auto& geometry = test.scene.geometry;
            geometry.add_box({0, 0, -100}, {width / 2, 150, 100});
            if (neighbour == Tread) geometry.add_box({-90, 0, -40}, {75, 150, 20});
            if (neighbour == Wall) geometry.add_box({-48, 0, 80}, {5, 150, 70});
            if (neighbour == SecondRail) geometry.add_box({-36, 0, -100}, {1, 150, 100});
            test.use();
            r.w.set_vec(pawn, "Location", {x, 0, shape.z});
            CHECK(place_pawn_on_floor(r.w, pawn));
            const Vec3 up{0, 0, 1};
            // Travelling along the cap must probe its transverse axis.
            const bool valid = me_check_valid_floor(r.w, pawn, {0, 1, 0}, up, false);
            // TdGame #6555 gives R=30. The escape centre (-33) spans
            // [-63,-3] and starts inside the wall at [-53,-43]. The
            // 22DF probe returns time zero, accepted at 012B7393..9A
            // before the slide flag is read at 012B73B6.
            CHECK_EQ(valid, !leave);
            CHECK_NEAR(r.pos().x, x, .01f);
            CHECK_EQ(me_check_valid_floor(r.w, pawn, {1, 0, 0}, up, true), !leave);
            CHECK_NEAR(r.pos().x, leave ? -(shape.x + width / 2 + 2) : x, .01f);
            CHECK_NEAR(r.pos().z, shape.z, .01f);
        };
        check(20, 0, Open, false);
        check(2, -18, Tread, false);
        check(2, -18, Wall, false);
        check(2, -18, SecondRail, false);
        check(2, -18, Open, true);
    });
}

TEST(me_walking_sp00_scaffold_landing) {
    enum Approach { Standing, Crouching, HardFall };
    for (auto approach : {Standing, Crouching, HardFall}) on_sp00([&](Walk& r) {
        const bool hard = approach == HardFall;
        auto* pawn = r.game.pawn;
        auto& w = r.w;
        const auto timer = names().make("SlideOffLedge");
        r.start({-940, -7886, 5970}, 0);
        for (int i = 0; i < 30 && w.get_byte(pawn, "MovementState") != 2; ++i) r.tick();
        CHECK_EQ(w.get_byte(pawn, "Physics"), PHYS_Falling);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 2);

        // Seed the last approach to the plastic cover, independently of
        // launch speed. The thin scaffold below it tops out at Z=5409.
        // At x -375 the box starts inside the wall and the PC pushes it out
        // first (sp00_walk_cases cover_land). -381.5 is clear of it.
        const int before = r.info().landings;
        w.set_vec(pawn, "Location", {-381.5f, -7886, 5514});
        w.set_vec(pawn, "Velocity", {410, 0, -1200});
        w.set_float(pawn, "EnterFallingHeight", hard ? 6110.f : 5876.f);
        r.tick();
        CHECK_EQ(r.info().landings - before, hard ? 0 : 1);
        if (hard) {
            CHECK(r.velocity().z < -1100);
            // PC sp00_walk_cases clear_hard, tick 0.
            CHECK_NEAR(r.pos().z, 5459.11f, .1f);
        } else {
            // PC sp00_walk_cases clear_land and crouch_land, tick 0. The
            // slide off the cover follows on tick 7 in both.
            CHECK_NEAR(r.pos().z, 5500.f, .1f);
            CHECK(r.walking());
            CHECK_NEAR(w.get_vec(pawn, "Floor").z, 1.f, .01f);
            CHECK_NEAR(w.timer_rate(pawn, timer, pawn), .2f, .001f);
            const uint32_t buttons = approach == Crouching ? uint32_t(MeL2) : 0u;
            r.tick();
            for (int i = 0; i < 3; ++i) r.tick(128, 0, buttons);
            CHECK(r.walking() && w.is_timer_active(pawn, timer, pawn));
            if (approach == Crouching) CHECK_EQ(w.get_byte(pawn, "MovementState"), 15);
            for (int i = 0; i < 3 && r.walking(); ++i) r.tick(128, 0, buttons);
            CHECK(!w.is_timer_active(pawn, timer, pawn));
        }
        CHECK_EQ(w.get_byte(pawn, "Physics"), PHYS_Falling);
        CHECK(!r.info().on_floor && !w.get_object(pawn, "Base"));
        // PC clear_land, crouch_held and clear_hard: a falling pawn's Floor
        // is straight up, never zero.
        CHECK_NEAR(w.get_vec(pawn, "Floor").z, 1.f, .001f);
        CHECK(r.pos().x < -380);
        CHECK(w.get_float(pawn, "EvadeTimer") > 0);
        for (int i = 0; i < 9; ++i) r.tick();
        // PC clear_land tick 16, crouch_off tick 8; in clear_hard the wall
        // starts the timer again and tick 9 still has .1 left.
        CHECK_NEAR(w.get_float(pawn, "EvadeTimer"), hard ? .1f : 0.f, .001f);
        CHECK(r.pos().z < 5480 && r.velocity().z < 0);

        // An explicit switch to a hand move's physics must disarm the
        // old recheck even when its deadline is less than one tick away.
        constexpr uint8_t PHYS_Flying = 4;
        w.set_timer(pawn, .01f, false, timer, pawn);
        CHECK(actor_set_physics(w, pawn, PHYS_Flying));
        CHECK(!w.is_timer_active(pawn, timer, pawn));
    });
}
}  // namespace
