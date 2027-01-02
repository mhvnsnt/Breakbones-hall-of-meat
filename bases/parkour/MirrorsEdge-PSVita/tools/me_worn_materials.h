#pragma once
// The materials that the Kismet of the loaded maps puts on the meshes of the level (SeqAct_SetMaterial). The cook makes a
// draw for each of them, see src/vita/scene_worn.h.

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

#include "core/me_mesh_bodies.h"

namespace amr::me {

// Component and section, then the materials that it can wear, null for none.
using WornMaterials = std::map<std::pair<Object*, int>, std::vector<Object*>>;

inline WornMaterials worn_materials(Linker& lk) {
    WornMaterials out;
    for (auto* op : lk.objects()) {
        for (auto* actor : kismet_targets(op, "SeqAct_SetMaterial")) {
            if (!apt::is_a(actor, "DynamicSMActor")) continue;
            auto* mesh = apt::property(actor, "StaticMeshComponent").object();
            const int section = apt::property(op, "MaterialIndex").as<int32_t>(PropKind::Int);
            if (!mesh || section < 0) continue;
            auto& all = out[{mesh, section}];
            auto* material = apt::property(op, "NewMaterial").object();
            if (std::find(all.begin(), all.end(), material) == all.end()) all.push_back(material);
        }
    }
    return out;
}

}  // namespace amr::me
