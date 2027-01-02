#pragma once
// The bodies that Kismet can give to the actors of a level: SeqAct_SetStaticMesh, most of them behind a
// SeqAct_RandomSwitch. The scene cook adds each one once, and the live scene shows it for every actor that wears it.
// The collision cook adds a spare placement of each one for every actor that collides.
#include <algorithm>
#include <unordered_map>
#include <vector>

#include "core/linker.h"
#include "core/me_placement.h"
#include "core/particle_source.h"
#include "core/props.h"

namespace amr::me {

// The placed actors that an op of this class names, in the order of its links.
inline std::vector<Object*> kismet_targets(Object* op, const char* kind) {
    std::vector<Object*> out;
    if (!op || !op->cls || !op->props || (op->flags & RF_ArchetypeObject) || !apt::is_a(op, kind))
        return out;
    const auto links = apt::property(op, "VariableLinks");
    for (int i = 0; i < links.array().num; ++i) {
        const auto variables = links.element(i).field("LinkedVariables");
        for (int j = 0; j < variables.array().num; ++j) {
            auto* actor = apt::property(variables.element(j).object(), "ObjValue").object();
            if (me_placed_actor(actor) && std::find(out.begin(), out.end(), actor) == out.end()) out.push_back(actor);
        }
    }
    return out;
}
inline std::vector<Object*> mesh_targets(Object* op) { return kismet_targets(op, "SeqAct_SetStaticMesh"); }

// The meshes that the actions of a level can give each of its actors, once each, in the order of the exports. The place of a
// mesh in its list, from 1, is the number of its spare placement in the cooked collision: the cook and the game both ask here.
using MeshChoices = std::unordered_map<const Object*, std::vector<Object*>>;
inline void add_mesh_choices(const std::vector<Object*>& exports, MeshChoices& out) {
    for (auto* op : exports) {
        const auto targets = mesh_targets(op);
        auto* mesh = targets.empty() ? nullptr : apt::property(op, "NewStaticMesh").object();
        if (!mesh) continue;
        for (const auto* actor : targets) {
            auto& list = out[actor];
            if (std::find(list.begin(), list.end(), mesh) == list.end()) list.push_back(mesh);
        }
    }
}

}  // namespace amr::me
