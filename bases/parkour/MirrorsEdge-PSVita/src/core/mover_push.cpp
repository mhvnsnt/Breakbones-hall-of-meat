#include "mover_push.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "actor_collision.h"
#include "collision.h"
#include "host_checks.h"
#include "movement.h"
#include "pc_matrix.h"

namespace amr {

bool mover_moves_slow = std::getenv("ME_MOVER_MOVES_SLOW") != nullptr;

namespace {

#if ME_HOST_CHECKS
// ME_CHECK_MOVER_MOVES: ask each pawn both ways.
struct ReachCheck {
    unsigned long long asked = 0, pawns = 0, met = 0, other = 0;
    bool on = std::getenv("ME_CHECK_MOVER_MOVES") != nullptr;
    ~ReachCheck() {
        if (on) std::fprintf(stderr, "ME_CHECK_MOVER_MOVES movers=%llu pawns=%llu reached=%llu other=%llu\n", asked, pawns, met, other);
    }
} reach_check;
#endif

// Kept for the class of the last one, until a class is freed: a later one can get its address.
struct Flag {
    const char* name;
    Class* owner = nullptr;
    Property* prop = nullptr;
    uint64_t generation = 0;
    bool of(Object* o) {
        if (!o || !o->props || !o->cls) return false;
        if (owner != o->cls || generation != class_generation()) {
            owner = o->cls;
            generation = class_generation();
            prop = owner->find_prop(names().make(name));
            if (prop && prop->pk != PropKind::Bool) prop = nullptr;
        }
        return prop && bool_get(prop, o->props + prop->offset);
    }
};

Vec3 minus(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

// Where the mover carries a point that stands still on it. The sums are in the order of the PC (0x00c1328c).
// The PC makes the two matrices with AActor::WorldToLocal (0x00b5f870, called at 0x00c12fdc with the old place)
// and AActor::LocalToWorld (0x00b5f1f0, called at 0x00c130a8 with the new one). Both read PrePivot.
Vec3 carried(World& w, Object* mover, const Vec3& at, const Vec3& from, const Rot3& from_rotation) {
    const float whole = w.get_float(mover, "DrawScale");
    const Vec3 scale = w.get_vec(mover, "DrawScale3D");
    PcPose pose{from, from_rotation, {scale.x * whole, scale.y * whole, scale.z * whole}, w.get_vec(mover, "PrePivot")};
    const auto a = pc_world_to_local(pose, whole, scale);
    pose.location = w.get_vec(mover, "Location");
    pose.rotation = w.get_rot(mover, "Rotation");
    const auto b = pc_local_to_world(pose);
    const Vec3 in{((a.m[0][0] * at.x + a.m[2][0] * at.z) + a.m[1][0] * at.y) + a.m[3][0],
                  ((a.m[2][1] * at.z + a.m[1][1] * at.y) + a.m[0][1] * at.x) + a.m[3][1],
                  ((a.m[2][2] * at.z + a.m[1][2] * at.y) + a.m[0][2] * at.x) + a.m[3][2]};
    return {((b.m[0][0] * in.x + b.m[2][0] * in.z) + b.m[1][0] * in.y) + b.m[3][0],
            ((b.m[2][1] * in.z + b.m[1][1] * in.y) + b.m[0][1] * in.x) + b.m[3][1],
            ((b.m[2][2] * in.z + b.m[1][2] * in.y) + b.m[0][2] * in.x) + b.m[3][2]};
}

// The pawns of the world, looked up again only after an actor came or went.
const std::vector<Object*>& world_pawns(World& w) {
    static const World* owner = nullptr;
    static uint64_t revision = 0, generation = 0;
    static std::vector<Object*> pawns;
    if (owner != &w || revision != w.actor_list_revision() || generation != linker_generation()) {
        owner = &w;
        revision = w.actor_list_revision();
        generation = linker_generation();
        pawns.clear();
        for (auto* actor : w.actors())
            if (actor && actor->cls && w.pawn_class() && actor->is_a(w.pawn_class())) pawns.push_back(actor);
    }
    return pawns;
}

constexpr uint8_t kInterpolating = 7, kRigidBody = 10;

bool physics_mover(World& w, Object* actor) {
    const uint8_t physics = w.get_byte(actor, "Physics");
    return w.get_bool(actor, "bCollideActors") && (physics == kInterpolating || physics == kRigidBody);
}

class LiveSteps final : public PushSteps {
public:
    LiveSteps(World& world, CollisionWorld& geometry, Object* component) : w(world), geometry(geometry), part(component) {}

    std::vector<Object*> reached(Object* mover) override {
        std::vector<Object*> list;
        Vec3 low, high;
        if (!geometry.component_box(part, &low, &high)) return list;
        // An empty broad phase also rules out non-blocking contacts. No push or
        // callback can intervene when no pawn even reaches the box.
        box_clear = !mover_moves_slow;
        // Nearly every pawn is far away, so the boxes come first. None of the questions changes anything.
        for (auto* pawn : world_pawns(w)) {
            if (!mover_moves_slow && (!w.is_live(pawn) || !boxes_meet(actor_shape(w, pawn), low, high))) continue;
            box_clear = false;
            if (blocked(mover, pawn) && touches(pawn, low, high)) list.push_back(pawn);
        }
#if ME_HOST_CHECKS
        if (reach_check.on) {
            std::vector<Object*> again;
            for (auto* pawn : world_pawns(w))
                if (blocked(mover, pawn) && touches(pawn, low, high)) again.push_back(pawn);
            ++reach_check.asked;
            reach_check.pawns += world_pawns(w).size();
            reach_check.met += again.size();
            reach_check.other += again != list;
        }
#endif
        met |= !list.empty();
        return list;
    }
    // The end of 0x00c12f50, after the push: those that the mover covers and does not block.
    void touch(Object* mover) {
        if (box_clear) return;
        Vec3 low, high;
        if (!geometry.component_box(part, &low, &high)) return;
        std::vector<Object*> list;
        for (auto* pawn : world_pawns(w))
            if (w.is_live(pawn) && boxes_meet(actor_shape(w, pawn), low, high) && w.get_bool(pawn, "bCollideActors") &&
                !actor_is_based_on(pawn, mover) && touches(pawn, low, high)) list.push_back(pawn);
        for (auto* pawn : list) {
            if (!w.is_live(mover) || !w.is_live(pawn) || blocked(mover, pawn)) continue;
            met = true;
            mover_touches_pawn(w, mover, pawn);
        }
    }
    bool blocked(Object* mover, Object* pawn) override {
        if (!w.is_live(pawn) || !w.get_bool(pawn, "bCollideActors") || actor_is_based_on(pawn, mover)) return false;
        return actor_blocked_by(mover, pawn, actor_shape(w, pawn).component);
    }
    bool overlaps(Object* pawn, Object*) override {
        Vec3 low, high;
        return w.is_live(pawn) && geometry.component_box(part, &low, &high) && touches(pawn, low, high);
    }
    bool line(Object*, const Vec3& start, const Vec3& end, Vec3* normal) override {
        LineTraceQuery query;
        query.context = part;
        query.accept = only_part;
        SweepHit hit{};
        if (!geometry.line_trace(start, end, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query)) return false;
        *normal = hit.normal;
        return true;
    }
    void move_smooth(Object* pawn, const Vec3& delta) override { me_move_pawn_smooth(w, pawn, delta); }
    void move(Object* pawn, const Vec3& delta) override { me_move_pawn(w, pawn, delta); }
    bool encroaching_on(Object* mover, Object* pawn) override {
        bool veto = false;
        w.event_parms(mover, "EncroachingOn", [&](Function* fn, uint8_t* parms) { fill(fn, parms, pawn); },
                      [&](Function* fn, const uint8_t* parms) {
            if (const auto* ret = fn->return_prop) veto = bool_get(ret, parms + ret->offset);
        });
        return veto;
    }
    void ran_into(Object* mover, Object* pawn) override { tell(mover, "RanInto", pawn); }
    void encroached_by(Object* pawn, Object* mover) override { tell(pawn, "EncroachedBy", mover); }
    bool met = false;

private:
    static bool only_part(const void* wanted, Object*, Object* component, CollisionSource) { return component == wanted; }
    static void fill(Function* fn, uint8_t* parms, Object* other) {
        if (const auto* p = fn->find_prop(names().make("Other"))) std::memcpy(parms + p->offset, &other, sizeof other);
    }
    void tell(Object* who, const char* event, Object* other) {
        if (!w.is_live(who)) return;
        w.event_parms(who, event, [&](Function* fn, uint8_t* parms) { fill(fn, parms, other); });
    }
    static bool boxes_meet(const ActorShape& shape, const Vec3& low, const Vec3& high) {
        const auto &at = shape.location, &half = shape.half_extent;
        return shape.valid() && at.x + half.x >= low.x && at.x - half.x <= high.x && at.y + half.y >= low.y &&
               at.y - half.y <= high.y && at.z + half.z >= low.z && at.z - half.z <= high.z;
    }
    bool touches(Object* pawn, const Vec3& low, const Vec3& high) const {
        const auto shape = actor_shape(w, pawn);
        return boxes_meet(shape, low, high) && geometry.overlaps_component(part, shape.location, shape.half_extent);
    }
    World& w;
    CollisionWorld& geometry;
    Object* part;
    bool box_clear = false;
};

Flag blocks_actors{"bBlockActors"}, no_encroach_check{"bNoEncroachCheck"}, stops_boxes{"BlockNonZeroExtent"},
    collides{"bCollideActors"}, part_collides{"CollideActors"};

// The component that meets the pawns, or nothing for a mover that they never feel.
Object* felt_part(World& w, Object* mover, Object* solid) {
    if (!collides.of(mover)) return nullptr;
    if (solid) return part_collides.of(solid) ? solid : nullptr;
    auto* component = w.get_object(mover, "CollisionComponent");
    return part_collides.of(component) && stops_boxes.of(component) ? component : nullptr;
}

// The component that the pawns run into, or nothing for a mover that stops nobody.
Object* solid_part(World& w, Object* mover) {
    if (!blocks_actors.of(mover)) return nullptr;
    auto* component = w.get_object(mover, "CollisionComponent");
    return stops_boxes.of(component) ? component : nullptr;
}

}  // namespace

bool push_reached_pawns(World& w, Object* mover, const Vec3& old_location, const Rot3& old_rotation, PushSteps& steps) {
    if (!physics_mover(w, mover)) return false;
    const auto pawns = steps.reached(mover);
    if (pawns.empty()) return false;
    const Vec3 location = w.get_vec(mover, "Location");
    const Rot3 rotation = w.get_rot(mover, "Rotation");
    const bool turned = rotation.pitch != old_rotation.pitch || rotation.yaw != old_rotation.yaw ||
                        rotation.roll != old_rotation.roll;
    for (auto* pawn : pawns) {
        if (!w.is_live(pawn)) continue;
        bool still = true;
        if (!physics_mover(w, pawn) && w.get_bool(pawn, "bPushedByEncroachers")) {
            Vec3 push = minus(location, old_location);
            if (turned) {
                const Vec3 at = w.get_vec(pawn, "Location");
                const Vec3 way = minus(carried(w, mover, at, old_location, old_rotation), at);
                push = {way.x * 1.5f + push.x, way.y * 1.5f + push.y, way.z * 1.5f + push.z};
            }
            const bool blocks = w.get_bool(mover, "bBlockActors");
            w.set_bool(mover, "bBlockActors", false);
            steps.move_smooth(pawn, push);
            still = steps.overlaps(pawn, mover);
            Vec3 normal;
            if (still && steps.line(mover, w.get_vec(pawn, "Location"), w.get_vec(mover, "Location"), &normal)) {
                const float radius = w.get_float(w.get_object(pawn, "CylinderComponent"), "CollisionRadius");
                const Vec3 out{normal.x * radius, normal.y * radius, (normal.z + .1f) * radius};
                steps.move_smooth(pawn, out);
                push = {out.x + push.x, out.y + push.y, out.z + push.z};
                still = steps.overlaps(pawn, mover);
            }
            w.set_bool(mover, "bBlockActors", blocks);
            if (!w.is_live(pawn)) continue;
            // Back towards the mover, up to the contact.
            if (!still) steps.move(pawn, {push.x * -1.f, push.y * -1.f, push.z * -1.f});
            // APawn::PushedBy (0x00f2e450)
            w.set_bool(pawn, "bForceFloorCheck", true);
        }
        if (still && steps.encroaching_on(mover, pawn)) return true;
        steps.ran_into(mover, pawn);
    }
    for (auto* pawn : pawns)
        if (steps.blocked(mover, pawn)) steps.encroached_by(pawn, mover);
    return false;
}

bool mover_check_encroachment(World& w, Object* mover, const Vec3& old_location, const Rot3& old_rotation, bool* met) {
    if (no_encroach_check.of(mover)) return false;
    auto* solid = solid_part(w, mover);
    auto* felt = w.linker().profile() == GameProfile::MirrorsEdge ? felt_part(w, mover, solid) : nullptr;
    auto* geometry = solid || felt ? collision_world() : nullptr;
    if (!geometry) return false;
    LiveSteps steps(w, *geometry, solid ? solid : felt);
    const bool stopped = solid && push_reached_pawns(w, mover, old_location, old_rotation, steps);
    if (felt && !stopped) steps.touch(mover);
    if (met) *met |= steps.met;
    return stopped;
}

bool mover_caught_child(World& w, Object* mover, Object* child) {
    auto* component = solid_part(w, mover);
    auto* geometry = component ? collision_world() : nullptr;
    // The child is the one that is blocked here, by the mover.
    if (!geometry || !w.is_live(child) || (no_encroach_check.of(mover) && no_encroach_check.of(child)) ||
        !actor_blocked_by(child, mover, component)) return false;
    LiveSteps steps(w, *geometry, component);
    return steps.overlaps(child, mover) && steps.encroaching_on(mover, child);
}

}  // namespace amr
