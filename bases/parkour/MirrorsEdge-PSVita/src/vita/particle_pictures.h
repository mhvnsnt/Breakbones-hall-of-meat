#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "core/linker.h"
#include "core/particle_life.h"

namespace amr::vita {

// Some blasts are spawned on demand. Their templates already belong to
// the loaded effects group, but no placed component has read them yet.
// Read only the visual side, without adding records to ParticleLife.
inline std::vector<std::string> particle_pictures(const ParticleLife& life, const Linker& linker) {
    auto files = life.picture_files();
    const auto* group = linker.find("FX_ExplosionEffects.Effects");
    if (!group) return files;
    const auto* base = linker.find_class("Engine.ParticleSystem");
    if (!base) return files;
    for (const auto* system : linker.export_children(group, base)) {
        if (!system->props || system->synthesized) continue;
        const auto program = particles::decode(system, true);
        for (const auto& slot : program.slots)
            for (const auto& lod : slot.lods) {
                if (!lod.visual) continue;
                const auto& path = lod.visual->material.texture;
                if (!path.empty() && std::find(files.begin(), files.end(), path) == files.end())
                    files.push_back(path);
            }
    }
    return files;
}

} // namespace amr::vita
