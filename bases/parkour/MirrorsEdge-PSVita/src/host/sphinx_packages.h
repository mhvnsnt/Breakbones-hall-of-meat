#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/instance.h"

namespace amr::sphinx::host {

inline bool load(Linker& linker, const std::string& directory,
                 const std::vector<std::string>& levels, std::string& error) {
    std::vector<std::string> packages{
        "Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"
    };
    packages.insert(packages.end(), levels.begin(), levels.end());
    for (const auto& name : packages) {
        auto package = Package::load_file(directory + "/" + name + ".upk", &error);
        if (!package) {
            error = name + ": " + error;
            return false;
        }
        linker.add_package(std::move(package));
    }
    if (!linker.link()) {
        error = "structural link failure";
        return false;
    }
    InstanceStats stats;
    // Unrelated asset properties can be unsupported. The compiler checks the
    // instantiated Sphinx definitions and the required fields it consumes.
    instantiate_all(linker, &stats);
    return true;
}

inline constexpr const char* first_fight = "Chapter1_W1_VoT_05_NPC";

}  // namespace amr::sphinx::host
