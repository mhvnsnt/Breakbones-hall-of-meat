#include "../../tools/me_cast_clip.h"
#include "test.h"
#include "temp_dir.h"
#include "vita/me_sp01_vita.h"
#include "vita/camera.h"
#include "core/kismet.h"
#include "core/me_matinee.h"
#include "core/me_world.h"
#include "core/particle_source.h"
#include <cstring>
#include "vita/scene_file.h"
#include <algorithm>
#include <fstream>
using namespace amr;

TEST(me_cast_clip_with_a_number_at_its_end_is_found) {
    AnimSet set;
    for (const char* name : {"Windy", "Windy_9", "windy_90", "Still"}) {
        set.sequences.emplace_back();
        set.sequences.back().name = name;
    }
    const Name windy = names().make("Windy");
    const auto numbered = [&](int32_t number) { Name n = windy; n.number = number; return me_cast_clip(set, n); };
    CHECK(numbered(0) == &set.sequences[0]);
    CHECK(numbered(10) == &set.sequences[1]);
    CHECK(numbered(91) == &set.sequences[2]);  // "Windy_90"
    CHECK(numbered(90) == nullptr);
    CHECK(me_cast_clip(set, names().make("Still")) == &set.sequences[3]);
}

TEST(me_cast_uses_the_whole_chapter_and_cross_package_factories) {
    namespace fs = std::filesystem;
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!stage || !data) {
        amrtest::skip("needs ME_FLIGHT_STAGE and ME_SP01_DATA");
        return;
    }
    vita::Sp01VitaSession game;
    vita::Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!game.boot(opt, why) || !game.start(why)) throw std::runtime_error(why);
    const auto& spec = *campaign::chapter_for_id(opt.chapter);
    amrtest::TempDir dir("me-cast-chapter-XXXXXX");
    for (const auto& file : fs::directory_iterator(fs::absolute(stage) / "characters")) {
        if (file.path().filename() == "cast.list") continue;
        const auto dest = fs::path(dir.path) / file.path().filename();
        std::error_code ec;
        fs::create_symlink(file.path(), dest, ec);
        if (ec) fs::copy_file(file.path(), dest);  // MinGW can lack symlink support.
    }
    auto load = [&](const std::string& owner, const char* type) {
        std::ofstream(dir.path + "/cast.list") << owner << "\t1\tmissing.vsk\tTest.Mesh\t"
                                               << type << "\t\t1\t0 0 0\t0 0 0\n";
        vita::Sp01VitaCharacters cast;
        why.clear();
        return cast.load(game.story().scene.world, dir.path, why, &spec.zones.front());
    };
    CHECK(load("OtherWorld", "placed"));
    CHECK(!load("OtherWorld", "factory"));
    CHECK(why.find("missing.vsk") != std::string::npos);
    CHECK(!load(spec.persistent, "placed"));
    CHECK(why.find("missing.vsk") != std::string::npos);
    const auto& first = spec.zones.front();
    const auto later = std::find_if(spec.sublevels.begin(), spec.sublevels.end(), [&](const auto& level) {
        return std::find(first.begin(), first.end(), level) == first.end();
    });
    CHECK(later != spec.sublevels.end());
    if (later != spec.sublevels.end()) {
        CHECK(!load(*later, "matinee"));
        CHECK(why.find("missing.vsk") != std::string::npos);
    }
}

static bool load_cast_checkpoint(vita::Sp01VitaSession& game, const char* chapter, const char* folder,
                                 const char* checkpoint, std::string& why) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* stage = std::getenv("ME_STORY_STAGE");
    const auto* table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table || !std::filesystem::exists(std::string(stage) + folder + "/characters/cast.list")) {
        amrtest::skip("needs ME_SP01_DATA, ME_STORY_TABLE and ME_STORY_STAGE with the chapter cast");
        return false;
    }
    std::ifstream rows(table);
    campaign::add_chapters(rows);
    vita::Sp01VitaOptions opt;
    opt.chapter = chapter;
    opt.language = "INT";
    opt.root = data;
    opt.stage = std::string(stage) + folder;
    if (!game.boot(opt, why) || !game.start(why) || !game.resume_checkpoint(checkpoint, why))
        throw std::runtime_error(why);
    if (game.pending_zone_swap()) {
        const int zone = game.target_zone_index();
        std::vector<SceneBinding> bindings;
        if (!vita::load_scene_bindings(game.zone_scene_path(zone), &bindings, &why) ||
            !game.commit_zone_swap(zone, SceneBindingPlan(bindings), why)) throw std::runtime_error(why);
    }
    if (!game.load_characters(why)) throw std::runtime_error(why);
    return true;
}

// The slice between Chase and Mall starts with three hidden cars, two sharing one rig.
// At 30 Hz both patrol cars cross the retail door view during the first loop.
TEST(me_cast_hidden_convoy_cars_have_separate_rows) {
    vita::Sp01VitaSession game;
    std::string why;
    game.characters().full_meshes(true);
    if (!load_cast_checkpoint(game, "SP08", "/sp08", "Atrium_soft_cp", why)) return;
    auto& cast = game.characters();
    // A resumed chapter has no first-person pose until the first ticks.
    PadSample pad{};
    pad.dt = 1.f / 30;
    auto& w = game.story().scene.world;
    for (int tick = 1; tick <= 345; ++tick) {
        if (!game.tick_pad(pad)) throw std::runtime_error("Atrium tick failed");
        if (!w.script_errors().empty()) throw std::runtime_error(w.script_errors().front());
    }
    // PC cars/door camera only. Leave actor transforms, visibility and clip time untouched.
    const auto pov = apt::property(w.local_player()->player_camera(), "CameraCache").field("POV");
    auto put = [&](const char* name, auto value) {
        const auto dest = pov.field(name);
        if (!dest.data || dest.property->elem_size != int(sizeof(value))) throw std::runtime_error(name);
        std::memcpy(const_cast<uint8_t*>(dest.data), &value, sizeof(value));
    };
    put("Location", Vec3{-642.993f, 21641.2f, -76.9761f});
    put("Rotation", Rot3{17, -16375, 28});
    put("FOV", 90.f);
    std::vector<Object*> cars;
    for (auto* a : w.actors()) {
        if (!a || !a->package || a->package->name() != "Convoy_Chase-Mall_Slc") continue;
        const int id = a->export_index + 1;
        if (id != 5766 && id != 5768 && id != 5769) continue;
        auto* component = w.get_object(a, "SkeletalMeshComponent");
        CHECK(component);
        if (!component) continue;
        cars.push_back(component);
        CHECK(!w.get_bool(a, "bHidden"));
        CHECK(!w.get_bool(component, "HiddenGame"));
    }
    CHECK_EQ(cars.size(), 3u);
    CHECK(game.capture_characters(why));
    const auto sizes = cast.draw_capacities();
    for (auto* car : cars) {
        size_t count = 0;
        for (size_t i = cast.kFirstProp; i < sizes.size(); ++i) {
            if (cast.prop_component(i) != car) continue;
            ++count;
            const int mesh = cast.draw_mesh(i);
            CHECK(mesh >= 0);
            CHECK_EQ(sizes[i], car->outer->export_index + 1 == 5766 ? 6332u : 6641u);
            if (mesh >= 0) CHECK_EQ(sizes[i], cast.npcs[size_t(mesh)].vertices.size());
        }
        CHECK_EQ(count, 1u);
    }
}

TEST(me_cast_scraper_weapon_socket_and_rotor_motion) {
    vita::Sp01VitaSession game;
    std::string why;
    if (!load_cast_checkpoint(game, "SP09", "/sp09", "Scraper_Mill-Main_Slc", why)) return;
    auto& cast = game.characters();
    auto& w = game.story().scene.world;
    std::vector<vita::AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts.at(0).vertices.size());
    std::vector<std::vector<vita::AliceDrawVertex>> buffers;
    std::vector<vita::AliceDrawVertex*> outputs;
    for (auto size : cast.draw_capacities()) buffers.emplace_back(size);
    for (auto& row : buffers) outputs.push_back(row.data());
    auto find = [&](int id) {
        for (auto* a : w.actors())
            if (a && a->package && a->package->name() == "Scraper_Heli_Spt" && a->export_index + 1 == id) return a;
        throw std::runtime_error("missing rooftop actor " + std::to_string(id));
    };
    auto* gun = find(6845);
    auto* driver = find(6841);
    auto* parent = w.get_object(driver, "SkeletalMeshComponent");
    auto* weapon = w.get_object(gun, "SkeletalMeshComponent");
    auto* aircraft = w.get_object(find(6861), "SkeletalMeshComponent");
    const auto* rig = w.vm().me_state->matinee_cast->find(parent);
    if (!rig || !rig->pose_only()) throw std::runtime_error("missing socket carrier");
    for (int tick = 1; tick <= 2520; ++tick) {
        if (tick == 30) {
            auto* op = w.linker().find("Scraper_Heli_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_Switch_7");
            if (!op || !w.kismet()->activate_input(op, 0)) throw std::runtime_error("rooftop switch");
        }
        PadSample pad{};
        if (!game.tick_pad(pad)) throw std::runtime_error("rooftop tick failed");
        if (!w.script_errors().empty()) throw std::runtime_error(w.script_errors().front());
        if (tick >= 3) {
            if (!game.capture_characters(why)) throw std::runtime_error(why);
            if (!cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size()))
                throw std::runtime_error("rooftop skinning failed");
        }
        if (tick < 30) continue;
        const auto bone = w.get_name(gun, "BaseBoneName");
        BoneXform world;
        if (w.get_bool(gun, "bHidden") || w.get_object(gun, "Base") != driver ||
            names().str(bone) != "RightWeapon" || !rig->bone_transform(w, bone, 0, world))
            throw std::runtime_error("lost WeaponSocket at " + std::to_string(tick));
        const auto at = w.get_vec(gun, "Location");
        auto distance = [&](Vec3 p) { return std::hypot(at.x - p.x, at.y - p.y, at.z - p.z); };
        if (distance(world.pos) > .01f) throw std::runtime_error("socket drift at " + std::to_string(tick));
        if (tick != 2025 && tick != 2324) continue;
        // Retail jackmeta/aim and cabin actor dumps, in world units.
        CHECK(distance(tick == 2025 ? Vec3{-6798.51f, 6698.45f, 75176.59f}
                                    : Vec3{-6748.69f, 6808.16f, 75208.88f}) < .04f);
        bool has_weapon = false, has_rotor = false;
        for (size_t i = 0; i < cast.kMaxDraws; ++i) {
            const int mesh = cast.draw_mesh(i);
            if (mesh < 0) continue;
            const auto* c = cast.draw_component(i);
            CHECK(c != parent);
            if (c == weapon) has_weapon = true;
            if (c != aircraft) continue;
            for (const auto& mat : cast.npcs.at(size_t(mesh)).materials) {
                if (!(mat.flags & vita::kMeRotorSpin)) continue;
                has_rotor = true;
                const auto& uv = cast.aircraft().motion(mat.flags);
                CHECK(std::abs(uv[0] - std::cos(2. * w.time())) < 1e-6);
                CHECK(std::abs(uv[1] - std::sin(2. * w.time())) < 1e-6);
            }
        }
        CHECK(has_weapon);
        CHECK(has_rotor);
    }
}
