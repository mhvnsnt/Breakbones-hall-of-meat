#pragma once

#include <cstring>

#include "objects.h"
#include "package.h"

namespace amr {
class World;

// Prefabs are exported in the level package too. Only their placed actors
// have a Level outer; the template's transform is not a world transform.
inline bool me_placed_actor(const Object* actor) {
    return actor && actor->outer && actor->outer->cls &&
           actor->outer->cls->name == names().make("Level") &&
           !(actor->flags & (RF_ClassDefaultObject | RF_ArchetypeObject));
}

inline Object* me_primary_mesh(Object* actor) {
    if (!actor || !actor->cls || !actor->props) return nullptr;
    const auto* p = actor->cls->find_prop(names().make("StaticMeshComponent"));
    Object* mesh = nullptr;
    if (p && (p->pk == PropKind::Component || p->pk == PropKind::Object))
        std::memcpy(&mesh, actor->props + p->offset, sizeof mesh);
    return mesh;
}

// An inherited component has no local export. The stable locator for ALC3
// is (placed actor, template component), never the VM pointer or an ordinal.
inline Object* me_inherited_mesh(Object* actor) {
    if (!me_placed_actor(actor) || !actor->archetype ||
        !(actor->archetype->flags & RF_ArchetypeObject)) return nullptr;
    auto* mesh = me_primary_mesh(actor);
    return mesh && mesh->outer == actor && mesh->export_index < 0 && mesh->archetype &&
           mesh->archetype->outer == actor->archetype ? mesh : nullptr;
}

void instance_me_meshes(World& world);
}  // namespace amr
