#pragma once

#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/kismet.h"
#include "core/me_campaign.h"
#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_training.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/vm.h"
#include "core/world.h"

namespace amr {
// One map alone, with the scripts of the game.
struct Map {
    MeRuntime rt;
    std::unique_ptr<World> world;
    Map(const std::string& map, const std::string& data, const std::string& plain) {
        std::string why;
        auto wanted = campaign::chapter_packages(campaign::chapter_for_map("Escape_p")->zones.front());
        wanted.resize(8);  // the scripts and the start-up package
        std::vector<std::string> maps;  // one, or some with commas
        std::istringstream list(map);
        for (std::string name; std::getline(list, name, ',');) maps.push_back(name);
        wanted.insert(wanted.end(), maps.begin(), maps.end());
        for (const auto& name : wanted) {
            auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
            if (!p) p = Package::load_file(data + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
            if (!p) throw std::runtime_error(name + ": " + why);
            rt.linker.add_package(std::move(p));
        }
        rt.linker.link();
        if (!load_pc_config(data + "/game", "INT", &rt.config, &why)) throw std::runtime_error(why);
        instantiate_all(rt.linker, &rt.instances, [&] { rt.applied = apply_config(rt.linker, rt.config, rt.config); });
        (void)take_native_export_errors();  // a map alone misses the meshes and sounds of its neighbours
        rt.vm = std::make_unique<Vm>(rt.linker);
        rt.vm->register_core_natives();
        world = std::make_unique<World>(rt.linker, *rt.vm);
        rt.vm->world = world.get();
        if (!world->adopt_levels(maps, &why)) throw std::runtime_error(map + ": " + why);
        register_kismet_natives(*rt.vm, *world);
        world->register_natives();
        register_engine_actor_natives(*rt.vm, *world);
        register_anim_natives(*rt.vm, *world);
        register_me_pc_startup_natives(*rt.vm);
        register_me_gameplay_natives(*rt.vm);
        register_me_player_natives(*rt.vm);
        register_me_parkour_natives(*world, *rt.vm);
    }
};
}  // namespace amr
