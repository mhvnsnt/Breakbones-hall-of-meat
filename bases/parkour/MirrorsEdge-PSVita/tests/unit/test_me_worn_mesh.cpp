// A mover whose mesh Kismet changes has the collision of the new mesh (PC 0x00be5380: out of the level and in again).
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <set>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/collision.h"
#include "core/level_collision.h"
#include "core/me_mesh_bodies.h"
#include "core/me_placement.h"
#include "core/me_parkour.h"
#include "core/me_sp01.h"
#include "core/me_campaign.h"
#include "core/movement.h"
#include "core/particle_source.h"
#include "me_one_map.h"
#include "temp_dir.h"
#include "test.h"

using namespace amr;

namespace {

std::string packages_with(const std::string& level) {
    const char *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *root = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    for (const std::string& folder : {std::string(plain ? plain : ""), root ? std::string(root) + "/plain" : std::string()})
        if (!folder.empty() && std::filesystem::exists(folder + "/" + level + ".upk")) return folder;
    return {};
}

struct Tally { int swaps = 0, casts = 0, hits = 0, other = 0, wrong = 0; };

// Gives each actor each of its meshes through the native of the game. After each one the cooked level must answer like
// a level cooked as it stands now.
Tally wear_everything(const std::string& level, size_t actors_wanted) {
    Tally tally;
    Map map(level, std::getenv("ME_SP01_DATA"), packages_with(level));
    auto& w = *map.world;
    auto& lk = map.rt.linker;
    amrtest::TempDir dir("me-worn-XXXXXX");
    LevelCollisionIdentity id;
    std::string why;
    CHECK(level_collision_identity(lk, level, "", &id, &why, nullptr, 3));
    const auto path = dir.path + "/" + level + ".alc";
    CollisionGeometry cooked;
    CHECK(cooked.cook_level_instanced(path, lk, level, id.key, id.sources, &why));
    auto loaded = std::make_unique<CollisionGeometry>();
    CHECK(loaded->load_level_cooked(path, lk, id.key, id.sources, &why, 3));
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    CHECK(cooked.same_triangles(*loaded, &why));
    set_level_collision_world(std::make_unique<LevelCollisionWorld>());
    CHECK(level_collision_world()->adopt(level, std::move(loaded)));

    me::MeshChoices choices;
    for (size_t i = 0; i < lk.packages().size(); ++i)
        if (lk.packages()[i]->name() == level) me::add_mesh_choices(lk.package_exports(i), choices);
    std::vector<Object*> actors;
    for (const auto& [actor, meshes] : choices)
        if (w.get_bool(const_cast<Object*>(actor), "bCollideActors")) actors.push_back(const_cast<Object*>(actor));
    std::sort(actors.begin(), actors.end(), [](auto* a, auto* b) { return a->export_index < b->export_index; });
    CHECK_EQ(actors.size(), actors_wanted);
    std::mt19937 random(7);
    for (auto* actor : actors) {
        auto* component = w.get_object(actor, "StaticMeshComponent");
        auto meshes = choices[actor];
        meshes.push_back(w.get_object(component, "StaticMesh"));  // and back to the one of the package
        for (auto* mesh : meshes) {
            w.event_parms(component, "SetStaticMesh", [&](Function* fn, uint8_t* to) {
                for (auto* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Object)
                        std::memcpy(to + p->offset, &mesh, sizeof mesh);
            });
            CHECK(w.get_object(component, "StaticMesh") == mesh);
            ++tally.swaps;
            // Cooked anew, the mesh of now is the one of the package.
            CollisionGeometry fresh, now;
            CHECK(fresh.cook_level_instanced(path, lk, level, id.key, id.sources, &why));
            CHECK(now.load_level_cooked(path, lk, id.key, id.sources, &why, 3));
            Vec3 lo{}, hi{};
            const bool there = level_collision_world()->component_box(component, &lo, &hi);
            if (!there) { lo = hi = w.get_vec(actor, "Location"); }
            for (int i = 0; i < 400; ++i) {
                const auto in = [&](float a, float b) { return std::uniform_real_distribution<float>(a - 100, b + 100)(random); };
                const Vec3 from{in(lo.x, hi.x), in(lo.y, hi.y), in(lo.z, hi.z)}, to{in(lo.x, hi.x), in(lo.y, hi.y), in(lo.z, hi.z)};
                const Vec3 extent = i & 1 ? Vec3{30, 30, 86} : Vec3{};
                const auto ours = level_collision_world()->trace(from, to, extent, component);
                const auto plain = now.line_trace(from, to, extent, component);
                ++tally.casts;
                tally.hits += plain.hit;
                tally.wrong += ours.hit != plain.hit || ours.time != plain.time || std::memcmp(&ours.normal, &plain.normal, sizeof ours.normal);
                tally.other += there != now.component_box(component, &lo, &hi);
            }
        }
    }
    uninstall_level_collision();
    std::printf("    %s: %zu actors, %d changes, %d casts, %d hits, %d wrong, %d boxes wrong\n", level.c_str(), actors.size(), tally.swaps, tally.casts, tally.hits, tally.wrong, tally.other);
    return tally;
}

}  // namespace

TEST(me_worn_mesh_gives_its_collision) {
    if (!std::getenv("ME_SP01_DATA") || packages_with("Subway_Train_Spt").empty() || packages_with("Subway_Roof_Spt").empty()) {
        amrtest::skip("requires ME_SP01_DATA, and ME_CAMPAIGN_PLAIN or ME_CAMPAIGN_DATA_ROOT with chapter 4");
        return;
    }
    const auto train = wear_everything("Subway_Train_Spt", 4), roof = wear_everything("Subway_Roof_Spt", 3);
    CHECK(train.hits > 100);  // the bars are thin: most casts of the box around one miss it
    CHECK_EQ(train.wrong, 0);
    CHECK_EQ(roof.wrong, 0);
    CHECK_EQ(train.other + roof.other, 0);
}

// The ride on the roof of the train, chapter 4. The rings of the tunnel run past her, and Kismet gives some of them a bar or none
// at every round. She stands still on the roof: a bar that comes by must touch her, and the level takes 20 for it (SeqEvent_Touch,
// SeqAct_CauseDamage). A bar blocks nobody, so only the mover can tell that it covers her.
TEST(me_campaign_bars_of_the_tunnel_hurt_her) {
    const char *data = std::getenv("ME_CAMPAIGN_DATA_ROOT"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table) {
        amrtest::skip("needs campaign data, ME_STORY_STAGE and ME_STORY_TABLE");
        return;
    }
    const std::filesystem::path root(stage);
    std::ifstream input(table);
    campaign::add_chapters(input);
    auto* spec = campaign::chapter_for_id("SP04");
    auto* cp = spec ? spec->checkpoint("Train_Ride") : nullptr;
    if (!cp) throw std::runtime_error("missing checkpoint Train_Ride");
    sp01::Levels providers;
    for (size_t i = 0; i < spec->zones.size(); ++i) {
        const auto dir = root / "sp04" / ("E" + std::to_string(i));
        providers.push_back(std::filesystem::exists(dir / "collision") ? dir.string() : "");
    }
    MeRuntime rt;
    const auto& levels = spec->zones.at(cp->zone);
    sp01::boot(rt, data, (root / "plain").string(), levels, "INT");
    sp01::Session game(rt);
    game.prepare(levels, root.string(), providers);
    auto& w = game.scene.world;
    const auto start = game.start();
    std::string why = start.error;
    if (!why.empty() || !game.resume_checkpoint("Train_Ride", why)) throw std::runtime_error(why);
    auto* her = w.get_object(w.local_player()->controller(), "Pawn");
    // The trigger that sends the trains off, and the car whose roof she rides (export numbers of the package, from 1).
    Object *leave = nullptr, *car = nullptr;
    for (auto* o : w.linker().objects()) {
        if (!o || !o->package || o->package->name() != "Subway_Train_Spt") continue;
        if (o->export_index + 1 == 7486) leave = o;
        if (o->export_index + 1 == 2547) car = o;
    }
    CHECK(leave && car);
    if (!leave || !car) return;
    PadSample pad{};
    pad.dt = 1.f / 30;
    const float at_x = w.get_vec(car, "Location").x, at_y = 21920;
    int hits = 0, others = 0, worn = 0, riding = 0;
    std::set<Object*> rings;
    bool on_roof = false;
    Object* stood_on = nullptr;
    // The blow throws her: where she is in each tick after one that no other follows, and her move.
    struct Step { float along, across; int move; };
    std::vector<Step> path, kept;
    Vec3 from{};
    for (int frame = 0; frame < 1700 && w.is_live(her); ++frame) {
        if (frame == 5) w.set_vec(her, "Location", w.get_vec(leave, "Location"));
        Vec3 lo{}, hi{};
        if (!on_roof && frame > 5 && collision_world()->component_box(w.get_object(car, "StaticMeshComponent"), &lo, &hi) &&
            lo.y < at_y - 1000 && hi.y > at_y + 350) {
            on_roof = true;
            w.set_vec(her, "Location", {at_x, at_y, hi.z + 100});
            w.set_vec(her, "Velocity", {});
            w.set_rot(her, "Rotation", {0, 16384, 0});  // along the train, as in the recording
            w.set_rot(w.local_player()->controller(), "Rotation", {0, 16384, 0});
        }
        const int before = apt::property(her, "Health").as<int32_t>(PropKind::Int);
        if (!game.tick(pad)) throw std::runtime_error("the ride stopped");
        const int lost = before - apt::property(her, "Health").as<int32_t>(PropKind::Int);
        hits += lost == 20;
        const Vec3 now = w.get_vec(her, "Location");
        if (lost == 20) {
            path.clear();
            from = now;
        }
        if (hits && path.size() < 31) path.push_back({now.y - from.y, now.x - from.x, int(w.get_byte(her, "MovementState"))});
        if (path.size() == 31 && kept.empty()) kept = path;
        others += lost > 0 && lost != 20;
        auto* base = w.get_object(her, "Base");
        riding += on_roof && base && base->package == car->package;  // a blow can throw her to the next car
        if (std::getenv("ME_TRAIN_PATH") && (lost || base != stood_on))
            std::printf("      frame %d: lost %d, health %d, at %.0f %.0f %.0f, move %d, on %s\n", frame, lost, before - lost, double(now.x), double(now.y), double(now.z), int(w.get_byte(her, "MovementState")), base ? base->path().c_str() : "nothing");
        stood_on = base;
        for (const auto& swap : w.mesh_swaps()) {
            if (swap.actor->package->name() != "Subway_Train_Spt") continue;
            rings.insert(swap.actor);
            worn += w.get_bool(swap.actor, "bCollideActors") && collision_world()->component_box(swap.component, &lo, &hi);
        }
    }
    std::printf("    %d ticks on the train, %zu rings changed, solid in %d, %d blows of 20, %d others\n", riding, rings.size(), worn, hits, others);
    CHECK(riding > 500);
    CHECK(!rings.empty());
    CHECK(worn > 0);
    CHECK(hits > 0);
    CHECK_EQ(others, 0);
    // One blow of the PC at the same place of the train, reports/train-ride-pc, trb.csv from frame 598, 30 ticks a second.
    static const float pc[] = {0.00f, 11.90f, 27.11f, 42.31f, 57.51f, 72.71f, 87.92f, 103.12f, 124.54f, 147.93f, 171.32f, 194.71f, 218.10f, 241.49f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f, 251.97f};
    CHECK_EQ(kept.size(), size_t(31));
    if (kept.size() != 31) return;
    float worst = 0, across = 0;
    int stumbles = 0;
    for (size_t i = 0; i < kept.size(); ++i) {
        if (i < std::size(pc)) worst = std::max(worst, std::fabs(kept[i].along - pc[i]));
        across = std::max(across, std::fabs(kept[i].across));
        stumbles += kept[i].move == 35;
        if (std::getenv("ME_TRAIN_PATH")) std::printf("      %zu: %.2f across %.2f move %d\n", i, double(kept[i].along), double(kept[i].across), kept[i].move);
    }
    std::printf("    thrown %.1f units in %d ticks of move 35, at most %.2f from the PC, %.2f across\n", double(kept.back().along), stumbles, double(worst), double(across));
    CHECK_EQ(kept.front().move, 35);
    CHECK_EQ(stumbles, 29);
    CHECK(worst < 1);
    CHECK(across < 1);
}

// The PC walk in the ventilation duct at 30 Hz (25 December). The floor throws the crouching pawn up once.
// The separate, non-blocking mesh starts the Matinee that takes the floor away.
TEST(me_campaign_crouching_over_a_grating_opens_it) {
    const char *data = std::getenv("ME_CAMPAIGN_DATA_ROOT"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table || !std::filesystem::exists(std::filesystem::path(stage) / "sp04/E1/collision")) {
        amrtest::skip("needs campaign data, ME_STORY_TABLE and chapter 4 in ME_STORY_STAGE");
        return;
    }
    const std::filesystem::path root(stage);
    std::ifstream input(table);
    campaign::add_chapters(input);
    auto* spec = campaign::chapter_for_id("SP04");
    const std::string start = "subway_inside_renovation";
    auto* cp = spec ? spec->checkpoint(start) : nullptr;
    if (!cp) throw std::runtime_error("missing checkpoint " + start);
    sp01::Levels providers(spec->zones.size());
    providers.at(cp->zone) = (root / "sp04" / ("E" + std::to_string(cp->zone))).string();
    MeRuntime rt;
    const auto& levels = spec->zones.at(cp->zone);
    sp01::boot(rt, data, (root / "plain").string(), levels, "INT");
    sp01::Session game(rt);
    game.prepare(levels, root.string(), providers);
    auto& w = game.scene.world;
    std::string why = game.start().error;
    if (!why.empty() || !game.resume_checkpoint(start, why)) throw std::runtime_error(why);
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    Object *sensor = nullptr, *floor = nullptr, *event = nullptr;
    for (auto* o : w.linker().objects()) {
        if (!o || !o->package || o->package->name() != "Subway_Ren_Spt") continue;
        if (o->export_index + 1 == 1883) sensor = o;
        if (o->export_index + 1 == 1884) floor = o;
        if (o->export_index + 1 == 4123) event = o;
    }
    if (!sensor || !floor || !event) throw std::runtime_error("missing grating");
    CHECK(!w.get_bool(sensor, "bBlockActors"));
    CHECK(w.get_bool(floor, "bBlockActors"));
    PadSample pad{};
    pad.dt = 1.f / 30;
    pad.buttons = MeL2;
    core_natives_seed(1);
    int launch = -1;
    float far = 0;
    bool grabbed = false;
    for (int tick = 0; tick < 90; ++tick) {
        if (tick == 12) {
            pawn_set_slide_base(w, pawn, nullptr, {0, 0, 1});
            w.set_bool(pawn, "bJustTeleported", true);
            w.set_vec(pawn, "Location", {-2963, -11166, 5816});
            w.set_vec(pawn, "Velocity", {});
            for (auto* actor : {pawn, pc}) w.set_rot(actor, "Rotation", {0, -16384, 0});
        }
        if (tick >= 30) pad.ly = 0, pad.buttons = 0;
        if (!game.tick(pad)) throw std::runtime_error("the crawl stopped");
        const auto at = w.get_vec(pawn, "Location"), v = w.get_vec(pawn, "Velocity");
        if (tick < 30) continue;
        if (launch < 0 && v.z > 200) {
            launch = tick;
            CHECK_NEAR(v.z, 261.f, .1f);
            CHECK_EQ(apt::property(event, "TriggerCount").as<int32_t>(PropKind::Int), 1);
        }
        if (launch < 0) continue;
        // The PC recording, relative to the first throw. Without the touch she bounces again at +11.
        if (tick == launch + 7) CHECK_NEAR(at.z, 5824.5f, .1f);
        if (tick == launch + 13) CHECK_NEAR(at.z, 5770.f, .1f);
        if (tick == launch + 14) CHECK_NEAR(at.z, 5783.7f, .1f);
        far = std::min(far, at.y);
        grabbed |= w.get_byte(pawn, "MovementState") == 14;
    }
    CHECK(launch >= 0);
    CHECK_EQ(apt::property(event, "TriggerCount").as<int32_t>(PropKind::Int), 1);
    CHECK_NEAR(far, -11329.f, 1.f);
    CHECK(grabbed);
    CHECK_EQ(w.get_byte(pawn, "MovementState"), 3);
}
