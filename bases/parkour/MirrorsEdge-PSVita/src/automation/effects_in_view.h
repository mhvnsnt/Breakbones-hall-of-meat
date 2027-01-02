#pragma once
// The particle effects that the player should see now, counted from the actors of the world. The code that draws them has
// no part in it, so a renderer that draws none is found out. Sprites and meshes are apart: they are drawn in two ways.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/movement.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "core/ue_math.h"
#include "core/world.h"

namespace amr::vita {

struct EffectCount { uint16_t sprites = 0, meshes = 0; };

// Emitters placed in the levels that run, near the camera, inside the picture, with nothing between them and the eye.
// `reach` in units. It walks the actors and sends a ray to the nearest ones: for one frame in thirty, not for each.
inline EffectCount effects_in_view(World& w, const PlayerCameraPOV& view, float aspect, float reach = 4000.f) {
    static constexpr size_t kRays = 6;
    struct Found { float distance; Object* actor; const Object* system; Vec3 at; };
    std::vector<Found> found;
    const Class* emitter = w.linker().find_class("Engine.Emitter");
    if (!emitter) return {};
    Vec3 axis[3];
    rot_axes(view.rotation.pitch, view.rotation.yaw, view.rotation.roll, &axis[0].x, &axis[1].x, &axis[2].x);
    const float wide = std::tan(view.fov * .00872665f), high = wide / aspect;
    for (auto* actor : w.actors()) {
        if (!actor || !actor->is_a(emitter) || !w.is_live(actor) || apt::property(actor, "bHidden").flag()) continue;
        const auto* component = apt::property(actor, "ParticleSystemComponent").object();
        const auto* system = apt::property(component, "Template").object();
        const bool runs = apt::property(component, "bIsActive").flag() || apt::property(component, "bAutoActivate").flag();
        if (!system || !runs || apt::property(component, "bWasDeactivated").flag() ||
            apt::property(component, "bWasCompleted").flag() || apt::property(component, "HiddenGame").flag()) continue;
        const Vec3 at = w.get_vec(actor, "Location");
        const Vec3 d{at.x - view.location.x, at.y - view.location.y, at.z - view.location.z};
        const auto along = [&](const Vec3& a) { return d.x * a.x + d.y * a.y + d.z * a.z; };
        const float ahead = along(axis[0]);
        if (ahead < 50.f || ahead > reach || std::fabs(along(axis[1])) > ahead * wide || std::fabs(along(axis[2])) > ahead * high)
            continue;
        found.push_back({ahead, actor, system, at});
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.distance < b.distance; });
    if (found.size() > kRays) found.resize(kRays);
    EffectCount out;
    for (const auto& f : found) {
        if (auto* world = collision_world(); world && world->ray_blocked(view.location, f.at, nullptr, nullptr, RayPurpose::Visibility)) continue;
        const auto emitters = apt::property(f.system, "Emitters");
        for (int i = 0; i < emitters.array().num; ++i) {
            const auto levels = apt::property(emitters.element(i).object(), "LODLevels");
            const auto* level = levels.array().num ? levels.element(0).object() : nullptr;
            if (!level || !apt::property(level, "bEnabled").flag(true)) continue;
            ++(apt::is_a(apt::property(level, "TypeDataModule").object(), "ParticleModuleTypeDataMesh") ? out.meshes : out.sprites);
        }
    }
    return out;
}

}  // namespace amr::vita
