#pragma once

#include "actor_collision.h"
#include "component_time.h"
#include "movement.h"

namespace amr::me_trace {

// One can_walk_to call, one pawn and a fixed blocking trace policy.
// Discard before any script callback or real movement.
class WalkBlockers {
    struct Candidate {
        Object* actor;
        ActorShape shape;
    };
    std::vector<Candidate> actors_;
    bool ready_ = false;

public:
    // The list for this pawn. trace() makes it when nobody has.
    void read(World& world, Object* pawn, const ActorLineTrace& policy);
    bool same(const WalkBlockers& other) const;
    bool trace(World& world, Object* pawn, Vec3 start, Vec3 end, Vec3 extent,
               const ActorLineTrace& policy, CollisionHit* hit);
};

inline bool world_ray(Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit,
                      const Object* sight_target = nullptr) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = flags;
    policy.complex = (flags & 0x20000) != 0;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(source, flags);
    query.filter = &filter;
    if (sight_target) return geometry->ray_blocked(from,to,&query,source,RayPurpose::Sight,sight_target);
    return geometry->line_trace(from, to, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
}

// The same ray for a loose body of the physics library: `part` is its component. Volumes stop it by the rules of bodies.
// `only`: a caller that sends many rays makes the filter once, and can leave more actors out. With the same filter, and nothing
// that moves between them, those rays can share a batch.
inline bool body_ray(Object* source, const Object* part, Vec3 from, Vec3 to, SweepHit& hit, const CollisionActorFilter* only = nullptr, uint64_t batch = 0) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = 0x86;
    auto query = policy.geometry_query();
    const auto filter = only ? CollisionActorFilter{} : blocking_volume_trace_filter(source, policy.flags);
    query.filter = only ? only : &filter;
    query.body = part;
    query.sweep_batch = batch;
    query.nearby_movers = batch != 0;
    query.rules = LineTraceQuery::kBodyRules | policy.flags;
    const auto ask = [&] { return geometry->line_trace(from, to, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query); };
    if (!ask()) return false;
    if (hit.source != CollisionSource::Brush || hit.time > 0.f) return true;
    // The middle of the body is in the volume already: nothing here pushes it out, so it falls as if the volume were not there.
    query.body = nullptr;
    query.rules = 0;
    hit = {};
    return ask();
}

// A box against the same things.
inline bool world_box(Object* source, Vec3 from, Vec3 to, Vec3 extent, uint32_t flags, SweepHit& hit) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = flags;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(source, flags);
    query.filter = &filter;
    return geometry->line_trace(from, to, extent, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
}

// The same ray, and the doors, lifts and other movers. The nearest of the two.
inline bool world_or_mover_ray(World& w, Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit) {
    bool found = world_ray(source, from, to, flags, hit);
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = flags;
    SweepHit mover;
    if (actor_trace(w, source, from, to, {}, false, &mover, &policy) && (!found || mover.time <= hit.time)) {
        hit = mover;
        found = true;
    }
    return found;
}

// The same ray for a caller that only asks whether the world is in the way.
// Rays between which nothing moves can share a batch.
inline bool world_blocks(Object* source, Vec3 from, Vec3 to, uint32_t flags, RayPurpose purpose,
                         uint64_t batch = 0) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = flags;
    policy.complex = (flags & 0x20000) != 0;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(source, flags);
    query.filter = &filter;
    query.sweep_batch = batch;
    query.nearby_movers = batch != 0;
    return geometry->ray_blocked(from, to, &query, source, purpose);
}

inline ActorLineTrace movement_policy(Object* pawn, uint32_t flags) {
    ActorLineTrace policy{pawn, ActorTraceTargets::Blocking};
    policy.flags = flags;
    policy.skip_pawns = !(flags & kTracePawns);
    policy.complex = (flags & 0x20000u) != 0;
    return policy;
}

// What a line check of a move reports: the simple shape of a mesh, and the contact moved back along the way as the
// component does it (0x00dbb52b). Only a caller that has a reason asks for the raw contact.
inline bool movement_hit(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent,
                         uint32_t flags, SweepHit& hit, bool simple_box = true, bool component_time = true,
                         SweepContact contact = SweepContact::Any, uint64_t batch = 0,
                         WalkBlockers* blockers = nullptr, bool nearby_movers = false) {
    const auto policy = movement_policy(pawn, flags);
    auto query = policy.geometry_query();
    query.sweep_batch = batch;
    query.nearby_movers = nearby_movers;
    query.simple_box = simple_box && !(flags & 0x20100u);
    query.simple_line = component_time && !(flags & 0x20100u);
    query.material = true;
    query.bsp_material = (flags & 0x800u) != 0;
    query.past_end = component_time;
    query.first_found = component_time && (flags & 0x200u);
    const auto filter = blocking_volume_trace_filter(pawn, flags);
    query.filter = &filter;
    // With 0x100000 a volume asks where the pawn stands: only a walk in thought keeps him in place.
    if (blockers || !(flags & 0x100000u)) query.rules = LineTraceQuery::kMoveRules | flags;
    // UWorld::MoveActor and a line check run the same LineCheck of each component: a trace that stands for a move
    // must not stop at the inner side of a hull either.
    bool found = collision_world()->line_trace(start, end, extent, &hit, nullptr, -2.f,
                                               contact == SweepContact::Blocking, contact, &query);
    if (found && component_time) component_contact(hit, start, end, extent);
    SweepHit actor;
    const bool blocked = blockers ? blockers->trace(w, pawn, start, end, extent, policy, &actor)
                                  : actor_trace(w, pawn, start, end, extent, true, &actor, &policy);
    if (blocked && (!found || actor.time < hit.time)) {
        hit = actor;
        found = true;
    }
    // Two-sided ALC3 rays retain the triangle's winding. TdMove needs
    // the contact facing the cast origin (the vent and rail have opposite
    // winding to their walkable side).
    const bool as_on_pc = component_time && collision_world()->component_sweeps() && (!ray_triangles || extent.x != 0.f || extent.y != 0.f || extent.z != 0.f);
    if (found && !as_on_pc && hit.normal.x * (end.x - start.x) + hit.normal.y * (end.y - start.y) +
                 hit.normal.z * (end.z - start.z) > 0.f)
        hit.normal = {-hit.normal.x, -hit.normal.y, -hit.normal.z};
    return found;
}

}  // namespace amr::me_trace
