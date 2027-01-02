#pragma once
#include "core/me_matinee.h"
#include "core/particle_source.h"

#include <stdexcept>

namespace amr {

// An actor with a skeleton that stands in a level without a Matinee, for the table of the cast.
enum class CastStand {
    none,   // not such an actor, or a default
    empty,  // it names no mesh, and neither does its archetype: the PC game draws nothing. The table still names it
    body,
};

inline CastStand cast_stand(Object* actor) {
    const bool person = apt::is_a(actor, "SkeletalMeshActor");
    if (!(person || apt::is_a(actor, "KAsset")) || (actor->flags & (RF_ClassDefaultObject | RF_ArchetypeObject))) return CastStand::none;
    if (me_cast_mesh(apt::property(actor, "SkeletalMeshComponent").object())) return CastStand::body;
    return person ? CastStand::empty : CastStand::none;
}

// Whether the levels have no pedestrian at all. A spawner that names no body is a fault of the cook, not an empty street.
inline bool empty_street(size_t bodies, size_t spawners) {
    if (!bodies && spawners) throw std::runtime_error("a spawner of pedestrians names no body");
    return !bodies;
}

}  // namespace amr
