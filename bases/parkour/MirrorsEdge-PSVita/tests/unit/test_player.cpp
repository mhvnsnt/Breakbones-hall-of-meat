// Synthetic tests for the local player, the player tick order and the pawn
// movement natives. The packages declare only what these paths read: Engine's
// Actor/Pawn/Controller/LocalPlayer/PlayerInput/Camera classes, the two events
// LocalPlayer calls on the controller, and a tiny level that holds the pawn.
#include <stdexcept>

#include "player_fixture.h"
#include "watched_fields.h"
#include "core/streaming.h"
#include "core/me_navigation.h"
#include "core/bound_reads.h"

TEST(bound_reads_follow_class_and_level_unload) {
    struct Reads {
        explicit Reads(Class* cls) : speed(cls, "GroundSpeed") {}
        bound::Scalar speed;
    };
    Synth s;
    s.eng.add_class("Level", s.eng.imp("Core", "Class", "Object"), {}, {});
    s.eng.add_class("Runner", s.object_cls, {{"GroundSpeed", s.eng.floatp}}, {});
    Linker lk;
    lk.add_package(Package::load("Engine", s.eng.b.build(), nullptr));
    CHECK(lk.link());
    Vm vm(lk);
    World w(lk, vm);
    Pkg room;
    const int level = room.new_export(room.imp("Engine", "Class", "Level"), 0, "PersistentLevel");
    const int actor = room.new_export(room.imp("Engine", "Class", "Actor"), level, "Visitor");
    for (int id : {level, actor}) {
        auto& body = room.b.body(id);
        body.i32(0);
        room.b.put_name(body, "None");
    }
    room.b.body(level).i32(level).i32(1).i32(actor);
    std::vector<Object*> exports;
    std::string error;
    CHECK(lk.link_package(Package::load("Room", room.b.build(), &error), &exports, &error));
    InstanceStats stats;
    CHECK(instantiate_all(lk, &stats));
    auto* runner = vm.new_object(lk.find_class("Engine.Runner"), nullptr, names().make("Runner0"));
    auto* visitor = lk.find("Room.PersistentLevel.Visitor");
    if (!runner || !visitor) throw std::runtime_error("missing test actors");
    CHECK_EQ(w.adopt_streamed_level(visitor->outer, {visitor}), size_t(1));
    w.set_float(runner, "GroundSpeed", 31.f);
    w.set_float(visitor, "GroundSpeed", 52.f);
    auto first = bound::bind<Reads>(w, runner, false);
    auto other = bound::bind<Reads>(w, visitor, false);
    CHECK(first->speed.prop && other->speed.prop && first->speed.prop->offset != other->speed.prop->offset);
    CHECK_EQ(first->speed(w, runner), 31.f);
    CHECK_EQ(other->speed(w, visitor), 52.f);
    w.set_float(runner, "GroundSpeed", 63.f);
    CHECK_EQ(first->speed(w, runner), 63.f);
    CHECK(bound::bind<Reads>(w, runner, false) == first);
    ObjectSet removed(exports.begin(), exports.end());
    w.remove_level(removed);
    CHECK(lk.unload_package("Room", removed));
    auto next = bound::bind<Reads>(w, runner, false);
    CHECK(next != first);
    CHECK_EQ(next->speed(w, runner), 63.f);
    CHECK_EQ(bound::bind<Reads>(w, runner, true)->speed(w, runner), 63.f);
}

TEST(player_creates_local_player_and_input) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pc = f.make("Engine.PlayerController");
    CHECK(pc != nullptr);
    if (!pc) return;
    pc->outer = f.world->world_info() ? f.world->world_info()->outer : nullptr;
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(pc, &why));
    CHECK(why.empty());
    CHECK(player.object() != nullptr);
    CHECK(player.controller() == pc);
    CHECK(player.player_input() != nullptr);
    CHECK(player.player_camera() != nullptr);
    CHECK(g_order.size() == 2 && g_order[0] == "init_input" && g_order[1] == "camera");
    CHECK(int_prop(player.object(), "CurrentNetSpeed") > 0);
    CHECK(int_prop(player.object(), "ControllerId") == 0);
    Object* pc_player = nullptr;
    Property* pp = pc->cls->find_prop(names().make("Player"));
    if (pp) std::memcpy(&pc_player, pc->props + pp->offset, sizeof pc_player);
    CHECK(pc_player == player.object());

    // A second create is refused; the PlayerInput outlives the first call.
    g_order.clear();
    CHECK(!player.create(pc, &why));
}

TEST(player_axes_and_tick) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pc = f.make("Engine.PlayerController");
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(pc, &why));
    if (!player.player_input()) return;
    player.begin_frame();
    player.set_axis("aBaseY", 1.f);
    player.set_axis("aTurn", -0.5f);
    CHECK_NEAR(player.axis("aBaseY"), 1.f, 1e-6);
    CHECK_NEAR(player.axis("aTurn"), -0.5f, 1e-6);
    g_axis_seen = -1.f;
    g_player_dt = 0.f;
    player.tick(0.25f);
    CHECK_NEAR(g_player_dt, 0.25f, 1e-6);
    CHECK_NEAR(g_axis_seen, 1.f, 1e-6);
    CHECK_EQ(player.ticks(), 1);
    player.set_axis("not_an_axis", 1.f);
    CHECK_EQ(player.axis("not_an_axis"), 0.f);
    // begin_frame zeroes the accumulators the script PlayerInput adds into.
    player.begin_frame();
    CHECK_EQ(player.axis("aBaseY"), 0.f);
    CHECK_EQ(player.axis("aTurn"), 0.f);
}

TEST(world_class_cursor_survives_nested_walks_and_membership_changes) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    auto* pawn = f.lk.find_class("Engine.Pawn");
    auto* actor = f.lk.find_class("Engine.Actor");
    auto* first = f.level_pawn_obj();
    CHECK(pawn && actor && first);
    if (!pawn || !actor || !first) return;
    size_t outer = 0;
    CHECK(w.next_actor_of_class(pawn, &outer) == first);
    std::string why;
    auto* second = w.spawn(pawn, nullptr, Name{}, Vec3{}, Rot3{}, nullptr, &why);
    auto* third = w.spawn(pawn, nullptr, Name{}, Vec3{}, Rot3{}, nullptr, &why);
    CHECK(second && third);
    if (!second || !third) return;
    size_t nested = 0;
    while (w.next_actor_of_class(actor, &nested)) {}
    CHECK(w.next_actor_of_class(pawn, &outer) == second);
    nested = 0;
    CHECK(w.next_actor_of_class(pawn, &nested) == first);
    CHECK(w.next_actor_of_class(pawn, &outer) == third);
    CHECK(!w.next_actor_of_class(pawn, &outer));
    CHECK(w.destroy(second));
    CHECK(w.next_actor_of_class(pawn, &nested) == third);
    CHECK(!w.next_actor_of_class(pawn, &nested));
    // The cursor is an actor index, including when a caller starts between matches.
    for (size_t from = 0; from <= w.actors().size() + 1; ++from) {
        size_t cursor = from;
        size_t i = from;
        while (i < w.actors().size() && !w.actors()[i]->is_a(pawn)) ++i;
        CHECK(w.next_actor_of_class(pawn, &cursor) == (i < w.actors().size() ? w.actors()[i] : nullptr));
        CHECK_EQ(cursor, i < w.actors().size() ? i + 1 : w.actors().size());
    }
}

TEST(world_tick_runs_actor_then_pawn_then_player) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    put_byte_prop(pawn, "Physics", PHYS_Walking);
    put_float_prop(pawn, "GroundSpeed", 400.f);
    put_float_prop(pawn, "AccelRate", 2048.f);
    put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 0.f, 0.f});
    put_vec_prop(pawn, "Location", Vec3{0.f, 0.f, 10.f});
    put_vec_prop(pawn, "Velocity", Vec3{0.f, 0.f, 0.f});

    Object* pc = f.make("Engine.PlayerController");
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(pc, &why));
    f.world->set_local_player(&player);
    g_order.clear();
    f.world->tick(0.1f);
    // The adopted actors tick before the player; the pawn's physics runs in the
    // actor list before PlayerTick.
    bool actor_before_player = false;
    for (size_t i = 0; i < g_order.size(); ++i) {
        if (g_order[i] == "actor_tick") actor_before_player = true;
        if (g_order[i] == "player_tick") CHECK(actor_before_player);
    }
    CHECK(!g_order.empty() && g_order.back() == "player_tick");
    CHECK_NEAR(vec_prop(pawn, "Velocity").x, 204.8f, 0.5f);
    CHECK(vec_prop(pawn, "Location").z == 10.f);
}

TEST(movement_natives_walk_and_desired_rotation) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    put_byte_prop(pawn, "Physics", PHYS_Walking);
    put_float_prop(pawn, "GroundSpeed", 400.f);
    put_float_prop(pawn, "AccelRate", 2048.f);
    put_vec_prop(pawn, "Location", Vec3{0.f, 0.f, 100.f});
    put_vec_prop(pawn, "Velocity", Vec3{0.f, 0.f, 0.f});
    put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 0.f, 0.f});
    float moved = 0.f;
    for (int i = 0; i < 10; ++i) moved += tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 v = vec_prop(pawn, "Velocity");
    CHECK_NEAR(v.x, 400.f, 0.5f);
    CHECK_NEAR(v.z, 0.f, 1e-6);
    CHECK_NEAR(vec_prop(pawn, "Location").z, 100.f, 1e-6);
    CHECK(moved > 0.f);
    // Stopping decelerates with the physics volume's GroundFriction until the
    // velocity reaches zero.
    put_vec_prop(pawn, "Acceleration", Vec3{0.f, 0.f, 0.f});
    for (int i = 0; i < 30; ++i) tick_pawn(*f.world, pawn, 0.1f);
    CHECK_NEAR(vec_prop(pawn, "Velocity").x, 0.f, 0.01f);
    CHECK_NEAR(vec_prop(pawn, "Location").z, 100.f, 1e-6);

    // DesiredRotation: 20000 units/s = 2000 units in 0.1 s.
    put_byte_prop(pawn, "Physics", PHYS_Walking);
    Rot3 start{0, 1000, 0}, rate{0, 20000, 0};
    Property* r = pawn->cls->find_prop(names().make("Rotation"));
    Property* rr = pawn->cls->find_prop(names().make("RotationRate"));
    Property* dr = pawn->cls->find_prop(names().make("DesiredRotation"));
    Property* set = pawn->cls->find_prop(names().make("bDesiredRotationSet"));
    std::memcpy(pawn->props + r->offset, &start, 12);
    std::memcpy(pawn->props + rr->offset, &rate, 12);
    Rot3 want{0, 5000, 0};
    std::memcpy(pawn->props + dr->offset, &want, 12);
    bool_set(set, pawn->props + set->offset, true);
    tick_desired_rotation(*f.world, pawn, 0.1f);
    Rot3 now{};
    std::memcpy(&now, pawn->props + r->offset, 12);
    CHECK_EQ(now.yaw, 3000);
    CHECK(bool_get(set, pawn->props + set->offset));
    want.yaw = 3000;
    std::memcpy(pawn->props + dr->offset, &want, 12);
    tick_desired_rotation(*f.world, pawn, 0.1f);
    CHECK(!bool_get(set, pawn->props + set->offset));
}

TEST(pawn_natives_remote_view_and_special_move) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    Function* set = static_cast<Function*>(f.lk.find("Engine.Pawn.SetRemoteViewPitch"));
    Function* doing = static_cast<Function*>(f.lk.find("Engine.Pawn.IsDoingASpecialMove"));
    CHECK(set != nullptr && doing != nullptr);
    if (!set || !doing) return;
    std::vector<uint8_t> buf(size_t(std::max(set->props_size, 16)), 0);
    int32_t pitch = 32768;
    std::memcpy(buf.data() + int_parm(set, "NewRemoteViewPitch"), &pitch, 4);
    f.vm.call(pawn, set, buf.data());
    CHECK_EQ(byte_prop(pawn, "RemoteViewPitch"), 128u);

    put_byte_prop(pawn, "SpecialMove", 0);
    std::vector<uint8_t> b2(size_t(std::max(doing->props_size, 16)), 0);
    f.vm.call(pawn, doing, b2.data());
    CHECK(!bool_get(doing->return_prop, b2.data() + doing->return_prop->offset));
    put_byte_prop(pawn, "SpecialMove", 3);
    std::vector<uint8_t> b3(size_t(std::max(doing->props_size, 16)), 0);
    f.vm.call(pawn, doing, b3.data());
    CHECK(bool_get(doing->return_prop, b3.data() + doing->return_prop->offset));
}

// ---------------------------------------------------------------------------
// Pawn physics over synthetic collision geometry: step up, wall slide, fall
// and Landed, the walkable slope limit and the initial floor placement.
// ---------------------------------------------------------------------------
TEST(movement_collision_step_up) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{2000.f, 1000.f, 10.f});  // floor top 0
    cw.geometry.add_box(Vec3{590.f, 0.f, 10.f}, Vec3{500.f, 1000.f, 10.f});  // step top 20
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, Vec3{0.f, 0.f, 78.f}, PHYS_Walking);
    put_vec_prop(pawn, "Acceleration", Vec3{400.f, 0.f, 0.f});
    for (int i = 0; i < 10; ++i) tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK(loc.x > 180.f);
    CHECK_NEAR(loc.z, 98.f, 1.5f);  // 78 + the 20-unit step
    CHECK(pawn_movement_info(pawn).on_floor);
    CHECK_NEAR(pawn_movement_info(pawn).floor_normal.z, 1.f, 1e-3);
    set_collision_world(nullptr);
}

TEST(movement_collision_wall_slide) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{2000.f, 2000.f, 10.f});  // floor top 0
    cw.geometry.add_box(Vec3{200.f, 0.f, 100.f}, Vec3{10.f, 2000.f, 100.f}); // wall x 190..210
    cw.geometry.finalize();
    set_collision_world(&cw);
    g_hit_wall = 0;
    g_wall_normal = Vec3{0.f, 0.f, 0.f};
    reset_pawn(pawn, Vec3{0.f, 0.f, 78.f}, PHYS_Walking);
    put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 2048.f, 0.f});
    for (int i = 0; i < 20; ++i) tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 loc = vec_prop(pawn, "Location");
    // Stopped at the wall (its -X face is at 190; the inscribed box's half
    // width is 34/sqrt(2) = 24.04) and still moving along +Y.
    CHECK_NEAR(loc.x, 166.f, 2.f);
    CHECK(loc.y > 300.f);
    CHECK(g_hit_wall > 0);
    CHECK(g_wall_normal.x < -0.9f);
    CHECK(pawn_movement_info(pawn).on_floor);
    set_collision_world(nullptr);
}

TEST(movement_collision_rising_pawn_can_slide_up_a_wall_corner) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box({0.f, 0.f, -10.f}, {1000.f, 1000.f, 10.f});
    cw.geometry.add_box({200.f, 0.f, 250.f}, {10.f, 1000.f, 250.f});
    cw.geometry.add_box({0.f, 200.f, 250.f}, {1000.f, 10.f, 250.f});
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, {165.9f, 165.9f, 78.f}, PHYS_Falling);
    put_vec_prop(pawn, "Velocity", {200.f, 200.f, 840.f});
    tick_pawn(*f.world, pawn, 1.f / 30.f);
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK_NEAR(loc.x, 166.f, .2f);
    CHECK_NEAR(loc.y, 166.f, .2f);
    CHECK(loc.z > 100.f);
    CHECK(vec_prop(pawn, "Velocity").z > 0.f);
    CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Falling));
    set_collision_world(nullptr);
}

namespace {

template <typename CheckWorld>
void with_cooked_pawn_world(Fixture& f, CollisionGeometry& geometry, CheckWorld check) {
    geometry.finalize();
    char path[] = "/tmp/amr-pawn-wall-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    const std::vector<uint8_t> key{1, 2, 3, 4, 5, 6, 7, 8};
    for (unsigned format : {1u, 3u}) {
        std::string error;
        const bool saved = format == 1
            ? geometry.save_level_cooked(path, f.lk, key, {}, &error)
            : geometry.save_level_instanced(path, f.lk, key, {}, &error);
        CHECK(saved);
        if (!saved) continue;
        auto loaded = std::make_unique<CollisionGeometry>();
        const bool read = loaded->load_level_cooked(path, f.lk, key, {}, &error, format);
        CHECK(read);
        if (!read) continue;
        CHECK_EQ(loaded->is_instanced(), format == 3);
        LevelCollisionWorld cw;
        CHECK(cw.adopt("fixture", std::move(loaded)));
        set_collision_world(&cw);
        check(cw);
        set_collision_world(nullptr);
    }
    std::remove(path);
}

constexpr float kPawnHalfWidth = kDefaultCollisionRadius * 0.70710678f;

}  // namespace

TEST(movement_collision_floor_contact_keeps_later_wall_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;

    constexpr float floor_z = 116704.f;
    constexpr float wall_y = 2380.f;
    const Vec3 extent{kPawnHalfWidth, kPawnHalfWidth, kDefaultCollisionHalfHeight};
    for (float rise : {floor_z - std::nextafter(floor_z, 0.f), 0.5f, 20.f, 100.f}) {
        CollisionGeometry geometry;
        geometry.add_triangle({34336.f, 2336.f, floor_z}, {33952.f, 2688.f, floor_z - rise},
                              {33952.f, 2336.f, floor_z});
        geometry.add_box({34138.f, wall_y - 10.f, floor_z + 150.f}, {100.f, 10.f, 150.f});
        with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld& cw) {
            Vec3 start{34138.f, 2406.f, floor_z + kDefaultCollisionHalfHeight};
            if (rise >= 0.5f) {
                reset_pawn(pawn, start, PHYS_Walking);
                CHECK(place_pawn_on_floor(*f.world, pawn));
                start = vec_prop(pawn, "Location");
            } else {
                const Vec3 end{start.x, start.y - 20.f, start.z};
                const auto contact = cw.trace(start, end, extent, nullptr, -2.f, true);
                CHECK(contact.hit);
                CHECK_EQ(contact.time, 0.f);
                CHECK_EQ(contact.triangle, 0);
            }
            const float exact_z = start.z;
            for (float z : {exact_z, std::nextafter(exact_z, 0.f)}) {
                start.z = z;
                reset_pawn(pawn, start, PHYS_Walking);
                put_vec_prop(pawn, "Acceleration", Vec3{0.f, -2048.f, 0.f});
                tick_pawn(*f.world, pawn, 0.1f);
                CHECK_NEAR(vec_prop(pawn, "Location").y, wall_y + kPawnHalfWidth, 1e-3f);
                CHECK(pawn_movement_info(pawn).wall_hits > 0);
                CHECK(pawn_movement_info(pawn).on_floor);
                CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Walking));
            }
        });
    }
}

TEST(movement_collision_fall_past_flush_ledge_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry geometry;
    geometry.add_box({-100.f, 0.f, -100.f}, {100.f, 200.f, 100.f});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, {kPawnHalfWidth, 0.f, kDefaultCollisionHalfHeight}, PHYS_Falling);
        put_vec_prop(pawn, "Velocity", Vec3{0.f, 0.f, -200.f});
        float z = kDefaultCollisionHalfHeight;
        for (int tick = 0; tick < 3; ++tick) {
            tick_pawn(*f.world, pawn, 0.1f);
            CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Falling));
            CHECK(!pawn_movement_info(pawn).on_floor);
            const float next_z = vec_prop(pawn, "Location").z;
            CHECK(next_z < z);
            z = next_z;
        }
    });
}

TEST(movement_collision_grazes_jamb_and_floor_seam_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry doorway;
    doorway.add_box({0.f, 0.f, -10.f}, {500.f, 500.f, 10.f});
    doorway.add_triangle({-200.f, 0.f, 0.f}, {0.f, 0.f, 200.f}, {0.f, 0.f, 0.f});
    doorway.add_triangle({-200.f, 0.f, 0.f}, {-200.f, 0.f, 200.f}, {0.f, 0.f, 200.f});

    CollisionGeometry seam;
    seam.add_triangle({-200.f, 0.f, 0.f}, {200.f, 0.f, 0.f}, {200.f, 200.f, 0.f});
    seam.add_triangle({-200.f, 0.f, 0.f}, {200.f, 200.f, 0.f}, {-200.f, 200.f, 0.f});
    seam.add_triangle({-200.f, -10.f, 0.f}, {200.f, -10.f, 0.f}, {0.f, 0.f, -1e-6f});
    // The ceiling prevents stepping over the seam from masking a false wall hit.
    seam.add_box({0.f, 0.f, 170.f}, {300.f, 300.f, 10.f});

    for (auto* geometry : {&doorway, &seam}) {
        const Vec3 start = geometry == &doorway
            ? Vec3{kPawnHalfWidth, kPawnHalfWidth + 10.f, kDefaultCollisionHalfHeight}
            : Vec3{0.f, kPawnHalfWidth + 5.f, kDefaultCollisionHalfHeight};
        with_cooked_pawn_world(f, *geometry, [&](LevelCollisionWorld&) {
            reset_pawn(pawn, start, PHYS_Walking);
            put_vec_prop(pawn, "Acceleration", Vec3{0.f, -2048.f, 0.f});
            tick_pawn(*f.world, pawn, 0.1f);
            CHECK_NEAR(vec_prop(pawn, "Location").y, start.y - 20.48f, 1e-3f);
            CHECK_EQ(pawn_movement_info(pawn).wall_hits, 0);
            CHECK(pawn_movement_info(pawn).on_floor);
        });
    }
}

TEST(movement_collision_grazes_penetrated_ceiling_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    constexpr float ceiling = 116900.f;
    CollisionGeometry geometry;
    geometry.add_triangle({34336.f, 2336.f, ceiling}, {33952.f, 2336.f, ceiling},
                          {33952.f, 2688.f, std::nextafter(ceiling, INFINITY)});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld& cw) {
        const Vec3 start{34138.f, 2406.f,
                         std::nextafter(ceiling - kDefaultCollisionHalfHeight, INFINITY)};
        SweepHit hit;
        CHECK(!cw.sweep_cylinder(start, {start.x, start.y - 20.f, start.z},
                                kDefaultCollisionRadius, kDefaultCollisionHalfHeight, &hit));
    });
}

TEST(movement_collision_steps_up_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry geometry;
    geometry.add_box({0.f, 0.f, -10.f}, {500.f, 500.f, 10.f});
    geometry.add_box({150.f, 0.f, 10.f}, {100.f, 100.f, 10.f});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, {20.f, 0.f, kDefaultCollisionHalfHeight}, PHYS_Walking);
        put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 0.f, 0.f});
        for (int tick = 0; tick < 4; ++tick) tick_pawn(*f.world, pawn, 0.1f);
        const Vec3 after = vec_prop(pawn, "Location");
        CHECK(after.x > 50.f);
        CHECK_NEAR(after.z, kDefaultCollisionHalfHeight + 20.f, 1e-3f);
        CHECK(pawn_movement_info(pawn).on_floor);
    });
}

TEST(movement_collision_steps_under_low_ceiling_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    constexpr float height = kDefaultCollisionHalfHeight;
    constexpr float lip = 10.f;
    for (float clearance : {20.f, 0.f}) {
        CollisionGeometry geometry;
        geometry.add_box({0, 0, -10}, {500, 500, 10});
        geometry.add_box({150, 0, lip / 2}, {100, 100, lip / 2});
        // End the ceiling beyond the lip so the full pawn has to travel
        // beneath it before the raised move can land on the step.
        geometry.add_box({40, 0, 2 * height + clearance + 10}, {130, 100, 10});
        with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
            reset_pawn(pawn, {0, 0, height}, PHYS_Walking);
            put_vec_prop(pawn, "Acceleration", {2048, 0, 0});
            for (int tick = 0; tick < 4; ++tick) tick_pawn(*f.world, pawn, 0.1f);
            const auto loc = vec_prop(pawn, "Location");
            if (clearance > 0) CHECK(loc.x > 50.f);
            else CHECK_NEAR(loc.x, 50.f - kPawnHalfWidth, 1e-3f);
            CHECK_NEAR(loc.z, height + (clearance > 0 ? lip : 0.f), 1e-3f);
            CHECK(pawn_movement_info(pawn).on_floor);
        });
    }
}

TEST(movement_collision_step_up_uses_nearer_actor_ceiling) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn);
    if (!pawn) return;
    auto* ceiling = f.world->spawn(f.lk.find_class("Engine.Actor"), nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(ceiling);
    if (!ceiling) return;
    f.world->set_bool(ceiling, "bCollideActors", true);
    f.world->set_bool(ceiling, "bBlockActors", true);
    f.world->set_float(ceiling, "CollisionRadius", 130.f);
    f.world->set_float(ceiling, "CollisionHeight", 5.f);
    constexpr float height = kDefaultCollisionHalfHeight;
    const auto set_clearance = [&](float clearance) {
        f.world->set_vec(ceiling, "Location", {40, 0, 2 * height + clearance + 5});
    };
    CollisionGeometry geometry;
    geometry.add_box({0,0,-10}, {500,500,10});
    geometry.add_box({150,0,5}, {100,100,5});
    geometry.add_box({40,0,2 * height + 39}, {130,100,10});  // 29 UU clearance
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        for (float clearance : {20.f, 0.f}) {
            set_clearance(clearance);
            reset_pawn(pawn, {0, 0, height}, PHYS_Walking);
            put_vec_prop(pawn, "Acceleration", {2048, 0, 0});
            for (int tick = 0; tick < 4; ++tick) tick_pawn(*f.world, pawn, 0.1f);
            const auto loc = vec_prop(pawn, "Location");
            if (clearance > 0) CHECK(loc.x > 50.f);
            else CHECK(loc.x < 50.f);
            CHECK_NEAR(loc.z, height + (clearance > 0 ? 10.f : 0.f), 1e-3f);
        }
    });
}

TEST(movement_collision_corner_blocks_entry_and_allows_escape_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry geometry;
    geometry.add_box({100.f, 100.f, -10.f}, {300.f, 300.f, 10.f});
    geometry.add_box({100.f, -10.f, 100.f}, {300.f, 10.f, 120.f});
    geometry.add_box({-10.f, 100.f, 100.f}, {10.f, 300.f, 120.f});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, {60.f, 60.f, kDefaultCollisionHalfHeight}, PHYS_Walking);
        put_vec_prop(pawn, "Acceleration", Vec3{-2048.f, -2048.f, 0.f});
        for (int tick = 0; tick < 10; ++tick) tick_pawn(*f.world, pawn, 0.1f);
        const Vec3 corner = vec_prop(pawn, "Location");
        CHECK_NEAR(corner.x, kPawnHalfWidth, 1e-3f);
        CHECK_NEAR(corner.y, kPawnHalfWidth, 1e-3f);
        put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 2048.f, 0.f});
        for (int tick = 0; tick < 4; ++tick) tick_pawn(*f.world, pawn, 0.1f);
        const Vec3 escaped = vec_prop(pawn, "Location");
        CHECK(escaped.x > 60.f && escaped.y > 60.f);
        CHECK(pawn_movement_info(pawn).on_floor);
    });
}

TEST(movement_collision_small_uphill_move_at_large_coordinates_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry ramp;
    constexpr float origin = -100000.f;
    ramp.add_triangle({origin - 200.f, origin + 200.f, origin},
                      {origin + 200.f, origin - 200.f, origin + 200.f},
                      {origin + 200.f, origin + 200.f, origin});
    ramp.add_triangle({origin - 200.f, origin + 200.f, origin},
                      {origin - 200.f, origin - 200.f, origin + 200.f},
                      {origin + 200.f, origin - 200.f, origin + 200.f});
    with_cooked_pawn_world(f, ramp, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, {origin, origin, origin + 200.f}, PHYS_Walking);
        CHECK(place_pawn_on_floor(*f.world, pawn));
        const auto start = vec_prop(pawn, "Location");
        put_vec_prop(pawn, "Acceleration", Vec3{-88.f, -180.f, 0.f});
        for (int tick = 0; tick < 15; ++tick) tick_pawn(*f.world, pawn, 1.f / 30.f);
        const auto end = vec_prop(pawn, "Location");
        CHECK(end.y < start.y - 10.f);
        CHECK(end.z > start.z + 5.f);
        CHECK_EQ(pawn_movement_info(pawn).wall_hits, 0);
        CHECK(pawn_movement_info(pawn).on_floor);
    });
}

TEST(movement_collision_small_slide_along_angled_wall_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    const Vec3 origin{-143937.f, -70605.f, -134665.f};
    constexpr float tx = 0.11770f, ty = 0.99305f;
    const float x = origin.x - kPawnHalfWidth - 5.f;
    const float y = origin.y;
    const Vec3 bottom_left{x - tx * 500.f, y - ty * 500.f, origin.z - 200.f};
    const Vec3 bottom_right{x + tx * 500.f, y + ty * 500.f, origin.z - 200.f};
    const Vec3 top_right{bottom_right.x, bottom_right.y, origin.z + 200.f};
    const Vec3 top_left{bottom_left.x, bottom_left.y, origin.z + 200.f};
    CollisionGeometry geometry;
    geometry.add_box({origin.x, origin.y, origin.z - kDefaultCollisionHalfHeight - 10.f},
                     {500.f, 500.f, 10.f});
    geometry.add_triangle(bottom_left, bottom_right, top_right);
    geometry.add_triangle(bottom_left, top_right, top_left);
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, origin, PHYS_Walking);
        put_vec_prop(pawn, "Acceleration", Vec3{-1500.f, 1400.f, 0.f});
        for (int tick = 0; tick < 30; ++tick) tick_pawn(*f.world, pawn, 1.f / 30.f);
        const Vec3 end = vec_prop(pawn, "Location");
        CHECK(end.y > origin.y + 250.f);
        CHECK(end.x > origin.x);
        CHECK(pawn_movement_info(pawn).wall_hits > 0);
    });
}

TEST(movement_collision_shallow_entry_keeps_thin_and_solid_walls_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    for (bool solid : {false, true}) {
        CollisionGeometry geometry;
        geometry.add_box({0.f, 0.f, -10.f}, {5000.f, 5000.f, 10.f});
        if (solid) {
            geometry.add_box({-50.f, 0.f, 100.f}, {50.f, 4000.f, 100.f});
        } else {
            geometry.add_triangle({0.f, -4000.f, 0.f}, {0.f, 4000.f, 0.f}, {0.f, 4000.f, 300.f});
            geometry.add_triangle({0.f, -4000.f, 0.f}, {0.f, 4000.f, 300.f}, {0.f, -4000.f, 300.f});
        }
        with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
            const Vec3 start{kPawnHalfWidth + 0.01f, -1000.f, kDefaultCollisionHalfHeight};
            reset_pawn(pawn, start, PHYS_Walking);
            put_vec_prop(pawn, "Velocity", Vec3{-0.38f, 400.f, 0.f});
            put_vec_prop(pawn, "Acceleration", Vec3{-3.8f, 4000.f, 0.f});
            for (int tick = 0; tick < 30; ++tick) {
                tick_pawn(*f.world, pawn, 0.1f);
                CHECK_NEAR(vec_prop(pawn, "Location").x, kPawnHalfWidth, 1e-4f);
                CHECK(pawn_movement_info(pawn).wall_hits > 0);
            }
            CHECK(vec_prop(pawn, "Location").y > start.y + 500.f);
        });
    }
}

TEST(movement_collision_deep_overlap_blocks_inward_drift_and_allows_escape) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry geometry;
    geometry.add_box({0.f, 0.f, -10.f}, {5000.f, 5000.f, 10.f});
    geometry.add_triangle({0.f, -8000.f, -50.f}, {0.f, 8000.f, -50.f}, {0.f, 0.f, 1600.f});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld& cw) {
        const Vec3 start{kPawnHalfWidth - 0.13f, -1000.f, kDefaultCollisionHalfHeight};
        reset_pawn(pawn, start, PHYS_Walking);
        set_pawn_native_braking(pawn, true);
        float min_x = start.x;
        for (int tick = 0; tick < 90; ++tick) {
            put_vec_prop(pawn, "Acceleration", Vec3{-0.00019f * 2048.f, 2048.f, 0.f});
            tick_pawn(*f.world, pawn, 1.f / 30.f);
            min_x = std::min(min_x, vec_prop(pawn, "Location").x);
        }
        CHECK(min_x >= start.x);
        CHECK(vec_prop(pawn, "Location").y > start.y + 1000.f);
        SweepHit hit;
        CHECK(!cw.sweep_cylinder(start, {start.x + 1.f, start.y, start.z},
                                 kDefaultCollisionRadius, kDefaultCollisionHalfHeight, &hit));
    });
}

TEST(movement_collision_grazes_plane_through_origin_in_alc1_and_alc3) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    CollisionGeometry jamb;
    const float x = -kPawnHalfWidth;
    jamb.add_triangle({x - 200.f, 0.f, 0.f}, {x, 0.f, 200.f}, {x, 0.f, 0.f});
    jamb.add_triangle({x - 200.f, 0.f, 0.f}, {x - 200.f, 0.f, 200.f}, {x, 0.f, 200.f});
    with_cooked_pawn_world(f, jamb, [&](LevelCollisionWorld& cw) {
        // An overlap inside the contact skin grazes the jamb. A deeper one blocks.
        for (float dx : {-1e-7f, -1e-6f, -0.01f, -0.5f * kContactSkin, -2.f * kContactSkin, -1.f}) {
            SweepHit hit;
            CHECK_EQ(cw.sweep_cylinder({dx, kPawnHalfWidth + 10.f, kDefaultCollisionHalfHeight},
                                       {dx, kPawnHalfWidth - 10.f, kDefaultCollisionHalfHeight},
                                       kDefaultCollisionRadius, kDefaultCollisionHalfHeight, &hit),
                     dx < -kContactSkin);
        }
    });
}

TEST(movement_collision_fall_and_land) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{1000.f, 1000.f, 10.f});  // floor top 0
    cw.geometry.finalize();
    set_collision_world(&cw);
    g_landed = 0;
    g_landed_normal = Vec3{0.f, 0.f, 0.f};
    reset_pawn(pawn, Vec3{0.f, 0.f, 500.f}, PHYS_Falling);
    int ticks = 0;
    while (byte_prop(pawn, "Physics") == PHYS_Falling && ticks < 100) {
        tick_pawn(*f.world, pawn, 0.1f);
        ++ticks;
    }
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK(ticks > 5 && ticks < 30);
    CHECK_NEAR(loc.z, 78.f, 0.5f);
    CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Walking));
    CHECK_EQ(g_landed, 1);
    CHECK_NEAR(g_landed_normal.z, 1.f, 1e-3);
    CHECK_NEAR(vec_prop(pawn, "Velocity").z, 0.f, 1e-3);
    CHECK(pawn_movement_info(pawn).landings == 1);
    set_collision_world(nullptr);
}

TEST(movement_collision_walkable_slope) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    // z = 0.577x (30 degrees), normal (-0.5, 0, 0.866): above WalkableFloorZ.
    cw.geometry.add_triangle(Vec3{0.f, -500.f, 0.f}, Vec3{2000.f, 0.f, 1154.7f},
                             Vec3{0.f, 500.f, 0.f});
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, Vec3{500.f, 0.f, 500.f}, PHYS_Walking);
    // The initial placement accepts the walkable slope and puts the box on it.
    CHECK(place_pawn_on_floor(*f.world, pawn));
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK(loc.z < 500.f);
    CHECK(loc.z > 280.f);  // the ramp at x=500 is z=288.7
    CHECK(pawn_movement_info(pawn).on_floor);
    CHECK(pawn_movement_info(pawn).floor_normal.z > 0.8f);
    CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Walking));
    // A small horizontal move up the slope keeps the pawn grounded and raises
    // its centre with the surface (the floor pass follows the ramp).
    put_vec_prop(pawn, "Velocity", Vec3{100.f, 0.f, 0.f});
    put_vec_prop(pawn, "Acceleration", Vec3{100.f, 0.f, 0.f});
    for (int i = 0; i < 5; ++i) tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 after = vec_prop(pawn, "Location");
    CHECK(after.x > loc.x + 20.f);
    CHECK(after.z > loc.z);
    CHECK(pawn_movement_info(pawn).on_floor);
    set_collision_world(nullptr);
}

TEST(movement_collision_steep_slope_falls) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    // z = 2x, normal (-2, 0, 1)/sqrt(5): Z 0.447, below WalkableFloorZ.
    cw.geometry.add_triangle(Vec3{0.f, -500.f, 0.f}, Vec3{500.f, 0.f, 1000.f},
                             Vec3{0.f, 500.f, 0.f});
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, Vec3{-50.f, 0.f, 78.f}, PHYS_Walking);
    put_vec_prop(pawn, "Velocity", Vec3{300.f, 0.f, 0.f});
    put_vec_prop(pawn, "Acceleration", Vec3{300.f, 0.f, 0.f});
    for (int i = 0; i < 6; ++i) tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Falling));
    CHECK(loc.z < 80.f);  // it did not walk up the 63-degree slope
    CHECK(!pawn_movement_info(pawn).on_floor);
    set_collision_world(nullptr);
}

TEST(movement_collision_place_on_floor) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{1000.f, 1000.f, 10.f});  // floor top 0
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, Vec3{0.f, 0.f, 96.f}, PHYS_Walking);
    CHECK(place_pawn_on_floor(*f.world, pawn));
    CHECK_NEAR(vec_prop(pawn, "Location").z, 78.f, 0.5f);
    CHECK_NEAR(vec_prop(pawn, "Floor").z, 0.f, 0.5f);
    CHECK(pawn_movement_info(pawn).on_floor);
    set_collision_world(nullptr);
}

TEST(movement_collision_trace_natives) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    Object actor;
    Object component;
    Class component_class;
    Property collision_enable;
    collision_enable.name = names().make("CollideActors");
    collision_enable.pk = PropKind::Bool;
    collision_enable.bool_mask = 4;
    collision_enable.elem_size = 4;
    component_class.own_props = {&collision_enable};
    uint32_t component_flags = 4;
    component.cls = &component_class;
    component.props = reinterpret_cast<uint8_t*>(&component_flags);
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{100.f, 100.f, 10.f}, &actor, &component);
    cw.geometry.finalize();
    set_collision_world(&cw);

    auto find = [](Function* fn, const char* n) { return fn->find_prop(names().make(n)); };
    auto put_vec = [&](Function* fn, uint8_t* p, const char* n, const Vec3& v) {
        if (Property* pr = find(fn, n))
            if (pr->pk == PropKind::Struct) std::memcpy(p + pr->offset, &v, 12);
    };
    auto put_obj = [&](Function* fn, uint8_t* p, const char* n, Object* o) {
        if (Property* pr = find(fn, n))
            if (pr->pk == PropKind::Object || pr->pk == PropKind::Component)
                std::memcpy(p + pr->offset, &o, sizeof o);
    };
    auto put_bool = [&](Function* fn, uint8_t* p, const char* n, bool v) {
        if (Property* pr = find(fn, n))
            if (pr->pk == PropKind::Bool) bool_set(pr, p + pr->offset, v);
    };
    auto put_int = [&](Function* fn, uint8_t* p, const char* n, int32_t v) {
        if (Property* pr = find(fn, n))
            if (pr->pk == PropKind::Int) std::memcpy(p + pr->offset, &v, 4);
    };

    // Engine.Actor.Trace down onto the box top: hit at z=0, normal +Z, the
    // box's actor as the return.
    Vec3 hit_loc{}, hit_norm{};
    Object* hit_actor = nullptr;
    CHECK(f.world->event_parms(
        pawn, "Trace",
        [&](Function* fn, uint8_t* p) {
            put_vec(fn, p, "TraceEnd", Vec3{0.f, 0.f, -100.f});
            put_vec(fn, p, "TraceStart", Vec3{0.f, 0.f, 100.f});
            put_bool(fn, p, "bTraceActors", true);
            put_vec(fn, p, "Extent", Vec3{0.f, 0.f, 0.f});
            put_int(fn, p, "ExtraTraceFlags", 0);
        },
        [&](Function* fn, const uint8_t* p) {
            if (Property* pr = find(fn, "HitLocation")) std::memcpy(&hit_loc, p + pr->offset, 12);
            if (Property* pr = find(fn, "HitNormal")) std::memcpy(&hit_norm, p + pr->offset, 12);
            if (Property* pr = find(fn, "ReturnValue"))
                std::memcpy(&hit_actor, p + pr->offset, sizeof hit_actor);
        }));
    CHECK_NEAR(hit_loc.z, 0.f, 0.01f);
    CHECK_NEAR(hit_norm.z, 1.f, 0.01f);
    CHECK(hit_actor == &actor);

    // FastTrace: blocked downward, clear upward.
    bool clear = true;
    auto fast = [&](const Vec3& start, const Vec3& end) {
        CHECK(f.world->event_parms(
            pawn, "FastTrace",
            [&](Function* fn, uint8_t* p) {
                put_vec(fn, p, "TraceEnd", end);
                put_vec(fn, p, "TraceStart", start);
                put_vec(fn, p, "BoxExtent", Vec3{0.f, 0.f, 0.f});
                put_bool(fn, p, "bTraceBullet", false);
            },
            [&](Function* fn, const uint8_t* p) {
                if (Property* pr = find(fn, "ReturnValue")) clear = bool_get(pr, p + pr->offset);
            }));
        return clear;
    };
    CHECK(!fast(Vec3{0.f, 0.f, 100.f}, Vec3{0.f, 0.f, -100.f}));
    CHECK(fast(Vec3{0.f, 0.f, 100.f}, Vec3{0.f, 0.f, 200.f}));

    // Disable world participation live: FastTrace now misses, while the
    // explicit TraceComponent primitive query still hits the supplied mesh.
    component_flags = 0;
    CHECK(fast(Vec3{0.f, 0.f, 100.f}, Vec3{0.f, 0.f, -100.f}));
    // TraceComponent: only the named component's triangles block.
    bool component_hit = false;
    Object* other = &actor;  // a component that owns no triangle here
    CHECK(f.world->event_parms(
        pawn, "TraceComponent",
        [&](Function* fn, uint8_t* p) {
            put_obj(fn, p, "InComponent", &component);
            put_vec(fn, p, "TraceEnd", Vec3{0.f, 0.f, -100.f});
            put_vec(fn, p, "TraceStart", Vec3{0.f, 0.f, 100.f});
            put_vec(fn, p, "Extent", Vec3{0.f, 0.f, 0.f});
            put_bool(fn, p, "bComplexCollision", false);
        },
        [&](Function* fn, const uint8_t* p) {
            if (Property* pr = find(fn, "ReturnValue"))
                component_hit = bool_get(pr, p + pr->offset);
        }));
    CHECK(component_hit);
    component_hit = true;
    CHECK(f.world->event_parms(
        pawn, "TraceComponent",
        [&](Function* fn, uint8_t* p) {
            put_obj(fn, p, "InComponent", other == &actor ? &component : &actor);
            // A different component: swap to an object with no triangles.
            put_obj(fn, p, "InComponent", &actor);
            put_vec(fn, p, "TraceEnd", Vec3{0.f, 0.f, -100.f});
            put_vec(fn, p, "TraceStart", Vec3{0.f, 0.f, 100.f});
            put_vec(fn, p, "Extent", Vec3{0.f, 0.f, 0.f});
            put_bool(fn, p, "bComplexCollision", false);
        },
        [&](Function* fn, const uint8_t* p) {
            if (Property* pr = find(fn, "ReturnValue"))
                component_hit = bool_get(pr, p + pr->offset);
        }) == false || component_hit == false);
    CHECK(!component_hit);
    component_hit = true;
    CHECK(f.world->event_parms(
        pawn, "TraceComponent",
        [&](Function* fn, uint8_t* p) {
            put_obj(fn, p, "InComponent", nullptr);
            put_vec(fn, p, "TraceEnd", Vec3{0.f, 0.f, -100.f});
            put_vec(fn, p, "TraceStart", Vec3{0.f, 0.f, 100.f});
        },
        [&](Function* fn, const uint8_t* p) {
            if (Property* pr = find(fn, "ReturnValue"))
                component_hit = bool_get(pr, p + pr->offset);
        }));
    CHECK(!component_hit);
    component_flags = 4;
    CHECK(!fast(Vec3{0.f, 0.f, 100.f}, Vec3{0.f, 0.f, -100.f}));
    set_collision_world(nullptr);
}

// The context adapter must consume one press, not one event per held frame.
TEST(player_context_button_edges_and_failed_script) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    LocalPlayer player(*f.world, f.vm);
    CHECK(!player.set_context_button(true).accepted);
    std::string why;
    CHECK(player.create(f.make("Engine.PlayerController"), &why));
    static int calls;
    calls = 0;
    f.vm.register_native("Engine.PlayerController.StartContextAction",
        [](Vm& vm, Frame& frame, Object*, uint8_t*) { vm.finish(frame); ++calls; });
    auto first = player.set_context_button(true);
    CHECK(first.accepted && first.changed && first.pressed && first.dispatched && first.script_ok);
    CHECK(!first.context_started); // returning successfully is not an interaction
    player.begin_frame();
    for (int i = 0; i < 20; ++i) {
        auto held = player.set_context_button(true);
        CHECK(held.accepted && !held.changed && !held.dispatched);
    }
    CHECK_EQ(calls, 1);
    auto released = player.set_context_button(false);
    CHECK(released.accepted && released.changed && !released.pressed && !released.dispatched);
    CHECK(!player.set_context_button(false).changed);
    CHECK(player.set_context_button(true).script_ok);
    CHECK_EQ(calls, 2);
    player.set_context_button(false);
    f.vm.register_native("Engine.PlayerController.StartContextAction",
        [](Vm& vm, Frame& frame, Object*, uint8_t*) {
            vm.finish(frame); ++calls; throw VmError{"context test failure"};
        });
    auto failed = player.set_context_button(true);
    CHECK(failed.accepted && failed.dispatched && !failed.script_ok);
    CHECK(!player.set_context_button(true).dispatched);
    CHECK_EQ(calls, 3);
    player.set_context_button(false);
    CHECK(player.set_context_button(true).dispatched);
    CHECK_EQ(calls, 4);
}

TEST(player_device_sample_replays_axes_and_button_edges) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pc = f.make("Engine.PlayerController");
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(pc, &why));
    static int calls;
    calls = 0;
    f.vm.register_native("Engine.PlayerController.StartContextAction",
        [](Vm& vm, Frame& frame, Object*, uint8_t*) { vm.finish(frame); ++calls; });
    LocalInputSample input;
    input.axes = {.5f, -.25f, .75f, -.5f, .25f, 7.f, -3.f};
    input.context_down = true;
    player.begin_frame();
    CHECK(player.apply_input(input).dispatched);
    CHECK(player.sample_input().axes == input.axes);
    CHECK(player.sample_input().context_down);
    player.begin_frame();
    CHECK(!player.apply_input(input).changed);
    CHECK_EQ(calls, 1);
    input.context_down = false;
    player.begin_frame();
    auto released = player.apply_input(input);
    CHECK(released.changed && !released.dispatched);
    CHECK(!player.sample_input().context_down);
    CHECK_EQ(calls, 1);
}

TEST(native_walking_braking_stops_exactly_and_substeps) {
    // Original sub_82676888: 30-ms steps, double friction and weighted
    // average. Independent scalar evaluation for 400 uu/s at 1/30 s.
    const float dt = 1.f / 30.f;
    const float last = 400.f * (1.f - 16.f * .03f);
    const float tail = last * (1.f - 16.f * (dt - .03f));
    const float expected = (last * .03f + tail * (dt - .03f)) / dt;
    Vec3 v = brake_walking_velocity({400.f, 0.f, 0.f}, dt, 8.f);
    CHECK_NEAR(v.x, expected, .0001f);
    for (int i = 0; i < 12; ++i) v = brake_walking_velocity(v, dt, 8.f);
    CHECK_EQ(v.x, 0.f); CHECK_EQ(v.y, 0.f); CHECK_EQ(v.z, 0.f);
    for (float residual : {0.f, .00009f, .1f, 9.99f}) {
        v = brake_walking_velocity({-residual, residual, 0.f}, dt, 8.f);
        CHECK_EQ(v.x, 0.f); CHECK_EQ(v.y, 0.f);
    }
}

namespace {
std::vector<std::string> route_calls;
Object* route_destroy = nullptr;
Object* route_spawn_on = nullptr;
void route_probe(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    const std::string event = names().str(f.node->name);
    route_calls.push_back(names().str(self->name) + ":" + event);
    if (event == "SetInitialState") vm.world->set_bool(self,"bScriptInitialized",true);
    if (event == "PreBeginPlay" && route_destroy) {
        Object* doomed = route_destroy; route_destroy = nullptr;
        vm.world->destroy(doomed);
    }
    if (event == "PreBeginPlay" && self == route_spawn_on) {
        route_spawn_on = nullptr;
        vm.world->spawn(self->cls, nullptr, {}, {}, {}, nullptr, nullptr);
    }
}
void bind_route(Fixture& f) {
    route_calls.clear(); route_destroy = route_spawn_on = nullptr;
    for (const char* n : {"PreBeginPlay", "PostBeginPlay", "SetInitialState"})
        CHECK(f.vm.register_native(std::string("Engine.Actor.")+n, route_probe));
}
}
TEST(begin_route_finishes_pre_pass_before_begin_and_skips_destroyed_slots) {
    Fixture f; CHECK(f.ok); if (!f.ok) return;
    bind_route(f);
    Object* a = f.level_pawn_obj(); Object* doomed = f.world->world_info();
    CHECK(a && doomed); if (!a || !doomed) return;
    // Kill a future slot during Pre, then grow the same live array. No skipped
    // neighbour, stale snapshot or duplicate spawned callback is permitted.
    route_destroy = doomed; route_spawn_on = a;
    f.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(), size_t(6));
    if (route_calls.size() != 6) return;
    CHECK(route_calls[0] == "ThePawn:PreBeginPlay");
    CHECK(route_calls[1].find(":PreBeginPlay") != std::string::npos);
    CHECK(route_calls[2] == "ThePawn:PostBeginPlay");
    CHECK(route_calls[3] == "ThePawn:SetInitialState");
    CHECK(route_calls[4].find(":PostBeginPlay") != std::string::npos);
    CHECK(route_calls[5].find(":SetInitialState") != std::string::npos);
    f.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(), size_t(6)); // native Begin cannot repeat
}
TEST(begin_route_static_initialized_and_state_probe_gates) {
    Fixture f; CHECK(f.ok); if (!f.ok) return; bind_route(f);
    Object* a = f.level_pawn_obj(); Object* wi = f.world->world_info();
    f.world->set_bool(a, "bStatic", true);
    f.world->set_bool(wi, "bScriptInitialized", true);
    f.world->route_level(a->outer);
    CHECK(route_calls.empty()); CHECK(f.world->get_bool(a, "bScriptInitialized"));
    Fixture g; CHECK(g.ok); if (!g.ok) return; bind_route(g);
    a = g.level_pawn_obj(); wi = g.world->world_info();
    g.world->set_bool(a,"bStatic",true); g.world->set_bool(a,"bRouteBeginPlayEvenIfStatic",true);
    g.world->set_bool(wi,"bScriptInitialized",true);
    g.vm.state_of(a); // class probe mask is zero: suppress both wrappers
    g.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(),size_t(1));
    if (!route_calls.empty()) CHECK(route_calls[0] == "ThePawn:SetInitialState");
}

TEST(begin_route_honours_the_current_script_state_ignore_mask) {
    Fixture f; CHECK(f.ok); if (!f.ok) return; bind_route(f);
    Object* a = f.level_pawn_obj();
    f.world->set_bool(f.world->world_info(),"bScriptInitialized",true);
    a->cls->probe_mask = (uint64_t(1)<<55) | (uint64_t(1)<<57);
    State st; st.kind=ObjKind::State; st.ignore_mask=~(uint64_t(1)<<55);
    f.vm.state_of(a).state=&st;
    f.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(),size_t(2));
    if (route_calls.size()==2) {
        CHECK(route_calls[0]=="ThePawn:PostBeginPlay");
        CHECK(route_calls[1]=="ThePawn:SetInitialState");
    }
}

TEST(begin_route_initial_game_helpers_finish_spawn_before_level_routing) {
    Fixture f; CHECK(f.ok); if (!f.ok) return; bind_route(f);
    for (Object* a : f.world->actors()) f.world->set_bool(a,"bScriptInitialized",true);
    f.world->prepare_begin_play();
    Object* helper=f.world->spawn(f.lk.find_class("Engine.Pawn"),nullptr,{}, {}, {},nullptr,nullptr);
    CHECK(helper != nullptr); if (!helper) return;
    CHECK_EQ(route_calls.size(),size_t(3));
    if (route_calls.size()==3) {
        CHECK(route_calls[0].find(":PreBeginPlay")!=std::string::npos);
        CHECK(route_calls[1].find(":PostBeginPlay")!=std::string::npos);
        CHECK(route_calls[2].find(":SetInitialState")!=std::string::npos);
    }
    f.world->route_level(helper->outer);
    CHECK_EQ(route_calls.size(),size_t(3));
}

TEST(begin_route_enable_disable_updates_the_lifecycle_probe_gate) {
    Fixture f; CHECK(f.ok); if (!f.ok) return; bind_route(f);
    Object* a=f.level_pawn_obj();
    f.world->set_bool(f.world->world_info(),"bScriptInitialized",true);
    a->cls->probe_mask=(uint64_t(1)<<55) | (uint64_t(1)<<57);
    f.vm.state_of(a);
    CHECK(f.vm.set_lifecycle_probe(a,names().make("PreBeginPlay"),false));
    CHECK(f.vm.set_lifecycle_probe(a,names().make("PostBeginPlay"),false));
    CHECK(f.vm.set_lifecycle_probe(a,names().make("PostBeginPlay"),true));
    f.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(),size_t(2));
    if(route_calls.size()==2) {
        CHECK(route_calls[0]=="ThePawn:PostBeginPlay");
        CHECK(route_calls[1]=="ThePawn:SetInitialState");
    }
}

TEST(begin_route_retains_cooked_ordinals_after_release_and_recaptures_reload) {
    Synth s;
    s.eng.add_class("Level", s.eng.imp("Core", "Class", "Object"), {}, {});
    Pkg room;
    const int level = room.new_export(room.imp("Engine", "Class", "Level"), 0, "PersistentLevel");
    const int first = room.new_export(room.imp("Engine", "Class", "Actor"), level, "First");
    const int second = room.new_export(room.imp("Engine", "Class", "Actor"), level, "Second");
    for (int actor : {first, second}) {
        room.b.body(actor).i32(0); room.b.put_name(room.b.body(actor), "None");
    }
    auto& tail = room.b.body(level);
    tail.i32(0); room.b.put_name(tail, "None");
    tail.i32(level).i32(3).i32(second).i32(0).i32(first);
    Linker lk;
    lk.add_package(Package::load("Engine", s.eng.b.build(), nullptr));
    CHECK(lk.link());
    Vm vm(lk); World world(lk, vm);
    world.original_begin_route = true;
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<Object*> exports; std::string error;
        CHECK(lk.link_package(Package::load("Room", room.b.build(), &error), &exports, &error));
        InstanceStats stats; CHECK(instantiate_all(lk, &stats));
        Object* owner = lk.resolve(exports[0]->package, level);
        Object* a = lk.resolve(owner->package, first);
        Object* b = lk.resolve(owner->package, second);
        world.capture_level_actor_arrays(exports);
        owner->package->release_bytes(); owner->package->release_bodies();
        CHECK_EQ(world.adopt_streamed_level(owner, {a, b}), size_t(2));
        CHECK_EQ(world.actors().size(), size_t(2));
        CHECK(world.actors()[0] == (pass == 0 ? b : a));
        CHECK(world.actors()[1] == (pass == 0 ? a : b));
        ObjectSet removed(exports.begin(), exports.end());
        world.remove_level(removed);
        CHECK(lk.unload_package("Room", removed));
        // Change the new package's order: retaining a cache keyed by a reused
        // level pointer would replay the stale order on the second pass.
        patch_i32(tail, 20, first); patch_i32(tail, 28, second);
    }
}

namespace {

struct TraceFixture : Fixture {
    GeometryCollisionWorld collision;
    Object* caller = nullptr;

    TraceFixture() : caller(level_pawn_obj()) {
        CHECK(ok && caller);
        set_collision_world(&collision);
    }
    ~TraceFixture() { set_collision_world(nullptr); }

    Object* target(float x, bool blocking) {
        Class* cls = lk.find_class("Engine.Actor");
        Object* actor = world->spawn(cls, nullptr, {}, {x, 0.f, 0.f}, {}, nullptr, nullptr);
        CHECK(actor);
        world->set_bool(actor, "bCollideActors", true);
        world->set_bool(actor, "bBlockActors", blocking);
        world->set_bool(actor, "bProjTarget", true);
        world->set_float(actor, "CollisionRadius", 5.f);
        world->set_float(actor, "CollisionHeight", 5.f);
        return actor;
    }

    Object* trace(Object* source, uint8_t actor_arg, int32_t flags = 0, Vec3 extent = {}) {
        // Use script tokens so the native sees omitted arguments as well as
        // explicit false. World::event_parms always supplies its buffer fields.
        auto* fn = vm.find_function(source, names().make("Trace"));
        auto native = vm.native_of(fn);
        CHECK(native);
        if (!native) return nullptr;
        std::vector<uint8_t> code{EX_EmptyParmValue, EX_EmptyParmValue};
        auto append = [&](const auto& value) {
            const auto* first = reinterpret_cast<const uint8_t*>(&value);
            code.insert(code.end(), first, first + sizeof(value));
        };
        code.push_back(EX_VectorConst);
        append(Vec3{100.f, 0.f, 0.f});
        code.push_back(EX_VectorConst);
        append(Vec3{});
        code.push_back(actor_arg);
        code.push_back(EX_VectorConst);
        append(extent);
        code.push_back(EX_EmptyParmValue);
        code.push_back(EX_IntConst);
        append(flags);
        code.push_back(EX_EndFunctionParms);
        Frame frame{fn, source, code.data(), 0, int32_t(code.size())};
        Object* result = nullptr;
        native(vm, frame, source, reinterpret_cast<uint8_t*>(&result));
        CHECK_EQ(frame.ip, frame.code_size);
        return result;
    }
};

}  // namespace

TEST(script_trace_default_uses_callers_collide_actors) {
    TraceFixture f;
    Object* target = f.target(20.f, true);
    CHECK(f.trace(f.caller, EX_EmptyParmValue) == nullptr);
    f.world->set_bool(f.caller, "bCollideActors", true);
    CHECK(f.trace(f.caller, EX_EmptyParmValue) == target);
    CHECK(f.trace(f.caller, EX_False) == nullptr);
}

TEST(script_trace_blocking_flag_requires_a_block_for_the_source) {
    TraceFixture f;
    Object* projectile_target = f.target(20.f, false);
    Object* blocker = f.target(50.f, true);
    f.world->set_bool(f.caller, "bBlockActors", true);
    CHECK(f.trace(f.caller, EX_True) == projectile_target);
    CHECK(f.trace(f.caller, EX_True, 8) == blocker);
    f.world->set_bool(f.caller, "bBlockActors", false);
    CHECK(f.trace(f.caller, EX_True, 8) == nullptr);
}

TEST(script_trace_excludes_source_and_ownership_from_both_paths) {
    TraceFixture f;
    f.world->set_bool(f.caller, "bCollideActors", true);
    Object* parent = f.target(45.f, true);
    Object* child = f.target(15.f, true);
    Object* other = f.target(85.f, true);
    f.world->set_object(f.caller, "Owner", parent);
    f.world->set_object(child, "Owner", f.caller);
    f.collision.geometry.add_box({0, 0, 0}, {2, 2, 2}, f.caller);
    f.collision.geometry.add_box({30, 0, 0}, {2, 2, 2}, child);
    f.collision.geometry.add_box({60, 0, 0}, {2, 2, 2}, parent);
    f.collision.geometry.add_box({90, 0, 0}, {2, 2, 2}, other);
    f.collision.geometry.finalize();
    CHECK(f.trace(f.caller, EX_False) == other);
    CHECK(f.trace(f.caller, EX_True, 0, {1, 1, 1}) == other);
}

TEST(script_trace_controller_uses_pawn_unless_force_controller_is_set) {
    TraceFixture f;
    Object* controller = f.make("Engine.PlayerController");
    Object* pawn = f.caller;
    Object* other = f.target(60.f, true);
    f.world->set_object(controller, "Pawn", pawn);
    f.world->set_vec(pawn, "Location", {20, 0, 0});
    f.world->set_bool(pawn, "bCollideActors", true);
    f.world->set_float(pawn, "CollisionRadius", 5.f);
    f.world->set_float(pawn, "CollisionHeight", 5.f);
    CHECK(f.trace(controller, EX_True) == other);
    CHECK(f.trace(controller, EX_True, 16) == pawn);
    CHECK(f.trace(controller, EX_EmptyParmValue) == nullptr);
    f.world->set_object(controller, "Pawn", nullptr);
    CHECK(f.trace(controller, EX_True) == pawn);
}

// An event call supplies every declared parameter through the buffer, so
// TraceComponent takes its start from the buffer and never falls back to the
// caller's Location. The "optional parameter skipped" flag of an earlier
// script call must not decide that.
TEST(script_trace_component_reads_a_parameter_buffer_start) {
    TraceFixture f;
    Object* caller = f.caller;
    f.world->set_vec(caller, "Location", {100.f, 0.f, 0.f});
    Object* component = f.make("Engine.TestObject");
    CHECK(component != nullptr);
    if (!component) return;
    f.collision.geometry.add_box({50.f, 0.f, 0.f}, {2.f, 2.f, 2.f}, nullptr, component);
    f.collision.geometry.finalize();
    // A script call that omits its trailing optional parameters leaves the
    // shared flag set for the frame that follows.
    {
        auto* fn = f.vm.find_function(caller, names().make("FastTrace"));
        auto native = f.vm.native_of(fn);
        CHECK(native);
        if (!native) return;
        const Vec3 end{100.f, 0.f, 0.f};
        std::vector<uint8_t> code{EX_VectorConst};
        const auto* bytes = reinterpret_cast<const uint8_t*>(&end);
        code.insert(code.end(), bytes, bytes + sizeof end);
        code.push_back(EX_EndFunctionParms);
        Frame frame{fn, caller, code.data(), 0, int32_t(code.size())};
        uint32_t clear = 0;
        native(f.vm, frame, caller, reinterpret_cast<uint8_t*>(&clear));
        CHECK_EQ(frame.ip, frame.code_size);
    }
    auto* fn = f.vm.find_function(caller, names().make("TraceComponent"));
    auto native = fn ? f.vm.native_of(fn) : nullptr;
    CHECK(native);
    if (!native) return;
    std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
    auto put = [&](const char* name, const void* value, size_t size) {
        Property* p = fn->find_prop(names().make(name));
        CHECK(p != nullptr);
        if (p) std::memcpy(parms.data() + p->offset, value, size);
    };
    const Vec3 start{0.f, 0.f, 0.f};
    const Vec3 end{100.f, 0.f, 0.f};
    const Vec3 extent{0.f, 0.f, 0.f};
    put("InComponent", &component, sizeof component);
    put("TraceEnd", &end, sizeof end);
    put("TraceStart", &start, sizeof start);
    put("Extent", &extent, sizeof extent);
    Frame frame;
    frame.node = fn;
    frame.object = caller;
    frame.locals = parms.data();
    frame.parm_buffer = true;
    uint32_t hit = 0;
    native(f.vm, frame, caller, reinterpret_cast<uint8_t*>(&hit));
    CHECK(hit != 0);  // the 0 -> 100 segment crosses the component's box
}

// TV-0054 E/H/A/R/W/P vectors: test the same helpers called by the retail profile.
TEST(movement_tv0054_retail_arithmetic) {
    using Opening = RetailStepOpening;
    const auto vector = [](Vec3 got, Vec3 expected) {
        CHECK_NEAR(got.x, expected.x, 1e-5f);
        CHECK_NEAR(got.y, expected.y, 1e-5f);
        CHECK_NEAR(got.z, expected.z, 1e-5f);
    };
    vector(retail_movement_extent(17.0f, 39.5f), {17.0170001984f, 17.0170001984f, 39.5f});
    vector(retail_movement_extent(34.0f, 79.0f), {34.0340003967f, 34.0340003967f, 79.0f});
    vector(retail_movement_extent(0.0f, 0.0f), {0.0f, 0.0f, 0.0f});
    CHECK_EQ(retail_step_height(35.0f), 37.0f);
    CHECK_EQ(retail_step_height(35.0f), 37.0f);
    CHECK_EQ(retail_step_height(15.0f), 17.0f);
    CHECK(retail_step_opening(0.0f, 0.0f, 0.0f, 0.0f, .7f, true) == Opening::UpForward);
    CHECK(retail_step_opening(0.0f, 0.0f, 1.0f, 0.0f, .7f, true) == Opening::Refused);
    CHECK(retail_step_opening(0.1f, 0.1f, 3.0f, 2.0f, .7f, true) == Opening::Refused);
    CHECK(retail_step_opening(0.09f, 0.09f, 2.0f, 2.0f, .7f, true) == Opening::Skip);
    CHECK(retail_step_opening(0.08f, 0.08f, 0.0f, 0.0f, .7f, true) == Opening::Skip);
    CHECK(retail_step_opening(0.0799f, 0.0799f, 0.0f, 0.0f, .7f, true) == Opening::UpForward);
    CHECK(retail_step_opening(0.7f, 0.7f, 3.0f, 2.0f, .7f, true) == Opening::UpForward);
    CHECK(retail_step_opening(0.3f, 0.3f, 0.0f, 0.0f, .7f, false) == Opening::SlopedForward);
    CHECK_EQ(retail_step_recurse(0.0f, 0.0f, 256.0f), false);
    CHECK_EQ(retail_step_recurse(0.0f, 0.5625f, 256.0f), false);
    CHECK_EQ(retail_step_recurse(0.0f, 0.56251f, 256.0f), true);
    CHECK_EQ(retail_step_recurse(0.08f, 0.99f, 256.0f), false);
    CHECK_EQ(retail_step_recurse(0.0f, 1.0f, 256.0f), false);
    vector(retail_step_project({16.0f, 8.0f, 2.0f}, {-1.0f, 0.0f, 0.2f}, 0.25f), {0.0f, 6.0f, 1.5f});
    vector(retail_step_project({16.0f, 0.0f, 0.0f}, {-2.0f, -2.0f, 0.2f}, 0.25f), {6.0f, -6.0f, 0.0f});
    vector(retail_step_project({16.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, 0.5f), {8.0f, 0.0f, 0.5f});
    CHECK_NEAR(retail_step_pullback(37.0f, false), 1.0f, 1e-6f);
    CHECK_NEAR(retail_step_pullback(37.0f, true), 0.0f, 1e-6f);
    CHECK_NEAR(retail_step_pullback(4.0f, false), 0.4f, 1e-6f);
    CHECK_NEAR(retail_step_pullback(0.5f, false), 0.1f, 1e-6f);
}

TEST(streamed_chains_read_the_footer_only_for_competing_heads) {
    Pkg eng, map;
    const int actor = eng.add_class("Actor", eng.imp("Core", "Class", "Object"), {{"WorldInfo", eng.objp}}, {});
    eng.add_class("WorldInfo", actor, {{"NavigationPointList", eng.objp}, {"CoverList", eng.objp}}, {});
    const int point = eng.add_class("NavigationPoint", actor, {{"nextNavigationPoint", eng.objp}}, {});
    eng.add_class("CoverLink", point, {{"NextCoverLink", eng.objp}}, {});
    map.add_actor_export(map.imp("Engine", "Class", "WorldInfo"), "Info");

    // A streamed level with a little-endian v536 footer. Both lists
    // nominate the second actor when their links are stripped.
    PkgBuilder room;
    const int level = room.add_export(0, 0, 0, "Level");
    for (uint8_t ref : {3, 2, 3, 2, 0}) room.body(level).u8(ref).u8(0).u8(0).u8(0);
    room.add_export(0, 0, level, "A");
    room.add_export(0, 0, level, "B");
    const auto data = room.build();
    char path[] = "/tmp/amr-chain-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    CHECK_EQ(write(fd, data.data(), data.size()), ssize_t(data.size()));
    close(fd);
    std::string err;
    auto pkg = Package::load_file(path, Package::Mode::kStream, &err);
    unlink(path);
    CHECK(pkg);
    if (!pkg) return;
    auto& summary = const_cast<PackageSummary&>(pkg->summary());
    summary.version = 536;
    summary.licensee = 43;
    Object owner;
    owner.package = pkg.get();
    owner.export_index = level - 1;
    Linker lk;
    lk.add_package(Package::load("Engine", eng.b.build(), nullptr));
    lk.add_package(Package::load("Map", map.b.build(), nullptr));
    CHECK(lk.link());
    InstanceStats stats;
    CHECK(instantiate_all(lk, &stats));
    Vm vm(lk);
    World w(lk, vm);
    w.original_begin_route = false;
    CHECK(w.adopt_levels({"Map"}, &err));
    auto* cover = lk.find_class("Engine.CoverLink");
    auto* a = vm.new_object(cover, &owner, names().make("A"));
    auto* b = vm.new_object(cover, &owner, names().make("B"));
    CHECK(a && b);
    if (!a || !b) return;
    a->export_index = 1;
    b->export_index = 2;
    size_t cursor = 0;
    CHECK(!w.next_actor_of_class(cover, &cursor));
    CHECK_EQ(w.adopt_streamed_level(&owner, {a, nullptr, a, b}), size_t(2));
    CHECK(w.next_actor_of_class(cover, &cursor) == a);
    CHECK(w.next_actor_of_class(cover, &cursor) == b);
    CHECK(!w.next_actor_of_class(cover, &cursor));
    CHECK(w.get_object(a, "WorldInfo") == w.world_info());
    w.set_object(b, "WorldInfo", nullptr);
    CHECK_EQ(w.adopt_streamed_level(&owner, {b}), size_t(0));
    CHECK(w.get_object(b, "WorldInfo") == w.world_info());

    for (unsigned split = 0; split < 4; ++split) {
        w.set_object(w.world_info(), "NavigationPointList", nullptr);
        w.set_object(w.world_info(), "CoverList", nullptr);
        w.set_object(a, "nextNavigationPoint", nullptr);
        w.set_object(a, "NextCoverLink", split & 2 ? nullptr : b);
        w.set_object(b, "nextNavigationPoint", split & 1 ? nullptr : a);
        w.set_object(b, "NextCoverLink", nullptr);
        const auto before = io_counters();
        me_link_navigation(w, &owner, {a, b});
        CHECK_EQ(io_delta(before).requests, uint64_t(split != 0));
        CHECK(w.get_object(w.world_info(), "NavigationPointList") == b);
        CHECK(w.get_object(w.world_info(), "CoverList") == (split & 2 ? b : a));
        CHECK(w.get_object(b, "nextNavigationPoint") == a);
        CHECK(w.get_object(split & 2 ? b : a, "NextCoverLink") == (split & 2 ? a : b));
    }
}


TEST(adopted_level_has_full_actor_storage_and_world_geometry_flag) {
    // Regression: BSP hits surface the native-only Engine.Level (props_size 0)
    // in Pawn.Base; Actor properties past WorldInfo (e.g. Base.Velocity.Z in
    // AlicePawn.DoJump) must stay within Level's allocated buffer, and
    // Base.bWorldGeometry must read true.
    Pkg eng;
    const int32_t core_obj = eng.imp("Core", "Class", "Object");
    const int32_t vec = eng.add_struct("Vector", {eng.floatp, eng.floatp, eng.floatp});
    const int32_t level_cls = eng.add_class("Level", core_obj, {}, {});
    const int32_t actor_cls = eng.add_class(
        "Actor", core_obj,
        {
            {"bWorldGeometry", eng.boolp},
            {"WorldInfo", eng.objp},
            // Placed after WorldInfo (like cooked Engine.Actor.Velocity at +472).
            {"Velocity", eng.structp, 0, vec},
        },
        {});
    const int32_t wi_cls = eng.add_class("WorldInfo", actor_cls, {}, {});

    Pkg map;
    const int32_t level_exp = map.new_export(map.imp("Engine", "Class", "Level"), 0, "PersistentLevel");
    const int32_t wi_exp = map.new_export(map.imp("Engine", "Class", "WorldInfo"), level_exp, "WorldInfo_0");
    map.b.body(level_exp).i32(0); map.b.put_name(map.b.body(level_exp), "None");
    map.b.body(wi_exp).i32(0); map.b.put_name(map.b.body(wi_exp), "None");

    Pkg stream;
    const int32_t s_level = stream.new_export(stream.imp("Engine", "Class", "Level"), 0, "PersistentLevel");
    const int32_t s_actor = stream.new_export(stream.imp("Engine", "Class", "Actor"), s_level, "Actor_0");
    stream.b.body(s_level).i32(0); stream.b.put_name(stream.b.body(s_level), "None");
    stream.b.body(s_actor).i32(0); stream.b.put_name(stream.b.body(s_actor), "None");
    (void)level_cls; (void)wi_cls;

    Linker lk;
    lk.add_package(Package::load("Engine", eng.b.build(), nullptr));
    lk.add_package(Package::load("Map", map.b.build(), nullptr));
    CHECK(lk.link());
    std::vector<Object*> streamed;
    std::string err;
    CHECK(lk.link_package(Package::load("Sub", stream.b.build(), &err), &streamed, &err));
    InstanceStats stats;
    CHECK(instantiate_all(lk, &stats));

    Vm vm(lk);
    World world(lk, vm);
    world.original_begin_route = false;
    CHECK(world.adopt_levels({"Map"}, &err));

    Object* sub_level = lk.resolve(streamed[0]->package, s_level);
    Object* sub_actor = lk.resolve(streamed[0]->package, s_actor);
    CHECK_EQ(world.adopt_streamed_level(sub_level, {sub_actor}), size_t(1));

    Class* actor = lk.find_class("Engine.Actor");
    Property* p_bwg = actor->find_prop(names().make("bWorldGeometry"));
    Property* p_wi = actor->find_prop(names().make("WorldInfo"));
    Property* p_vel = actor->find_prop(names().make("Velocity"));
    CHECK(p_bwg && p_wi && p_vel);
    CHECK(p_vel->offset > p_wi->offset);

    auto read_inst = [&](Object* target, Property* prop, void* out) {
        std::vector<uint8_t> code;
        if (prop->pk == PropKind::Bool) code.push_back(EX_BoolVariable);
        code.push_back(EX_InstanceVariable);
        const uint32_t id = prop->id;
        code.resize(code.size() + Linker::kScriptPtrSize, 0);
        std::memcpy(code.data() + code.size() - Linker::kScriptPtrSize, &id, sizeof id);
        Frame frame;
        frame.object = target;
        frame.code = code.data();
        frame.code_size = int32_t(code.size());
        vm.step(frame, target, static_cast<uint8_t*>(out));
    };

    for (Object* lv : {lk.find("Map.PersistentLevel"), sub_level}) {
        CHECK(lv && lv->props);
        if (!lv || !lv->props) continue;
        CHECK(lv->props_size >= actor->props_size);
        Object* got_wi = nullptr;
        uint32_t got_bwg = 0;
        Vec3 got_vel{1.f, 2.f, 3.f};
        read_inst(lv, p_wi, &got_wi);
        read_inst(lv, p_bwg, &got_bwg);
        read_inst(lv, p_vel, &got_vel);
        CHECK(got_wi == world.world_info());
        CHECK(got_bwg != 0);
        CHECK_EQ(got_vel.x, 0.f);
        CHECK_EQ(got_vel.y, 0.f);
        CHECK_EQ(got_vel.z, 0.f);
    }
}

TEST(streaming_rejects_false_property_list_before_component_tags) {
    Pkg engine;
    const auto object = engine.imp("Core", "Class", "Object");
    engine.add_class("StaticMeshComponent", object,
                     {{"StaticMesh", engine.objp}, {"CollideActors", engine.boolp}}, {});
    Linker lk;
    lk.add_package(Package::load("Engine", engine.b.build(), nullptr));
    CHECK(lk.link());
    InstanceStats instances;
    CHECK(instantiate_all(lk, &instances));
    Vm vm(lk);
    World world(lk, vm);
    Streaming stream(lk, vm, world);
    stream.set_loader([](const std::string& name, std::string* err) {
        PkgBuilder room;
        // The indices and zero bool deliberately make the misaligned list
        // terminate successfully after two unknown tags.
        room.name("None");
        room.name("BoolProperty");
        const auto core = room.import("Core", "Package", 0, "Core");
        const auto object = room.import("Core", "Class", core, "Object");
        const auto engine = room.import("Engine", "Package", 0, "Engine");
        const auto cls = room.import("Core", "Class", engine, "StaticMeshComponent");
        const auto owner = room.add_export(object, 0, 0, "Owner");
        const auto mesh = room.add_export(object, 0, 0, "Mesh");
        const auto comp = room.add_export(cls, 0, owner, "Component");
        for (auto id : {owner, mesh}) {
            room.body(id).i32(0);
            room.put_name(room.body(id), "None");
        }
        auto& body = room.body(comp);
        body.i32(0).i32(room.name("TemplateRecord"));
        room.put_name(body, "StaticMesh");
        room.put_name(body, "ObjectProperty");
        body.i32(4).i32(0).i32(mesh);
        room.put_name(body, "CollideActors");
        room.put_name(body, "BoolProperty");
        body.i32(0).i32(0).u8(0);
        room.put_name(body, "None");
        return Package::load(name, room.build(), err);
    });
    CHECK(stream.load_asset_package("Room"));
    auto* component = lk.find("Room.Owner.Component");
    auto* mesh = lk.find("Room.Mesh");
    CHECK(component && mesh);
    if (!component || !mesh) return;
    CHECK(world.get_object(component, "StaticMesh") == mesh);
    CHECK_EQ(stream.stats().tags_parsed, 2u);
    CHECK_EQ(stream.stats().tags_failed, 0u);
}

TEST(world_tick_walks_sparse_words_in_snapshot_order) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    w.filter_static_ticks(true);
    for (auto* a : w.actors()) if (a) w.set_bool(a, "bStatic", true);
    auto* cls = f.lk.find_class("Engine.Actor");
    static std::vector<Object*> seen;
    std::vector<Object*> expected;
    // Leave an entire word empty, then put two adjacent callbacks on
    // opposite sides of the next word boundary and one in the tail.
    while (w.actors().size() < 203) {
        const size_t slot = w.actors().size();
        auto* a = w.spawn(cls, nullptr, {}, {}, {}, nullptr, nullptr);
        CHECK(a && w.actors().size() == slot + 1);
        if (!a || w.actors().size() != slot + 1) return;
        const bool active = slot == 31 || slot == 32 || slot == 63 ||
                            slot == 128 || slot == 191 || slot == 192 || slot == 202;
        w.set_bool(a, "bStatic", !active);
        if (active) expected.push_back(a);
    }
    CHECK_EQ(expected.size(), 7u);
    CHECK(f.vm.register_native("Engine.Actor.Tick", [](Vm& vm, Frame& frame, Object* self, uint8_t*) {
        vm.get_float(frame);
        vm.finish(frame);
        seen.push_back(self);
    }));
    for (int i = 0; i < 2; ++i) {
        seen.clear();
        CHECK(w.tick(.01f));
        CHECK(seen == expected);
    }
    seen.clear();
}

TEST(world_static_tick_snapshot_handles_callback_edits) {
    for (bool filter : {false, true}) {
        Fixture f;
        CHECK(f.ok);
        if (!f.ok) return;
        auto& world = *f.world;
        world.filter_static_ticks(filter);
        static Object *first, *later, *doomed, *added;
        static std::vector<Object*> order;
        first = f.level_pawn_obj();
        later = world.world_info();
        auto* cls = f.lk.find_class("Engine.Actor");
        doomed = world.spawn(cls, nullptr, {}, {}, {}, nullptr, nullptr);
        added = nullptr;
        CHECK(first && later && doomed);
        if (!first || !later || !doomed) return;
        world.set_bool(later, "bStatic", true);
        CHECK(f.vm.register_native("Engine.Actor.Tick", [](Vm& vm, Frame& frame, Object* self, uint8_t*) {
            vm.get_float(frame);
            vm.finish(frame);
            order.push_back(self);
            if (self == first && !added) {
                vm.world->set_bool(later, "bStatic", false);
                auto* type = doomed->cls;
                vm.world->destroy(doomed);
                added = vm.world->spawn(type, nullptr, {}, {}, {}, nullptr, nullptr);
            }
        }));
        order.clear();
        world.tick(0.01f);
        CHECK(added && order == std::vector<Object*>({first, later}));
        order.clear();
        world.tick(0.01f);
        CHECK(order == std::vector<Object*>({first, later, added}));
        world.set_bool(first, "bStatic", true);
        order.clear();
        world.tick(0.01f);
        CHECK(order == std::vector<Object*>({later, added}));
        world.set_bool(first, "bStatic", false);
        order.clear();
        world.tick(0.01f);
        CHECK(order == std::vector<Object*>({first, later, added}));
    }
}

namespace {
void script_static(Vm& vm, Object* actor, bool value) {
    const auto* prop = actor->cls->find_prop(names().make("bStatic"));
    CHECK(prop && prop->pk == PropKind::Bool);
    if (!prop || prop->pk != PropKind::Bool) return;
    uint8_t code[4 + Linker::kScriptPtrSize] = {EX_LetBool, EX_BoolVariable, EX_InstanceVariable};
    std::memcpy(code + 3, &prop->id, sizeof prop->id);
    code[sizeof code - 1] = value ? EX_True : EX_False;
    Frame frame;
    frame.object = actor;
    frame.code = code;
    frame.code_size = sizeof code;
    vm.step(frame, actor, nullptr);
    CHECK_EQ(frame.ip, frame.code_size);
    CHECK(vm.world->get_bool(actor, "bStatic") == value);
}
}

TEST(world_static_tick_list_observes_script_stores) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& world = *f.world;
    world.filter_static_ticks(true);
    static Object *first, *later;
    static std::vector<Object*> seen;
    first = f.level_pawn_obj();
    later = world.world_info();
    CHECK(first && later);
    if (!first || !later) return;
    CHECK(f.vm.register_native("Engine.Actor.Tick", [](Vm& vm, Frame& frame, Object* self, uint8_t*) {
        vm.get_float(frame);
        vm.finish(frame);
        seen.push_back(self);
        if (self == first) script_static(vm, later, false);
    }));
    script_static(f.vm, first, true);
    script_static(f.vm, later, true);
    seen.clear();
    world.tick(0.01f);
    CHECK(seen.empty());
    // The cached list is empty. The first store must rebuild it before
    // dispatch, and the callback must unfreeze the later slot immediately.
    script_static(f.vm, first, false);
    world.tick(0.01f);
    CHECK(seen == std::vector<Object*>({first, later}));
}

TEST(watched_fields_hear_every_store) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& world = *f.world;
    world.filter_static_ticks(true);
    auto* actor = f.level_pawn_obj();
    const auto at = [&](const char* name) {
        auto* p = actor->cls->find_prop(names().make(name));
        if (!p) throw std::runtime_error(std::string("no field ") + name);
        return p;
    };
    auto *life = at("LifeSpan"), *frozen = at("bStatic");
    auto *collides = at("bCollideActors"), *component = at("CollisionComponent");
    CHECK(life->watched && frozen->watched && collides->watched && component->watched);
    CHECK_EQ(watched_fields_are_scalars(f.lk), 6u);  // the two that say what a particle can hit too
    StoreForms forms{f.vm, world, actor, f.lk.find_function(actor->cls, names().make("GiveFloat"))};
    forms.floats(life);
    forms.bools(frozen);
    forms.bools(collides);
    forms.objects(component);
    const auto flag = [&](bool on) { return [&, on] { world.set_bool(actor, "bCollideActors", on); }; };
    world.set_bool(actor, "bCollideActors", false);
    forms.heard("set_bool of a literal", collides, 1, flag(true));
    forms.heard("next set_bool of a literal", collides, 1, flag(false));
    forms.unwatched(at("GroundSpeed"), at("bRouteBeginPlayEvenIfStatic"));
    forms.stops_sweeps(at("bCollideWorld"), at("bRouteBeginPlayEvenIfStatic"));
    const auto literal = [&] { world.set_float(actor, "LifeSpan", 1.f); };
    forms.heard("first set_float of a literal", life, 1, literal);
    forms.heard("next set_float of a literal", life, 1, literal);
    forms.heard("restored clock", life, 0, [&] { world.restore_checkpoint_clock(3, 1.); });

    // An out parameter: the caller names the field, the callee stores.
    const auto giver = [&](const Property* field) {
        return f.lk.find_function(actor->cls, names().make(field == life ? "GiveFloat" : "GiveFlag"));
    };
    const auto call = [&](const Property* field) {
        forms.t(EX_FinalFunction).object(giver(field)).instance(field).t(EX_EndFunctionParms);
    };
    static float given;
    for (const char* path : {"Engine.Actor.GiveFloat", "Engine.Actor.GiveFlag"})
        f.vm.register_native(path, [](Vm& vm, Frame& frame, Object*, uint8_t*) {
            float discarded = 0.f;
            Property* lent = nullptr;
            auto* out = vm.get_ref(frame, reinterpret_cast<uint8_t*>(&discarded), &lent);
            vm.finish(frame);
            CHECK(lent && out != reinterpret_cast<uint8_t*>(&discarded));
            const float v = ++given;
            if (lent && lent->pk == PropKind::Bool) bool_set(lent, out, true);  // its word holds other flags
            else std::memcpy(out, &v, sizeof v);
        });
    for (auto* field : {life, frozen, collides}) {
        given = 0.f;
        call(field);
        forms.run("out parameter of a native", field);
        CHECK_EQ(given, 40.f);
    }
    for (auto* field : {life, frozen, collides}) {
        auto* give = giver(field);
        give->func_flags = FUNC_Defined | FUNC_HasOutParms;
        give->native_fn = nullptr;
        const auto* p = give->own_props.front();
        if (field == life) forms.t(EX_Let).t(EX_LocalOutVariable).object(p).number(7.f);
        else forms.t(EX_LetBool).t(EX_BoolVariable).t(EX_LocalOutVariable).object(p).t(EX_False);
        give->script = forms.function()->script;
        call(field);
        forms.run("out parameter of a script", field);
        if (field == life) CHECK_EQ(world.get_float(actor, "LifeSpan"), 7.f);
    }
}

TEST(literal_is_told_from_a_buffer) {
    static char writable[] = "Location";
    char local[] = "Location";
    const std::string heap(64, 'L');
    const bool slow = literals_slow;
    literals_slow = false;
    CHECK(is_literal("Location"));
    CHECK(!is_literal(writable));
    CHECK(!is_literal(local));
    CHECK(!is_literal(heap.c_str()));
    CHECK(!is_literal(nullptr));
    // The same buffer with another text is another name.
    NameTable table(false);
    const uint32_t first = table.intern(writable);
    writable[0] = 'V';
    CHECK(table.intern(writable) != first);
    CHECK_EQ(table.literal(writable), UINT32_MAX);
    const char* spelling = "Location";
    CHECK_EQ(table.literal(spelling), UINT32_MAX);
    CHECK_EQ(table.intern(spelling), first);
    CHECK_EQ(table.literal(spelling), first);
    // Switched off, the same names come from the compared path.
    literals_slow = true;
    table.forget_literals();
    CHECK(!is_literal(spelling));
    CHECK_EQ(table.intern(spelling), first);
    CHECK_EQ(table.literal(spelling), UINT32_MAX);
    literals_slow = slow;
}

TEST(world_typed_reads_agree_first_and_again) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    auto* a = f.level_pawn_obj();
    CHECK(a);
    if (!a) return;
    const bool slow = literals_slow;
    const auto at = [&](const char* name) {
        const auto* p = a->cls->find_prop(names().make(name));
        CHECK(p);
        return p;
    };
    const Property *eye = at("EyeHeight"), *turning = at("bDesiredRotationSet"),
                   *neighbour = at("bLockDesiredRotation"), *pitch = at("RemoteViewPitch"),
                   *place = at("Location"), *owner = at("Owner"), *component = at("CollisionComponent");
    if (!eye || !turning || !neighbour || !pitch || !place || !owner || !component) return;
    CHECK(component->pk == PropKind::Component);
    // The first pass has no slots. The second one fills them and the others use them.
    for (int pass = 0; pass < 4; ++pass) {
        literals_slow = pass == 0;
        const float height = 2.5f + float(pass);
        w.set_float(a, "EyeHeight", height);
        float stored;
        std::memcpy(&stored, a->props + eye->offset, 4);
        CHECK_EQ(stored, height);
        CHECK_EQ(w.get_float(a, "EyeHeight"), height);
        for (const bool value : {true, false}) {
            const bool beside = bool_get(neighbour, a->props + neighbour->offset);
            bool_set(turning, a->props + turning->offset, value);
            CHECK_EQ(w.get_bool(a, "bDesiredRotationSet"), value);
            CHECK_EQ(w.get_bool(a, "bLockDesiredRotation"), beside);
        }
        a->props[pitch->offset] = uint8_t(pass + 1);
        CHECK_EQ(int(w.get_byte(a, "RemoteViewPitch")), pass + 1);
        const Vec3 spot{float(pass), 20.f, -3.f};
        w.set_vec(a, "Location", spot);
        CHECK(!std::memcmp(a->props + place->offset, &spot, sizeof spot));
        const Vec3 read = w.get_vec(a, "Location");
        CHECK(!std::memcmp(&read, &spot, sizeof spot));
        Object* const before = w.get_object(a, "CollisionComponent");
        w.set_object(a, "Owner", a);
        CHECK(w.get_object(a, "Owner") == a);
        w.set_object(a, "Owner", nullptr);
        CHECK(!w.get_object(a, "Owner"));
        Object* held = nullptr;
        std::memcpy(&held, a->props + component->offset, sizeof held);
        CHECK(before == held);
        // Another kind reads as nothing and stores nothing, with a slot or without.
        CHECK_EQ(w.get_float(a, "bDesiredRotationSet"), 0.f);
        CHECK(!w.get_bool(a, "EyeHeight"));
        w.set_float(a, "RemoteViewPitch", 9.f);
        CHECK_EQ(int(w.get_byte(a, "RemoteViewPitch")), pass + 1);
        CHECK_EQ(w.get_float(a, "NoSuchField"), 0.f);
        CHECK_EQ(w.get_float(nullptr, "EyeHeight"), 0.f);
        // An object without a buffer has no fields, even when its class has slots.
        Object bare;
        bare.cls = a->cls;
        CHECK_EQ(w.get_float(&bare, "EyeHeight"), 0.f);
        CHECK(!w.get_bool(&bare, "bDesiredRotationSet"));
    }
    literals_slow = slow;
}

TEST(world_property_cache_rechecks_both_colliding_spellings) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* a = f.level_pawn_obj();
    CHECK(a);
    if (!a) return;
    char storage[2048]{};
    char* first = storage;
    const auto set = [](const char* s) {
        return (uint32_t(reinterpret_cast<uintptr_t>(s)) * 2654435761u) >> 23;
    };
    char* second = first + 16;
    while (second < storage + sizeof storage - 16 && set(second) != set(first)) ++second;
    CHECK(set(second) == set(first));
    std::strcpy(first, "Location");
    std::strcpy(second, "Velocity");
    auto* location = a->cls->find_prop(names().make(first));
    auto* velocity = a->cls->find_prop(names().make(second));
    CHECK(location && velocity && location != velocity);
    CHECK(f.world->prop_of(a, first) == location);
    CHECK(f.world->prop_of(a, second) == velocity);
    CHECK(f.world->prop_of(a, first) == location);
    std::strcpy(second, "Missing");
    CHECK(!f.world->prop_of(a, second));
    std::strcpy(first, "Velocity");
    CHECK(f.world->prop_of(a, first) == velocity);
}
