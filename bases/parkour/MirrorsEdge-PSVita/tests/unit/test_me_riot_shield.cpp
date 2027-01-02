// The riot shield: the only mesh of the campaign whose triangles a shot tests, and it belongs to the policeman.
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include "core/actor_collision.h"
#include "core/anim.h"
#include "core/animtree.h"
#include "core/instance.h"
#include "core/kismet.h"
#include "core/me_training.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/particle_image.h"
#include "core/props.h"
#include "core/skelmesh.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"

using namespace amr;

// A square in two triangles across X, and one behind it: the first one on the way counts, from either side.
TEST(me_bone_triangles_give_the_first_one_on_the_way) {
    BoneTriangles bone;
    bone.points = {{0, -10, -10}, {0, 10, -10}, {0, 10, 10}, {0, -10, 10}, {5, -10, -10}, {5, 10, -10}, {5, 10, 10}};
    bone.triangles = {{{0, 1, 2}, 0}, {{0, 2, 3}, 1}, {{4, 5, 6}, 2}};
    bone.nodes = {{{0, -10, -10}, {5, 10, 10}, 0, 1, 2}, {{0, -10, -10}, {0, 10, 10}, 1, 2, 0}, {{5, -10, -10}, {5, 10, 10}, 1, 1, 2}};
    float time = 0;
    Vec3 normal;
    int material = -1;
    CHECK(bone.line_check({-20, 3, -3}, {20, 3, -3}, &time, &normal, &material));
    CHECK_EQ(material, 0);
    CHECK_NEAR(time, .5f, 1e-6);
    CHECK_NEAR(std::fabs(normal.x), 1.f, 1e-6);
    const float side = normal.x;
    CHECK(bone.line_check({-20, -3, 3}, {20, -3, 3}, &time, &normal, &material));
    CHECK_EQ(material, 1);
    CHECK(bone.line_check({20, 3, -3}, {-20, 3, -3}, &time, &normal, &material));
    CHECK_EQ(material, 2);
    CHECK_NEAR(time, .375f, 1e-6);
    CHECK_NEAR(normal.x, side, 1e-6);  // the order of the corners gives the side, not the way of the shot
    CHECK(!bone.line_check({-20, 11, 0}, {20, 11, 0}, &time, &normal, &material));
    CHECK(!bone.line_check({-20, 3, -3}, {-1, 3, -3}, &time, &normal, &material));
}

// ME_RIOT_PACKAGES names a folder with Core, Engine, GameFramework, Ts, Tp, TdGame, WP_RiotShield, CH_TKY_Cop_Riot and AT_Cop.
TEST(me_riot_shield_stops_a_shot_from_the_front) {
    const char* folder = std::getenv("ME_RIOT_PACKAGES");
    if (!folder) {
        amrtest::skip("ME_RIOT_PACKAGES unset");
        return;
    }
    Linker lk;
    std::string error;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "WP_RiotShield", "CH_TKY_Cop_Riot", "AT_Cop"}) {
        auto pkg = Package::load_file(std::string(folder) + "/" + name + ".upk", Package::Mode::kStream, &error);
        if (!pkg) throw std::runtime_error(name + (": " + error));
        lk.add_package(std::move(pkg));
    }
    InstanceStats instances;
    lk.link();
    instantiate_all(lk, &instances);
    Vm vm(lk);
    World w(lk, vm);
    vm.register_core_natives();
    vm.world = &w;
    register_kismet_natives(vm, w);
    w.register_natives();
    register_engine_actor_natives(vm, w);
    register_anim_natives(vm, w);
    register_me_gameplay_natives(vm);

    auto spawn = [&](const char* cls, Vec3 at) {
        auto* type = lk.find_class(cls);
        auto* actor = type ? w.spawn(type, nullptr, {}, at, {}, nullptr, &error) : nullptr;
        if (!actor) throw std::runtime_error(std::string("cannot spawn ") + cls + ": " + error);
        return actor;
    };
    auto* cop = spawn("TdGame.TdBotPawn", {0, 0, 0});
    auto* body = w.get_object(cop, "Mesh3p");
    auto* figure = lk.find("CH_TKY_Cop_Riot.SK_TKY_Cop_Riot");
    CHECK(body && figure);
    if (!body || !figure) return;
    w.set_object(body, "SkeletalMesh", figure);
    w.set_object(body, "PhysicsAsset", lk.find("CH_TKY_Cop_Riot.Male3p_Physics"));
    w.set_object(body, "AnimTreeTemplate", lk.find("AT_Cop.AT_Cop"));
    auto* shield = spawn("TdGame.TdInv_Shield", {0, 0, 0});
    w.set_object(shield, "Instigator", cop);
    w.event(shield, "Activate");
    auto* plate = w.get_object(shield, "Mesh3p");
    CHECK(plate != nullptr);
    if (!plate) return;
    // Every copy of the component keeps the name of its template. TdBotPawn.TakeDamage asks for it.
    CHECK(names().str(w.get_name(plate, "TemplateName")) == "RiotShield");
    CHECK(w.skeletal_attachment(plate).parent == body);

    CHECK(!w.get_bool(plate, "bEnableLineCheckWithBounds"));  // the bounds test of 0x00d50570 is not for this mesh
    auto* tree = animtree_runtime(w, plate);
    AnimTreeRuntime::BoneMatrices pose;
    CHECK(tree && tree->bone_matrices(pose, false, true));
    const auto* mesh = pose.mesh;
    CHECK(mesh && mesh->bone_triangles.size() == 1);
    if (!mesh || mesh->bone_triangles.size() != 1) return;
    const auto& bone = mesh->bone_triangles[0];
    CHECK_EQ(bone.nodes.size(), 579u);
    CHECK_EQ(bone.triangles.size(), 1086u);
    CHECK_EQ(bone.points.size(), 1174u);

    // Straight at the middle of a triangle of the shield, from both sides, and beside the shield.
    int index;
    Mat4 at;
    CHECK(tree->find_bone_index(names().make("Shield_Root"), &index) && pose.get(index, at));
    auto* player = spawn("TdGame.TdPlayerPawn", {5000, 0, 0});
    ActorLineTrace shot{player, ActorTraceTargets::Projectile, false, false, true, 0x228bf};
    shot.complex = true;
    size_t met = 0, tried = 0;
    for (size_t i = 0; i < bone.triangles.size(); i += 40) {
        const auto& t = bone.triangles[i];
        const Vec3 a = mat4_point(at, bone.points[t.v[0]]), b = mat4_point(at, bone.points[t.v[1]]), c = mat4_point(at, bone.points[t.v[2]]);
        const Vec3 middle{(a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3, (a.z + b.z + c.z) / 3};
        for (const float way : {-1.f, 1.f}) {
            const Vec3 far{way * at.m[8], way * at.m[9], way * at.m[10]};
            const Vec3 from{middle.x + far.x * 300, middle.y + far.y * 300, middle.z + far.z * 300};
            const Vec3 to{middle.x - far.x * 2, middle.y - far.y * 2, middle.z - far.z * 2};
            CollisionHit hit;
            ++tried;
            if (!actor_trace(w, player, from, to, {}, false, &hit, &shot)) continue;
            CHECK(hit.actor == cop);
            met += hit.component == plate && hit.bone_name == names().make("Shield_Root");
        }
    }
    std::fprintf(stderr, "    %zu of %zu shots meet the shield\n", met, tried);
    CHECK(met * 4 >= tried * 3);  // the rest meets an arm or the chest first
    // The same shots as damage of a person: the script asks for the name of the component that was hit.
    auto* person = spawn("TdGame.TdPlayerController", {5000, 0, 0});
    w.set_object(person, "Pawn", player);
    w.set_object(player, "Controller", person);
    const auto hurt = [&](const CollisionHit& hit) {
        const int32_t full = 100;
        auto* health = cop->props + w.prop_of(cop, "Health")->offset;
        std::memcpy(health, &full, sizeof full);
        const int32_t damage = 20;
        Object* type = lk.find_class("TdGame.TdDmgType_Bullet");
        CHECK(type && w.event_parms(cop, "TakeDamage", [&](Function* fn, uint8_t* args) {
            for (auto* p : fn->own_props) {
                const auto key = names().str(p->name);
                if (key == "Damage" || key == "DamageAmount") std::memcpy(args + p->offset, &damage, sizeof damage);
                if (key == "InstigatedBy" || key == "EventInstigator") std::memcpy(args + p->offset, &person, sizeof person);
                if (key == "DamageType") std::memcpy(args + p->offset, &type, sizeof type);
                if (key == "HitLocation") std::memcpy(args + p->offset, &hit.location, sizeof hit.location);
                if (key == "HitInfo") {
                    const auto* component = p->ref ? static_cast<Struct*>(p->ref)->find_prop(names().make("HitComponent")) : nullptr;
                    CHECK(component != nullptr);
                    if (component) std::memcpy(args + p->offset + component->offset, &hit.component, sizeof hit.component);
                }
            }
        }));
        int32_t left;
        std::memcpy(&left, health, sizeof left);
        return full - left;
    };
    CollisionHit on_shield, on_body;
    {
        const auto& t = bone.triangles[0];
        const Vec3 a = mat4_point(at, bone.points[t.v[0]]), way{at.m[8], at.m[9], at.m[10]};
        for (const float side : {-300.f, 300.f})
            if (!on_shield.component)
                actor_trace(w, player, {a.x + side * way.x, a.y + side * way.y, a.z + side * way.z}, a, {}, false, &on_shield, &shot);
    }
    for (int i = 0; i < 16 && on_body.component != body; ++i) {  // from the side that the shield leaves free
        const float turn = 3.14159265f * i / 8;
        on_body = {};
        actor_trace(w, player, {300 * std::cos(turn), 300 * std::sin(turn), 20}, {0, 0, 20}, {}, false, &on_body, &shot);
    }
    CHECK(on_shield.component == plate);
    CHECK(on_body.actor == cop && on_body.component == body);
    const int through_shield = hurt(on_shield), into_body = hurt(on_body);
    std::fprintf(stderr, "    20 of damage: the shield lets %d through, the body takes %d\n", through_shield, into_body);
    CHECK_EQ(through_shield, 0);
    CHECK(into_body > 0);

    // A shot that asks for no triangles finds no shield: it has no physics asset.
    shot.complex = false;
    CollisionHit simple;
    const Vec3 middle = mat4_point(at, bone.points[bone.triangles[0].v[0]]);
    actor_trace(w, player, {middle.x + 300 * at.m[8], middle.y + 300 * at.m[9], middle.z + 300 * at.m[10]}, middle, {}, false, &simple, &shot);
    CHECK(simple.component != plate);
}

// The same mesh from a closed package, as in play: the bytes that the package kept are there for one read.
TEST(me_riot_shield_keeps_its_triangles_in_a_closed_package) {
    const char* folder = std::getenv("ME_RIOT_PACKAGES");
    if (!folder) {
        amrtest::skip("ME_RIOT_PACKAGES unset");
        return;
    }
    Linker lk;
    std::string error;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "WP_RiotShield"}) {
        auto pkg = Package::load_file(std::string(folder) + "/" + name + ".upk", Package::Mode::kStream, &error);
        if (!pkg) throw std::runtime_error(name + (": " + error));
        lk.add_package(std::move(pkg));
    }
    InstanceStats instances;
    lk.link();
    instantiate_all(lk, &instances);
    auto* plate = lk.find("WP_RiotShield.SK_WP_RiotShield");
    CHECK(plate != nullptr);
    if (!plate) return;
    animtree_retain_native_assets(lk, {plate}, "test", true);
    for (const auto& pkg : lk.packages()) pkg->release_bytes();
    const auto index = size_t(plate->export_index);
    CHECK(plate->package->retained_native_export_bytes(index) > 0);
    // The bones alone use up nothing.
    SkelMesh bones, whole;
    CHECK(load_skeletal_bind_pose(lk, plate, &bones, &error));
    CHECK(plate->package->retained_native_export_bytes(index) > 0);
    CHECK(load_skeletal_mesh(lk, plate, &whole, &error));
    CHECK_EQ(plate->package->retained_native_export_bytes(index), 0u);
    for (const auto* mesh : {&bones, &whole}) {
        CHECK_EQ(mesh->bone_triangles.size(), 1u);
        if (!mesh->bone_triangles.empty()) CHECK_EQ(mesh->bone_triangles[0].triangles.size(), 1086u);
    }
#ifdef AMR_TEST_SWITCHES
    bool refused = false;
    std::vector<uint8_t> bytes;
    try {
        (void)plate->package->peek_native_export(index, 16, bytes);
    } catch (const std::logic_error&) {
        refused = true;
    }
    CHECK(refused);
#endif
}
