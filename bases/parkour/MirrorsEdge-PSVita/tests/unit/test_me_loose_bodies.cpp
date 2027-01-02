// Loose props of the levels: who gets a body, what wakes it, what it says when it touches, and what it costs asleep.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>

#include "core/animtree.h"
#include "core/me_body_pairs.h"
#include "core/me_factories.h"
#include "core/me_force_field.h"
#include "core/me_level_factories.h"
#include "core/me_placement.h"
#include "core/me_rigid_body.h"
#include "core/mesh.h"
#include "core/movement.h"
#include "core/me_trace.h"
#include "core/particle_source.h"
#include "core/scene_binding.h"
#include "core/streaming.h"
#include "loose_new_way.h"
#include "me_one_map.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;
using namespace amr::vita;

namespace {

constexpr float kTick = 1.f / 30;

// Where the package of a level is: a folder of a few chapters can lack it.
std::string folder_of(const std::string& level) {
    const char *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *root = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    for (const std::string& folder : {std::string(plain ? plain : ""), root ? std::string(root) + "/plain" : std::string()})
        if (!folder.empty() && std::filesystem::exists(folder + "/" + level + ".upk")) return folder;
    return {};
}

// A level alone, with a wide floor where the test wants one.
struct Loose {
    LooseNewWay way;
    MeNativeState state;
    Map map;
    World& w = *map.world;
    MeRigidBodies& bodies = state.rigid_bodies;
    GeometryCollisionWorld ground;
    CollisionWorld* before = collision_world();

    explicit Loose(const std::string& name) : map(name, std::getenv("ME_SP01_DATA"), folder_of(name.substr(0, name.find(',')))) {
        map.rt.vm->me_state = &state;
        set_collision_world(&ground);
    }
    ~Loose() {
        map.rt.vm->me_state = nullptr;
        set_collision_world(before);
    }

    void floor(Vec3 under) {
        ground.geometry.add_box({under.x, under.y, under.z - 50}, {4000, 4000, 50});
        ground.geometry.finalize();
    }
    Object* find(const std::string& path) {
        for (auto* o : w.linker().objects())
            if (o && o->path() == path) return o;
        return nullptr;
    }
    Object* placed(const char* level, const char* name) { return find(std::string(level) + ".TheWorld.PersistentLevel." + name); }
    Object* part(Object* prop) { return w.get_object(prop, w.prop_of(prop, "StaticMeshComponent") ? "StaticMeshComponent" : "SkeletalMeshComponent"); }
    void call(Object* on, const char* what, const std::function<void(const std::string&, uint8_t*)>& fill = {}) {
        CHECK(w.event_parms(on, what, [&](Function* fn, uint8_t* args) {
            if (fill) for (auto* p : fn->own_props) if (p->prop_flags & CPF_Parm) fill(names().str(p->name), args + p->offset);
        }));
    }
    float speed(Object* component) {
        const auto* body = bodies.find(component);
        return body ? std::sqrt(body->velocity.x * body->velocity.x + body->velocity.y * body->velocity.y + body->velocity.z * body->velocity.z) : 0;
    }
};

bool has(const char* level) {
    if (std::getenv("ME_SP01_DATA") && !folder_of(level).empty()) return true;
    amrtest::skip("requires ME_SP01_DATA, and ME_CAMPAIGN_PLAIN or ME_CAMPAIGN_DATA_ROOT with %s", level);
    return false;
}

}  // namespace

TEST(me_mesh_material_uses_the_asset_without_an_override) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    const auto check = [&](Object* c, int index, Object* expected) {
        const auto get = [&](int slot) {
            Object* result = nullptr;
            CHECK(w.event_parms(c, "GetMaterial", [&](Function* fn, uint8_t* args) {
                std::memcpy(args + fn->own_props.front()->offset, &slot, sizeof slot);
            }, [&](Function* fn, const uint8_t* args) {
                std::memcpy(&result, args + fn->return_prop->offset, sizeof result);
            }));
            return result;
        };
        CHECK(expected && get(index) == expected);
        const auto reads = package_disk_reads();
        CHECK(get(index) == expected);
        CHECK_EQ(package_disk_reads(), reads);
        auto* other = w.new_subobject(w.linker().find_class("Engine.MaterialInstanceConstant"), c);
        set_mesh_material(w, c, index, other);
        CHECK(other && get(index) == other);
        set_mesh_material(w, c, index, nullptr);
        CHECK(get(index) == expected);
        CHECK(!get(-1) && !get(9999));
    };
    auto* door = game.part(game.placed("Escape_Off", "KActor_4"));
    auto* asset = w.get_object(door, "StaticMesh");
    RenderMesh lod;
    std::string why;
    if (!load_static_mesh(w.linker(), asset, &lod, &why) || lod.sections.size() < 2) throw std::runtime_error(why);
    asset->package->release_bytes();
    check(door, 0, lod.sections[0].material);
    check(door, 1, lod.sections[1].material);
    for (auto* o : w.linker().objects()) {
        if (!apt::is_a(o, "SkeletalMesh") || o->export_index < 0 || !o->package || o->package->released()) continue;
        const auto* asset = animtree_kept_mesh(w.linker(), o);
        if (!asset || asset->materials.empty() || !asset->materials.front()) continue;
        auto* c = w.new_subobject(w.linker().find_class("Engine.SkeletalMeshComponent"), door->outer);
        w.set_object(c, "SkeletalMesh", o);
        o->package->release_bytes();
        return check(c, 0, asset->materials.front());
    }
    throw std::runtime_error("no skeletal material");
}

// The way before is the one a player gets: a call that wakes the door gives it no body, and the same call does with the switch.
TEST(me_loose_prop_waits_for_its_switch) {
    CHECK_EQ(loose_old, std::getenv("ME_LOOSE_NEW") == nullptr);
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto* door = game.placed("Escape_Off", "KActor_4");
    CHECK(door != nullptr);
    if (!door) return;
    loose_old = true;
    game.call(game.part(door), "WakeRigidBody");
    CHECK_EQ(game.bodies.size(), size_t(0));
    loose_old = false;
    game.call(game.part(door), "WakeRigidBody");
    CHECK_EQ(game.bodies.awake(), size_t(1));
}

// The loose door of the office. It has no body until something asks. Awake it falls and comes to rest, and then the scene
// has nothing left to walk and sends no ray.
TEST(me_loose_prop_asleep_costs_nothing) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    auto* door = game.placed("Escape_Off", "KActor_4");
    CHECK(door != nullptr);
    if (!door) return;
    auto* part = game.part(door);
    const Vec3 stood = w.get_vec(door, "Location");
    game.floor({stood.x, stood.y, stood.z - 120});
    CHECK_EQ(int(w.get_byte(door, "Physics")), 10);
    w.set_vec(door, "InitialLocation", stood);  // what its PostBeginPlay keeps
    w.set_rot(door, "InitialRotation", w.get_rot(door, "Rotation"));
    CHECK_EQ(game.bodies.size(), size_t(0));
    game.bodies.step(w, kTick);
    CHECK_EQ(w.get_vec(door, "Location").z, stood.z);
    game.call(part, "WakeRigidBody");
    CHECK_EQ(game.bodies.awake(), size_t(1));
    int ticks = 0;
    for (; ticks < 600 && game.bodies.awake(); ++ticks) game.bodies.step(w, kTick);
    const Vec3 lies = w.get_vec(door, "Location"), rests = w.get_vec(door, "Velocity");
    std::printf("    rests after %d ticks, %.1f lower\n", ticks, double(stood.z - lies.z));
    CHECK(ticks > 5 && ticks < 600);
    CHECK(lies.z < stood.z - 20);
    CHECK(rests.x == 0 && rests.y == 0 && rests.z == 0);
    CHECK_EQ(game.bodies.size(), size_t(1));
    game.bodies.step(w, kTick);
    CHECK_EQ(game.bodies.rays(), size_t(0));
    CHECK_EQ(game.bodies.awake(), size_t(0));
    // A checkpoint puts it back exactly where the level has it, asleep.
    const Rot3 first = w.get_rot(door, "InitialRotation");
    game.call(door, "Reset");
    for (int i = 0; i < 3; ++i) game.bodies.step(w, kTick);
    const Rot3 back = w.get_rot(door, "Rotation");
    CHECK_EQ(w.get_vec(door, "Location").z, stood.z);
    CHECK(back.pitch == first.pitch && back.yaw == first.yaw && back.roll == first.roll);
    CHECK_EQ(game.bodies.awake(), size_t(0));
    // A blow wakes it again, a new kind of movement takes its body away.
    game.call(part, "AddImpulse", [](const std::string& name, uint8_t* at) {
        const Vec3 up{0, 0, 90000};
        if (name == "Impulse") std::memcpy(at, &up, sizeof up);
    });
    CHECK_EQ(game.bodies.awake(), size_t(1));
    game.bodies.step(w, kTick);
    CHECK(w.get_vec(door, "Location").z > stood.z);
    actor_set_physics(w, door, 0);
    CHECK_EQ(game.bodies.size(), size_t(0));
    const Vec3 left = w.get_vec(door, "Location");
    for (int i = 0; i < 5; ++i) game.bodies.step(w, kTick);
    CHECK_EQ(w.get_vec(door, "Location").z, left.z);
    CHECK_EQ(game.bodies.awake(), size_t(0));
}

// A checkpoint calls Reset on every prop of the level. One that nobody moved gets no body from it, and one that flies stops
// at once: scripts read the speed of the actor.
TEST(me_loose_prop_put_back_leaves_no_body_and_no_speed) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    auto* door = game.placed("Escape_Off", "KActor_4");
    CHECK(door != nullptr);
    if (!door) return;
    auto* part = game.part(door);
    const Vec3 stood = w.get_vec(door, "Location");
    const Rot3 turn = w.get_rot(door, "Rotation");
    w.set_vec(door, "InitialLocation", stood);
    w.set_rot(door, "InitialRotation", turn);
    game.call(door, "Reset");
    CHECK_EQ(game.bodies.size(), size_t(0));
    CHECK_EQ(w.get_vec(door, "Location").z, stood.z);
    CHECK_EQ(w.get_rot(door, "Rotation").yaw, turn.yaw);
    game.call(part, "AddRadialImpulse", [&](const std::string& name, uint8_t* to) {  // a blast that does not reach it
        const Vec3 origin{stood.x - 100, stood.y, stood.z};
        const float reach = 10, much = 500;
        if (name == "Origin") std::memcpy(to, &origin, sizeof origin);
        if (name == "Radius") std::memcpy(to, &reach, sizeof reach);
        if (name == "Strength") std::memcpy(to, &much, sizeof much);
    });
    CHECK_EQ(game.bodies.size(), size_t(0));
    game.call(part, "AddImpulse", [](const std::string& name, uint8_t* at) {
        const Vec3 up{0, 0, 90000};
        if (name == "Impulse") std::memcpy(at, &up, sizeof up);
    });
    for (int i = 0; i < 3; ++i) game.bodies.step(w, kTick);
    CHECK(w.get_vec(door, "Velocity").z > 10);
    game.call(door, "Reset");
    const Vec3 speed = w.get_vec(door, "Velocity"), spin = w.get_vec(door, "AngularVelocity");
    CHECK(speed.x == 0 && speed.y == 0 && speed.z == 0 && spin.x == 0 && spin.y == 0 && spin.z == 0);
    CHECK_EQ(w.get_vec(door, "Location").z, stood.z);
    for (int i = 0; i < 3; ++i) game.bodies.step(w, kTick);
    CHECK_EQ(w.get_vec(door, "Location").z, stood.z);
    CHECK_EQ(game.bodies.awake(), size_t(0));
}

// 0x00ee1a67: bSpawnInSameLevel puts the thing in the level of the action, so it leaves with that level. Without the flag it
// belongs to the world. Six factories of the game set it: three of the boat, two of the factory roof, one of the subway.
TEST(me_loose_prop_of_a_factory_belongs_to_the_level_that_asks) {
    if (!has("Boat_p") || !has("Boat_Deck_Spt")) return;
    Loose game("Boat_p,Boat_Deck_Spt");
    auto& w = game.w;
    const auto* level = w.linker().find_class("Engine.Level");
    int kept = 0;
    for (auto* factory : w.linker().objects()) {
        if (!factory || !factory->cls || factory->cls->path() != "Engine.ActorFactoryRigidBody" || !w.get_bool(factory, "bSpawnInSameLevel")) continue;
        Object* made = nullptr;
        CHECK(me_factory_create(*game.map.rt.vm, factory, {0, 0, 500}, {}, made) && made);
        if (!made) continue;
        ++kept;
        CHECK(made->outer && made->outer->is_a(level) && made->outer->path().rfind("Boat_Deck_Spt.", 0) == 0);
        CHECK(made->outer != w.world_info()->outer);
        CHECK(!w.get_object(made, "Owner"));
        w.set_bool(factory, "bSpawnInSameLevel", false);
        Object* other = nullptr;
        CHECK(me_factory_create(*game.map.rt.vm, factory, {0, 0, 900}, {}, other) && other);
        if (other) CHECK(other->outer == w.world_info()->outer);
    }
    CHECK_EQ(kept, 3);
}

// AddRadialImpulse (0x00d44fb0): a change of speed is the same for every body, a push is divided by its mass.
TEST(me_loose_prop_a_blast_asks_the_mass) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    auto* door = game.placed("Escape_Off", "KActor_4");
    CHECK(door != nullptr);
    if (!door) return;
    auto* part = game.part(door);
    const Vec3 at = w.get_vec(door, "Location");
    const auto blast = [&](bool speed, float reach) {
        game.bodies.remove(door);
        game.call(part, "AddRadialImpulse", [&](const std::string& name, uint8_t* to) {
            const Vec3 origin{at.x - 100, at.y, at.z};
            const float much = 500;
            if (name == "Origin") std::memcpy(to, &origin, sizeof origin);
            if (name == "Radius") std::memcpy(to, &reach, sizeof reach);
            if (name == "Strength") std::memcpy(to, &much, sizeof much);
            if (name == "bVelChange") { const uint32_t yes = speed; std::memcpy(to, &yes, sizeof yes); }
        });
        return game.speed(part);
    };
    const float speed = blast(true, 1000), push = blast(false, 1000);
    const auto* body = game.bodies.find(part);
    CHECK(body != nullptr);
    if (!body) return;
    std::printf("    speed %.4f, pushed %.4f, mass %.3f\n", double(speed), double(push), double(body->mass));
    CHECK_NEAR(speed, 10.f, .001f);  // 500 units a second in metres
    CHECK_NEAR(push * body->mass, speed, .001f);
    CHECK(body->mass > 1.01f || body->mass < .99f);
    CHECK_EQ(game.bodies.awake(), size_t(1));
    CHECK_EQ(blast(true, 10), 0.f);  // out of reach: it sleeps on
    CHECK_EQ(game.bodies.awake(), size_t(0));
}

// What the first touch of the falling door does. 0x00ea6840 and 0x00ea4670: the level hears a contact that closes faster than
// the event asks. 0x00ea8a10: its material wants a hit of .4 to be heard, and .2 seconds between two.
TEST(me_loose_prop_tells_its_level_how_fast_it_hits) {
    if (!has("Escape_Off")) return;
    CHECK(!me_script_hears(0, 1e6f) && !me_script_hears(100, 99.99f) && me_script_hears(100, 100));
    for (const bool deaf : {false, true}) {
        Loose game("Escape_Off");
        auto& w = game.w;
        std::string why;
        CHECK(w.kismet()->initialize({"Escape_Off"}, &why));
        auto* door = game.placed("Escape_Off", "KActor_4");
        const auto* kind = w.linker().find_class("Engine.SeqEvent_RigidBodyCollision");
        Object* event = nullptr;
        for (auto* o : w.linker().objects())
            if (o && o->props && kind && o->is_a(kind) && w.get_object(o, "Originator") == door) event = o;
        CHECK(door && event);
        if (!door || !event) return;
        w.begin_play();
        int32_t often = 0;  // the event of this door is spent after one hit
        std::memcpy(event->props + w.prop_of(event, "MaxTriggerCount")->offset, &often, 4);
        auto* part = game.part(door);
        CHECK(w.get_bool(part, "bNotifyRigidBodyCollision"));
        if (deaf) w.set_float(event, "MinCollisionVelocity", 5000);
        const Vec3 stood = w.get_vec(door, "Location");
        game.floor({stood.x, stood.y, stood.z - 200});
        const auto told = [&] {
            int32_t count = 0;
            std::memcpy(&count, event->props + w.prop_of(event, "TriggerCount")->offset, 4);
            return count;
        };
        w.set_float(door, "LastImpactTime", -1);
        game.call(part, "WakeRigidBody");
        int ticks = 0, before = 0;
        for (; ticks < 60 && w.get_float(door, "LastImpactTime") == -1.f; ++ticks) {
            before = told();
            game.bodies.step(w, kTick);
        }
        std::printf("    touches in tick %d, level told %d\n", ticks, int(told()));
        CHECK(ticks > 5 && ticks < 60);
        CHECK_EQ(before, 0);                      // not while it falls
        CHECK_EQ(told() > 0, !deaf);
        CHECK_EQ(w.get_float(door, "LastImpactTime"), float(w.time()));
        const int heard = told();  // more than the event asks, not as much
        w.set_float(event, "MinCollisionVelocity", 200);
        w.kismet()->notify_rigid_collision(door, nullptr, 200, stood);
        CHECK_EQ(told(), heard);
        w.kismet()->notify_rigid_collision(door, nullptr, 200.01f, stood);
        CHECK_EQ(told(), heard + 1);
    }
}

// 0x00ea6840. Both are components in the script, not plain objects.
TEST(me_loose_prop_tells_its_script_the_two_components) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    auto *door = game.placed("Escape_Off", "KActor_4"), *part = door ? game.part(door) : nullptr;
    CHECK(part != nullptr);
    if (!part) return;
    const auto* mesh = w.get_object(part, "StaticMesh");  // any other object stands for the other side
    int asked = 0;
    w.event_parms(door, "RigidBodyCollision", [&](Function* fn, uint8_t* parms) {
        me_tell_components(fn, parms, part, mesh);
        for (const auto& [name, wanted] : {std::pair<const char*, const Object*>{"HitComponent", part}, {"OtherComponent", mesh}}) {
            const auto* p = fn->find_prop(names().make(name));
            CHECK(p != nullptr);
            if (!p) continue;
            const Object* got = nullptr;
            std::memcpy(&got, parms + p->offset, sizeof got);
            CHECK(got == wanted);
            ++asked;
        }
    });
    CHECK_EQ(asked, 2);
}

// A prop on a joint would fall, for joints are not simulated: the hook of the crane stays, the box beside it moves.
TEST(me_loose_prop_on_a_joint_stays) {
    if (!has("Cranes_Plaza_Spt")) return;
    Loose game("Cranes_Plaza_Spt");
    auto& w = game.w;
    int held = 0, loose = 0;
    const auto *props = w.linker().find_class("Engine.KActor"), *joints = w.linker().find_class("Engine.RB_ConstraintActor");
    size_t cursor = 0;
    while (auto* prop = w.next_actor_of_class(props, &cursor)) {
        if (w.get_byte(prop, "Physics") != 10) continue;
        bool joined = false;
        size_t next = 0;
        while (auto* joint = w.next_actor_of_class(joints, &next)) joined |= w.get_object(joint, "ConstraintActor1") == prop || w.get_object(joint, "ConstraintActor2") == prop;
        const Vec3 at = w.get_vec(prop, "Location");
        game.call(game.part(prop), "WakeRigidBody");
        for (int i = 0; i < 5; ++i) game.bodies.step(w, kTick);
        CHECK_EQ(w.get_vec(prop, "Location").z == at.z, joined);
        ++(joined ? held : loose);
    }
    std::printf("    %d on a joint, %d loose\n", held, loose);
    CHECK(held > 0 && loose > 0);
}

// ActorFactoryPhysicsAsset, 0x00ee2390: the level throws a second dead rat (Stormdrain_StdP_Spt, after the sound of a trigger).
TEST(me_loose_prop_a_factory_throws_a_rat) {
    if (!has("Stormdrain_StdP_Spt")) return;
    Loose game("Stormdrain_StdP_Spt");
    auto& w = game.w;
    std::string why;
    CHECK(w.kismet()->initialize({"Stormdrain_StdP_Spt"}, &why));
    Object *op = nullptr, *factory = nullptr;
    const auto* kind = w.linker().find_class("Engine.ActorFactoryPhysicsAsset");
    for (auto* o : w.linker().objects()) {
        if (!o || !o->props || !o->cls || o->cls->path() != "Engine.SeqAct_ActorFactory") continue;
        if (auto* f = w.get_object(o, "Factory"); f && kind && f->is_a(kind)) op = o, factory = f;
    }
    CHECK(op && factory);
    if (!op || !factory) return;
    const auto* assets = w.linker().find_class("Engine.KAsset");
    const auto rats = [&] {
        std::vector<Object*> out;
        size_t cursor = 0;
        while (auto* a = w.next_actor_of_class(assets, &cursor))
            if (w.get_object(game.part(a), "PhysicsAsset") == w.get_object(factory, "PhysicsAsset")) out.push_back(a);
        return out;
    };
    const auto old = rats();
    const Vec3 start{2141.4f, -21318.5f, -5352.f};
    game.floor({start.x, start.y, start.z - 60});
    CHECK(w.kismet()->activate_input(op, 0));
    Object* rat = nullptr;
    for (int i = 0; i < 30 && !rat; ++i) {
        w.kismet()->tick(kTick);
        for (auto* a : rats())
            if (std::find(old.begin(), old.end(), a) == old.end()) rat = a;
    }
    CHECK(rat != nullptr);
    if (!rat) return;
    auto* part = game.part(rat);
    const Vec3 at = w.get_vec(rat, "Location"), speed = w.get_vec(rat, "Velocity");
    std::printf("    %s at %.1f %.1f %.1f, speed %.0f %.0f %.0f\n", rat->cls->path().c_str(), double(at.x), double(at.y), double(at.z), double(speed.x), double(speed.y), double(speed.z));
    CHECK_NEAR(at.x, start.x, 1.f);
    CHECK_NEAR(at.y, start.y, 1.f);
    CHECK_NEAR(at.z, start.z, 1.f);
    CHECK(speed.x == 400.f && speed.y == -100.f && speed.z == -200.f);
    CHECK(w.get_object(part, "SkeletalMesh") == w.get_object(factory, "SkeletalMesh") && w.get_object(part, "SkeletalMesh"));
    CHECK(w.get_object(rat, "ReplicatedMesh") == w.get_object(factory, "SkeletalMesh"));
    CHECK(!w.get_bool(rat, "bDamageAppliesImpulse"));
    CHECK_EQ(game.bodies.awake(), size_t(1));
    game.bodies.step(w, kTick);
    const Vec3 next = w.get_vec(rat, "Location");
    CHECK_NEAR(next.x - at.x, 400 * kTick, .5f);
    CHECK_NEAR(next.y - at.y, -100 * kTick, .5f);
    int ticks = 1;
    for (; ticks < 600 && game.bodies.awake(); ++ticks) game.bodies.step(w, kTick);
    const Vec3 lies = w.get_vec(rat, "Location");
    std::printf("    rests after %d ticks at %.1f %.1f %.1f\n", ticks, double(lies.x), double(lies.y), double(lies.z));
    CHECK(ticks < 600);
    CHECK(lies.x > at.x + 20);
    CHECK(lies.z > start.z - 75 && lies.z < start.z);
}

// 0x00ee1ea0. A cover plate of the subway that was hit: the level takes the hanging one away and a factory makes the one that falls.
TEST(me_loose_prop_a_broken_plate_falls) {
    if (!has("Subway_Train_Spt")) return;
    Loose game("Subway_Train_Spt");
    auto& w = game.w;
    std::string why;
    CHECK(w.kismet()->initialize({"Subway_Train_Spt"}, &why));
    const auto node = [&](int number) {
        for (auto* o : w.linker().objects())
            if (o && o->package && o->package->name() == "Subway_Train_Spt" && o->export_index + 1 == number) return o;
        return static_cast<Object*>(nullptr);
    };
    Object *take_away = node(6337), *hangs = node(2554), *place = node(2706), *factory = node(3);
    CHECK(take_away && hangs && place && factory);
    if (!take_away || !hangs || !place || !factory) return;
    const auto* kind = w.linker().find_class("Engine.KActorSpawnable");
    const auto plate = [&] {
        size_t cursor = 0;
        return w.next_actor_of_class(kind, &cursor);
    };
    const Vec3 at = w.get_vec(place, "Location");
    game.floor({at.x, at.y, at.z - 300});
    CHECK(!plate() && w.is_live(hangs));
    CHECK(w.kismet()->activate_input(take_away, 0));
    for (int i = 0; i < 20; ++i) w.kismet()->tick(kTick);  // SpawnDelay is half a second
    auto* made = plate();
    CHECK(made && w.get_bool(hangs, "bHidden") && !w.get_bool(hangs, "bCollideActors"));  // bNoDelete: OnDestroy shuts it down
    if (!made) return;
    CHECK(w.get_object(game.part(made), "StaticMesh") == w.get_object(factory, "StaticMesh") && w.get_object(factory, "StaticMesh"));
    CHECK_NEAR(w.get_vec(made, "DrawScale3D").z, 1.4f, 1e-6f);
    CHECK_NEAR(w.get_vec(made, "Location").z, at.z, 1.f);
    CHECK_EQ(game.bodies.awake(), size_t(1));  // bStartAwake, without any speed
    int ticks = 0;
    for (; ticks < 600 && game.bodies.awake(); ++ticks) game.bodies.step(w, kTick);
    const Vec3 lies = w.get_vec(made, "Location");
    std::printf("    a plate fell from %.1f to %.1f and rests after %d ticks\n", double(at.z), double(lies.z), ticks);
    CHECK(ticks < 600 && lies.z < at.z - 100 && lies.z > at.z - 330);
}

// The end of 0x00efa9e0. Another kind of cover plate: the level shows a loose one that stands ready, and gives it physics 10. That alone wakes it.
TEST(me_loose_prop_wakes_when_it_gets_its_physics) {
    struct Plate { const char* level; int take_away, falls; };
    for (const Plate plate : {Plate{"Subway_Train_Spt", 6336, 2704}, Plate{"Scraper_Roof_Spt", 2387, 1028}, Plate{"Scraper_Roof_Spt", 2388, 1023}}) {
        if (!has(plate.level)) return;
        Loose game(plate.level);
        auto& w = game.w;
        instance_me_meshes(w);  // as the start of a level: two of these plates have the mesh of their prefab
        std::string why;
        CHECK(w.kismet()->initialize({plate.level}, &why));
        Object *take_away = nullptr, *falls = nullptr;
        for (auto* o : w.linker().objects()) {
            if (!o || !o->package || o->package->name() != plate.level) continue;
            if (o->export_index + 1 == plate.take_away) take_away = o;
            if (o->export_index + 1 == plate.falls) falls = o;
        }
        CHECK(take_away && falls);
        if (!take_away || !falls) return;
        const Vec3 at = w.get_vec(falls, "Location");
        game.floor({at.x, at.y, at.z - 300});
        CHECK(w.get_bool(falls, "bHidden") && w.get_byte(falls, "Physics") != 10);
        for (int i = 0; i < 5; ++i) game.bodies.step(w, kTick);
        CHECK_EQ(game.bodies.size(), size_t(0));
        CHECK(w.kismet()->activate_input(take_away, 0));
        for (int i = 0; i < 3; ++i) w.kismet()->tick(kTick);
        CHECK(!w.get_bool(falls, "bHidden"));
        CHECK_EQ(int(w.get_byte(falls, "Physics")), 10);
        CHECK_EQ(game.bodies.awake(), size_t(1));
        int ticks = 0;
        for (; ticks < 600 && game.bodies.awake(); ++ticks) game.bodies.step(w, kTick);
        const Vec3 lies = w.get_vec(falls, "Location");
        std::printf("    %s: from %.1f to %.1f, rests after %d ticks\n", plate.level, double(at.z), double(lies.z), ticks);
        CHECK(ticks < 600 && lies.z < at.z - 100 && lies.z > at.z - 330);
    }
}

// The speed of a factory is that of its place when it says so, and a constant spin comes with it.
TEST(me_loose_prop_a_factory_gives_speed_and_spin) {
    if (!has("Factory_Roof-Lbay_Spt") || !has("Boat_Deck_Spt")) return;
    const auto make = [](const char* map, int number, const Rot3& turn, Vec3& speed, Vec3& spin, Vec3& scale) {
        Loose game(map);
        auto& w = game.w;
        Object *factory = nullptr, *made = nullptr;
        for (auto* o : w.linker().objects())
            if (o && o->package && o->package->name() == map && o->export_index + 1 == number) factory = o;
        CHECK(factory && me_factory_create(*game.map.rt.vm, factory, {0, 0, 500}, turn, made) && made);
        if (!made) return;
        speed = w.get_vec(made, "Velocity");
        scale = w.get_vec(made, "DrawScale3D");
        auto* body = game.bodies.of(w, game.part(made), made);
        CHECK(body && !body->asleep);
        if (body) spin = body->angular;
        CHECK_EQ(w.get_bool(made, "bDamageAppliesImpulse"), w.get_bool(factory, "bDamageAppliesImpulse"));
    };
    Vec3 speed{}, spin{}, scale{};
    make("Factory_Roof-Lbay_Spt", 1, {0, 16384, 0}, speed, spin, scale);
    std::printf("    weight: speed %.0f %.0f %.0f, spin %.2f %.2f %.2f\n", double(speed.x), double(speed.y), double(speed.z), double(spin.x), double(spin.y), double(spin.z));
    CHECK(speed.x == 0 && speed.y == 0 && speed.z == -200);
    CHECK(spin.x != 0 || spin.y != 0 || spin.z != 0);
    make("Boat_Deck_Spt", 140, {0, 16384, 0}, speed, spin, scale);  // (-40, 40, 5), a quarter turn
    CHECK_NEAR(speed.x, -40.f, .01f);
    CHECK_NEAR(speed.y, -40.f, .01f);
    CHECK_NEAR(speed.z, 5.f, .01f);
    CHECK_NEAR(scale.x, .9f, 1e-6f);
}

// The level itself asks: the weights of the lift in chapter 6, and the wreck of a vent in chapter 7, which it takes away after 5 seconds.
TEST(me_loose_prop_the_level_drops_weights_and_wreck) {
    if (!has("Factory_Roof-Lbay_Spt") || !has("Boat_Deck_Spt")) return;
    const auto run = [](const char* map, std::vector<int> actions, int seconds) {
        Loose game(map);
        auto& w = game.w;
        std::string why;
        CHECK(w.kismet()->initialize({map}, &why));
        const auto* kind = w.linker().find_class("Engine.KActorSpawnable");
        const auto made = [&] {
            size_t cursor = 0, n = 0;
            while (auto* a = w.next_actor_of_class(kind, &cursor)) n += w.is_live(a);
            return n;
        };
        CHECK_EQ(made(), size_t(0));
        for (int number : actions)
            for (auto* o : w.linker().objects())
                if (o && o->package && o->package->name() == map && o->export_index + 1 == number) CHECK(w.kismet()->activate_input(o, 0));
        for (int i = 0; i < 15; ++i) w.kismet()->tick(kTick);
        const size_t first = made();
        CHECK_EQ(game.bodies.awake(), first);
        for (int i = 0; i < seconds * 30; ++i) w.kismet()->tick(kTick);
        std::printf("    %s: %zu made, %zu left after %d s\n", map, first, made(), seconds);
        return std::make_pair(first, made());
    };
    CHECK(run("Factory_Roof-Lbay_Spt", {1671, 1672}, 1) == std::make_pair(size_t(2), size_t(2)));
    CHECK(run("Boat_Deck_Spt", {6676, 6677, 6678}, 6) == std::make_pair(size_t(3), size_t(0)));
}

// What a factory makes stands in the persistent level and no package holds it. The picture has its mesh once, as for the cars of
// the traffic: every piece is drawn where it lies, and nothing is left when the level takes it away.
TEST(me_loose_prop_is_drawn_where_it_lies) {
    if (!has("Boat_p") || !has("Boat_Deck_Spt")) return;
    Loose game("Boat_p,Boat_Deck_Spt");
    auto& w = game.w;
    std::string why;
    CHECK(w.kismet()->initialize({"Boat_Deck_Spt"}, &why));
    std::vector<Object*> actions;
    std::vector<SceneBinding> rows;  // as the cook writes them
    for (auto* o : w.linker().objects()) {
        if (!o || !o->package || o->package->name() != "Boat_Deck_Spt" || o->export_index < 6675 || o->export_index > 6677) continue;
        actions.push_back(o);
        auto *factory = w.get_object(o, "Factory"), *place = me_factory_place(o);
        CHECK(factory && place && me_made_class(factory));
        if (!factory || !place) return;
        SceneBinding b;
        b.actor = SceneBinding::any_actor;
        b.component = w.get_object(factory, "StaticMesh")->path();
        b.level = place->outer->path();
        for (int k = 0; k < 4; ++k) b.baked_actor[5 * k] = 1.f;
        b.baked_actor[12] = 100.f;
        if (std::none_of(rows.begin(), rows.end(), [&](const SceneBinding& r) { return r.component == b.component; })) rows.push_back(b);
    }
    CHECK_EQ(actions.size(), size_t(3));
    StreamingState stream;  // the persistent level has no row there
    stream.loaded(stream.add_level("Boat_Deck_Spt", ""), true);
    SceneBindingPlan plan(rows);
    const auto* kind = w.linker().find_class("Engine.KActorSpawnable");
    int shown = 0, wrong = 0, ticks = 0;
    const auto look = [&](const std::vector<SceneBindingState>& states) {
        std::vector<Vec3> drawn;
        for (size_t i = 0; i < rows.size(); ++i)
            for (uint32_t k = 0; k < states[i].count; ++k) {
                const auto& s = states[states[i].first + k];
                float at[16];
                scene_matrix_multiply(s.delta, rows[i].baked_actor, at);
                if (s.visible) drawn.push_back({at[12], at[13], at[14]});
            }
        size_t cursor = 0;
        int lost = 0;
        while (auto* a = w.next_actor_of_class(kind, &cursor)) {
            if (!w.is_live(a) || w.get_bool(a, "bHidden")) continue;
            const Vec3 p = w.get_vec(a, "Location");
            const auto it = std::find_if(drawn.begin(), drawn.end(), [&](const Vec3& d) { return std::hypot(d.x - p.x, d.y - p.y, d.z - p.z) < .1f; });
            if (it == drawn.end()) ++lost;
            else drawn.erase(it), ++shown;
        }
        wrong += lost || !drawn.empty();
    };
    for (auto* action : actions) CHECK(w.kismet()->activate_input(action, 0));
    for (; ticks < 6 * 30 + 15; ++ticks) {
        w.kismet()->tick(kTick);
        game.bodies.step(w, kTick);
        look(plan.sync(w, &stream));
        look(sync_scene_bindings(rows, w, &stream));
    }
    size_t left = 0;
    for (const auto& s : plan.sync(w, &stream)) left += s.visible && !s.count;
    std::printf("    %zu meshes, drawn %d times in %d ticks, %d wrong, %zu left\n", rows.size(), shown, ticks, wrong, left);
    CHECK(shown > 600);  // three pieces for five seconds, looked at twice
    CHECK_EQ(wrong, 0);
    CHECK_EQ(left, size_t(0));
}

// 0x00ee1a00: a StaticMeshActor is bStatic, so the one action of the levels that asks for it in play (chapter 4) gets nothing on the PC either.
TEST(me_loose_prop_a_still_mesh_is_not_made_in_play) {
    if (!has("Subway_Train_Spt")) return;
    Loose game("Subway_Train_Spt");
    auto& w = game.w;
    std::string why;
    CHECK(w.kismet()->initialize({"Subway_Train_Spt"}, &why));
    Object* action = nullptr;
    for (auto* o : w.linker().objects())
        if (o && o->package && o->package->name() == "Subway_Train_Spt" && o->export_index + 1 == 6261) action = o;
    auto* factory = action ? w.get_object(action, "Factory") : nullptr;
    CHECK(factory && factory->cls->path() == "Engine.ActorFactoryStaticMesh");
    if (!factory) return;
    const auto still = [&] {
        size_t cursor = 0, n = 0;
        while (w.next_actor_of_class(w.linker().find_class("Engine.StaticMeshActor"), &cursor)) ++n;
        return n;
    };
    const size_t before = still();
    CHECK(w.kismet()->activate_input(action, 0));
    for (int i = 0; i < 30; ++i) w.kismet()->tick(kTick);
    CHECK_EQ(still(), before);
    Object* made = action;
    CHECK(me_factory_create(*game.map.rt.vm, factory, {}, {}, made) && !made);  // known, and refused
}

// A blast of the level (0x00d4a100) asks the collision tree, not a list of classes: a thrown grenade flies away as well.
TEST(me_loose_prop_a_blast_of_the_level_reaches_a_grenade) {
    if (!has("Escape_Intro_Spt")) return;
    Loose game("Escape_Intro_Spt");
    auto& w = game.w;
    auto* blast = game.placed("Escape_Intro_Spt", "RB_RadialImpulseActor_0");
    auto* kind = w.linker().find_class("TdGame.TdProj_FlashbangGrenade");
    auto* source = blast ? w.get_object(blast, "ImpulseComponent") : nullptr;
    CHECK(source && kind);
    if (!source || !kind) return;
    const Vec3 origin = w.get_vec(blast, "Location");
    const auto speed_after = [&](bool in_tree, float away) {
        std::string why;
        auto* grenade = w.spawn(kind, nullptr, Name{}, {origin.x + away, origin.y, origin.z}, {}, nullptr, &why);
        CHECK(grenade != nullptr);
        if (!grenade) { std::printf("    %s\n", why.c_str()); return -1.f; }
        const Vec3 way{1, 0, 0};
        w.set_float(grenade, "Speed", 0);
        game.call(grenade, "Init", [&](const std::string& name, uint8_t* to) { if (name == "Direction") std::memcpy(to, &way, sizeof way); });
        auto* part = game.bodies.part(grenade);
        CHECK(part != nullptr);
        if (!part) return -1.f;
        auto* body = game.bodies.find(part);
        body->velocity = {};
        w.set_bool(part, "CollideActors", in_tree);
        game.call(source, "FireImpulse", [&](const std::string& name, uint8_t* to) { if (name == "Origin") std::memcpy(to, &origin, sizeof origin); });
        const float speed = game.speed(part);
        w.destroy(grenade);
        return speed;
    };
    const float much = w.get_float(source, "ImpulseStrength"), wide = w.get_float(source, "ImpulseRadius");
    CHECK(w.get_bool(source, "bVelChange"));
    const float near = speed_after(true, 100), far = speed_after(true, wide + 50), outside = speed_after(false, 100);
    std::printf("    %.3f metres a second from %.0f units, beyond the radius %.3f, out of the tree %.3f\n", double(near), double(much), double(far), double(outside));
    CHECK_NEAR(near, much / 50, .01f);
    CHECK_EQ(far, 0.f);
    CHECK_EQ(outside, 0.f);
}

// The rat of the factory is in the picture: the cook knows it by the factory, the game by its mesh.
TEST(me_loose_prop_what_a_factory_makes_is_drawn) {
    const char *data = std::getenv("ME_CAMPAIGN_DATA_ROOT"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table || !std::filesystem::exists(std::string(stage) + "/sp02/characters/cast.list")) {
        amrtest::skip("needs ME_CAMPAIGN_DATA_ROOT, ME_STORY_STAGE with the characters of SP02 and ME_STORY_TABLE");
        return;
    }
    const LooseNewWay way;
    std::ifstream input(table);
    campaign::add_chapters(input);
    Sp01VitaSession session;
    Sp01VitaOptions opt;
    opt.chapter = "SP02";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = std::string(stage) + "/sp02";
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) || !session.resume_checkpoint("Gate_3", why)) {
        std::printf("    %s\n", why.c_str());
        CHECK(false);
        return;
    }
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    const auto play = [&](int ticks) {
        PadSample pad{};
        pad.dt = kTick;
        for (int i = 0; i < ticks; ++i) CHECK(session.tick_pad(pad));
    };
    play(60);
    Object* op = nullptr;
    const auto* kind = w.linker().find_class("Engine.ActorFactoryPhysicsAsset");
    for (auto* o : w.linker().objects())
        if (o && o->props && o->cls && o->cls->path() == "Engine.SeqAct_ActorFactory")
            if (auto* f = w.get_object(o, "Factory"); f && f->is_a(kind)) op = o;
    CHECK(op != nullptr);
    if (!op) return;
    // She stands on the ledge where it falls and looks at it.
    auto* pawn = w.get_object(pc, "Pawn");
    const Vec3 stand{2240, -21150, -5370};
    const Rot3 look{-2000, -13000, 0};
    CHECK(session.load_characters(why));
    CHECK(w.kismet()->activate_input(op, 0));
    Object* rat = nullptr;
    int drawn = 0, vertices = 0;
    auto& cast = session.characters();
    for (int i = 0; i < 90; ++i) {
        w.set_vec(pawn, "Location", stand);
        w.set_vec(pawn, "Velocity", {});
        w.set_rot(pc, "Rotation", look);
        play(1);
        const auto* assets = w.linker().find_class("Engine.KAsset");
        size_t cursor = 0;
        while (auto* a = w.next_actor_of_class(assets, &cursor))
            if (a->export_index < 0) rat = a;
        if (!rat) continue;
        CHECK(session.capture_characters(why));
        for (size_t row = Sp01VitaCharacters::kFirstProp; row < Sp01VitaCharacters::kMaxDraws; ++row)
            if (cast.prop_component(row) == w.get_object(rat, "SkeletalMeshComponent")) {
                ++drawn;
                const auto& mesh = cast.npcs[size_t(cast.draw_mesh(row))];
                vertices = std::max(vertices, int(mesh.vertices.size()));
            }
    }
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    std::printf("    made %d, drawn on %d ticks with %d vertices\n", rat != nullptr, drawn, vertices);
    CHECK(rat != nullptr);
    CHECK(drawn > 30);
    for (const auto& line : cast.undrawn()) CHECK(line.find("SK_Rat") == std::string::npos);
}

// A field of the level over a box: the force is in newtons and the speed in metres a second, as the PC hands them over (0x00d45220).
TEST(me_force_field_pushes_a_loose_body) {
    if (!has("Cranes_Plaza_Spt")) return;
    Loose game("Cranes_Plaza_Spt");
    auto& w = game.w;
    auto& fields = game.state.force_fields;
    Object *funnel = nullptr, *ball = nullptr, *prop = nullptr, *part = nullptr;
    for (const auto& [kind, found] : {std::pair<const char*, Object**>{"Engine.RB_CylindricalForceActor", &funnel}, {"Engine.RB_RadialForceActor", &ball}}) {
        size_t next = 0;
        while (auto* one = w.next_actor_of_class(w.linker().find_class(kind), &next)) {
            w.set_bool(one, "bForceActive", false);
            if (!w.get_bool(one, "bPhysXMutatable")) *found = one;
        }
    }
    size_t cursor = 0;
    while (auto* one = w.next_actor_of_class(w.linker().find_class("Engine.KActor"), &cursor)) {
        part = game.part(one);
        if (w.get_byte(one, "Physics") == 10 && !w.get_bool(one, "bWakeOnLevelStart") && w.get_bool(one, "bCollideActors") && w.get_bool(part, "CollideActors")) {
            prop = one;
            break;
        }
    }
    CHECK(funnel && ball && prop);
    if (!funnel || !ball || !prop) return;
    const auto place = [&](Object* field) {
        w.set_vec(field, "Location", w.get_vec(prop, "Location"));
        w.set_rot(field, "Rotation", {});
        w.set_bool(field, "bForceApplyToRigidBodies", true);
        w.set_float(field, "ForceRadius", 1000);
    };
    place(funnel);
    for (const auto* zero : {"RadialStrength", "RotationalStrength", "HeightOffset"}) w.set_float(funnel, zero, 0);
    w.set_float(funnel, "LiftStrength", 15);
    w.set_float(funnel, "LiftFalloffHeight", 1);
    for (const auto* size : {"ForceTopRadius", "ForceHeight"}) w.set_float(funnel, size, 1000);
    const auto tick = [&] {
        fields.tick(w);
        game.bodies.drive(w, fields.active());
        game.bodies.step(w, kTick);
    };
    tick();
    CHECK_EQ(fields.active().size(), size_t(0));
    CHECK_EQ(game.bodies.size(), size_t(0));

    // A prop that says no to fields stays asleep. Without the flag the first tick wakes it.
    w.set_bool(funnel, "bForceActive", true);
    w.set_bool(part, "bIgnoreForceField", true);
    tick();
    CHECK_EQ(fields.active().size(), size_t(1));
    auto* body = game.bodies.find(part);
    CHECK(!body || body->asleep);
    w.set_bool(part, "bIgnoreForceField", false);
    tick();
    body = game.bodies.find(part);
    CHECK(body && !body->asleep);
    if (!body) return;
    const float fall = actor_gravity_z(w, prop) / 50.f, lift = 15.f / body->mass;
    std::printf("    lift %.3f m/s2, gravity %.3f, speed after a tick %.4f\n", lift, fall, body->velocity.z);
    CHECK_NEAR(body->velocity.z, (lift + fall) * kTick, .01f * std::fabs(lift + fall) * kTick);

    // Off again, and then on for other bodies than this one: only gravity is left.
    w.set_bool(funnel, "bForceActive", false);
    float before = body->velocity.z;
    tick();
    CHECK_NEAR(body->velocity.z - before, fall * kTick, .02f * std::fabs(fall) * kTick);
    w.set_bool(funnel, "bForceActive", true);
    auto* channels = funnel->props + w.prop_of(funnel, "CollideWithChannels")->offset;
    uint32_t all = 0;
    const uint32_t none = 0;
    std::memcpy(&all, channels, sizeof all);
    std::memcpy(channels, &none, sizeof none);
    before = body->velocity.z;
    tick();
    CHECK_NEAR(body->velocity.z - before, fall * kTick, .02f * std::fabs(fall) * kTick);
    std::memcpy(channels, &all, sizeof all);

    // A funnel that holds what leaves its axis slower than 100. The body does 3 m/s, which is 150 world units.
    w.set_bool(funnel, "bForceApplyToProjectiles", false);
    w.set_float(funnel, "LiftStrength", 0);
    w.set_float(funnel, "RadialStrength", -30);
    w.set_float(funnel, "EscapeVelocity", 100);
    body->velocity = {3, 0, 0};
    const Vec3 middle{body->position.x * 50 - 500, body->position.y * 50, body->position.z * 50};
    w.set_vec(funnel, "Location", middle);
    tick();
    std::printf("    held back: %.4f of 3 m/s\n", body->velocity.x);
    CHECK_NEAR(body->velocity.x, 3 - 15.f / body->mass * kTick, .1f * kTick * 15.f / body->mass);
    w.set_bool(funnel, "bForceActive", false);

    // The round field turns a body as well, and has a flag of its own.
    place(ball);
    w.set_vec(ball, "Location", {body->position.x * 50, body->position.y * 50, body->position.z * 50});
    w.set_byte(ball, "RadialForceMode", 0);
    w.set_float(ball, "ForceStrength", 0);
    w.set_float(ball, "SwirlStrength", 0);
    w.set_float(ball, "SpinTorque", 5);
    std::memcpy(ball->props + w.prop_of(ball, "CollideWithChannels")->offset, &all, sizeof all);
    w.set_bool(ball, "bForceActive", true);
    body->angular = {};
    w.set_bool(part, "bIgnoreRadialForce", true);
    tick();
    CHECK_EQ(body->angular.z, 0.f);
    w.set_bool(part, "bIgnoreRadialForce", false);
    const Vec3 turns = body->turn({0, 0, 5});
    tick();
    std::printf("    spin after a tick %.4f\n", body->angular.z);
    CHECK(turns.z > 0);
    CHECK_NEAR(body->angular.z, turns.z / body->mass * kTick, .05f * turns.z / body->mass * kTick);
}

// The one blast of the boss room of chapter 2: it is there for one tick, for the particles only, and is weaker away from its middle.
TEST(me_force_field_of_the_impulse_kind_lives_one_tick) {
    if (!has("Stormdrain_boss_Spt")) return;
    Loose game("Stormdrain_boss_Spt");
    auto& w = game.w;
    auto& fields = game.state.force_fields;
    Object* blast = nullptr;
    size_t next = 0;
    while (auto* one = w.next_actor_of_class(w.linker().find_class("Engine.RB_RadialForceActor"), &next))
        if (w.get_byte(one, "RadialForceMode") == 1) blast = one;
    CHECK(blast != nullptr);
    if (!blast) return;
    w.set_bool(blast, "bForceActive", true);
    fields.tick(w);
    size_t found = 0;
    for (const auto& f : fields.active()) {
        if (f.actor != blast) continue;
        ++found;
        CHECK(f.round && f.particles && !f.bodies);
        Vec3 push;
        const Vec3 at = w.get_vec(blast, "Location");
        const float radius = w.get_float(blast, "ForceRadius"), strength = w.get_float(blast, "ForceStrength");
        CHECK(f.push({at.x + radius * .25f, at.y, at.z}, {}, &push));
        CHECK_NEAR(push.x, .75f * strength, .001f * strength);
        CHECK(!f.push({at.x + radius * 1.01f, at.y, at.z}, {}, &push));
        CHECK_EQ(push.x, 0.f);
    }
    CHECK_EQ(found, size_t(1));
    CHECK(!w.get_bool(blast, "bForceActive"));
    fields.tick(w);
    for (const auto& f : fields.active()) CHECK(f.actor != blast);
    // Nobody asks a field whose actor is gone. The others stay until the next tick.
    w.set_bool(blast, "bForceActive", true);
    fields.tick(w);
    const auto all = fields.active().size();
    for (const char* flag : {"bNoDelete", "bStatic"}) w.set_bool(blast, flag, false);
    CHECK(w.destroy(blast));
    CHECK_EQ(fields.active().size(), all - 1);
    for (const auto& f : fields.active()) CHECK(f.actor != blast);
}

TEST(me_force_field_without_a_size_gives_a_number) {
    MeRoundField field;
    field.origin = {1, 2, 3};
    field.strength = 100;
    field.linear = true;
    Vec3 push{9, 9, 9};
    me_field_push(field, field.origin, {}, &push);
    CHECK_EQ(push.x, 0.f);
    CHECK_EQ(push.y, 0.f);
    CHECK_EQ(push.z, 0.f);
}

// A checkpoint puts the clock back, and a prop that was hit after that moment is heard again at once.
TEST(me_loose_prop_is_heard_after_the_clock_went_back) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    auto* door = game.placed("Escape_Off", "KActor_4");
    CHECK(door != nullptr);
    if (!door) return;
    game.call(door, "PostBeginPlay");  // gives it its sounds
    CHECK(w.get_object(door, "ImpactSoundComponent") && w.get_object(door, "ImpactSoundComponent2"));
    w.set_float(door, "LastImpactTime", 500);
    w.restore_checkpoint_clock(0, 100);
    CHECK_EQ(w.get_float(door, "LastImpactTime"), 100.f);
    w.restore_checkpoint_clock(0, 110);
    CHECK(game.bodies.first_sound);
    me_prop_heard(w, door, {5000, 0}, w.get_vec(door, "Location"), {0, 0, 1}, true);
    CHECK_EQ(w.get_float(door, "LastImpactTime"), float(w.time()));
    CHECK(!game.bodies.first_sound);
}

// The script of a prop makes the parts for its sound and its dust from the material that GetKActorPhysMaterial answers. The loose
// door of the office is the one prop of the game that lives with PhysX off and has such a material.
TEST(me_loose_prop_with_a_material_gets_its_sound_and_dust) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    int with = 0, without = 0;
    size_t next = 0;
    while (auto* prop = w.next_actor_of_class(w.linker().find_class("Engine.KActor"), &next)) {
        auto* material = me_prop_material(w, prop);
        auto *sound = material ? w.get_object(material, "ImpactSound") : nullptr, *dust = material ? w.get_object(material, "ImpactEffect") : nullptr;
        game.call(prop, "PostBeginPlay");
        auto *plays = w.get_object(prop, "ImpactSoundComponent"), *shows = w.get_object(prop, "ImpactEffectComponent");
        CHECK_EQ(plays != nullptr, sound != nullptr);
        CHECK_EQ(shows != nullptr, dust != nullptr);
        if (plays) CHECK(w.get_object(plays, "SoundCue") == sound);
        if (shows) CHECK(w.get_object(shows, "Template") == dust);
        if (sound) std::printf("    %s: %s, %s\n", prop->path().c_str(), sound->path().c_str(), dust ? dust->path().c_str() : "no dust");
        ++(sound ? with : without);
    }
    std::printf("    %d with a sound, %d without\n", with, without);
    CHECK(with > 0);
}

// With PhysX off the script of the game shuts the actors of the group PhysXOnly down when their level begins. It never reaches a
// static mesh or a light, which stay as they are, also on the PC. Those of the group PhysXRemove stay too. A field that was
// shut down while it was on pushes until the world is five seconds old, and then its tick is skipped.
TEST(me_actors_that_need_physx_are_shut_down) {
    const char* more = std::getenv("ME_PHYSX_LEVELS");
    std::istringstream levels(more ? more : "Cranes_Plaza_Spt,Edge_Pt1-Pt2_Slc,Subway_Stat");
    int shut = 0, stay = 0, still = 0, pushing = 0;
    for (std::string level; std::getline(levels, level, ',');) {
        if (!has(level.c_str())) return;
        Loose game(level);
        auto& w = game.w;
        w.set_object(w.world_info(), "Game", w.new_subobject(w.linker().find_class("TdGame.TdSPStoryGame"), w.world_info()->outer, nullptr, {}));
        std::vector<std::pair<Object*, bool>> marked;  // and whether it was hidden
        for (auto* a : w.actors())
            if (a && a->props && w.get_bool(a, "bPhysXMutatable")) marked.emplace_back(a, w.get_bool(a, "bHidden"));
        CHECK(!marked.empty());
        std::string first;
        w.begin_play();
        for (const auto& [a, hidden] : marked) {
            const auto group = NameTable::lower(names().str(w.get_name(a, "Group")));
            const bool fixed = w.get_bool(a, "bStatic");
            CHECK(w.is_live(a));
            if (group == "physxonly" && (!fixed || w.get_bool(a, "bRouteBeginPlayEvenIfStatic"))) {
                ++shut;
                CHECK(w.get_bool(a, "bHidden"));
                CHECK(!w.get_bool(a, "bCollideActors"));
                if (!fixed) CHECK(w.get_bool(a, "bStasis") && w.get_byte(a, "Physics") == 0);
                if (!w.get_bool(a, "bHidden") || w.get_bool(a, "bCollideActors")) std::printf("    not shut down: %s\n", a->path().c_str());
            } else {
                ++(group == "physxonly" ? still : stay);
                CHECK_EQ(w.get_bool(a, "bHidden"), hidden);
                CHECK(!w.get_bool(a, "bStasis"));
            }
        }
        auto& fields = game.state.force_fields;
        const auto shut_fields = [&] {
            fields.tick(w);
            return std::count_if(fields.active().begin(), fields.active().end(), [&](const auto& f) { return w.get_bool(f.actor, "bStasis"); });
        };
        for (const auto& [a, hidden] : marked)
            if (w.prop_of(a, "bForceActive") && w.get_bool(a, "bStasis")) w.set_bool(a, "bForceActive", true);
        pushing += int(shut_fields());
        while (w.time() <= 5.01) w.tick(.1f);
        CHECK_EQ(shut_fields(), 0);
    }
    std::printf("    %d shut down, %d of the group that nothing reaches, %d of the other group, %d fields still on at the start\n", shut, still, stay, pushing);
    CHECK(shut > 0 && still > 0 && stay > 0 && pushing > 0);
}

// Two shapes that touch: where, which way, how deep. The answers are known by hand.
TEST(me_body_pairs_find_where_two_shapes_touch) {
    MeShapeContact c[kMeShapeContacts];
    const MeBodyShape low{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, .5f}, 0};
    MeBodyShape high{{.5f, 0, .9f}, {1, 0, 0}, {0, 1, 0}, {0, 0, .5f}, 0};
    CHECK_EQ(me_shape_contacts(high, low, c), 4);
    for (int i = 0; i < 4; ++i) {
        CHECK_NEAR(c[i].normal.z, 1.f, 1e-6f);
        CHECK_NEAR(c[i].depth, .1f, 1e-5f);
        CHECK_NEAR(c[i].at.z, .45f, 1e-5f);
        CHECK(c[i].at.x > -.51f && c[i].at.x < 1.01f);
    }
    CHECK_EQ(me_shape_contacts(low, high, c), 4);
    CHECK_NEAR(c[0].normal.z, -1.f, 1e-6f);
    high.center.z = 1.01f;
    CHECK_EQ(me_shape_contacts(high, low, c), 0);
    // An edge across an edge: two bars, turned a quarter and standing on their edges.
    const float r = std::sqrt(.5f) * .1f;
    const MeBodyShape bar{{0, 0, 0}, {1, 0, 0}, {0, r, r}, {0, -r, r}, 0}, across{{0, 0, .27f}, {0, 1, 0}, {r, 0, r}, {-r, 0, r}, 0};
    CHECK_EQ(me_shape_contacts(across, bar, c), 1);
    CHECK_NEAR(c[0].normal.z, 1.f, 1e-5f);
    CHECK_NEAR(c[0].depth, 4 * r - .27f, 1e-5f);
    CHECK_NEAR(c[0].at.x, 0.f, 1e-5f);
    // A ball beside a box, over a box, and two balls.
    const MeBodyShape ball{{1.2f, 0, 0}, {}, {}, {}, .25f};
    CHECK_EQ(me_shape_contacts(ball, low, c), 1);
    CHECK_NEAR(c[0].normal.x, 1.f, 1e-6f);
    CHECK_NEAR(c[0].depth, .05f, 1e-5f);
    CHECK_EQ(me_shape_contacts(low, ball, c), 1);
    CHECK_NEAR(c[0].normal.x, -1.f, 1e-6f);
    CHECK_EQ(me_shape_contacts(ball, MeBodyShape{{1.6f, 0, 0}, {}, {}, {}, .25f}, c), 1);
    CHECK_NEAR(c[0].normal.x, -1.f, 1e-6f);
    CHECK_NEAR(c[0].depth, .1f, 1e-5f);
    // A capsule that lies on a box touches with its middle and both ends.
    CHECK_EQ(me_shape_contacts(MeBodyShape{{0, 0, .7f}, {}, {}, {.5f, 0, 0}, .25f}, low, c), 3);
    for (int i = 0; i < 3; ++i) CHECK_NEAR(c[i].depth, .05f, 1e-5f);
}

// The pile of the storm drain, recorded on the PC without PhysX hardware (ME_PILE_PC): six blocks, a board and a pole that overlap
// when they wake, on a pole that a track moves. Three blocks are thrown up, the rest settles.
TEST(me_body_pairs_the_pile_jumps_as_on_the_pc) {
    const char* recorded = std::getenv("ME_PILE_PC");
    if (!recorded) return amrtest::skip("requires ME_PILE_PC");
    if (!has("Stormdrain_boss_Spt") || !has("Stormdrain_boss")) return;
    struct Row { Vec3 at, speed; bool awake; };
    std::vector<std::vector<Row>> pc(8);
    std::ifstream file(recorded);
    std::string line;
    std::getline(file, line);
    while (std::getline(file, line)) {
        int since = 0, frame = 0, who = -1, rot[3], physics = 0, awake = 0;
        float time = 0;
        char mesh[64];
        Row row{};
        Vec3 spin{};
        if (std::sscanf(line.c_str(), "%d\t%d\t%f\tKActor_%d\t%63s\t%f\t%f\t%f\t%d\t%d\t%d\t%f\t%f\t%f\t%f\t%f\t%f\t%d\t%d", &since, &frame, &time, &who, mesh, &row.at.x, &row.at.y, &row.at.z,
                        &rot[0], &rot[1], &rot[2], &row.speed.x, &row.speed.y, &row.speed.z, &spin.x, &spin.y, &spin.z, &physics, &awake) != 19 || who < 0 || who > 7 || since < 0) continue;
        row.awake = awake;
        pc[size_t(who)].push_back(row);
    }
    CHECK(pc[7].size() > 100);
    const std::vector<std::string> levels{"Stormdrain_boss_Spt", "Stormdrain_boss", "Stormdrain_boss_art", "Stormdrain_boss_Bac", "Stormdrain_boss_Slc", "Stormdrain_boss_Slc_spt"};
    std::string all, why;
    for (const auto& level : levels) all += (all.empty() ? "" : ",") + level;
    Loose game(all.c_str());
    auto& w = game.w;
    instance_me_meshes(w);
    CHECK(w.kismet()->initialize({"Stormdrain_boss_Spt"}, &why));
    CHECK(game.ground.geometry.build(w.linker(), levels, &why));
    std::vector<Object*> pile;
    std::vector<Vec3> start;
    std::vector<float> top(8, -1e9f), pc_top(8, -1e9f);
    for (int i = 0; i < 8; ++i) {
        auto* o = game.placed("Stormdrain_boss_Spt", ("KActor_" + std::to_string(i)).c_str());
        CHECK(o != nullptr);
        if (!o) return;
        pile.push_back(o);
        start.push_back(w.get_vec(o, "Location"));
    }
    // SetPhysics of the level wakes them (0x00efa9e0).
    Object* action = nullptr;
    for (auto* o : w.linker().objects())
        if (o && o->package && o->package->name() == "Stormdrain_boss_Spt" && o->export_index + 1 == 5872) action = o;
    CHECK(action && w.kismet()->activate_input(action, 0));
    for (int i = 0; i < 3; ++i) w.kismet()->tick(kTick);
    CHECK_EQ(game.bodies.awake(), size_t(7));  // the long pole is not in the action: what touches it wakes it
    MeRigidBodies::log = [](const char* line) { std::printf("      %s\n", line); };
    size_t rays = 0, tests = 0, most = 0, most_tests = 0;
    int ticks = 0;
    for (; ticks < 200; ++ticks) {
        game.bodies.step(w, kTick);
        rays += game.bodies.rays();
        tests += game.bodies.pair_tests();
        most = std::max(most, game.bodies.rays());
        most_tests = std::max(most_tests, game.bodies.pair_tests());
        for (size_t i = 0; i < 8; ++i) {
            const Vec3 now = w.get_vec(pile[i], "Location");
            top[i] = std::max(top[i], now.z);
            if (size_t(ticks) < pc[i].size()) pc_top[i] = std::max(pc_top[i], pc[i][size_t(ticks)].at.z);
            if (!ticks) {  // what each one does when the overlaps are pushed apart
                const Vec3 then = pc[i][0].at, d{now.x - then.x, now.y - then.y, now.z - then.z};
                std::printf("      %zu: first tick ours %.1f speed %.0f, PC %.1f speed %.0f\n", i, double(now.z), double(w.get_vec(pile[i], "Velocity").z), double(then.z), double(pc[i][0].speed.z));
                CHECK(d.x * d.x + d.y * d.y + d.z * d.z < 4 * 4);
            }
        }
        if (!game.bodies.awake()) break;
    }
    int off = 0, pc_off = 0;
    for (size_t i = 0; i < 8; ++i) {
        const Vec3 now = w.get_vec(pile[i], "Location");
        const Vec3 then = pc[i][std::min(pc[i].size() - 1, size_t(ticks))].at;
        off += now.z < start[i].z - 100;
        pc_off += then.z < start[i].z - 100;
        std::printf("      %zu: ours top %.0f end %.0f %.0f %.0f | PC top %.0f end %.0f %.0f %.0f\n", i, double(top[i]), double(now.x), double(now.y), double(now.z), double(pc_top[i]), double(then.x), double(then.y), double(then.z));
    }
    std::printf("    %d ticks, awake %zu, rays %zu (most %zu), tests of shapes %zu (most %zu), off the roof %d, PC %d\n", ticks, game.bodies.awake(), rays, most, tests, most_tests, off, pc_off);
    MeRigidBodies::log = nullptr;
    // The three that lie on the pole of the track jump, the other three and the two long ones do not, and nobody falls off.
    for (size_t i = 0; i < 8; ++i) {
        const bool jumps = i == 4 || i == 5 || i == 7;
        CHECK_EQ(pc_top[i] > start[i].z + 10, jumps);
        CHECK_EQ(top[i] > start[i].z + 10, jumps);
    }
    CHECK_EQ(off, 0);
    CHECK_EQ(pc_off, 0);
    CHECK_EQ(game.bodies.awake(), size_t(0));
}

// 0x00d46230. The PC moves the body of an actor that a track moves, and what lies in its way wakes and is pushed. A swing pole
// of the storm drain is laid beside a sleeping block and goes 90 units towards it, or away.
TEST(me_loose_prop_a_mover_pushes_it) {
    if (!has("Stormdrain_boss_Spt")) return;
    const auto played = [](float way, bool told, size_t* most, float* speed) {
        Loose game("Stormdrain_boss_Spt");
        auto& w = game.w;
        instance_me_meshes(w);
        for (int i = 0; i < 8; ++i)  // only one block
            if (auto* o = game.placed("Stormdrain_boss_Spt", ("KActor_" + std::to_string(i)).c_str())) w.set_byte(o, "Physics", i == 6 ? 10 : 0);
        auto *block = game.placed("Stormdrain_boss_Spt", "KActor_6"), *pole = game.placed("Stormdrain_boss_Spt", "InterpActor_0");
        CHECK(block && pole);
        if (!block || !pole) return 0.f;
        const Vec3 high = w.get_vec(block, "Location");
        game.floor({high.x, high.y, high.z - 20});
        game.call(game.part(block), "WakeRigidBody");
        for (int i = 0; i < 600 && game.bodies.awake(); ++i) game.bodies.step(w, kTick);
        CHECK_EQ(game.bodies.awake(), size_t(0));
        const auto* body = game.bodies.find(game.part(block));
        CHECK(body != nullptr);
        if (!body) return 0.f;
        // The block is 26 by 50, turned by 18 degrees, and the pole 12 wide. The pole is longer than the block on both sides.
        const Vec3 middle{body->position.x * 50, body->position.y * 50, body->position.z * 50};
        Vec3 now{middle.x - 21.f - 6.f - 4.f, middle.y - 28.f, middle.z};
        w.set_vec(pole, "Location", now);
        *most = 0;
        for (int i = 0; i < 30; ++i) {
            const Vec3 was = now;
            now.x += way;
            w.set_vec(pole, "Location", now);
            if (told) game.bodies.moved(pole, was, w.get_rot(pole, "Rotation"));
            game.bodies.step(w, kTick);
            *most = std::max(*most, game.bodies.awake());
        }
        const float went = body->position.x * 50 - middle.x;
        *speed = body->velocity.x * 50;
        std::printf("    the pole goes %.0f a tick%s: the block goes %.1f, %zu awake, ends at a speed of %.1f\n", double(way), told ? "" : ", untold", double(went), *most, double(game.speed(game.part(block)) * 50));
        return went;
    };
    size_t awake[3]{};
    float speed[3]{};
    const float pushed = played(3, true, &awake[0], &speed[0]), left = played(-3, true, &awake[1], &speed[1]), untold = played(3, false, &awake[2], &speed[2]);
    CHECK_NEAR(speed[0], 3 / kTick, 2.f);  // as fast as the pole, not thrown and not left behind
    CHECK(pushed > 70 && pushed < 90);
    CHECK_EQ(awake[0], size_t(1));
    CHECK_EQ(left, 0.f);
    CHECK_EQ(awake[1], size_t(0));
    CHECK_EQ(untold, 0.f);
}

// The swing pole of the boss level is loose from the start, and its place is one of its ends: the other is 936 units away. A mover
// that passes there wakes it, and so does a thing that falls on it.
TEST(me_loose_prop_is_woken_at_its_far_end) {
    const char* level = "Stormdrain_boss_Spt";
    if (!has(level)) return;
    for (const char* by : {"a mover", "a mover above it", "a block"}) {
        const std::string what = by;
        Loose game(level);
        auto& w = game.w;
        instance_me_meshes(w);
        Object* pole = nullptr;
        for (int i = 0; i < 8; ++i)
            if (auto* o = game.placed(level, ("KActor_" + std::to_string(i)).c_str()); o && w.get_byte(o, "Physics") == 10) {
                CHECK(!pole);
                pole = o;
            }
        CHECK(pole != nullptr);
        if (!pole) return;
        auto* part = game.part(pole);
        const auto middle_of = [&](Object* actor) {
            const auto* body = game.bodies.of(w, game.part(actor));
            CHECK(body != nullptr);
            const Vec3 at = body ? body->position : Vec3{};
            game.bodies.remove(actor);
            return Vec3{at.x * 50, at.y * 50, at.z * 50};
        };
        const Vec3 place = w.get_vec(pole, "Location"), middle = middle_of(pole);
        const Vec3 half{middle.x - place.x, middle.y - place.y, middle.z - place.z};
        const float length = std::sqrt(half.x * half.x + half.y * half.y + half.z * half.z);
        CHECK(length > 400 && length < 500);
        if (!(length > 400)) return;
        const Vec3 out{half.x / length, half.y / length, half.z / length}, side{out.y, -out.x, 0};
        const auto beyond = [&](float along, float across, float up) {  // from the far end
            const float far = 2 * length + along;
            return Vec3{place.x + out.x * far + side.x * across, place.y + out.y * far + side.y * across, place.z + out.z * far + up};
        };
        size_t most = 0;
        const auto step = [&] {
            game.bodies.step(w, kTick);
            most = std::max(most, game.bodies.awake());
        };
        if (what == "a block") {
            auto* block = game.placed(level, "KActor_6");
            CHECK(block && block != pole);
            if (!block || block == pole) return;
            w.set_byte(block, "Physics", 10);
            const Vec3 stood = w.get_vec(block, "Location"), its = middle_of(block), to = beyond(-20, 0, 20);
            w.set_vec(block, "Location", {stood.x + to.x - its.x, stood.y + to.y - its.y, stood.z + to.z - its.z});
            game.call(game.part(block), "WakeRigidBody");
            CHECK_EQ(game.bodies.size(), size_t(1));
            step();
            CHECK_EQ(game.bodies.size(), size_t(2));  // the pole has its body before the block is there
            CHECK_EQ(most, size_t(1));
            for (int i = 0; i < 15; ++i) step();
            CHECK_EQ(most, size_t(2));
        } else {
            // Another pole, 922 long, in line with this one. The two overlap by some 60 units, and it goes across.
            auto* mover = game.placed(level, "InterpActor_0");
            CHECK(mover != nullptr);
            if (!mover) return;
            const Rot3 turn = w.get_rot(pole, "Rotation");
            w.set_rot(mover, "Rotation", turn);
            const float up = what == "a mover" ? 0.f : 200.f;
            Vec3 now = beyond(400, -60, up);
            w.set_vec(mover, "Location", now);
            for (int i = 1; i <= 20; ++i) {
                const Vec3 was = now;
                now = beyond(400, -60 + 6.f * float(i), up);
                w.set_vec(mover, "Location", now);
                game.bodies.moved(mover, was, turn);
                step();
            }
            CHECK_EQ(most, size_t(up == 0));
            CHECK_EQ(game.bodies.find(part) != nullptr, up == 0);
        }
        std::printf("    %s by %s: %zu awake at most, the end is %.0f from its place\n", pole->path().c_str(), by, most, double(2 * length));
    }
}

// 0x00d4dd80. A volume that lets every line through stops a loose thing when it has BlockRigidBody, and the channels of the two agree.
TEST(me_loose_prop_stops_at_a_volume) {
    int found = 0, clear = 0, fast = 0;
    for (const char* level : {"Escape_Off", "Subway_Ren", "Cranes_Plaza_Spt", "Edge_Pt2_Spt"}) {
        if (!has(level)) return;
        Loose game(level);
        auto& w = game.w;
        instance_me_meshes(w);
        std::string why;
        CHECK(game.ground.geometry.build_level(w.linker(), level, &why));
        // The smallest loose thing of the level.
        Object* prop = nullptr;
        float small = 1e9f;
        const auto *loose = w.linker().find_class("Engine.KActor"), *kind = w.linker().find_class("Engine.BlockingVolume");
        size_t cursor = 0;
        while (auto* o = w.next_actor_of_class(loose, &cursor)) {
            w.set_byte(o, "Physics", 10);
            // One without the flag goes through everything.
            const auto* body = game.part(o) && w.get_bool(game.part(o), "BlockRigidBody") ? game.bodies.of(w, game.part(o)) : nullptr;
            if (body && body->reach < small) { small = body->reach; prop = o; }
            game.bodies.remove(o);
        }
        if (!prop) continue;
        auto* part = game.part(prop);
        // A volume that lets lines through, and a free way of 150 units to a point of one of its sides.
        Object *volume = nullptr, *brush = nullptr;
        Vec3 start{}, end{}, side{}, face{};
        cursor = 0;
        int tried = 0, open = 0;
        while (auto* o = volume ? nullptr : w.next_actor_of_class(kind, &cursor)) {
            auto* component = w.get_object(o, "BrushComponent");
            const auto shape = actor_shape(w, o);
            if (o->cls != kind || !component || !shape.valid() || !w.get_bool(component, "BlockRigidBody") || w.get_bool(component, "BlockZeroExtent")) continue;
            ++tried;
            const Vec3 c = shape.location, h = shape.half_extent;
            for (const Vec3 to : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{0, 0, -1}, Vec3{0, 0, 1}})
                for (int k = 0; k < 81 && !volume; ++k) {
                    const float u = .2f * float(k % 9 - 4), v = .2f * float(k / 9 - 4), far = std::fabs(to.x) * h.x + std::fabs(to.y) * h.y + std::fabs(to.z) * h.z + 150;
                    const Vec3 off = to.x ? Vec3{0, u * h.y, v * h.z} : to.y ? Vec3{u * h.x, 0, v * h.z} : Vec3{u * h.x, v * h.y, 0};
                    const Vec3 a{c.x + off.x - to.x * far, c.y + off.y - to.y * far, c.z + off.z - to.z * far}, b{a.x + to.x * 190, a.y + to.y * 190, a.z + to.z * 190};
                    SweepHit body{}, line{};
                    if (!me_trace::body_ray(prop, part, a, b, body) || body.actor != o || body.time <= 0) continue;
                    ++open;
                    if (me_trace::world_ray(prop, a, b, 0x86, line)) continue;
                    volume = o; brush = component; start = a; end = b; side = to; face = body.location;
                }
        }
        std::printf("    %s: %d volumes let lines through, %d free points, the prop %s reaches %.0f\n", level, tried, open, prop->path().c_str(), double(small * 50));
        if (!volume) continue;
        ++found;
        SweepHit hit{};
        w.set_bool(brush, "BlockRigidBody", false);
        CHECK(!me_trace::body_ray(prop, part, start, end, hit) || hit.actor != volume);
        w.set_bool(brush, "BlockRigidBody", true);
        const auto channel = w.get_byte(brush, "RBChannel");
        w.set_byte(brush, "RBChannel", 15);
        CHECK(!me_trace::body_ray(prop, part, start, end, hit) || hit.actor != volume);
        w.set_byte(brush, "RBChannel", channel);
        CHECK(me_trace::body_ray(prop, part, start, end, hit));

        const auto along = [&](Vec3 v) { return (v.x - face.x) * side.x + (v.y - face.y) * side.y + (v.z - face.z) * side.z; };
        const auto thrown = [&](float speed) {
            w.set_vec(prop, "Location", start);
            w.set_vec(prop, "Velocity", {side.x * speed, side.y * speed, side.z * speed});
            game.call(part, "WakeRigidBody");
            float farthest = -1e9f;
            // It needs three ticks to get there. Later it can slide below a thin volume.
            for (int i = 0; i < 6 && game.bodies.find(part); ++i) {
                game.bodies.step(w, kTick);
                const Vec3 middle = game.bodies.find(part)->position;
                farthest = std::max(farthest, along({middle.x * 50, middle.y * 50, middle.z * 50}));
            }
            game.bodies.remove(prop);
            return farthest;
        };
        const float stopped = thrown(1500);
        // A small one goes 60 units in a step, more than its points look ahead.
        if (small * 50 < 25) {
            ++fast;
            const float end = thrown(3600);
            std::printf("    a fast one comes to %.0f\n", double(end));
            CHECK(end < 5);
        }
        w.set_bool(brush, "BlockRigidBody", false);
        const float passed = thrown(1500);
        std::printf("    %s side %.0f %.0f %.0f: thrown from 150 units the middle of the prop comes to %.0f, without the body of the volume to %.0f\n", volume->path().c_str(), double(side.x), double(side.y),
                    double(side.z), double(stopped), double(passed));
        CHECK(stopped < 5);
        // Where the level is near as well, that stops the prop before the volume can.
        clear += passed > stopped + 100;
    }
    CHECK(found > 0);
    CHECK(clear > 0);
    CHECK(fast > 0);
}

// The gate for the PC with PhysX does not open here, so the pieces of the glass sculpture stay hidden and asleep, as on a PC without it.
TEST(me_loose_prop_the_glass_of_the_mall_has_no_pieces) {
    if (!has("Mall_Mall_Lw")) return;
    Loose game("Mall_Mall_Lw");
    auto& w = game.w;
    instance_me_meshes(w);
    std::string why;
    CHECK(w.kismet()->initialize({"Mall_Mall_Lw"}, &why));
    Object* gate = nullptr;
    std::vector<Object*> pieces;
    for (auto* o : w.linker().objects()) {
        if (!o || !o->package || o->package->name() != "Mall_Mall_Lw") continue;
        const int number = o->export_index + 1;
        if (number == 4350) gate = o;
        if (number >= 1997 && number <= 2000) pieces.push_back(o);
    }
    CHECK(gate != nullptr && pieces.size() == 4);
    if (!gate) return;
    CHECK(!w.get_bool(gate, "bPhysXNotGate"));
    CHECK(w.kismet()->activate_input(gate, 0));
    for (int i = 0; i < 5; ++i) w.kismet()->tick(kTick);
    CHECK_EQ(game.bodies.awake(), size_t(0));
    for (auto* piece : pieces) CHECK(w.get_bool(piece, "bHidden"));
}
