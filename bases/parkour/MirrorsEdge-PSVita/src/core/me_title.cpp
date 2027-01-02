#include "core/me_title.h"

#include <cstdio>
#include <stdexcept>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/body_blob.h"
#include "core/config.h"
#include "core/engine_clock.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/matinee.h"
#include "core/me_parkour.h"
#include "core/me_training.h"
#include "core/natives_engine.h"
#include "core/player.h"
#include "core/ui/ui.h"

namespace amr {
namespace {
constexpr const char* kMap = "TdMainMenu";

// The choice of each mesh between its triangles and its simple shapes, written in the file and read back. The floor,
// UI_City.S_CityBaseWater_01, turns UseSimpleBoxCollision off and has no simple shape.
struct MeshChoice {
    const bool before = cooked_collision_flags();
    MeshChoice() { set_cooked_collision_flags(true); }
    ~MeshChoice() { set_cooked_collision_flags(before); }
};
}

MeTitle::MeTitle(const std::string& data, const std::vector<std::string>& folders, const std::string& language,
                 FILE* log, const std::function<void()>& packages_open)
    : log_(log), folders_(folders) {
    const auto begin = engine_clock_us();
    auto& lk = runtime_.linker;
    std::string why;
    runtime_.data_root = data;
    if (!load_pc_config(data + "/game", language, &runtime_.config, &why, /*keep_snapshot=*/true))
        throw std::runtime_error(why);
    const auto configured = engine_clock_us();
    timing_.config_us = configured - begin;
    const auto before = body_blob_counters();
    std::vector<std::string> names = {"Core", "Engine", "GameFramework", "IpDrv", "Ts", "Tp", "Fp", "TdGame"};
    for (auto& name : me_menu_packages(true)) names.push_back(std::move(name));
    names.push_back(kMap);
    for (const auto& name : names) {
        std::unique_ptr<Package> package;
        for (const auto& folder : folders)
            if ((package = Package::load_file(folder + "/" + name + ".upk", Package::Mode::kStream, &why))) break;
        if (!package && name == kMeMenuSounds) continue;
        if (!package || !package->summary().is_me()) throw std::runtime_error(name + ": expected v536/43 " + why);
        lk.add_package(std::move(package));
    }
    timing_.open_us = engine_clock_us() - configured;
    const auto blobs = body_blob_delta(before);
    timing_.amb1 = blobs.used;
    timing_.packages = blobs.packages;
    if (packages_open) packages_open();
    const auto linking = engine_clock_us();
    lk.link();
    const auto linked = engine_clock_us();
    timing_.link_us = linked - linking;
    if (!lk.errors().empty()) throw std::runtime_error(lk.errors().front());
    if (!instantiate_all(lk, &runtime_.instances, [&] {
            runtime_.applied = apply_config(lk, runtime_.config, runtime_.config);
        }) || !runtime_.instances.errors.empty())
        throw std::runtime_error(runtime_.instances.errors.empty() ? "title instances" : runtime_.instances.errors.front());
    runtime_.vm = std::make_unique<Vm>(lk);
    runtime_.vm->register_core_natives();
    timing_.inst_us = engine_clock_us() - linked;
}

MeTitle::~MeTitle() {
    menus_.reset();
    player_.reset();
    streaming_.reset();
    if (collision_world() == &collision_) set_collision_world(nullptr);
    if (runtime_.vm && runtime_.vm->me_state == &state_) runtime_.vm->me_state = nullptr;
}

void MeTitle::cook_collision(const std::string& data, const std::vector<std::string>& folders, const std::string& out) {
    MeTitle title(data, folders, "INT");
    auto& lk = title.runtime_.linker;
    World placements(lk, *title.runtime_.vm);
    instance_me_meshes(placements, lk.objects());
    LevelCollisionSourceHashes hashes;
    LevelCollisionIdentity id;
    std::string why;
    const auto file = out + "/" + kMap + ".alc";
    CollisionGeometry built, stored;
    const MeshChoice choice;
    if (!level_collision_identity(lk, kMap, "", &id, &why, &hashes, 3) ||
        !built.cook_level_instanced(file, lk, kMap, id.key, id.sources, &why) ||
        !stored.load_level_cooked(file, lk, id.key, id.sources, &why, 3) || !built.same_triangles(stored, &why))
        throw std::runtime_error(file + ": " + why);
    if (built.stats().bad_exports || built.stats().missing_meshes) throw std::runtime_error(file + ": incomplete collision");
}

// The image of the converter, as for the chapters: only that path knows the winding of the faces of the PC meshes and
// their simple bodies. alc3.sources beside it saves the full read of the packages.
void MeTitle::load_collision() {
    auto& lk = runtime_.linker;
    const MeshChoice choice;
    std::string why = "no file";
    for (const auto& folder : folders_) {
        const auto file = folder + "/" + kMap + ".alc";
        FileVersion there{};
        if (!file_version(file, there)) continue;
        LevelCollisionSourceHashes hashes;
        hashes.open_samples(folder + "/alc3.sources");
        LevelCollisionIdentity id;
        auto image = std::make_unique<CollisionGeometry>();
        if (level_collision_identity(lk, kMap, "", &id, &why, &hashes, 3) &&
            image->load_level_cooked(file, lk, id.key, id.sources, &why, 3) && collision_.adopt(kMap, std::move(image)))
            return;
        break;
    }
    // The menus need no floor: the player stays out of sight. They open without it, and the line says so.
    std::fprintf(log_ ? log_ : stdout, "title: no collision (%s)\n", why.c_str());
}

// The sequences of the map ask for TdMainMenu_Audio0 to 20, one song each. A map that is in no folder is left out.
void MeTitle::start_streaming() {
    const auto file = [folders = folders_](const std::string& name) {
        FileVersion there{};
        for (const auto& folder : folders)
            if (const auto path = folder + "/" + name + ".upk"; file_version(path, there)) return path;
        return std::string();
    };
    streaming_ = register_streaming(*runtime_.vm, *world_, [file](const std::string& name, std::string* error) {
        return Package::load_file(file(name), Package::Mode::kStream, error);
    }, false);
    streaming_->set_stock_kismet_actions(true);
    streaming_->set_present([file](const std::string& name) { return !file(name).empty(); });
    std::string error;
    if (!streaming_->initialize({kMap}, &error)) throw std::runtime_error("title: " + error);
}

void MeTitle::start(MeProfile* profile, const std::string& save_dir) {
    const auto begin = engine_clock_us();
    auto& vm = *runtime_.vm;
    std::string error;
    world_ = std::make_unique<World>(runtime_.linker, vm);
    auto& w = *world_;
    w.set_game_config(runtime_.config);
    instance_me_meshes(w, runtime_.linker.objects());
    load_collision();
    if (!w.adopt_levels({kMap}, &error)) throw std::runtime_error(error);
    actor_collision_reset();
    actor_collision_bind(runtime_.linker);
    set_collision_world(&collision_);
    register_kismet_natives(vm, w);
    w.register_natives();
    register_engine_actor_natives(vm, w);
    register_anim_natives(vm, w);
    start_streaming();
    register_audio_natives(vm, w);
    register_me_pc_startup_natives(vm);
    register_me_gameplay_natives(vm);
    register_me_player_natives(vm);
    register_me_parkour_natives(w, vm);
    vm.me_state = &state_;
    player_ = std::make_unique<LocalPlayer>(w, vm);
    menus_ = std::make_unique<MeMenus>(w, vm, *player_);
    if (!menus_->start(profile, save_dir, error)) throw std::runtime_error("menus: " + error);
    state_.scene_client = menus_->runtime().client;
    // The address that both scripts use to come back here.
    const auto game = start_game(w, vm, "?Name=Player?Game=TdGame.TdMenuGameInfo", player_.get());
    steps_ = game.steps;
    if (!game.error.empty()) throw std::runtime_error("title: " + game.error);
    // Behind the menus the director tracks of the map hold the camera (0x00e42290).
    w.kismet()->matinee()->directed_player = player_->controller();
    menus_->login();
    timing_.start_us = engine_clock_us() - begin;
    if (log_) std::fprintf(log_, "title config_us=%u open_us=%u link_us=%u inst_us=%u start_us=%u amb1=%u/%u\n",
                           unsigned(timing_.config_us), unsigned(timing_.open_us), unsigned(timing_.link_us),
                           unsigned(timing_.inst_us), unsigned(timing_.start_us), unsigned(timing_.amb1),
                           unsigned(timing_.packages));
}

// Each song has a map of its own and is 3 MB or more. When its map has left, its waves leave too; one that still fades out goes
// at a later look.
void MeTitle::release_songs() {
    if (++frames_ % 64) return;
    std::unordered_set<std::string> left;
    for (const auto& level : streaming_->state().levels())
        if (!streaming_->state().wants_loaded(level.name)) left.insert(level.package);
    if (!left.empty()) audio_release_waves(*world_, left);
}

MeMenuOrder MeTitle::frame(const MeMenuPad& pad) {
    menus_->keys(pad);
    if (!menus_->paused())
        world_->tick(pad.dt, [&](bool, float&) {
            player_->begin_frame();
            return true;
        });
    menus_->step(pad.dt);
    audio_tick(pad.dt, false);
    release_songs();
    return menus_->take_order();
}

}  // namespace amr
