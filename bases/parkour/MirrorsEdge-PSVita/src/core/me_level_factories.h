#pragma once
// What the actions of a level can create: the one list for the cooks and their checks.
#include <vector>

#include "linker.h"
#include "me_placement.h"
#include "particle_source.h"

namespace amr {

struct MeLevelFactory {
    Object* action = nullptr;   // the SeqAct_ActorFactory
    Object* factory = nullptr;  // its Factory, an ActorFactory of any kind
    Object* mesh = nullptr;     // that the factory itself names, skeletal or static. None for a bot: see td_factory_template
};

// 0x00ee1a00: the class of what a factory makes. None for a class whose actors only a level can place.
inline Class* me_made_class(const Object* factory) {
    for (const char* field : {"GameplayActorClass", "NewActorClass"}) {
        auto* value = apt::property(factory, field).object();
        if (!value || value->kind != ObjKind::Class) continue;
        auto* type = static_cast<Class*>(value);
        return type->cdo && !apt::property(type->cdo, "bStatic").flag() && !apt::property(type->cdo, "bNoDelete").flag() ? type : nullptr;
    }
    return nullptr;
}

// The first place in the level where an action makes something.
inline Object* me_factory_place(const Object* action) {
    const auto links = apt::property(action, "VariableLinks");
    for (int i = 0; i < links.array().num; ++i) {
        if (links.element(i).field("PropertyName").as<Name>(PropKind::Name) != names().make("SpawnPoints")) continue;
        const auto variables = links.element(i).field("LinkedVariables");
        for (int j = 0; j < variables.array().num; ++j) {
            auto* actor = apt::property(variables.element(j).object(), "ObjValue").object();
            if (me_placed_actor(actor)) return actor;
        }
    }
    return nullptr;
}

// Every action of one package that has a factory, in the order of the package.
inline std::vector<MeLevelFactory> me_level_factories(const Linker& lk, size_t package) {
    std::vector<MeLevelFactory> out;
    for (auto* action : lk.package_exports(package)) {
        if (!action || !action->props || (action->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) || !apt::is_a(action, "SeqAct_ActorFactory")) continue;
        auto* factory = apt::property(action, "Factory").object();
        if (!factory) continue;
        auto* mesh = apt::property(factory, "SkeletalMesh").object();
        if (!mesh) mesh = apt::property(factory, "StaticMesh").object();
        out.push_back({action, factory, mesh});
    }
    return out;
}

}  // namespace amr
