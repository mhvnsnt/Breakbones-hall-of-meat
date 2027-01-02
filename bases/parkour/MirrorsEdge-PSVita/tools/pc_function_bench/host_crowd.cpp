// The walk of the pedestrians. The file is included with other names for the animation tree, the rays and the paths:
// the case answers them.
#include "core/animtree.h"
#include "core/kismet.h"
#include "core/me_navigation.h"
#include "core/me_trace.h"
#include "core/natives_engine.h"
#include "core/skelmesh.h"
#include "host.h"

namespace pcbench {
using namespace amr;
struct CrowdTree {
    std::string key;
    bool set_blend(Object* node, float target, float seconds) {
        const std::string label = node == current->object("action") ? "action" : "speed";
        current->loose("blend." + label + ".count")++;
        current->number("blend." + label + ".target") = target;
        current->number("blend." + label + ".seconds") = seconds;
        return true;
    }
    bool set_anim(Object*, Name name) { return current->loose("clipname") = uint32_t(name.index), true; }
    bool play_anim(Object*, bool loop, float rate, bool, float start, bool) {
        return current->loose("plays") += 1 + (loop || rate != 1.f || start != 0.f) * 100, true;
    }
};
inline CrowdTree* crowd_tree(World&, Object*) { static CrowdTree tree; return &tree; }
inline Object* crowd_path(World&, Vec3, float, Class*, amr::CrowdLinks* = nullptr) { return current->loose("found") ? current->object("path") : nullptr; }
// The box of a mesh, for the case of the neighbours: the component already holds it, in the axes of the world.
inline const MeshBox* crowd_box(const Linker&, Object* mesh) {
    static MeshBox box;
    for (const char* label : {"m0", "m1", "m2"}) {
        auto* component = current->object(label);
        if (current->world.get_object(component, "SkeletalMesh") != mesh) continue;
        std::memcpy(&box, component->props + current->world.prop_of(component, "Bounds")->offset, sizeof(Vec3) * 2);
        return &box;
    }
    return nullptr;
}
inline bool crowd_placed(World&, Object*, Object*, Vec3*, bool = false) { return true; }
inline void keep(const std::string& key, Vec3 v) { for (int k = 0; k < 3; ++k) current->number(key + "+" + std::to_string(4 * k)) = (&v.x)[k]; }
}
namespace amr {
inline std::vector<CollisionHit> crowd_hits(World&, Object*, const Vec3&, const Vec3&, const Vec3&, bool, const ActorLineTrace*) {
    std::vector<CollisionHit> hits(pcbench::current->loose("pit") ? 1 : 0);
    for (auto& hit : hits) hit.actor = pcbench::current->object("volume"), hit.time = 0.f;
    return hits;
}
namespace me_trace {
inline bool crowd_ray(Object*, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit) {
    auto& b = *pcbench::current;
    pcbench::keep("ray.from", from);
    pcbench::keep("ray.to", to);
    b.loose("ray.flags") = flags;
    if (!b.loose("ground.hit")) return false;
    hit.time = b.number("ground.time");
    hit.location = {0, 0, b.number("ground.z")};
    return true;
}
}
}
#define animtree_runtime_for_object pcbench::crowd_tree
#define actor_trace_hits crowd_hits
#define animtree_mesh_box pcbench::crowd_box
#define animtree_component_to_world pcbench::crowd_placed
#define world_ray crowd_ray
#define me_crowd_path pcbench::crowd_path
#include "core/crowd.cpp"
#undef me_crowd_path
#undef world_ray
#undef animtree_component_to_world
#undef animtree_mesh_box
#undef actor_trace_hits
#undef animtree_runtime_for_object

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register step_of("crowd_step", [](Bench& b) {
    return [&b] {
        core_natives_seed(b.loose("seed"));
        for (const char* label : {"action", "speed"}) b.loose(std::string("blend.") + label + ".count") = 0;
        b.loose("plays") = 0;
        // A search replaces the list of the neighbours: each row gets it back.
        auto* agent = b.object("agent");
        auto& near = *reinterpret_cast<ScriptArray*>(agent->props + b.world.prop_of(agent, "NearbyAgents")->offset);
        const ScriptArray given = near;
        near = {};
        array_resize(near, given.num, sizeof(Object*));
        std::memcpy(near.data, given.data, size_t(given.num) * sizeof(Object*));
        step(b.world, b.object("self"), agent, b.number("dt"), 1);  // somebody who is seen: each tick
        array_resize(near, 0, sizeof(Object*));
        near = given;
        b.loose("rand") = core_natives_crt_state();
    };
});
const pcbench::Register near_of("crowd_near", [](Bench& b) {
    return [&b] {
        const Vec3 at{b.number("at+0"), b.number("at+4"), b.number("at+8")};
        const float radius = b.number("radius");
        for (const char* n : {"0", "1", "2"}) {
            auto* other = b.object(std::string("a") + n);
            Member fresh;  // his box is not the one of the last row
            b.loose(std::string("found.a") + n) = crowd_touches(b.world, other, fresh, at, radius * radius);
        }
    };
});
}
