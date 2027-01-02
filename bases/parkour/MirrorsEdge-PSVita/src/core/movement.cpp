// Pawn physics and rotation (movement.h): the APawn walking/falling pass over
// the level collision world.
#include "movement.h"
#include "bound_reads.h"
#include "host_checks.h"
#include "me_matinee.h"
#include "me_navigation.h"
#include "me_parkour.h"
#include "me_zipline.h"
#include "me_trace.h"
#include "me_world.h"
#include "level_collision.h"

#include "perf.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

#include "linker.h"
#include "names.h"
#include "natives_engine.h"
#include "particle_source.h"
#include "props.h"
#include "player.h"
#include "world.h"
#include "actor_collision.h"
#include "detmath.h"
#include "ue_math.h"

namespace amr {
#ifdef __vita__
bool me_names_slow = false;
bool me_mover_slow = false;
bool me_no_hull_push = false;
#else
bool me_names_slow = std::getenv("ME_NAMES_SLOW") != nullptr;
bool me_mover_slow = std::getenv("ME_MOVER_SLOW") != nullptr;
bool me_no_hull_push = std::getenv("ME_NO_HULL_PUSH") != nullptr;
#endif

namespace { bool use_retail_extent = false; }
bool retail_extent_enabled() { return use_retail_extent; }
void set_retail_extent(bool enabled) { use_retail_extent = enabled; }

RetailStepOpening retail_step_opening(float normal_z, float approach, float accumulated,
                                      float limit, float walkable, bool walking) {
    if (normal_z <= .1f && accumulated > limit) return RetailStepOpening::Refused;
    if (approach < .08f || normal_z >= walkable) return RetailStepOpening::UpForward;
    return walking ? RetailStepOpening::Skip : RetailStepOpening::SlopedForward;
}

bool retail_step_recurse(float approach, float time, float length_squared) {
    return time < 1.f && approach < .08f && length_squared * time > 144.f;
}

float retail_step_pullback(float distance, bool accurate) {
    return accurate || distance <= 0.f ? 0.f : std::clamp(.1f * distance, .1f, 1.f);
}

static Vec3 runner_velocity(World& w, Object* pawn, Vec3 v) {
    if (!w.get_bool(pawn, "bCanDoTakedownMoves")) return v;  // 0x011ecc31, only the runners of the pursuit
    auto* info = w.world_info();
    return me_runner_velocity(w, pawn, v, w.get_float(info, "TimeSeconds"), actor_gravity_z(w, info));
}

namespace {

CollisionWorld* g_collision = nullptr;
std::unique_ptr<GeometryCollisionWorld> g_level_world;   // traces: every loaded level
std::vector<std::string> g_level_names;
std::unique_ptr<LevelCollisionWorld> g_level_forest;
std::map<const Object*, PawnMovementInfo> g_pawn_info;

// Sweeps one slide may spend, and so the surfaces it can remember.
constexpr int kMaxSlides = 4;
// The most a slide moves the box back out of one surface in one sweep, uu.
constexpr float kMaxLift = 2.f * kContactSkin;
// A remainder this close to a plane, as a share of its length, is along it.
constexpr float kPlaneTolerance = 1e-4f;
// A floor this far below the box, in uu, is the one it already stands on.
constexpr float kRestingDrop = 0.05f;

// AMR_MOVE_TRACE=1 prints every sweep contact the walking/falling pass makes,
// with the triangle, the normal and the remaining delta, for replay analysis.
bool move_trace() {
    static const bool on = std::getenv("AMR_MOVE_TRACE") != nullptr;
    return on;
}

long g_move_tick = -1;  // the last tick_pawn call, for the contact trace

void trace_contact(const char* what, int iteration, const SweepHit& hit, const Vec3& delta,
                   const Vec3& vel) {
    if (!move_trace()) return;
    std::printf(
        "move tick %ld %s i%d t%.4f loc (%.3f, %.3f, %.3f) n (%.4f, %.4f, %.4f) d (%.3f, %.3f, %.3f) "
        "v (%.2f, %.2f, %.2f) %s tri %d actor %s comp %s\n",
        g_move_tick, what, iteration, double(hit.time), double(hit.location.x), double(hit.location.y),
        double(hit.location.z), double(hit.normal.x), double(hit.normal.y),
        double(hit.normal.z), double(delta.x), double(delta.y), double(delta.z),
        double(vel.x), double(vel.y), double(vel.z),
        collision_source_name(hit.source), int(hit.triangle),
        hit.actor ? hit.actor->path().c_str() : "-",
        hit.component ? hit.component->path().c_str() : "-");
    auto* world = dynamic_cast<GeometryCollisionWorld*>(movement_collision());
    Vec3 v[3];
    auto* forest=dynamic_cast<LevelCollisionWorld*>(movement_collision());
    if (hit.triangle >= 0 && ((world && world->geometry.triangle_vertices(size_t(hit.triangle),v)) ||
        (forest && forest->triangle_vertices(size_t(hit.triangle),v)))) {
        std::printf("  tri %d corners (%.3f, %.3f, %.3f) (%.3f, %.3f, %.3f) (%.3f, %.3f, %.3f)\n",
                    int(hit.triangle), double(v[0].x), double(v[0].y), double(v[0].z),
                    double(v[1].x), double(v[1].y), double(v[1].z), double(v[2].x),
                    double(v[2].y), double(v[2].z));
    }
}

float vlen(const Vec3& v) { return detmath::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
float vlen_xy(const Vec3& v) { return detmath::sqrt(v.x * v.x + v.y * v.y); }
float vdot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 vsub(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vadd(const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vmul(const Vec3& a, float s) { return Vec3{a.x * s, a.y * s, a.z * s}; }

// Shortest signed delta between two rotator components (65536 per turn).
int32_t rot_delta(int32_t from, int32_t to) {
    int32_t d = (to - from) & 0xFFFF;
    if (d > 32767) d -= 65536;
    return d;
}

int32_t rot_move(int32_t from, int32_t delta, float max_step) {
    if (std::fabs(float(delta)) <= max_step) return from + delta;
    return from + (delta > 0 ? int32_t(max_step) : -int32_t(max_step));
}

Name may_fall_name() { static const Name value = names().make("MayFall"); return value; }
Name bump_name() { static const Name value = names().make("Bump"); return value; }
Name level_name() { static const Name value = names().make("Level"); return value; }
Name translation_name() { static const Name value = names().make("Translation"); return value; }
Name origin_name() { static const Name value = names().make("Origin"); return value; }
Name delta_time_name() { static const Name value = names().make("DeltaTime"); return value; }

// Linker paths require a string lookup. Bind the small, fixed movement
// class set once per provider, including negative results.
struct MovementClasses {
    const Linker* linker;
    uint64_t generation, revision;
    Class* game_pawn;
    Class* pawn;
    Class* player;
    Class* bot;
    Class* controller;
};

const MovementClasses& movement_classes(World& world) {
    static MovementClasses cached{};
    auto& lk = world.linker();
    const auto generation = linker_generation();
    if (cached.linker != &lk || cached.generation != generation || cached.revision != lk.binding_revision()) {
        cached = {&lk, generation, lk.binding_revision(), lk.find_class("GameFramework.GamePawn"), lk.find_class("TdGame.TdPawn"),
                  lk.find_class("TdGame.TdPlayerPawn"), lk.find_class("TdGame.TdBotPawn"),
                  lk.find_class("Engine.PlayerController")};
    }
    return cached;
}

// --- pawn properties -------------------------------------------------------
float object_float(World& w, Object* object, const char* name, float def) {
    Property* p = w.prop_of(object, name);
    float v = def;
    if (p && p->pk == PropKind::Float && p->size() >= 4 && object->props)
        std::memcpy(&v, object->props + p->offset, 4);
    return v;
}

// The cylinder carries CollisionRadius and CollisionHeight (half height).
Object* pawn_component(World& w, Object* pawn, const char* field = "CollisionComponent") {
    return w.get_object(pawn, field);
}

struct PawnShape {
    float radius = kDefaultCollisionRadius;
    float half_height = kDefaultCollisionHalfHeight;
    uint64_t sweep_batch = 0;
};

// The cylinder is approximated by the axis-aligned box inscribed in it, so a
// box corner never reaches outside the real cylinder: half-size
// (radius/sqrt(2), radius/sqrt(2), CollisionHeight).
Vec3 pawn_extent(const PawnShape& s) {
    const float r = s.radius * 0.70710678f;
    return Vec3{r, r, s.half_height};
}

PawnShape pawn_shape(World& w, Object* pawn) {
    PawnShape s;
    Object* comp = pawn_component(w, pawn);
    if (!comp) return s;
    const float r = object_float(w, comp, "CollisionRadius", s.radius);
    const float h = object_float(w, comp, "CollisionHeight", s.half_height);
    if (r > 0.5f) s.radius = r;
    if (h > 0.5f) s.half_height = h;
    return s;
}

float gravity_z(World& w, Object* pawn) {
    if (Object* pv = w.get_object(pawn, "PhysicsVolume")) {
        Property* gp = w.prop_of(pv, "Gravity");
        if (gp && gp->pk == PropKind::Struct && gp->size() >= 12 && pv->props) {
            Vec3 g{};
            std::memcpy(&g, pv->props + gp->offset, sizeof g);
            if (g.z != 0.f) return g.z;
        }
    }
    Object* wi = w.world_info();
    if (wi) {
        float g = w.get_float(wi, "GlobalGravityZ");
        if (g == 0.f) g = w.get_float(wi, "DefaultGravityZ");
        if (g != 0.f) return g;
    }
    return kDefaultGravityZ;
}

float terminal_velocity(World& w, Object* pawn) {
    if (Object* pv = w.get_object(pawn, "PhysicsVolume")) {
        const float t = object_float(w, pv, "TerminalVelocity", kDefaultTerminalVelocity);
        if (t > 0.f) return t;
    }
    return kDefaultTerminalVelocity;
}

float max_step_height(World& w, Object* pawn) {
    const float v = object_float(w, pawn, "MaxStepHeight", kDefaultMaxStepHeight);
    return v > 0.f ? v : kDefaultMaxStepHeight;
}

float walkable_floor_z(World& w, Object* pawn) {
    const float v = object_float(w, pawn, "WalkableFloorZ", kDefaultWalkableFloorZ);
    return v > 0.f && v <= 1.f ? v : kDefaultWalkableFloorZ;
}

// --- events ----------------------------------------------------------------
void fill_object_parm(Function* fn, uint8_t* parms, const char* name, Object* value) {
    Property* p = fn->find_prop(names().make(name));
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
        std::memcpy(parms + p->offset, &value, sizeof value);
}

void fill_vec_parm(Function* fn, uint8_t* parms, const char* name, const Vec3& value) {
    Property* p = fn->find_prop(names().make(name));
    if (p && p->pk == PropKind::Struct && p->size() >= 12)
        std::memcpy(parms + p->offset, &value, 12);
}

// Height of the pawn above a floor hit's centre, i.e. the contact of the box.
Vec3 box_contact(const SweepHit& hit, float half_height) {
    return Vec3{hit.location.x, hit.location.y, hit.location.z - half_height};
}

void report_wall(World& w, Object* pawn, const SweepHit& hit) {
    w.event_parms(
        pawn, "HitWall",
        [&](Function* fn, uint8_t* p) {
            fill_vec_parm(fn, p, "HitNormal", hit.normal);
            fill_object_parm(fn, p, "Wall", hit.actor);
            fill_object_parm(fn, p, "WallComp", hit.component);
        });
}

void report_bump(World& w, Object* pawn, Object* other, Object* other_component,
                 const Vec3& normal) {
    // The engine sends Bump instead of HitWall when the blocker is an actor
    // with a collision primitive (another pawn, a movable prop). The level's
    // BSP, brushes and placed meshes go through HitWall.
    if (!other) return;
    w.event_parms(pawn, "Bump", [&](Function* fn, uint8_t* p) {
        fill_object_parm(fn, p, "Other", other);
        fill_object_parm(fn, p, "OtherComp", other_component);
        fill_vec_parm(fn, p, "HitNormal", normal);
    });
    w.event_parms(other, "Bump", [&](Function* fn, uint8_t* p) {
        fill_object_parm(fn, p, "Other", pawn);
        fill_object_parm(fn, p, "OtherComp", nullptr);
        fill_vec_parm(fn, p, "HitNormal", normal);
    });
}

void retail_notify_bump(World& w, Object* receiver, Object* other, Object* component,
                        Vec3 normal) {
    if (!w.is_live(receiver)) return;
    if (move_trace()) {
        std::printf("move tick %ld NotifyBump %s <- %s comp %s n (%.9g, %.9g, %.9g)\n",
                    g_move_tick, receiver->path().c_str(), other->path().c_str(),
                    component ? component->path().c_str() : "-", normal.x, normal.y, normal.z);
    }
    auto fill = [&](Function* fn, uint8_t* parms) {
        fill_object_parm(fn, parms, "Other", other);
        fill_object_parm(fn, parms, "OtherComp", component);
        fill_vec_parm(fn, parms, "HitNormal", normal);
    };
    if (receiver->is_a(w.linker().find_class("Engine.Pawn"))) {
        auto* controller = w.get_object(receiver, "Controller");
        bool consumed = false;
        const bool probed = w.vm().is_event_probed(controller, names().make("NotifyBump"));
        if (probed) {
            w.event_parms(controller, "NotifyBump", fill, [&](Function* fn, const uint8_t* parms) {
                if (const auto* result = fn->return_prop) consumed = bool_get(result, parms + result->offset);
            });
        }
        if (move_trace() && controller) {
            auto* bump = w.vm().find_function(controller, bump_name());
            std::printf("move tick %ld Controller.NotifyBump probed=%d consumed=%d Bump=%s\n",
                        g_move_tick, int(probed), int(consumed), bump ? bump->path().c_str() : "-");
        }
        if (consumed) return;
    }
    if (w.is_live(receiver) && w.vm().is_event_probed(receiver, bump_name()))
        w.event_parms(receiver, "Bump", fill);
}

void report_landed(World& w, Object* pawn, const SweepHit& floor, bool notify_controller) {
    const auto fill = [&](Function* fn, uint8_t* parms) {
        fill_vec_parm(fn, parms, "HitNormal", floor.normal);
        fill_object_parm(fn, parms, "FloorActor", floor.actor);
    };
    bool handled = false;
    if (notify_controller) {
        w.event_parms(w.get_object(pawn, "Controller"), "NotifyLanded", fill,
            [&](Function* fn, const uint8_t* parms) {
                if (const auto* result = fn->return_prop) handled = bool_get(result, parms + result->offset);
            });
    }
    if (!handled && w.is_live(pawn))
        w.event_parms(pawn, "Landed", fill);
}

Object* active_special_move(World& world, Object* pawn) {
    const uint8_t index = world.get_byte(pawn, "SpecialMove");
    if (!index) return nullptr;
    const auto* moves = world.prop_of(pawn, "SpecialMoves");
    const auto* inner = moves && moves->pk == PropKind::Array ? prop_inner(moves) : nullptr;
    if (!inner || inner->pk != PropKind::Object) return nullptr;
    const auto& array = *reinterpret_cast<const ScriptArray*>(pawn->props + moves->offset);
    return index < array.num ? static_cast<Object* const*>(array.data)[index] : nullptr;
}

// --- queries ---------------------------------------------------------------
LineTraceQuery pawn_collision_query(World& w, Object* pawn, const CollisionActorFilter& filter,
                                    uint64_t sweep_batch = 0) {
    LineTraceQuery query;
    query.complex = (cooked_collision_flags() || w.linker().profile() == GameProfile::MirrorsEdge) &&
                    w.get_bool(pawn, "bCollideComplex");
    query.filter = filter ? &filter : nullptr;
    query.sweep_batch = sweep_batch;
    query.rules = LineTraceQuery::kPawnRules;
    return query;
}

// MoveActor selects the first blocking contact across level and actor shapes.
bool trace_move(World& w, CollisionWorld* cw, Object* pawn, const Vec3& start,
                const Vec3& delta, const PawnShape& s, SweepHit* hit, bool td_move = false, unsigned move_flags = 0) {
    const bool retail = td_move || use_retail_extent;
    const auto filter = blocking_volume_trace_filter(pawn);
    auto query = pawn_collision_query(w, pawn, filter, s.sweep_batch);
    query.retail_move_extent = retail;
    query.td_move_extent = query.past_end = td_move;
    query.nearby_movers = td_move && s.sweep_batch;
    // 00C1231A adds TRACE_Material (0x800) for MOVE_Material (4).
    if (td_move && (move_flags & 4)) query.material = true;
    const bool ignore_bases = td_move && (move_flags & 1);
    if (ignore_bases) {
        query.context = &pawn;
        query.rules |= 1;
        query.accept = [](const void* source, Object* actor, Object*, CollisionSource) {
            return !actor || !actor_is_based_on(*static_cast<Object* const*>(source), actor);
        };
    } else if (use_retail_extent && w.get_byte(pawn, "Physics") == PHYS_Slide) {
        query.context = pawn;
        query.rules |= 2;
        query.accept = [](const void* source, Object* actor, Object* component, CollisionSource) {
            return retail_move_blocker(static_cast<const Object*>(source), actor, component);
        };
    }
    const bool world_blocked = cw &&
        cw->sweep_cylinder(start, vadd(start, delta), s.radius, s.half_height, hit, &delta, &query);
    if (td_move && world_blocked) {
        // 00C123E2..00C123FE requests the cylinder extent. Component
        // LineCheck owns the pullback, including brushes and BSP.
        me_trace::component_contact(*hit, start, vadd(start,delta), {s.radius,s.radius,s.half_height});
    } else if (retail && world_blocked &&
        (hit->source == CollisionSource::Convex || hit->source == CollisionSource::Box ||
         hit->source == CollisionSource::Sphere)) {
        const float distance = vlen(delta);
        if (distance > 0.f) {
            hit->time = std::max(0.f, hit->time - retail_step_pullback(distance, false) / distance);
            hit->location = vadd(start, vmul(delta, hit->time));
        }
    }
    SweepHit actor_hit;
    perf::Zone zone(perf::kMoveActors);
    if (actor_blocking_sweep(w, pawn, start, vadd(start, delta), s.radius, s.half_height, &actor_hit,
                             retail, ignore_bases) &&
        (!world_blocked || actor_hit.time <= hit->time)) {
        *hit = actor_hit;
        return true;
    }
    return world_blocked;
}

// Drop onto the first walkable surface. A steeper face in the way must
// be cleared by a swept move before the lower floor can support the box.
bool drop_to_floor(World& w, Object* pawn, CollisionWorld& cw, const PawnShape& s, const Vec3& from, float distance,
                   float walkable, SweepHit* out, const Vec3* walking_from = nullptr) {
    const Vec3 end{from.x, from.y, from.z - distance};
    const auto filter = blocking_volume_trace_filter(pawn);
    const auto query = pawn_collision_query(w, pawn, filter, s.sweep_batch);
    // Only walkable-normal triangles can be the floor: a wall that shares the
    // start contact must not take the hit from the surface the pawn stands on.
    // Walking's direct floor line checks use the cylinder dimensions without
    // MoveActor's horizontal inflation.
    // ATdPawn::physWalking (GOG 0x012bfc34) passes both full radii
    // to the direct floor trace on every map. A step-up retry still
    // uses the moving pawn's extent.
    const Vec3 extent = (walking_from || use_retail_extent)
        ? Vec3{s.radius, s.radius, s.half_height} : pawn_extent(s);
    if (!cw.line_trace(from, end, extent, out, nullptr, walkable, true,
                       SweepContact::Blocking, &query)) return false;
    if (out->time * distance <= kRestingDrop) return true;
    SweepHit other;
    if (!cw.line_trace(from, end, extent, &other, nullptr, -2.f, true,
                       SweepContact::Blocking, &query) ||
        other.time >= out->time || other.normal.z >= walkable) return true;

    // At the downhill end of a plank the box can catch the sloping
    // end face between two walkable treads. Only follow it when moving
    // off our current base and away from the face. The lower tread
    // must already have been found within this step.
    if (!walking_from || !other.actor || other.actor != w.get_object(pawn, "Base") ||
        other.normal.z <= 0.f || out->normal.z < walkable ||
        (from.x - walking_from->x) * other.normal.x +
        (from.y - walking_from->y) * other.normal.y <= 0.f) return false;
    SweepHit next;
    if (actor_blocking_sweep(w, pawn, from, other.location, s.radius, s.half_height, &next, use_retail_extent))
        return false;
    // Project the unspent drop onto the side. Sweep the remaining
    // vertical distance only if the slide itself missed the tread.
    const Vec3 down{0, 0, end.z - other.location.z};
    const Vec3 along = vsub(down, vmul(other.normal, vdot(down, other.normal)));
    if (!trace_move(w, &cw, pawn, other.location, along, s, &next)) {
        const Vec3 slide = vadd(other.location, along);
        if (!trace_move(w, &cw, pawn, slide, {0, 0, end.z - slide.z}, s, &next)) return false;
    }
    // The projected foot can leave a narrow tread for the next one.
    // The first blocking hit must still be a walkable world surface
    // inside the original drop, never an intervening actor.
    if (next.normal.z < walkable || next.source == CollisionSource::Synthetic)
        return false;
    *out = next;
    return true;
}

// The sweep starts at the centre but already extends down to the feet.
bool find_floor(World& w, CollisionWorld& cw, Object* pawn, const PawnShape& s,
                const Vec3& loc, SweepHit* out, float fall_distance = -1.f,
                const Vec3* walking_from = nullptr) {
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kMoveFloor);
    const float max_step = max_step_height(w, pawn);
    const float walkable = walkable_floor_z(w, pawn);
    SweepHit hit;
    const bool me = w.linker().profile() == GameProfile::MirrorsEdge;
    const bool falling = me && fall_distance >= 0.f;
    const float distance = walking_from ? retail_step_height(max_step)
                         : me ? (falling ? fall_distance : max_step) + kContactSkin
                              : s.half_height + max_step + .1f;
    if (!drop_to_floor(w, pawn, cw, s, loc, distance, walkable, &hit, walking_from)) return false;
    if (hit.normal.z < walkable) return false;
    // A walkable surface up to MaxStepHeight below the centre is the floor
    // (a ramp or a step the horizontal move reached).
    if (hit.location.z > loc.z + (falling ? kContactSkin : max_step) + 0.05f) return false;
    // The floor probe only repairs resting contact. Recovery from a deep
    // spawn overlap belongs to the swept move, never to an unswept snap.
    if (hit.depth > 0.f && hit.depth <= kMaxLift) hit.location.z += hit.depth / hit.normal.z;
    if (out) *out = hit;
    return true;
}

// A pawn restored inside the roof can straddle two convex faces whose
// nearest escape planes point in opposite directions. A downward sweep
// then reports their sides instead of the floor. Require the actual
// walking surface between the centre and the feet before lifting. The
// PC moves up by 2.15 when floor distance is zero (0x012c0110).
bool recover_me_floor(World& w, CollisionWorld& cw, Object* pawn, const PawnShape& shape,
                      const Vec3& start, const Vec3& loc, SweepHit& floor) {
    const auto filter = blocking_volume_trace_filter(pawn);
    const auto query = pawn_collision_query(w, pawn, filter);
    const float walkable = walkable_floor_z(w, pawn);
    auto overlaps = [&](Vec3 p, SweepHit& hit) {
        const Vec3 feet{p.x, p.y, p.z - shape.half_height + kContactSkin};
        return cw.line_trace(p, feet, {}, &hit, nullptr, walkable, true,
                             SweepContact::Blocking, &query) && hit.time > 0.f;
    };
    SweepHit inside, previous;
    if (!overlaps(loc, inside)) return false;
    // Never use the correction to enter a new obstacle.
    if ((loc.x != start.x || loc.y != start.y || loc.z != start.z) &&
        (!overlaps(start, previous) || previous.actor != inside.actor ||
         previous.component != inside.component)) return false;
    const float depth = inside.location.z + shape.half_height - loc.z;
    const Vec3 lift{0, 0, std::min(depth, 2.15f)};
    SweepHit ceiling;
    if (trace_move(w, &cw, pawn, loc, lift, shape, &ceiling)) return false;
    floor = inside;
    floor.location = vadd(loc, lift);
    // A restore can start well below the surface. Keep resolving it on
    // subsequent ticks, even when the pawn has no horizontal motion.
    if (depth > lift.z) w.set_bool(pawn, "bForceFloorCheck", true);
    return true;
}

struct SlideResult {
    bool full = true;
    int walls = 0;
    SweepHit wall;
    bool floor = false;
    SweepHit floor_hit;
    float leftover = 0.f;  // |remaining delta| when the slide gave up
    Vec3 moved{0.f, 0.f, 0.f};  // the displacement applied, before position rounding
    bool cornered = false;  // stopped with no direction left between its surfaces
    bool retail_stepped = false;
};

// A surface that limits the rest of a slide: its unit normal and how far the
// box still has to move out of it (CollisionHit::depth).
struct SlidePlane {
    Vec3 normal;
    float depth;
};

// Removes the part of `r` that goes into the plane.
Vec3 slide_on(const Vec3& r, const Vec3& n) {
    const float dn = vdot(r, n);
    return dn < 0.f ? vsub(r, vmul(n, dn)) : r;
}

// The part of `r` along the line two planes share. Parallel planes share no
// line and do not limit each other, so `r` is returned unchanged.
Vec3 slide_between(const Vec3& r, const Vec3& a, const Vec3& b) {
    const Vec3 line{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    const float n2 = line.x * line.x + line.y * line.y + line.z * line.z;
    if (!(n2 > 1e-8f)) return r;
    return vmul(line, vdot(r, line) / n2);
}

// True when `r` heads into the plane by more than float rounding leaves.
bool enters(const Vec3& r, const Vec3& n) { return vdot(r, n) < -kPlaneTolerance * vlen(r); }

Vec3 unit_vector(Vec3 v) {
    const float len = vlen(v);
    return len > 1e-8f ? vmul(v, 1.f / len) : Vec3{};
}

bool retail_step_eligible(World& w, Object* pawn, const SweepHit& hit) {
    return !hit.actor || hit.actor == w.get_object(pawn, "Base") ||
           !w.prop_of(hit.actor, "bCanStepUpOn") || w.get_bool(hit.actor, "bCanStepUpOn");
}

void retail_step_move(World& w, CollisionWorld* cw, Object* pawn, const PawnShape& shape,
                      Vec3& location, Vec3 delta, SweepHit& hit, const char* phase) {
    if (w.get_byte(pawn, "ArcheTypeID") == 3) delta.x = 0.f;
    hit = {};
    const bool notify = use_retail_extent && w.get_byte(pawn, "Physics") == PHYS_Slide;
    if (vlen(delta) <= 1e-6f || !trace_move(w, cw, pawn, location, delta, shape, &hit)) {
        location = vadd(location, delta);
        hit.time = 1.f;
    } else {
        location = hit.location;
    }
    w.set_vec(pawn, "Location", location);
    if (move_trace()) {
        auto row = hit;
        row.location = location;
        trace_contact(phase, 0, row, delta, notify ? w.get_vec(pawn, "Velocity") : Vec3{});
    }
    if (notify && hit.hit && hit.time < 1.f) {
        retail_move_notify_blocking_hit(w, pawn, hit);
        location = w.get_vec(pawn, "Location");
    }
}

// The walking caller has already committed the incoming hit. Every move
// below consumes its own fraction and shares the same out Hit with stepUp.
void retail_alice_step(World& w, CollisionWorld* cw, Object* pawn, const PawnShape& shape,
                       const Vec3& desired, Vec3 delta, Vec3& location, SweepHit hit,
                       Vec3 up = {0.f, 0.f, 1.f}) {
    const Vec3 down = vmul(up, -retail_step_height(max_step_height(w, pawn)));
    const auto accum = [&] { return w.get_float(pawn, "fStepUpAccumZ"); };
    const auto record = [&](float dz) { w.set_float(pawn, "fStepUpAccumZ", accum() + dz); };
    const auto move = [&](Vec3 d, const char* phase) {
        retail_step_move(w, cw, pawn, shape, location, d, hit, phase);
    };
    const auto step_down = [&] {
        const float before = location.z;
        move(down, "retail-step-down");
        record(location.z - before);
    };
    const auto notify_wall = [&] {
        if (hit.actor && hit.source == CollisionSource::Synthetic &&
            !(use_retail_extent && w.get_byte(pawn, "Physics") == PHYS_Slide))
            report_bump(w, pawn, hit.actor, hit.component, hit.normal);
        else report_wall(w, pawn, hit);
        location = w.get_vec(pawn, "Location");
        return w.is_live(pawn) && w.get_byte(pawn, "Physics") != PHYS_Falling;
    };

    for (;;) {
        bool owes_down = true;
        const auto opening = retail_step_opening(hit.normal.z, vdot(hit.normal, up), accum(),
                                                  w.get_float(pawn, "fStepUpBugZ"),
                                                  walkable_floor_z(w, pawn),
                                                  w.get_byte(pawn, "Physics") == PHYS_Walking);
        if (opening == RetailStepOpening::Refused) return;
        if (opening == RetailStepOpening::UpForward) {
            const float before = location.z;
            move(vmul(down, -1.f), "retail-step-up");
            move(delta, "retail-step-forward");
            const float rise = location.z - before;
            record(rise);
            w.set_bool(pawn, "bStepUp", rise > 0.f);
        } else if (opening == RetailStepOpening::SlopedForward) {
            auto slope = delta;
            slope.z += vlen(delta) * hit.normal.z;
            move(slope, "retail-step-slope");
            owes_down = false;
        }
        if (hit.time < 1.f) {
            if (retail_step_recurse(vdot(hit.normal, up), hit.time, vdot(delta, delta)) &&
                retail_step_eligible(w, pawn, hit)) {
                if (owes_down) step_down();
                // Down can replace Time, but must have left a blocked Hit
                // for another step to use.
                delta = vmul(delta, std::clamp(1.f - hit.time, 0.f, 1.f));
                if (vlen(delta) <= 1e-6f) return;
                continue;
            }
            if (!notify_wall()) return;
            const Vec3 first_normal = unit_vector({hit.normal.x, hit.normal.y, 0.f});
            Vec3 adjusted = retail_step_project(delta, first_normal, hit.time);
            if (vdot(adjusted, delta) >= 0.f && vdot(adjusted, adjusted) > 0.f) {
                move(adjusted, "retail-step-wall");
                if (hit.time < 1.f) {
                    if (!notify_wall()) return;
                    const float left = 1.f - hit.time;
                    if (vdot(first_normal, hit.normal) <= 0.f) {
                        adjusted = vmul(slide_between(adjusted, hit.normal, first_normal), left);
                        if (vdot(adjusted, desired) < 0.f) adjusted = vmul(adjusted, -1.f);
                    } else {
                        adjusted = vmul(vsub(adjusted, vmul(hit.normal, vdot(adjusted, hit.normal))), left);
                        if (vdot(adjusted, desired) <= 0.f) adjusted = {};
                    }
                    move(adjusted, "retail-step-two-walls");
                }
            }
        }
        if (owes_down) step_down();
        return;
    }
}

// One move with sliding (docs/MOVEMENT.md): sweep, advance to the contact,
// keep the part of the remaining delta that every surface hit so far allows,
// and repeat. A walking move stays in its support plane, which is the last
// walkable surface it hit or else the horizontal plane. A falling move slides
// in 3D. `wall` records the last blocking surface that is not walkable.
SlideResult slide_move(World& w, CollisionWorld* cw, Object* pawn, const PawnShape& s,
                       Vec3* loc, Vec3* vel, Vec3 delta, bool walking,
                       const SweepHit* first = nullptr, bool retail_step = false) {
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kMoveSlide);
    SlideResult out;
    const float walkable_z = walkable_floor_z(w, pawn);
    SlidePlane support{Vec3{0.f, 0.f, 1.f}, 0.f};
    bool on_floor = false;  // the support is a surface this move hit
    SlidePlane planes[kMaxSlides];
    int count = 0;
    Vec3 lift{0.f, 0.f, 0.f};
    const Vec3 requested = delta;
    for (int iteration = 0; iteration < kMaxSlides; ++iteration) {
        const Vec3 move = vadd(delta, lift);
        if (vlen(move) < 1e-4f) return out;
        SweepHit hit;
        bool blocked;
        if (iteration == 0 && first) {
            hit = *first;
            blocked = first->hit;
        } else {
            blocked = trace_move(w, cw, pawn, *loc, move, s, &hit);
        }
        // A jumping cylinder can start against a vertical seam in its
        // takeoff ramp. Try the same displacement Z first, without adding
        // any lift. Both legs must clear the full cylinder and actors.
        if (blocked && !walking && iteration == 0 && move.z > 0 && hit.time == 0 &&
            (hit.source == CollisionSource::StaticMesh || hit.source == CollisionSource::Convex) &&
            std::fabs(hit.normal.z) < .1f &&
            w.linker().profile() == GameProfile::MirrorsEdge && w.get_byte(pawn, "MovementState") == 11) {
            const Vec3 rise{0, 0, move.z};
            SweepHit obstacle;
            if (!trace_move(w, cw, pawn, *loc, rise, s, &obstacle) &&
                !trace_move(w, cw, pawn, vadd(*loc, rise), {move.x, move.y, 0}, s, &obstacle))
                blocked = false;
        }
        if (!blocked) {
            *loc = vadd(*loc, move);
            out.moved = vadd(out.moved, move);
            return out;
        }
        out.full = false;
        trace_contact("hit", iteration, hit, move, *vel);
        const bool touching = hit.time <= 1e-4f;
        if (!touching) {
            *loc = hit.location;
            out.moved = vadd(out.moved, vmul(move, hit.time));
        }
        const float left = 1.f - std::max(0.f, std::min(1.f, hit.time));
        Vec3 rem = vmul(delta, left);
        support.depth *= left;
        for (int i = 0; i < count; ++i) planes[i].depth *= left;

        const SlidePlane contact{hit.normal, hit.depth};
        const bool floor = hit.normal.z >= walkable_z;
        if (use_retail_extent && !walking && floor && hit.time < 1.f) {
            // Like APawn::physFalling, stop on the first walkable MoveActor
            // hit, including a wall-adjust retry. Do not slide past it.
            out.floor = true;
            out.floor_hit = hit;
            return out;
        }
        if (retail_step && !floor && retail_step_eligible(w, pawn, hit)) {
            const Vec3 contact_start = *loc;
            retail_alice_step(w, cw, pawn, s, requested, rem, *loc, hit);
            out.moved = vadd(out.moved, vsub(*loc, contact_start));
            out.retail_stepped = true;
            return out;
        }
        if (floor) {
            // Stop falling into the floor.
            out.floor = true;
            out.floor_hit = hit;
            if (vel->z < 0.f) vel->z = 0.f;
        } else {
            ++out.walls;
            out.wall = hit;
            const float vn = vdot(*vel, hit.normal);
            if (vn < 0.f) *vel = vsub(*vel, vmul(hit.normal, vn));
        }
        if (floor && walking) {
            // The earlier floor stays as an ordinary surface: two walkable
            // slopes that meet in a valley are walked along their crease.
            if (on_floor) planes[count++] = support;
            support = contact;
            on_floor = true;
            rem = slide_on(rem, support.normal);
        } else {
            planes[count++] = contact;
        }

        // The newest surface the remainder still heads into decides the slide.
        bool stuck = false;
        int limit = -1;
        for (int i = count - 1; i >= 0 && limit < 0; --i)
            if (vdot(rem, planes[i].normal) < 0.f) limit = i;
        if (limit >= 0) {
            const Vec3 wanted = rem;
            rem = walking ? slide_between(wanted, support.normal, planes[limit].normal)
                          : slide_on(wanted, planes[limit].normal);
            for (int i = 0; i < count && !stuck; ++i) {
                if (i == limit || !enters(rem, planes[i].normal)) continue;
                // A second surface: a walking move has no direction left.
                // A falling move follows the crease of the two.
                if (walking) {
                    stuck = true;
                } else {
                    rem = slide_between(wanted, planes[limit].normal, planes[i].normal);
                    for (int j = 0; j < count; ++j)
                        if (j != limit && j != i && enters(rem, planes[j].normal)) stuck = true;
                }
            }
        }
        // Sliding off one surface and then another can turn the remainder
        // around. A move never goes against the delta it was asked for.
        if (stuck || vdot(rem, requested) <= 0.f) {
            trace_contact("corner", iteration, hit, rem, *vel);
            rem = Vec3{0.f, 0.f, 0.f};
            out.cornered = true;
        }

        // Move back out of each surface the box has drifted into. A wall
        // pushes a walking box along the support plane.
        lift = on_floor ? vmul(support.normal, std::min(support.depth, kMaxLift))
                        : Vec3{0.f, 0.f, 0.f};
        for (int i = 0; i < count; ++i) {
            if (planes[i].depth <= 0.f) continue;
            Vec3 out_dir = planes[i].normal;
            if (walking)
                out_dir = vsub(out_dir, vmul(support.normal, vdot(out_dir, support.normal)));
            const float along = vdot(out_dir, planes[i].normal);
            if (along < 0.01f) continue;
            lift = vadd(lift, vmul(out_dir, std::min(planes[i].depth / along, kMaxLift)));
        }
        out.leftover = vlen(rem);
        if (vlen(vadd(rem, lift)) < 1e-3f || count == kMaxSlides) return out;
        delta = rem;
    }
    out.full = false;
    return out;
}

// Both resolutions use the same height and forward motion. A failed lift
// has no entry: the retry may need to exclude trim at the feet.
struct RaisedStep {
    Vec3 origin{};
    SweepHit obstacle{};
};

// Sweep up, forward and back down onto a walkable floor. ATdPawn also
// uses this path on an uphill contact to preserve horizontal travel.
// With `slide`, the raised move slides along walls like any other, and the
// step counts only if it ends higher than it began: a step in a corner
// between two walls is still climbed.
bool try_step_up(World& w, CollisionWorld& cw, Object* pawn, const PawnShape& s,
                 const Vec3& loc, const Vec3& delta, const SweepHit& contact, Vec3* out,
                 RaisedStep& attempt, Vec3* vel = nullptr,
                 SlideResult* slide = nullptr, bool foot_overlap = false) {
    const float max_step = max_step_height(w, pawn);
    const float walkable = walkable_floor_z(w, pawn);
    // GOG ATdPawn::stepUp (0x12b7886) adds two units to the sweeps.
    // The extra clearance lets a full-height step have a real down hit.
    const bool me = w.linker().profile() == GameProfile::MirrorsEdge;
    const float probe = me ? retail_step_height(max_step) : max_step;
    // At 0x12b79c2 the lift moves 0.1 uu away from the contact. Even a
    // barely tilted plank edge can block a strictly vertical sweep at t=0.
    const Vec3 away = me ? vmul(contact.normal, .1f) : Vec3{};
    const Vec3 desired_up = vadd(Vec3{loc.x, loc.y, loc.z + probe}, away);
    auto refuse = [&](const char* why, const SweepHit& hit) {
        trace_contact(why, 0, hit, delta, Vec3{0.f, 0.f, 0.f});
        return false;
    };
    SweepHit raised;
    Vec3 up = desired_up;
    const auto* previous = slide && attempt.obstacle.hit ? &attempt.obstacle : nullptr;
    if (previous) {
        up = attempt.origin;
    } else {
        SweepHit actor_hit;
        const auto filter = blocking_volume_trace_filter(pawn);
        const auto query = pawn_collision_query(w, pawn, filter, s.sweep_batch);
        bool world_blocked = cw.line_trace(loc, desired_up, pawn_extent(s), &raised,
                                           nullptr, -2.f, true, SweepContact::Clearance, &query);
        // Low trim already touching the feet can mask the real overhead
        // clearance. On an ME step retry, exclude just the step-height band
        // from the upward sweep. The raised move and drop still use full size.
        if (foot_overlap && world_blocked && raised.time == 0.f &&
            (raised.source == CollisionSource::StaticMesh || raised.source == CollisionSource::Convex) &&
            s.half_height > max_step) {
            const Vec3 offset{0, 0, max_step * .5f};
            SweepHit upper;
            if (!cw.line_trace(vadd(loc, offset), vadd(desired_up, offset), vsub(pawn_extent(s), offset),
                               &upper, nullptr, -2.f, true, SweepContact::Clearance, &query))
                world_blocked = false;
        }
        const bool actor_blocked = actor_blocking_sweep(w, pawn, loc, desired_up, s.radius,
                                                       s.half_height, &actor_hit);
        const bool actor_first = actor_blocked && (!world_blocked || actor_hit.time <= raised.time);
        if (actor_first) raised = actor_hit;
        if (world_blocked || actor_blocked) {
            // UE3's upward MoveActor may stop short. The horizontal move starts
            // at the actual raised position, even under a low lintel.
            up = raised.location;
            up.z = std::clamp(up.z, loc.z, desired_up.z);
            const float rise = up.z - loc.z;
            if (rise <= kContactSkin) return refuse("step-ceiling", raised);
            // The actor box sweep includes touching faces. Leave a skin gap
            // so the horizontal retry can move tangentially under that face.
            if (actor_first) up.z -= kContactSkin;
        }
    }
    // Sweep back to the requested horizontal destination. The separation
    // needed while lifting must not shave speed off every uphill tick.
    const Vec3 forward{delta.x + (loc.x - up.x), delta.y + (loc.y - up.y), delta.z};
    Vec3 top = vadd(up, forward);
    Vec3 speed = vel ? *vel : Vec3{0.f, 0.f, 0.f};
    SlideResult moved;
    if (slide) {
        top = up;
        moved = slide_move(w, &cw, pawn, s, &top, &speed, forward, true, previous);
        if (me) moved.moved = vadd(moved.moved, Vec3{up.x - loc.x, up.y - loc.y, 0.f});
    } else if (trace_move(w, &cw, pawn, up, forward, s, &raised)) {
        // ATdPawn::stepUp slides from this contact. No script or motion
        // callback runs before the raised retry in this walking batch.
        if (s.sweep_batch) attempt = {up, raised};
        return refuse("step-blocked", raised);
    }
    SweepHit floor;
    // Stock stepUp reuses its full Down vector even after a truncated lift.
    if (!drop_to_floor(w, pawn, cw, s, top, probe + (me ? away.z + kContactSkin : 1.f), walkable, &floor))
        return refuse("step-no-floor", floor);
    if (floor.normal.z < (me ? walkable : std::max(walkable, 0.9f))) return refuse("step-sloped", floor);
    const float drop = top.z - floor.location.z;
    if (drop <= 0.01f || drop > probe + 0.5f) return refuse("step-drop", floor);
    if (me && floor.location.z > loc.z + max_step + kContactSkin) {
        // The down sweep lands at the far end of this stride. On a
        // rising plank, measure the lip at the point that stopped us.
        // Count only the slope of that same component. Both sweeps
        // still have to fit in the original MaxStepHeight + 2 probe.
        const auto n = floor.normal;
        const float uphill = -(n.x * (top.x - loc.x) + n.y * (top.y - loc.y));
        if (contact.actor != floor.actor || contact.component != floor.component ||
            (floor.location.z - loc.z - max_step - kContactSkin) * n.z > uphill)
            return refuse("step-drop", floor);
    }
    if (actor_blocking_sweep(w, pawn, top, floor.location, s.radius, s.half_height, &raised))
        return refuse("step-actor", raised);
    if (slide && floor.location.z <= loc.z + kContactSkin && !(me && moved.full))
        return refuse("step-level", floor);
    *out = Vec3{top.x, top.y, floor.location.z};
    if (slide) {
        *vel = speed;
        *slide = moved;
    }
    return true;
}

// BSP hits in this runtime use the native Level object for WorldInfo.
// It has Actor storage but doesn't inherit the Actor class properties.
bool me_world_support(World& w, Object* base) {
    if (!base || !base->cls) return false;
    if (base == w.world_info() || base->cls->name == level_name()) return true;
    return w.is_live(base) && w.get_bool(base, "bWorldGeometry") && w.get_bool(base, "bCollideActors");
}

// ATdPawn::physWalking (0x012bfac7). Only reuse a contact on unchanged
// world geometry. Actor input, rotation, touches and timers still run.
bool me_resting_floor(World& w, Object* pawn, Vec3 pos, Vec3 delta, const PawnMovementInfo& info) {
    if (!info.on_floor || std::fabs(delta.x) >= 1.e-4f || std::fabs(delta.y) >= 1.e-4f ||
        std::fabs(delta.z) >= 1.e-4f || w.get_bool(pawn, "bForceFloorCheck")) return false;
    auto* base = w.get_object(pawn, "Base");
    if (!me_world_support(w, base)) return false;
    const auto offset = vsub(pos, w.get_vec(base, "Location"));
    const auto saved = w.get_vec(pawn, "RelativeLocation");
    return offset.x == saved.x && offset.y == saved.y && offset.z == saved.z &&
           w.get_vec(pawn, "Floor").z >= walkable_floor_z(w, pawn);
}

// --- property writes -------------------------------------------------------
void set_floor(World& w, Object* pawn, const PawnShape& s, const SweepHit& floor) {
    // Both EnlargeCollision and SlideOffLedge read the normal stored by
    // ATdPawn::physWalking (GOG 0x12bfc91). Other profiles use the point.
    const bool me = w.linker().profile() == GameProfile::MirrorsEdge;
    w.set_vec(pawn, "Floor", me ? floor.normal : box_contact(floor, s.half_height));
    update_actor_base(w, pawn, floor.actor);
    if (me && me_world_support(w, floor.actor) && w.get_object(pawn, "Base") == floor.actor) {
        w.set_vec(pawn, "RelativeLocation", vsub(floor.location, w.get_vec(floor.actor, "Location")));
        if (floor.depth > kMaxLift) w.set_bool(pawn, "bForceFloorCheck", true);
    }
}

bool notify_pawn_landed(World& w, Object* pawn, const SweepHit& floor, PawnMovementInfo* info) {
    // APawn::processLanded offers both callbacks the pretransition physics
    // and impact velocity, with the unit floor normal visible in script.
    info->on_floor = true;
    info->floor_normal = floor.normal;
    ++info->landings;
    w.set_vec(pawn, "Floor", floor.normal);
    report_landed(w, pawn, floor, true);
    return w.is_live(pawn);
}

void finish_pawn_landing(World& w, Object* pawn, const PawnShape& shape, const SweepHit& floor,
                          PawnMovementInfo* info) {
    if (w.get_byte(pawn, "Physics") == PHYS_Walking) {
        set_floor(w, pawn, shape, floor);
        auto velocity = w.get_vec(pawn, "Velocity");
        velocity.z = 0.f;
        w.set_vec(pawn, "Velocity", velocity);
    } else {
        info->on_floor = false;
    }
}

void notify_post_landed(World& w, Object* pawn) {
    auto* controller = w.get_object(pawn, "Controller");
    if (w.get_bool(controller, "bNotifyPostLanded")) w.event(controller, "NotifyPostLanded");
}

// --- the two physics states ------------------------------------------------
// AlicePawn Walking tail (retail 0x82AD27F8-0x82AD286C, SPEC-W1-alice-lockon-
// locomotion): dispatch the controller's UpdateLockonDeltaRot through its
// current state, then add a nonzero LockonModeDeltaYaw to the pawn yaw with the
// existing pitch and roll. No per-second cap or DeltaTime factor applies.
void lockon_walking_tail(World& w, Object* pawn) {
    static Class* alice_pawn = nullptr;
    static Class* alice_controller = nullptr;
    static const Linker* linker = nullptr;
    static uint64_t generation = 0;
    if (linker != &w.linker() || generation != linker_generation()) {
        generation = linker_generation();
        linker = &w.linker();
        alice_pawn = w.linker().find_class("AliceGame.AlicePawn");
        alice_controller = w.linker().find_class("AliceGame.AlicePlayerController");
    }
    if (!alice_pawn || !alice_controller || !pawn->is_a(alice_pawn)) return;
    Object* controller = w.get_object(pawn, "Controller");
    if (!controller || !controller->is_a(alice_controller) || !w.is_live(controller)) return;
    w.event(controller, "UpdateLockonDeltaRot");
    const Property* p = w.prop_of(controller, "LockonModeDeltaYaw");
    if (!p || p->pk != PropKind::Int || !controller->props) return;
    int32_t delta = 0;
    std::memcpy(&delta, controller->props + p->offset, sizeof delta);
    if (!delta) return;
    Rot3 rotation = w.get_rot(pawn, "Rotation");
    rotation.yaw += delta;
    w.set_rot(pawn, "Rotation", rotation);
}

namespace {
// The root-motion inputs of APawn::CalcVelocity: RMM_Velocity (1) or RMM_Accel
// (3) once the mesh's previous mode is not RMM_Ignore (2), unless the pawn
// forces regular velocity. Taking it clears the accumulated RootMotionDelta.
struct RootMotionDrive {
    bool accel_mode = false, velocity_mode = false;
    Vec3 translation{0, 0, 0};
    float magnitude = 0.f;
};

RootMotionDrive take_root_motion(World& w, Object* pawn, float dt) {
    RootMotionDrive drive;
    Object* mesh = nullptr;
    if (const Property* p = w.prop_of(pawn, "Mesh"); p && pawn->props &&
        (p->pk == PropKind::Component || p->pk == PropKind::Object))
        std::memcpy(&mesh, pawn->props + p->offset, sizeof mesh);
    if (!mesh || !mesh->props || dt <= 0.f || w.get_bool(pawn, "bForceRegularVelocity")) return drive;
    const uint8_t mode = w.get_byte(mesh, "RootMotionMode");
    if ((mode != 1 && mode != 3) || w.get_byte(mesh, "PreviousRMM") == 2) return drive;
    const Property* atom = w.prop_of(mesh, "RootMotionDelta");
    const Struct* type = atom ? prop_struct_type(const_cast<Property*>(atom)) : nullptr;
    const Property* translation = type ? type->find_prop(translation_name()) : nullptr;
    if (!translation) return drive;
    std::memcpy(&drive.translation, mesh->props + atom->offset + translation->offset, sizeof drive.translation);
    const Vec3 zero{0, 0, 0};
    std::memcpy(mesh->props + atom->offset + translation->offset, &zero, sizeof zero);
    drive.accel_mode = mode == 3;
    drive.velocity_mode = mode == 1;
    const double x = drive.translation.x, y = drive.translation.y, z = drive.translation.z;
    drive.magnitude = float(std::sqrt((x*x + y*y) + z*z) / dt);  // 00EFC573..00EFC5B5, rounded once
    return drive;
}
}  // namespace

// APawn::CalcVelocity's slide lane in RMM_Accel: with bSlidingToTarget set
// and elapsed below the duration, advance the elapsed clock by dt; at the
// crossing or the exact end clear the flag and both time fields. The lane
// stays active for this calculation and returns SlideToTargetDeltaVel.
Vec3 take_slide_velocity(World& w, Object* pawn, float dt) {
    if (!w.get_bool(pawn, "bSlidingToTarget")) return Vec3{0, 0, 0};
    const float duration = w.get_float(pawn, "SlideToTargetDuration");
    float elapsed = w.get_float(pawn, "SlideToTargetTimeAccumulated");
    if (!(elapsed < duration)) return Vec3{0, 0, 0};
    elapsed += dt;
    if (elapsed >= duration) {
        w.set_bool(pawn, "bSlidingToTarget", false);
        w.set_float(pawn, "SlideToTargetDuration", 0.f);
        w.set_float(pawn, "SlideToTargetTimeAccumulated", 0.f);
    } else {
        w.set_float(pawn, "SlideToTargetTimeAccumulated", elapsed);
    }
    return w.get_vec(pawn, "SlideToTargetDeltaVel");
}

float phys_walking(World& w, Object* pawn, float dt, const PawnShape& s, PawnMovementInfo* info) {
    Vec3 loc = w.get_vec(pawn, "Location");
    Vec3 vel = w.get_vec(pawn, "Velocity");
    Vec3 acc = w.get_vec(pawn, "Acceleration");
    float ground_speed = std::fabs(w.get_float(pawn, "GroundSpeed"));
    if (info->use_desired_speed)
        ground_speed *= std::max(0.f, w.get_float(pawn, "DesiredSpeed"));
    const RootMotionDrive root = take_root_motion(w, pawn, dt);
    if (root.velocity_mode) ground_speed = root.magnitude;
    // A walking pawn has no vertical velocity; the floor holds it up.
    vel.z = 0.f;
    acc.z = 0.f;

    const bool me_walk = !root.accel_mode && !root.velocity_mode &&
        w.linker().profile() == GameProfile::MirrorsEdge;
    const int state = me_walk ? w.get_byte(pawn, "MovementState") : 0;
    const bool me_player_walk = (state == 1 || state == 16 || state == 38 || state == 48) &&
        pawn->is_a(movement_classes(w).player);
    const bool me_bot_walk = state == 1 && !me_player_walk && pawn->is_a(movement_classes(w).bot) &&
        !w.get_bool(pawn, "bForceRMVelocity") && !w.get_bool(pawn, "bForceMaxAccel") &&
        !w.get_bool(w.get_object(pawn, "Controller"), "bPreciseDestination");
    const float acc_size = vlen(acc);
    if (root.accel_mode) {
        // CalcVelocity in RMM_Accel: the animation's world delta over dt is
        // the velocity, plus an active slide's velocity; the acceleration
        // follows it.
        const Vec3 slide = take_slide_velocity(w, pawn, dt);
        vel = Vec3{root.translation.x / dt + slide.x, root.translation.y / dt + slide.y, 0.f};
        w.set_vec(pawn, "Acceleration", Vec3{vel.x / dt, vel.y / dt, 0.f});
    } else if (!root.velocity_mode && w.linker().profile() == GameProfile::MirrorsEdge &&
               pawn->is_a(movement_classes(w).player) &&
               me_precise_walk_velocity(w, pawn, vel, acc, ground_speed, dt)) {
        // Already aimed by UTdMove::PrePerformPhysics, including walking Barge.
    } else if (me_player_walk || me_bot_walk) {
        vel = me_walk_velocity(w, pawn, vel, acc, info->floor_normal, ground_speed, dt, me_bot_walk);
        if (me_bot_walk && w.get_float(pawn, "ThisTick") > 0) vel = runner_velocity(w, pawn, vel);
    } else if (acc_size > 0.0001f) {
        // Acceleration is a force in uu/s^2, as APawn::physWalking integrates
        // it. The script already capped its size at Pawn.AccelRate.
        const float rate = std::max(0.f, std::fabs(w.get_float(pawn, "AccelRate")));
        const float a = rate > 0.f ? std::min(acc_size, rate) : acc_size;
        vel.x += acc.x / acc_size * a * dt;
        vel.y += acc.y / acc_size * a * dt;
        const float speed = vlen_xy(vel);
        if ((info->use_desired_speed || ground_speed > 0.f) && speed > ground_speed) {
            const float k = ground_speed / speed;
            vel.x *= k;
            vel.y *= k;
        }
    } else {
        // GroundFriction from the default physics volume (8 s^-1): the speed
        // loses `friction * dt` of itself each frame, so it decays
        // geometrically while nothing accelerates the pawn.
        const float friction = w.get_object(pawn, "PhysicsVolume")
                                   ? object_float(w, w.get_object(pawn, "PhysicsVolume"),
                                                  "GroundFriction", kDefaultGroundFriction)
                                   : kDefaultGroundFriction;
        const float speed = vlen_xy(vel);
        if (info->native_braking) {
            vel = brake_walking_velocity(vel, dt, friction);
            // CalcVelocity also applies the cooked current speed cap while
            // braking (UpdateAccel changes it to 150 on a half-turn).
            const float braking_speed = vlen_xy(vel);
            if (ground_speed > 0.f && braking_speed > ground_speed)
                vel = vmul(vel, ground_speed / braking_speed);
        } else if (speed > 0.0001f) {
            const float modifier = w.linker().profile() == GameProfile::MirrorsEdge &&
                                   w.get_byte(pawn, "MovementState") == 16 ? me_slide_friction(w, pawn) : 1.f;
            const float left = std::max(0.f, speed * (1.f - friction * modifier * dt));
            const float k = left / speed;
            vel.x *= k;
            vel.y *= k;
        }
    }

    const Vec3 start = loc;
    // ATdPawn::physWalking (PC 0x012bf676) only exempts teleports
    // that happen during this move. This also applies to spawned NPCs.
    const bool me = w.linker().profile() == GameProfile::MirrorsEdge;
    if (me) w.set_bool(pawn, "bJustTeleported", false);
    Vec3 delta{vel.x * dt, vel.y * dt, 0.f};
    CollisionWorld* cw = movement_collision_for(start);
    SlideResult slide;
    if (vlen(delta) > 1e-4f) {
        SweepHit first;
        // A step can probe the same doors repeatedly during lift, forward
        // motion, wall slide and drop. The ME solver here only changes local
        // vectors. HitWall, Bump and the subsequent floor query are outside.
        PawnShape sweep = s;
        if (me && cw) sweep.sweep_batch = cw->next_sweep_batch();
        first.hit = trace_move(w, cw, pawn, start, delta, sweep, &first);
        // GOG physWalking (0x12bf9f8) has already moved to the contact.
        // Only the remaining displacement may pass over a step or ramp.
        const Vec3 step_from = me && first.hit ? first.location : start;
        const Vec3 remaining = me && first.hit ? vmul(delta, 1.f - first.time) : delta;
        const bool can_step = first.hit &&
            (me ? first.normal.z < .08f || first.normal.z >= walkable_floor_z(w, pawn)
                : first.normal.z < walkable_floor_z(w, pawn));
        Vec3 stepped;
        RaisedStep attempt;
        // SP01 enables retail extents, but still needs ATdPawn's step and
        // wall slide. Projecting each horizontal tick onto a walkable ramp
        // bleeds speed, and a skipped Alice step drops the approach to a bevel.
        if (use_retail_extent && !me) {
            slide = slide_move(w, cw, pawn, sweep, &loc, &vel, delta, true, &first, true);
            if (!slide.retail_stepped) w.set_float(pawn, "fStepUpAccumZ", 0.f);
            else if (!w.is_live(pawn) || w.get_byte(pawn, "Physics") != PHYS_Walking)
                return vlen(vsub(loc, start));
        } else if (cw && can_step && !(first.actor && first.source == CollisionSource::Synthetic) &&
                   try_step_up(w, *cw, pawn, sweep, step_from, remaining, first, &stepped, attempt)) {
            loc = stepped;
            slide.full = true;
            slide.moved = delta;
        } else {
            const Vec3 speed = vel;
            slide = slide_move(w, cw, pawn, sweep, &loc, &vel, delta, true, &first);
            // Cornered on the flat: the way on may be up a step beside a wall.
            Vec3 raised_speed = speed;
            SlideResult raised;
            const bool me_wall = me && slide.walls;
            const bool ramp_wall = me_wall && slide.floor && vlen_xy(slide.moved) < vlen_xy(delta) - kContactSkin;
            // A corner can push the pawn sideways or even backwards by
            // the contact skin. Measure progress along the attempted move.
            // Convex trim or a bevel underfoot can deflect the pawn off
            // a narrow beam even before forward motion stops. Preserve
            // tangential motion along glancing vertical mesh contacts.
            const float length = vlen_xy(delta);
            const bool stalled = vdot(slide.moved, delta) < kContactSkin * length;
            const bool facing = vdot(first.normal, delta) < -.7f * length;
            const bool trim = first.source == CollisionSource::Convex || first.normal.z > .5f;
            const bool foot_overlap = me_wall && first.time == 0.f && (trim || (stalled && (!slide.floor || facing)));
            if (cw && (!me || can_step) && (slide.cornered || ramp_wall || foot_overlap) &&
                !(slide.wall.actor && slide.wall.source == CollisionSource::Synthetic) &&
                try_step_up(w, *cw, pawn, sweep, step_from, remaining, first, &stepped, attempt,
                            &raised_speed, &raised, foot_overlap)) {
                loc = stepped;
                vel = raised_speed;
                slide = raised;
                if (me) slide.moved = vadd(vsub(step_from, start), slide.moved);
            }
        }
    } else {
        loc = vadd(loc, delta);
        slide.moved = delta;
    }

    const float moved = vlen(vsub(loc, start));
    if (move_trace() && vlen(delta) > 1.f && moved < 0.1f * vlen(delta))
        std::printf("nomove tick %ld want %.3f got %.3f walls %d leftover %.3f\n",
                    g_move_tick, double(vlen(delta)), double(moved), slide.walls,
                    double(slide.leftover));
    if (slide.walls > 0) {
        info->wall_hits = slide.walls;
        info->wall_hit_total += slide.walls;
        info->last_wall_normal = slide.wall.normal;
        info->last_wall_actor = slide.wall.actor;
        info->last_wall_component = slide.wall.component;
        info->last_wall_source = slide.wall.source;
        info->last_wall_triangle = slide.wall.triangle;
        info->last_wall_time = slide.wall.time;
        // A blocking actor (another pawn, a movable cylinder) is bumped; the
        // level's BSP, brushes and placed meshes are walls.
        if (slide.wall.actor && slide.wall.source == CollisionSource::Synthetic) {
            report_bump(w, pawn, slide.wall.actor, slide.wall.component, slide.wall.normal);
        } else {
            report_wall(w, pawn, slide.wall);
        }
        // The script may leave the walking state from HitWall or Bump.
        if (w.get_byte(pawn, "Physics") != PHYS_Walking) {
            w.set_vec(pawn, "Velocity", vel);
            w.set_vec(pawn, "Location", loc);
            return moved;
        }
    }

    SweepHit floor;
    const bool resting = cw && me && me_resting_floor(w, pawn, start, delta, *info);
    if (me && !resting) w.set_bool(pawn, "bForceFloorCheck", false);
    bool found_floor = cw && !resting && find_floor(w, *cw, pawn, s, loc, &floor, -1.f, me ? &start : nullptr);
    // At a seam a neighbouring, lower roof can replace the missing
    // floor even while the pawn intersects the upper one.
    if (cw && me && !resting &&
        (!found_floor || floor.depth > kMaxLift || w.get_object(pawn, "Base") != floor.actor) &&
        w.get_bool(pawn, "bCollideWorld") && recover_me_floor(w, *cw, pawn, s, start, loc, floor))
        found_floor = true;
    if (resting) {
        info->floor_normal = w.get_vec(pawn, "Floor");
    } else if (found_floor) {
        if (me) loc = floor.location;
        else loc.z = floor.location.z;
        info->on_floor = true;
        info->floor_normal = floor.normal;
        set_floor(w, pawn, s, floor);
    } else if (cw) {
        // No walkable floor within a step: APawn::physWalking switches to
        // falling, and the next tick integrates gravity.
        info->on_floor = false;
        update_actor_base(w, pawn, nullptr);
        if (me) {
            w.set_vec(pawn, "Location", loc);
            actor_set_physics(w, pawn, PHYS_Falling);
        } else w.set_byte(pawn, "Physics", PHYS_Falling);
    }

    // The floor holds a walking pawn up: the slide's projection may have
    // left an upward component, but PHYS_Walking does not move in Z.
    vel.z = 0.f;
    if ((me_bot_walk || (me_player_walk && slide.walls)) && w.get_byte(pawn, "Physics") == PHYS_Walking) {
        // PC 0x012c08c5..0x012c0948 measures each horizontal component.
        // slide_move already removed the inward velocity. Scaling its
        // tangent by the travelled fraction would damp it a second time.
        if (!w.get_bool(pawn, "bJustTeleported")) {
            const float inv_dt = 1.f / dt;
            vel.x = (loc.x - start.x) * inv_dt;
            vel.y = (loc.y - start.y) * inv_dt;
        }
    } else {
        // Live native braking measures distance on the slide itself to
        // avoid rounding slow movement far from the origin. Paced route
        // fixtures keep the position measure their recordings used.
        const float wanted = vlen_xy(delta);
        const float got = info->native_braking
                              ? vlen_xy(slide.moved)
                              : vlen_xy(Vec3{loc.x - start.x, loc.y - start.y, 0.f});
        if (wanted > 1e-3f && got < wanted - 1e-3f) {
            const float k = got / wanted;
            vel.x *= k;
            vel.y *= k;
        }
    }
    w.set_vec(pawn, "Velocity", vel);
    w.set_vec(pawn, "Location", loc);
    // The Walking tail runs only when Walking reaches it; the early returns
    // above and a fall out of Walking bypass it.
    if (w.get_byte(pawn, "Physics") == PHYS_Walking) lockon_walking_tail(w, pawn);
    return vlen(vsub(loc, start));
}

// DoJump stages PendingVelocity until ASM_JumpStart.PlayRise applies it.
bool waiting_for_jump_rise(World& w, Object* pawn, const Vec3& velocity) {
    constexpr uint8_t kJumpStart = 3;   // SM_PHYS_Trans_Jump
    constexpr uint8_t kJumpWindup = 1;  // EMT_Jump
    return velocity.z == 0.f && w.get_byte(pawn, "SpecialMove") == kJumpStart &&
           w.get_byte(pawn, "CurrentJumpStatus") == kJumpWindup &&
           w.get_vec(pawn, "PendingVelocity").z > 0.f;
}

// Legacy movement for other receivers. TdPawn and its subclasses enter
// TdPhysics::fall via startNewPhysics below.
float phys_falling(World& w, Object* pawn, float dt, const PawnShape& s, PawnMovementInfo* info) {
    Vec3 loc = w.get_vec(pawn, "Location");
    Vec3 vel = w.get_vec(pawn, "Velocity");
    if (waiting_for_jump_rise(w, pawn, vel)) return 0.f;
    Vec3 acc = w.get_vec(pawn, "Acceleration");
    const bool me = w.linker().profile() == GameProfile::MirrorsEdge;
    const auto state = me ? w.get_byte(pawn, "MovementState") : 0;
    const bool walking = me && state == 1;
    const float gz = me ? actor_gravity_z(w, pawn) : gravity_z(w, pawn);
    const float terminal = terminal_velocity(w, pawn);

    // APawn::physFalling: RMM_Accel owns horizontal velocity while gravity
    // still controls Z. SlideToTarget is consumed by walking's CalcVelocity.
    const RootMotionDrive root = take_root_motion(w, pawn, dt);
    if (root.accel_mode) {
        vel.x = root.translation.x / dt;
        vel.y = root.translation.y / dt;
        w.set_vec(pawn, "Acceleration", Vec3{0.f, 0.f, 0.f});
    } else {
        vel.x += acc.x * kDefaultAirControl * dt;
        vel.y += acc.y * kDefaultAirControl * dt;
    }
    const float old_z = vel.z;
    vel.z += gz * dt;
    if (vel.z < -terminal) vel.z = -terminal;
    const float fall_speed = vel.z;
    const Vec3 start = loc;
    Vec3 delta{vel.x * dt, vel.y * dt, (me ? .5f * (old_z + vel.z) : vel.z) * dt};
    CollisionWorld* cw = movement_collision_for(start);
    // A PC over-vault starts falling before the cylinder clears the rail.
    // Honor the script's flag before either sweep can dispatch HitWall or
    // Landed. Actor blocking and touches are independent of world geometry.
    if (me && !w.get_bool(pawn, "bCollideWorld"))
        cw = nullptr;
    SlideResult slide;
    if (vlen(delta) > 1e-4f) {
        slide = slide_move(w, cw, pawn, s, &loc, &vel, delta, false);
    } else {
        loc = vadd(loc, delta);
        slide.moved = delta;
    }
    info->falling_ticks++;
    if (slide.walls > 0) {
        info->wall_hits = slide.walls;
        info->wall_hit_total += slide.walls;
        info->last_wall_normal = slide.wall.normal;
        info->last_wall_actor = slide.wall.actor;
        info->last_wall_component = slide.wall.component;
        info->last_wall_source = slide.wall.source;
        info->last_wall_triangle = slide.wall.triangle;
        info->last_wall_time = slide.wall.time;
        if (slide.wall.actor && slide.wall.source == CollisionSource::Synthetic)
            report_bump(w, pawn, slide.wall.actor, slide.wall.component, slide.wall.normal);
        else
            report_wall(w, pawn, slide.wall);
    }

    SweepHit floor;
    const bool swept = use_retail_extent && slide.floor && slide.floor_hit.time < 1.f;
    bool landed = swept;
    if (!use_retail_extent && cw && vel.z <= 0.01f) {
        if (me && !walking) {
            // Probe just the interval the feet traversed. A larger walking
            // step-down here would land the pawn before reaching the floor.
            const Vec3 from{loc.x, loc.y, std::max(start.z, loc.z)};
            landed = find_floor(w, *cw, pawn, s, from, &floor, from.z - loc.z);
            if (!landed && slide.floor && fall_speed <= 0.f) {
                floor = slide.floor_hit;
                floor.location = loc;
                landed = true;
            }
        } else {
            landed = find_floor(w, *cw, pawn, s, loc, &floor);
        }
    }
    if (landed) {
        if (swept) {
            floor = slide.floor_hit;
            trace_contact("fall-landed", 0, floor, delta, vel);
        } else {
            loc.z = floor.location.z;
        }
        w.set_vec(pawn, "Location", loc);
        const bool alice_landing = pawn->is_a(w.linker().find_class("AliceGame.AlicePawn"));
        const bool kynapse_landing = pawn->is_a(w.linker().find_class("AliceGame.AliceGameKynapsePawn"));
        if (!alice_landing && !kynapse_landing) {
            info->on_floor = true;
            info->floor_normal = floor.normal;
            ++info->landings;
            w.set_byte(pawn, "Physics", PHYS_Walking);
            set_floor(w, pawn, s, floor);
            w.set_vec(pawn, "Velocity", {vel.x, vel.y, 0.f});
            report_landed(w, pawn, floor, false);
            return vlen(vsub(loc, start));
        }

        w.set_vec(pawn, "Velocity", {vel.x, vel.y, fall_speed});
        if (!notify_pawn_landed(w, pawn, floor, info)) return vlen(vsub(loc, start));

        if (w.get_byte(pawn, "Physics") == PHYS_Falling)
            w.set_byte(pawn, "Physics", PHYS_Walking);
        finish_pawn_landing(w, pawn, s, floor, info);
        notify_post_landed(w, pawn);
        return vlen(vsub(loc, start));
    }
    info->on_floor = false;
    update_actor_base(w, pawn, nullptr);
    // Falling integrates gravity but a blocked move must not keep reporting
    // the speed it could not apply.
    const float wanted = vlen(delta);
    const float got = info->native_braking ? vlen(slide.moved) : vlen(vsub(loc, start));
    if (!me && wanted > 1e-3f && got < wanted - 1e-3f) {
        const float k = got / wanted;
        vel.x *= k;
        vel.y *= k;
        vel.z *= k;
    }
    w.set_vec(pawn, "Velocity", vel);
    w.set_vec(pawn, "Location", loc);
    return vlen(vsub(loc, start));
}

bool dead_pawn(World& w, Object* pawn) {
    const auto* health = w.prop_of(pawn, "Health");
    int32_t value = 0;
    if (!health || health->pk != PropKind::Int) return false;
    std::memcpy(&value, pawn->props + health->offset, sizeof value);
    return value <= 0;
}

float alice_gravity_z(World& w, Object* pawn) {
    float gravity = actor_gravity_z(w, pawn);
    if (dead_pawn(w, pawn)) gravity *= 2.f;
    if (auto* move = active_special_move(w, pawn))
        gravity *= object_float(w, move, "GravityScale", 1.f);
    return gravity;
}

Object* pawn_physics_volume(World& w, Object* pawn) {
    auto* volume = w.get_object(pawn, "PhysicsVolume");
    return volume ? volume : w.get_object(w.world_info(), "DefaultPhysicsVolume");
}

Vec3 float_fall_velocity(World& w, Object* pawn, const PawnShape& shape, Object* volume,
                         const Vec3& loc, const Vec3& old_velocity, Vec3 acceleration, float dt) {
    float buoyancy = 0.f;
    float friction = 0.f;
    if (w.get_bool(volume, "bWaterVolume")) {
        // Use the host volume collision shape for the vertical depth check.
        const auto water = actor_shape(w, volume);
        const float waterline = water.location.z + water.half_extent.z;
        const float bottom = loc.z - shape.half_height;
        const float depth = water.valid()
            ? std::clamp((waterline - bottom) / (2.f * shape.half_height), 0.f, 1.f) : 1.f;
        buoyancy = w.get_float(pawn, "Buoyancy") * depth;
        friction = w.get_float(volume, "FluidFriction") * depth;
    }
    acceleration.z += alice_gravity_z(w, pawn);
    return vadd(vmul(old_velocity, 1.f - friction * dt), vmul(vmul(acceleration, 1.f - buoyancy), dt));
}

Vec3 bound_float_velocity(World& w, Object* pawn, const Vec3& acceleration, Vec3 velocity) {
    const uint8_t glide = w.get_byte(pawn, "GlideType");
    if (glide <= 1) {
        const float floor = w.get_float(pawn, glide == 0 ? "FloatDownGravityZ" : "GlideDownGravityZ");
        velocity.z = std::max(velocity.z, floor);
    }
    const float speed = vlen_xy(velocity);
    const float max_speed = w.get_float(pawn, "MaxFloatBoundSpeed");
    const float min_speed = w.get_float(pawn, "MinFloatBoundSpeed");
    if (speed > 1e-4f) {
        float bound = speed;
        if (speed > max_speed) bound = max_speed;
        else if (min_speed >= 0.f && speed < min_speed && vlen_xy(acceleration) < 1.f) bound = min_speed;
        velocity.x *= bound / speed;
        velocity.y *= bound / speed;
    }
    return velocity;
}

} // namespace

void retail_move_notify_blocking_hit(World& w, Object* mover, const SweepHit& hit) {
    actor_refresh_collision_components(mover);
    auto* other = hit.actor;
    if (!other || other == mover || !w.is_live(other)) return;
    if (w.get_bool(other, "bWorldGeometry")) {
        // NotifyBumpLevel is a separate native slot with no effect on Alice.
        return;
    }
    if (actor_is_based_on(mover, other)) return;
    auto* component = pawn_component(w, mover);
    retail_notify_bump(w, other, mover, component, hit.normal);
    retail_notify_bump(w, mover, other, hit.component, hit.normal);
}

Vec3 slide_calc_velocity(Vec3 v, Vec3 a, float dt, float friction, float speed, float accel_rate) {
    const float a2 = vdot(a, a);
    if (a2 == 0.f) {
        v = brake_walking_velocity(v, dt, friction);
    } else {
        const float magnitude = detmath::sqrt(a2);
        const Vec3 direction = a2 < 1e-8f ? Vec3{} : a2 == 1.f ? a : vmul(a, 1.f / magnitude);
        if (magnitude > accel_rate) a = vmul(direction, accel_rate);
        v = vsub(v, vmul(vsub(v, vmul(direction, vlen(v))), dt * friction));
        v = vadd(v, vmul(a, dt));
    }
    const float size = vlen(v);
    return size > speed && size > 0.f ? vmul(v, speed / size) : v;
}

float slide_substep(float remaining) {
    return remaining > .05f ? std::min(.05f, remaining * .5f) : remaining;
}

Vec3 slide_floor_drift(Vec3 normal, float walkable, float friction, float gravity, float dt) {
    if (normal.z < walkable || normal.z >= .99f || normal.z * friction >= 3.3f) return {};
    const Vec3 q{0.f, 0.f, gravity * dt * dt / (2.f * std::max(.5f, friction))};
    const Vec3 drift = vsub(q, vmul(normal, vdot(q, normal)));
    return vdot(drift, q) >= 0.f ? drift : Vec3{};
}

float slide_unused_time(float remaining, float step, Vec3 moved, Vec3 delta) {
    const float size = vlen(delta);
    return size > 0.f ? remaining + step * (1.f - std::min(1.f, vlen_xy(moved) / size)) : 0.f;
}

bool slide_can_dispatch(float dt, int iterations) {
    return dt >= .0003f && iterations < 8;
}

Vec3 slide_zone_velocity(Vec3 v, Vec3 zone, float dt) {
    return vadd(v, vmul(zone, 25.f * dt));
}

bool slide_snap_to_floor(float distance, bool new_base, bool starts_penetrating) {
    return new_base || distance > 2.4f || (distance < 1.9f && !starts_penetrating);
}

Vec3 slide_steep_nudge(Vec3 normal, float max_step, float distance) {
    const Vec3 rise{0.f, 0.f, max_step};
    return vsub(vadd(vmul(normal, .1f), vsub(rise, vmul(normal, vdot(rise, normal)))),
                Vec3{0.f, 0.f, distance});
}

Vec3 slide_finish_velocity(uint8_t physics, bool teleported, Vec3 v, Vec3 displacement, float dt) {
    if (physics == PHYS_Walking) {
        if (!teleported) v = vmul(displacement, 1.f / dt);
        v.z = 0.f;
    }
    return v;
}

namespace {

Vec3 slide_local_up(World& w, Object* pawn) {
    const auto rot = w.get_rot(pawn, "Rotation");
    float x[3], y[3], z[3];
    rot_axes(rot.pitch, rot.yaw, rot.roll, x, y, z);
    return {z[0], z[1], z[2]};
}

bool slide_has_driver(World& w, Object* pawn) {
    return w.get_object(pawn, "Controller") || w.get_bool(pawn, "bRunPhysicsWithNoController");
}

Vec3 slide_velocity(World& w, Object* pawn, float dt) {
    auto* controller = w.get_object(pawn, "Controller");
    const auto root = take_root_motion(w, pawn, dt);
    auto v = w.get_vec(pawn, "Velocity");
    auto a = w.get_vec(pawn, "Acceleration");
    float modifier = controller && controller->is_a(movement_classes(w).controller)
        ? 1.f : object_float(w, pawn, "DesiredSpeed", 1.f);
    if (w.get_bool(pawn, "bIsCrouched")) modifier *= w.get_float(pawn, "CrouchedPct");
    else if (w.get_bool(pawn, "bIsWalking")) modifier *= w.get_float(pawn, "WalkingPct");
    if (root.accel_mode) {
        v = vadd(vmul(root.translation, 1.f / dt), take_slide_velocity(w, pawn, dt));
        w.set_vec(pawn, "Acceleration", vmul(v, 1.f / dt));
    } else {
        const float cap = std::max(0.f, modifier * w.get_float(pawn, "AccelRate"));
        if (w.get_bool(pawn, "bForceMaxAccel")) {
            auto direction = unit_vector(a);
            if (vdot(direction, direction) == 0.f) direction = unit_vector(v);
            if (vdot(direction, direction) == 0.f) {
                const auto rotation = w.get_rot(pawn, "Rotation");
                float forward[3];
                rot_to_vector(rotation.pitch, rotation.yaw, forward);
                direction = {forward[0], forward[1], forward[2]};
            }
            a = vmul(direction, cap);
            w.set_vec(pawn, "Acceleration", a);
        }
        const float speed = root.velocity_mode ? root.magnitude :
            std::max(0.f, modifier * w.get_float(pawn, "GroundSpeed"));
        v = slide_calc_velocity(v, a, dt, w.get_float(pawn, "SlideFriction"), speed, cap);
    }
    w.set_vec(pawn, "AngularVelocity", {});
    w.set_vec(pawn, "Velocity", v);
    return v;
}

// TdPawn native movement. Keep MoveActor (implicit pawn shape) separate from
// SingleLineCheck (explicit extent and trace mask).
// Shared by nested startNewPhysics calls, including a landing that walks off
// another edge before its caller releases the current sweep (0205684C).
int td_fall_depth = 0;

struct PawnReads {
    explicit PawnReads(Class* cls) : type(cls) {}
    Class* type;
    bound::Byte physics{type, "Physics"};
    bound::Link controller{type, "Controller"};
    bound::Vector location{type, "Location"};
    bound::Vector velocity{type, "Velocity"};
    bound::Vector floor{type, "Floor"};
    bound::Flag b_collide_world{type, "bCollideWorld"};
    bound::Link base{type, "Base"};
    bound::Flag b_hard_attach{type, "bHardAttach"};
    bound::Link base_skel_component{type, "BaseSkelComponent"};
    bound::Scalar this_tick{type, "ThisTick"};
    bound::Vector acceleration{type, "Acceleration"};
    bound::Flag b_force_rm_velocity{type, "bForceRMVelocity"};
    bound::Flag b_force_regular_velocity{type, "bForceRegularVelocity"};
    bound::Vector rm_velocity{type, "RMVelocity"};
    bound::Scalar desired_speed{type, "DesiredSpeed"};
    bound::Flag b_is_crouched{type, "bIsCrouched"};
    bound::Scalar crouched_pct{type, "CrouchedPct"};
    bound::Flag b_is_walking{type, "bIsWalking"};
    bound::Scalar walking_pct{type, "WalkingPct"};
    bound::Scalar accel_rate{type, "AccelRate"};
    bound::Flag b_force_max_accel{type, "bForceMaxAccel"};
    bound::Rotation rotation{type, "Rotation"};
    bound::Flag b_force_max_accel_one_frame{type, "bForceMaxAccelOneFrame"};
    bound::Scalar braking_friction_strength{type, "BrakingFrictionStrength"};
    bound::Byte movement_state{type, "MovementState"};
    bound::Scalar min_walk_friction_modify{type, "MinWalkFrictionModify"};
    bound::Scalar max_walk_friction_modify{type, "MaxWalkFrictionModify"};
    bound::Link physics_volume{type, "PhysicsVolume"};
    bound::Scalar ground_speed{type, "GroundSpeed"};
    bound::Vector relative_location{type, "RelativeLocation"};
    bound::Flag b_force_floor_check{type, "bForceFloorCheck"};
    bound::Flag b_can_jump{type, "bCanJump"};
    bound::Flag b_can_walk_off_ledges{type, "bCanWalkOffLedges"};
    bound::Flag b_just_teleported{type, "bJustTeleported"};
    bound::Scalar target_mesh_translation_z{type, "TargetMeshTranslationZ"};
    bound::Flag b_wants_to_crouch{type, "bWantsToCrouch"};
    bound::Flag b_can_crouch{type, "bCanCrouch"};
    bound::Flag b_try_to_uncrouch{type, "bTryToUncrouch"};
    bound::Scalar uncrouch_time{type, "UncrouchTime"};
    bound::Scalar avg_physics_time{type, "AvgPhysicsTime"};
    bound::Link pending_touch{type, "PendingTouch"};
};

struct TdPhysics {
    World& w;
    Object* pawn;
    PawnShape shape;
    PawnMovementInfo& info;
    std::shared_ptr<const PawnReads> fields = bound::bind<PawnReads>(w, pawn, me_names_slow);

    uint8_t mode() const { return fields->physics(w, pawn); }
    Object* controller() const { return fields->controller(w, pawn); }
    Object* current() const { return me_current_move(w, pawn); }
    Vec3 loc() const { return fields->location(w, pawn); }
    Vec3 velocity() const { return fields->velocity(w, pawn); }
    Vec3 floor() const { return fields->floor(w, pawn); }
    Vec3 extent() const { return {shape.radius, shape.radius, shape.half_height}; }
    bool player() const { return pawn->is_a(movement_classes(w).player); }
    static bool stationary(Vec3 v) {
        return std::fabs(v.x)<.0001f && std::fabs(v.y)<.0001f && std::fabs(v.z)<.0001f;
    }
    // Only the walking substep opens a batch. The position and relative
    // offset written by move() belong to this pawn, never to an InterpActor.
    // End the group before dispatching script or handing a contact to a
    // native. A native can move a door without running any bytecode.
    void begin_sweeps() {
        auto* cw = collision_world();
        shape.sweep_batch = cw && !me_mover_slow ? cw->next_sweep_batch() : 0;
    }
    void end_sweeps() { shape.sweep_batch = 0; }

    SweepHit move(Vec3 d, unsigned flags = 0) {
        auto pos = loc();
        SweepHit h{};
        // 00C1230B: a move of no length asks nobody, not even the hull she stands in.
        if (d.x == 0 && d.y == 0 && d.z == 0) {
            h.time = 1;
            h.location = pos;
            return h;
        }
        auto* geometry = fields->b_collide_world(w, pawn) ? movement_collision_for(pos) : nullptr;
        if (!trace_move(w, geometry, pawn, pos, d, shape, &h, true, flags)) {
            h.time = 1;
            h.location = vadd(pos, d);
        } else {
            // 00C12494..00C12545: a player who began inside a hull goes one unit up and against the move, if she fits there.
            if (h.start_penetrating && player() && !me_no_hull_push) {
                actor_checked_far_move(w, pawn, vadd(pos, me_safe_normal({h.normal.x, h.normal.y, h.normal.z + 2.f})));
                pos = loc();
            }
            // 00C1254A..00C125D3 applies hit.Time to the requested delta,
            // not the rounded trace endpoint or the component hit location.
            h.location = vadd(pos, vmul(d, h.time));
        }
        w.set_vec(pawn, "Location", h.location);
        if ((d.x != 0 || d.y != 0 || d.z != 0) && info.moves.size() < 64)
            info.moves.push_back({pos, d, h.time, shape.radius, shape.half_height});
        // 00C120AB returns early for a zero delta. 00C12BF8..C86 refreshes the
        // offset from Base after any other move. SetBase leaves it alone.
        if (d.x != 0 || d.y != 0 || d.z != 0) {
            auto* base = fields->base(w, pawn);
            if (base && !fields->b_hard_attach(w, pawn) && !fields->base_skel_component(w, pawn))
                w.set_vec(pawn, "RelativeLocation", vsub(h.location, w.get_vec(base, "Location")));
        }
        if (move_trace()) trace_contact("td-move", 0, h, d, velocity());
        // 00C12CAC..00C12E66: every move that ends at an actor tells him and then the pawn. A brush of the level
        // has no actor here. The PC gives it the WorldInfo, which is world geometry.
        if (h.hit && h.actor && h.actor->is_a(w.actor_class()) && !w.get_bool(h.actor, "bWorldGeometry")) {
            const bool walking = shape.sweep_batch != 0;
            end_sweeps();
            retail_move_notify_blocking_hit(w, pawn, h);
            if (walking && mode() == PHYS_Walking) begin_sweeps();
        }
        return h;
    }
    SweepHit trace(Vec3 from, Vec3 to, Vec3 box, SweepContact contact = SweepContact::Any,
                   uint32_t mask = 0x20df) {
        SweepHit h{};
        if (!collision_world() || !me_trace::movement_hit(w, pawn, from, to, box, mask, h, true, true,
                contact, shape.sweep_batch, nullptr, shape.sweep_batch != 0)) {
            h = {};
            h.time = 1;
        }
        return h;
    }
    void rebase(const SweepHit& h) {
        if (h.actor != fields->base(w, pawn)) {
            end_sweeps();
            pawn_set_slide_base(w, pawn, h.actor, h.normal);
        }
    }
    // Where a controller wants its pawn to go, for a wall: vtable +3A4, 00FA4440 of a policeman.
    Vec3 wanted_way(Object* c) const {
        auto* p = w.get_object(c,"Pawn");
        if (!p) return velocity();
        return c->is_a(movement_classes(w).controller)
            ? w.get_vec(p,"Velocity") : vsub(w.get_vec(c,"Destination"),w.get_vec(p,"Location"));
    }
    // 00EF9ED0. True when the script of the controller answers for the wall.
    bool notify_hit_wall(Object* c, Vec3 normal, Object* wall) {
        bool consumed = false;
        w.event_parms(c,"NotifyHitWall",[&](Function* fn,uint8_t* args) {
            fill_vec_parm(fn,args,"HitNormal",normal);
            fill_object_parm(fn,args,"Wall",wall);
        },[&](Function* fn,const uint8_t* args) {
            if (auto* p = fn->return_prop) consumed = bool_get(p,args+p->offset);
        });
        return consumed;
    }
    // 00EFE520, walking path of a pawn without bDirectHitWall. The try as a crouched pawn (bCanCrouch) and
    // AdjustFromWall (bAdjustFromWalls) are switched off for every policeman.
    void walk_into_wall(Object* c, SweepHit h) {
        const auto a = fields->acceleration(w, pawn);
        if (!h.actor || (a.x==0 && a.y==0 && a.z==0)) return;
        h.normal = me_safe_normal(h.normal,true);
        if (vdot(h.normal,me_safe_normal(me_safe_normal(wanted_way(c)),true)) > w.get_float(c,"MinHitWall") ||
            notify_hit_wall(c,h.normal,h.actor) || !w.is_live(pawn)) return;
        move({0,0,-max_step_height(w,pawn)});
        report_wall(w,pawn,h);
    }

    void hit_wall(const SweepHit& h) {
        ++info.wall_hits;
        ++info.wall_hit_total;
        info.last_wall_normal = h.normal;
        info.last_wall_actor = h.actor;
        info.last_wall_component = h.component;
        info.last_wall_source = h.source;
        info.last_wall_triangle = h.triangle;
        info.last_wall_time = h.time;
        const bool walking = shape.sweep_batch != 0;
        end_sweeps();
        // 00EFE520: a pawn is no wall. The move itself has sent the bump.
        if (h.actor && h.actor->is_a(w.pawn_class())) {}
        else if (auto* c = controller(); c && mode() == PHYS_Walking && !w.get_bool(pawn,"bDirectHitWall")) walk_into_wall(c,h);
        else report_wall(w, pawn, h);
        if (walking && mode() == PHYS_Walking) begin_sweeps();
    }

    Vec3 facing() const {
        const auto r = fields->rotation(w, pawn);
        float forward[3];
        rot_to_vector(r.pitch,r.yaw,forward);
        return {forward[0],forward[1],forward[2]};
    }
    // 012B36BE and 00EFCC5E: she brakes in parts of 0.03 s and gets the mean of the speeds after each part.
    static Vec3 brake_speed(Vec3 v, float dt, float friction, float strength) {
        const auto original = v;
        const auto along = [&](Vec3 at) { return (at.y*original.y+at.z*original.z)+at.x*original.x; };
        Vec3 average{};
        for (float left = dt; left > 0;) {
            const float part = std::min(.03f, left);
            left -= part;
            v = vsub(v, vmul(vmul(vmul(vmul(v, 2.f), part), friction), strength));
            if (along(v) > 0) average = vadd(average, vmul(vmul(v, part), 1.f/dt));
        }
        return along(average) < 0 || vdot(average, average) < 100.f ? Vec3{} : average;
    }

    // 012B3050. Walking and both wall modes pass bFluid=bBuoyant=false.
    Vec3 calc_velocity(float dt, float limit, float friction, bool brake, bool fluid = false) {
        // The TdBotPawn override (01233C10) supplies its own time and
        // walking friction before delegating to the same TdPawn calculation.
        if (pawn->is_a(movement_classes(w).bot)) {
            dt = fields->this_tick(w, pawn);
            if (dt == 0) return velocity();
            if (mode()==PHYS_Walking) friction = 8.f;
            const auto v = pawn_velocity(dt, limit, friction, brake, fluid);
            const auto ran = runner_velocity(w, pawn, v);
            if (std::memcmp(&ran, &v, sizeof v)) w.set_vec(pawn, "Velocity", ran);
            return ran;
        }
        return pawn_velocity(dt, limit, friction, brake, fluid);
    }
    Vec3 pawn_velocity(float dt, float limit, float friction, bool brake, bool fluid) {
        auto v = velocity(), a = fields->acceleration(w, pawn);
        auto* mesh = pawn_component(w,pawn,"Mesh");
        const bool force_rm = fields->b_force_rm_velocity(w, pawn);
        const bool base = (!fields->b_force_regular_velocity(w, pawn) &&
            (force_rm || (mesh && w.get_byte(mesh, "RootMotionMode") != 2))) ||
            w.get_bool(controller(), "bPreciseDestination");
        if (base) {
            // 00EFC460 checks forced RM before consuming the mesh delta.
            w.set_vec(pawn,"AngularVelocity",{});
            const auto root = force_rm ? RootMotionDrive{} : take_root_motion(w, pawn, dt);
            if (force_rm) v = fields->rm_velocity(w, pawn);
            else if (root.accel_mode) {
                v = vmul(root.translation,1.f/dt);
                w.set_vec(pawn, "Acceleration", vmul(v, 1.f/dt));
            } else {
                float modifier = fields->controller(w, pawn) &&
                    controller()->is_a(movement_classes(w).controller) ?
                    1.f : fields->desired_speed(w, pawn);
                if (fields->b_is_crouched(w, pawn)) modifier *= fields->crouched_pct(w, pawn);
                else if (fields->b_is_walking(w, pawn)) modifier *= fields->walking_pct(w, pawn);
                float rate = fields->accel_rate(w, pawn)*modifier;
                limit *= modifier;
                if (root.velocity_mode) {
                    // 00EFC601: the rate that gives the speed of the animation within this step.
                    limit = root.magnitude;
                    rate = std::max(rate,limit/dt);
                }
                if (w.get_bool(controller(),"bPreciseDestination")) {
                    const auto d = vsub(w.get_vec(controller(),"Destination"),loc());
                    if (std::abs(d.z)<=shape.half_height && d.x*d.x+d.y*d.y<=shape.radius*shape.radius) {
                        w.set_bool(controller(),"bPreciseDestination",false);
                        a = v = {};
                    } else if (fields->b_force_max_accel(w, pawn)) {
                        const auto dir = me_safe_normal(d);
                        a = vmul(dir,rate);
                        v = vmul(dir,limit);
                    } else v = vmul(d,1.f/dt);
                } else {
                    auto dir = me_safe_normal(a);
                    if (fields->b_force_max_accel(w, pawn) && stationary(a)) {
                        a = vmul(stationary(v) ? facing() : me_safe_normal(v),rate);
                        dir = me_safe_normal(a);
                    } else if ((fields->b_force_max_accel(w, pawn) || root.velocity_mode) && !stationary(a))
                        a = vmul(dir,rate);
                    if (brake && a.x==0 && a.y==0 && a.z==0)
                        v = brake_speed(v,dt,friction,1.f);
                    else {
                        if (vdot(a,a)>rate*rate) a = vmul(me_safe_normal(a),rate);
                        const double x = v.x, y = v.y, z = v.z;
                        const float speed = float(std::sqrt((y*y+x*x)+z*z));
                        v = vsub(v,vmul(vmul(vsub(v,vmul(dir,speed)),dt),friction));
                    }
                    if (fluid) v = vmul(v,1.f-dt*friction);  // 00EFD54A
                    v = vadd(v,vmul(a,dt));
                }
                w.set_vec(pawn,"Acceleration",a);
                if (vdot(v,v)>limit*limit) v = vmul(me_safe_normal(v),limit);
            }
            w.set_vec(pawn, "RMVelocity", v);
            if (auto* m = current()) {
                const auto scale = w.get_vec(m, "RootMotionScale");
                v = {v.x*scale.x, v.y*scale.y, v.z*scale.z};
            }
        } else {
            // 012B3160..012B3194 keeps the product of the two factors in a register: it is rounded once, with the rate and with the limit.
            auto* active = current();
            const double scale = (double)me_move_speed_scale(w, pawn, nullptr) * (active ? w.get_float(active, "SpeedModifier") : 1.f);
            const float rate = float(fields->accel_rate(w, pawn)*scale);
            limit = float(scale*limit);
            if (fields->b_force_max_accel(w, pawn) || fields->b_force_max_accel_one_frame(w, pawn)) {
                w.set_bool(pawn, "bForceMaxAccelOneFrame", false);
                Vec3 dir;
                if (!stationary(a)) dir = me_safe_normal(a);
                else if (!stationary(v)) dir = me_safe_normal(v);
                else dir = facing();
                a = vmul(dir, rate);
                w.set_vec(pawn, "Acceleration", a);
            }
            if (!w.get_bool(current(), "bUsePreciseLocation")) {
                if (brake && a.x == 0 && a.y == 0 && a.z == 0) {
                    v = brake_speed(v, dt, friction, fields->braking_friction_strength(w, pawn));
                } else {
                    if (vdot(a,a) > rate*rate) {
                        a = vmul(me_safe_normal(a), rate);
                        w.set_vec(pawn, "Acceleration", a);
                    }
                    auto drag = vmul(vmul(v, dt), friction);
                    if (mode() == 12 || mode() == 13) drag.z = 0;
                    else drag = vmul(drag, .1f);
                    v = vsub(v, drag);
                }
            }
            if (fluid) v = vmul(v, 1.f - dt*friction);  // 012B3C06
            v = vadd(v, vmul(a, dt));
            if (vdot(v,v) > limit*limit) v = vmul(me_safe_normal(v), limit);
            w.set_vec(pawn, "RMVelocity", v);
        }
        w.set_vec(pawn, "Velocity", v);
        return v;
    }

    void leave_wall(uint8_t original, bool event_first) {
        if (event_first) w.event(pawn, "FallingOffWall");
        if (mode() == original) actor_set_physics(w, pawn, PHYS_Falling);
        if (!event_first) w.event(pawn, "FallingOffWall");
    }

    // 012B4550
    void climb_step(Vec3 delta, SweepHit h) {
        const auto out = vmul(floor(), w.get_float(pawn, "MaxWallStepHeight"));
        if (vdot(floor(), h.normal) < .95f) {
            move(out);
            h = move(delta);
            if (h.time < 1 && vdot(floor(), h.normal) < .95f) {
                move(vmul(delta, -(1-h.time)));
                move(vmul(out, -1));
                if (mode() == 13) {
                    w.event(pawn, "FallingOffWall");
                    actor_set_physics(w,pawn,PHYS_Falling);
                }
                auto v = velocity();
                v.z = 0;
                w.set_vec(pawn,"Velocity",v);
                return;
            }
        }
        if (h.time < 1 && vdot(floor(), h.normal) < .95f) {
            w.set_vec(pawn,"Floor",h.normal);
            move(vsub(delta,vmul(h.normal,vdot(delta,h.normal))));
        }
    }

    // 012B3E50
    void run_step(Vec3 delta, SweepHit h) {
        const auto inward = vmul(floor(), -w.get_float(pawn, "MaxWallStepHeight"));
        if (h.normal.z > .707f && mode() == 12) {
            report_landed(w, pawn, h, false);
            actor_set_physics(w, pawn, PHYS_Walking);
            return;
        }
        if (h.normal.z < -.707f && mode() == 12) {
            hit_wall(h);
            w.event(pawn,"FallingOffWall");
            actor_set_physics(w,pawn,PHYS_Falling);
            return;
        }
        if (vdot(floor(), h.normal) < .1f) {
            move(vmul(inward,-1));
            h = move(delta);
        }
        if (h.time < 1) {
            if (vdot(floor(), h.normal) < .4f) {
                move(inward);
                w.event(pawn,"FallingOffWall");
                actor_set_physics(w,pawn,PHYS_Falling);
                return;
            }
            // Rotate the old tangent frame about the two planes' intersection.
            const auto previous = floor();
            w.set_vec(pawn,"Floor",h.normal);
            auto cross = [](Vec3 a, Vec3 b) {
                return Vec3{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
            };
            const auto axis = me_safe_normal(cross(h.normal,previous));
            const auto tangent = me_safe_normal(cross(axis,previous));
            const auto projected = vadd(vadd(vmul(cross(axis,h.normal),vdot(delta,tangent)),
                                             vmul(axis,vdot(delta,axis))),vmul(h.normal,vdot(delta,previous)));
            if (vdot(projected,delta) >= 0) {
                w.set_bool(pawn,"bJustTeleported",true);
                move(projected);
            }
        }
        move(inward);
    }

    static int azimuth(Vec3 n) {
        return int(std::nearbyint(float(std::atan2((double)n.y, (double)n.x)*10430.2216796875f)));
    }
    void wall(float dt, int iteration, uint8_t original) {
        if (!slide_has_driver(w,pawn)) return;
        const bool run = original == 12;
        const int yaw = run ? azimuth(floor()) : 0;
        if (stationary(floor()) || (!run && velocity().z < 0)) {
            leave_wall(original, true);
            return dispatch(dt, iteration);
        }
        const auto old = velocity();
        auto v = calc_velocity(dt, w.get_float(pawn, "GroundSpeed")*4, me_slide_friction(w,pawn), false);
        const auto start = loc();
        w.set_bool(pawn, "bJustTeleported", false);
        float left = dt;
        if (run) ++iteration;  // 012BBCEF: before the first step too, so a run has one step less than a climb
        while (left > 0 && iteration < 8 && slide_has_driver(w,pawn)) {
            ++iteration;
            const auto max_step = max_step_height(w,pawn);
            const float step = left > .05f && (player() || vdot(v,v)*left*left >
                std::min(max_step*max_step,shape.radius*shape.radius)) ? slide_substep(left) : left;
            left -= step;
            const auto delta = vmul(v,step);
            auto h = move(delta);
            const auto wall_step = w.get_float(pawn, "MaxWallStepHeight");
            if (h.time < 1) {
                auto rest = vmul(delta, 1-h.time);
                if (w.get_bool(pawn, "bIsWallWalking")) {
                    if (run) run_step(rest,h);
                    else climb_step(rest,h);
                } else {
                    bool raised = false;
                    if (run) {
                        const float walkable = walkable_floor_z(w,pawn);
                        if (h.normal.z > walkable) {
                            move({0,0,wall_step});
                            const auto next = move(rest);
                            if (next.time < 1 && next.normal.z < walkable) h.normal = next.normal;
                            // 012BC10E: what is left for the wall is counted from the way down.
                            rest = vmul(delta, 1-move({0,0,-wall_step}).time);
                        }
                        if (h.normal.z < walkable) {
                            raised = true;
                            move({0,0,wall_step});
                            h = move(rest);
                        } else h.time = 1;
                    } else if (!(std::abs(h.normal.z) < .2f)) {
                        leave_wall(original,true);
                        return dispatch(dt,iteration);
                    }
                    if (!run || (h.time < 1 && h.normal.z < walkable_floor_z(w,pawn))) {
                        const auto incoming = velocity();
                        const auto n = h.normal;
                        auto t = vsub(incoming, vmul(n, (incoming.z*n.z+incoming.y*n.y)+incoming.x*n.x));
                        if (!run) {
                            t = vmul(me_safe_normal(t,true), std::sqrt(t.x*t.x+t.y*t.y));
                            w.set_bool(pawn, "bJustTeleported", true);
                        }
                        t.z = incoming.z;
                        w.set_bool(pawn, "bIsWallWalking", true);
                        v = t;
                        w.set_vec(pawn, "Velocity", t);
                        w.event(pawn, "ReachedWall");
                        if (run) w.set_bool(pawn, "bJustTeleported", true);
                    }
                    if (raised) move({0,0,-wall_step});
                }
            }
            const bool attached = w.get_bool(pawn, "bIsWallWalking");
            if (!attached && (!run || !(w.get_float(current(), "MoveActiveTime") > .2f))) continue;
            auto origin = loc(), box = extent();
            const auto toward = vmul(floor(), -(wall_step+2));
            if (run) {
                origin = vadd(origin, vmul(me_safe_normal(velocity(),true),35));
                box = vmul(box,.25f);
                origin.z -= box.z*.75f;
            }
            h = trace(origin, vadd(origin,toward), box);
            if (h.time >= 1 || (run && attached && vdot(floor(),h.normal)<.96f && vdot(h.normal,delta)>0)) {
                if (!run || h.time < 1 || mode() == original) {
                    // 012BCBA6: a run that has met a floor on the way falls too, it does not walk on.
                    leave_wall(run ? mode() : original,!run);
                    return dispatch(dt,iteration);
                }
            } else if (attached) {
                const auto contact = move(toward);
                if (!run && std::abs(h.normal.z) > .2f) {
                    leave_wall(original,false);
                    return dispatch(dt,iteration);
                }
                if (contact.time < 1) h = contact;
                w.set_vec(pawn, "Floor", h.normal);
                rebase(h);
            }
        }
        if (mode() != original) return;
        if (run) {
            auto rot = w.get_rot(pawn, "Rotation");
            rot.yaw = int32_t(uint32_t(rot.yaw) + int16_t(azimuth(floor())-yaw));
            w.set_rot(pawn, "Rotation", rot);
            actor_refresh_collision_components(pawn);
        }
        if (w.get_bool(pawn, "bJustTeleported") || mode() != original) return;
        auto measured = vmul(vsub(loc(),start),1.f/dt);
        if (run && !(vdot(velocity(),velocity()) > vdot(measured,measured))) return;
        if (!run && (old.z > measured.z || old.z >= 0)) measured = vsub(vmul(measured,2),old);
        w.set_vec(pawn, "Velocity", measured);
    }

    // The sums of the PC here go y, z, x.
    static float dot_yzx(Vec3 a, Vec3 b) { return (a.y*b.y+a.z*b.z)+a.x*b.x; }
    static float dot_zyx(Vec3 a, Vec3 b) { return (a.z*b.z+a.y*b.y)+a.x*b.x; }
    static Vec3 unit_zyx(Vec3 v) {
        const auto n = me_safe_normal({v.z,v.y,v.x});
        return {n.z,n.y,n.x};
    }

    // 012B0EC0. Undo the lateral move after testing the forward path.
    // The change in position determines whether visual compensation is owed.
    bool side_probe(Vec3 side, Vec3& delta, SweepHit& h, bool custom, bool check) {
        if ((side.x == 0 && side.y == 0 && side.z == 0) || -dot_yzx(me_safe_normal(delta), h.normal) < .707f) return false;
        const auto start = loc();
        const auto shift = vmul(side,32);
        const auto lateral = move(shift);
        bool success = false;
        if (lateral.time < 1 && lateral.time >= 0) {
            move(vmul(shift,-lateral.time));
        } else {
            if (!check || trace(loc(),vadd(loc(),vmul(me_safe_normal(delta,true),34)),extent()).time >= 1) {
                delta = vmul(delta,1-h.time);
                h = move(delta);
                success = h.time >= 1;
                if (h.time <= .05f && custom) {
                    // 012B13F1 keeps the contact of the last of these moves, also when it is the way down that is blocked.
                    const Vec3 down{0,0,-max_step_height(w,pawn)};
                    h = move(down);
                    if (const float lowered = h.time; lowered > .05f) {
                        h = move(delta);
                        success = h.time >= 1;
                        if (h.time <= .05f) move(vmul(down,-lowered));
                    }
                }
            }
            move(vmul(shift,-1));
        }
        const auto offset = vsub(start,loc());
        const bool teleport = offset.x*offset.x+offset.y*offset.y > delta.x*delta.x+delta.y*delta.y;
        w.set_bool(pawn, "bJustTeleported", teleport);
        if (teleport) {
            end_sweeps();
            me_offset_mesh_xy(w,pawn,offset,true);
            w.set_float(pawn, "EvadeTimer", .2f);
        }
        return success;
    }

    // 012C3790 (player), 01239730 (policeman). Nobody sidesteps a character, except one running policeman
    // another, when neither is in a melee and the other was not passed in the last 1.5 seconds.
    bool may_sidestep(const SweepHit& h) {
        const auto& classes = movement_classes(w);
        if (!h.actor || !h.actor->is_a(classes.game_pawn)) return true;
        if (!pawn->is_a(classes.bot) || !h.actor->is_a(classes.bot)) return false;
        const auto calm = [&](Object* bot) { // 011E8110
            auto* c = w.get_object(bot, "myController");
            return c && (!w.get_bool(c, "bIsInMeleeState") || w.get_float(c, "TimeSincePlayerLookedAtMe") > .05f);
        };
        const float now = w.get_float(w.world_info(), "TimeSeconds");
        if (!(w.get_float(pawn, "VelocityMagnitude2D") > w.get_float(pawn, "AnimationWalkSpeed") + 100.f) ||
            !calm(pawn) || !calm(h.actor) || !(now - w.get_float(h.actor, "EvadedTimeStamp") > 1.5f)) // 011E8140
            return false;
        w.set_float(pawn, "EvadedTimeStamp", now);
        return true;
    }

    // 012B7860. Re-enter with the remaining displacement on a second riser.
    void step_up(Vec3 desired, Vec3 delta, SweepHit& h) {
        const Vec3 down{0,0,-(max_step_height(w,pawn)+2)};
        const float walkable = walkable_floor_z(w,pawn);
        const auto part_along = [](Vec3 d, Vec3 n) { return vsub(d,vmul(n,dot_yzx(d,n))); };
        for (;;) {
            bool side_allowed = true, lowered = false;
            if (h.normal.z < .08f || h.normal.z >= walkable) {
                const auto before = h;
                move(vsub(vmul(h.normal,.1f),down));
                const auto raised = loc();
                h = move(delta);
                if (h.time >= 1 || h.normal.z < walkable) {
                    const auto center = vadd(loc(),w.get_vec(pawn_component(w,pawn),"Translation"));
                    const auto under = trace(center,vadd(center,down),extent(),SweepContact::Blocking);
                    if (under.time < 1 && under.normal.z < walkable) {
                        h = before;
                        move(vsub(raised,loc()));
                        side_allowed = false;
                    }
                }
            } else if (mode() != PHYS_Walking) {
                // 012B7938. A script took the walk away at the wall before: up the slope, and no way down after it.
                const double x = delta.x, y = delta.y, z = delta.z;
                h = move({delta.x,delta.y,float(std::sqrt((x*x+y*y)+z*z)*h.normal.z)+delta.z});
                lowered = true;
            }
            const auto lower = [&] { if (!lowered) h = move(down); };
            if (h.time >= 1) return lower();
            if (retail_step_recurse(h.normal.z,h.time,vdot(delta,delta))) {
                lower();
                delta = vmul(delta,1-h.time);
                continue;
            }
            bool blocked = true;
            if (side_allowed && h.normal.z < walkable && may_sidestep(h)) {
                auto candidate = delta;
                blocked = !side_probe(me_safe_normal(part_along(delta,h.normal),true),candidate,h,
                                      w.get_bool(current(),"bUseCustomCollision"),false);
                if (!blocked) return lower();
            }
            hit_wall(h);
            if (mode() == PHYS_Falling) return;
            const auto n = me_safe_normal({h.normal.x,h.normal.y,0});
            auto along = vmul(part_along(delta,n),1-h.time);
            const auto along_dir = unit_zyx(along);
            if (dot_zyx(along_dir,me_safe_normal(delta)) > .707f) {
                const double x = delta.x, y = delta.y, z = delta.z;
                along = vmul(vmul(along_dir,float(std::sqrt((x*x+y*y)+z*z))),1-h.time);
            }
            if ((along.x*delta.x+along.z*delta.z)+along.y*delta.y < 0) return lower();
            h = move(along);
            if (!side_allowed || h.time >= 1) return lower(); // 012B858A reads the time, not the slope: a floor she meets is a wall too
            const auto flat = me_safe_normal(along,true), facing_wall = me_safe_normal(h.normal,true);
            if ((double)flat.y*facing_wall.y+(double)flat.x*facing_wall.x < -.707 && may_sidestep(h)) {
                const auto lateral = me_safe_normal(vsub(along,vmul(h.normal,dot_zyx(along,h.normal))),true);
                blocked = !side_probe(vmul(lateral,-1),along,h,false,true);
            }
            if (!blocked) return lower();
            hit_wall(h);
            if (mode() == PHYS_Falling) return;
            h = move(two_walls(along,desired,n,h));
            return lower();
        }
    }

    void slide_material(SweepHit& h) {
        auto* c = controller();
        if (!c || !c->is_a(movement_classes(w).controller) ||
            w.get_byte(pawn,"MovementState") == 72) return;
        auto* material = component_hit_physical_material(w,h);
        if (!material) material = w.get_object(h.component,"PhysMaterialOverride");
        auto property = [&](Object* mat) -> Object* {
            auto* prop = w.get_object(mat,"PhysicalMaterialProperty");
            return prop && prop->is_a(w.linker().find_class("TdGame.TdPhysicalMaterialProperty")) ? prop : nullptr;
        };
        auto* prop = property(material);
        if (!prop) prop = property(w.get_object(pawn,"LastFootstepMaterial"));
        if (w.get_bool(prop,"bEnableUncontrolledSlide")) {
            w.set_bool(pawn,"bUncontrolledSlide",true);
            w.set_vec(pawn,"UncontrolledSlideNormal",h.normal);
        }
    }

    // The part of a step that she did not go is given back. After a fall at a wall (012C02F7) the PC works with the length as a
    // float, at an edge (012C0610) with the offsets as floats.
    static float refund(float left, float step, Vec3 from, Vec3 to, Vec3 delta, bool at_wall) {
        const double x = delta.x, y = delta.y, z = delta.z;
        double size = std::sqrt((x*x+z*z)+y*y);
        if (at_wall) size = float(size);
        else if (size==0) return 0;
        const double dx = at_wall ? (double)to.x-from.x : to.x-from.x, dy = at_wall ? (double)to.y-from.y : to.y-from.y;
        const auto fraction = std::sqrt(dy*dy+dx*dx)/size;
        return (1.f-(fraction>=1 ? 1.f : float(fraction)))*step+left;
    }

    void walk(float dt, int iteration) {
        if (float left = 0; walk_steps(dt,iteration,left)) dispatch(left,iteration);
    }

    // 012BEF70. True when another kind of movement has to take the rest of the tick.
    bool walk_steps(float dt, int& iteration, float& left) {
        if (!slide_has_driver(w,pawn)) {
            w.set_vec(pawn,"Velocity",{});
            w.set_vec(pawn,"Acceleration",{});
            return false;
        }
        const auto old_floor = floor();
        auto v = velocity(), a = fields->acceleration(w, pawn);
        const float heading = -vdot(me_safe_normal(old_floor,true),me_safe_normal(v,true));
        const float grade = float(heading*std::sqrt(1.-std::clamp(old_floor.z*old_floor.z,0.f,1.f)));
        const auto state = fields->movement_state(w, pawn);
        const bool sliding = state == 16 || state == 38 || state == 48;
        const auto scale = w.get_float(pawn,sliding ?
            (heading >= 0 ? "UpwardSlideFrictionScale" : "DownwardSlideFrictionScale") :
            (heading >= 0 ? "UpwardWalkFrictionScale" : "DownwardWalkFrictionScale"));
        float factor = (1+scale*grade)*me_slide_friction(w,pawn);
        if (!sliding) factor = std::clamp(factor,fields->min_walk_friction_modify(w, pawn),
                                         fields->max_walk_friction_modify(w, pawn));
        v.z = a.z = 0;
        w.set_vec(pawn,"Velocity",v);
        w.set_vec(pawn,"Acceleration",a);
        auto* volume = fields->physics_volume(w, pawn);
        const float friction = object_float(w, volume,"GroundFriction",kDefaultGroundFriction);
        const float speed = fields->ground_speed(w, pawn);
        v = calc_velocity(dt,speed,friction*factor,true);
        v = vadd(v,vmul(vmul(w.get_vec(volume,"ZoneVelocity"),25),dt));
        v.z = 0;
        const auto start = loc();
        auto* base = fields->base(w, pawn);
        bool checked_may_fall = false;
        const float max_step = max_step_height(w,pawn), drop = max_step+2;
        const float walkable = walkable_floor_z(w,pawn);
        w.set_bool(pawn,"bJustTeleported",false);
        // 012BF5DC..F61A clears one hit for the whole call. It keeps the last
        // floor contact from one substep to the next.
        SweepHit contact{};
        for (left = dt; left > 0 && iteration < 8 && slide_has_driver(w,pawn);) {
            ++iteration;
            const float step = slide_substep(left);
            left -= step;
            const auto before = loc();
            auto delta = vmul(v,step);
            const bool still = stationary(delta);
            SweepHit support{};
            struct EndStep {
                TdPhysics& td;
                ~EndStep() { td.end_sweeps(); }
            } end{*this};
            if (still) {
                left = 0;
                begin_sweeps();
            } else {
                // TdPlayerController +37C (011C29D0) tests Pawn at +1C0.
                if (player() && w.get_object(controller(),"Pawn")) {
                    // CheckLedge ends the group itself before a callback.
                    if (!probe_batch_slow) begin_sweeps();
                    delta = me_check_ledge(w,pawn,delta,&shape.sweep_batch);
                    if (w.get_float(controller(),"MoveTimer") == -1.f) left = 0;
                }
                if (!shape.sweep_batch) begin_sweeps();
                const auto n = floor();
                // 012BF8E8 only zeroes the time: StepUp gets the normal already
                // in the hit, not the floor's. With the floor's, its lift
                // backs away from the ramp and shortens every uphill tick.
                const bool into_floor = n.z < .98f && vdot(n,delta)<0;
                auto h = into_floor ? contact : move(delta);
                if (into_floor) {
                    h.hit = true;
                    h.time = 0;
                    h.location = loc();
                }
                if (h.time < 1) {
                    const double x = delta.x, y = delta.y, z = delta.z;
                    step_up(vmul(delta,1.f/float(std::sqrt((x*x+z*z)+y*y))),vmul(delta,1-h.time),h);
                    if (mode() == PHYS_Falling) {
                        end_sweeps();
                        left = refund(left,step,before,loc(),delta,true);
                        w.event(pawn,"Falling");
                        return true;
                    }
                    if (h.time < 1) support = h;
                }
                // 012BFA44: a script may have started another movement at the wall. Only the fall and the water stop the walk here.
                if (mode() == 3) return true;
            }
            float distance = 2.4f;
            auto* standing = fields->base(w, pawn);
            if (standing && standing!=w.world_info() && !w.get_bool(standing,"bCollideActors"))
                w.set_bool(pawn,"bForceFloorCheck",true);
            const auto same_offset = [&] {
                const auto offset = vsub(loc(),w.get_vec(standing,"Location"));
                const auto relative = fields->relative_location(w, pawn);
                return offset.x == relative.x && offset.y == relative.y && offset.z == relative.z;
            };
            if (support.actor) {
                // 012BFA16 reuses the final StepUp contact, including its material.
                support.time = .1f;
            } else if (still && standing && w.get_bool(standing,"bWorldGeometry") &&
                       same_offset() && !fields->b_force_floor_check(w, pawn)) {
                support = {true,.1f,loc(),floor(),standing};
            } else {
                w.set_bool(pawn,"bForceFloorCheck",false);
                const auto center = vadd(loc(),w.get_vec(pawn_component(w,pawn),"Translation"));
                // A vertical face already touching the cylinder cannot
                // obstruct a parallel drop and hide the supporting surface.
                support = trace(center,vsub(center,{0,0,drop}),extent(),SweepContact::Blocking);
                distance = drop*support.time;
            }
            w.set_vec(pawn,"Floor",support.normal);
            slide_material(support);
            if (support.normal.z < walkable && !still && vdot(support.normal,delta)<0) { // 012BFCB5 does not ask for the time
                const auto n = support.normal;
                support = move(vsub(vmul(n,max_step*n.z),{0,0,max_step}));
                if (mode() == PHYS_Walking) rebase(support);
                w.set_vec(pawn,"Floor",support.normal);
            } else if (support.time < 1 && (support.actor != fields->base(w, pawn) || distance > 2.4f)) {
                move(vmul(me_safe_normal({0,0,-drop}),std::max(0.f,distance-2.15f)));
                support.time = 0;
                if (mode() == PHYS_Walking) rebase(support);
            } else if (distance < 1.9f) {
                const auto above = move({0,0,2.15f-distance});
                support.time = 0;
                support.actor = above.actor; // 012C012F puts back the slope and the time, not the one she met
                support.component = above.component;
            }
            if (mode() == 3) return true;
            info.floor_normal = support.normal;
            info.on_floor = support.time < 1 && support.normal.z >= walkable;
            if (info.on_floor) {
                if (support.normal.z < .99f && friction*support.normal.z < 3.3f) {
                    const double g = me_pawn_gravity_wide(w,pawn);
                    const Vec3 fall{0,0,float((g*dt/(2*std::max(.5f,friction)))*dt)};
                    const auto drift = vsub(fall,vmul(support.normal,vdot(fall,support.normal)));
                    // 012C02D1 writes over the contact that the next step up starts from.
                    if (vdot(drift,fall)>=0) support = move(drift);
                }
                contact = support;
                continue;
            }
            end_sweeps();  // MayFall, revert, Falling and nested physics
            // 012C016C..017C -> 012C0451 even for a stationary, unbased
            // TdBotPawn. bCollideWorld gates MoveActor (00C122F1/232B),
            // not the independent 20DF floor check at 012BFC5E.
            auto* c = controller();
            const bool may_fall = !checked_may_fall && c && fields->b_can_jump(w, pawn) &&
                w.vm().is_event_probed(c,may_fall_name()) &&
                w.vm().find_function(c,may_fall_name());
            if (may_fall) { checked_may_fall = true; w.event(c,"MayFall"); }
            const bool can_jump = fields->b_can_jump(w, pawn);
            const bool revert = can_jump ? !fields->b_can_walk_off_ledges(w, pawn) &&
                (fields->b_is_walking(w, pawn) || fields->b_is_crouched(w, pawn)) :
                base && (w.get_bool(base,"bCollideActors") || base == w.world_info());
            if (!checked_may_fall && revert && !fields->b_just_teleported(w, pawn)) {
                w.set_vec(pawn,"Velocity",{});
                w.set_vec(pawn,"Acceleration",{});
                pawn_revert_slide_move(w,pawn,start);
                if (base && (w.get_bool(base,"bStatic") || w.get_bool(base,"bWorldGeometry") || !w.get_bool(base,"bMovable")))
                    pawn_set_slide_base(w,pawn,base,old_floor);
                if (controller()) w.set_float(controller(),"MoveTimer",-1);
                return false;
            }
            left = refund(left,step,before,loc(),delta,false);
            v = velocity();
            v.z = 0;
            w.set_vec(pawn,"Velocity",v);
            // 012C06CE -> 00EF99D0. The ClassCast at 011F3660 is
            // TdBotPawn (01D051CE), after Falling has had a chance to
            // change mode. 02020740 is GIsEditor, zero in the game.
            w.event(pawn,"Falling");
            if (mode() == PHYS_Walking) {
                actor_set_physics(w,pawn,PHYS_Falling);
                if (!pawn->is_a(movement_classes(w).bot) ||
                    ((distance>36 || support.normal.z<walkable) && fields->movement_state(w, pawn)!=77))
                    me_walk_off_ledge(w,pawn);
            }
            return true;
        }
        if (mode() == PHYS_Walking) {
            const auto displacement = vsub(loc(),start);
            if (std::abs(displacement.z)>4 && std::abs(displacement.z)<=max_step) {
                const float target = fields->target_mesh_translation_z(w, pawn);
                for (auto* field : {"Mesh1p","Mesh3p"}) if (auto* mesh = pawn_component(w,pawn,field)) {
                    auto t = w.get_vec(mesh,"Translation");
                    t.z = std::clamp(t.z-displacement.z,target-24,target+24);
                    w.set_vec(mesh,"Translation",t);
                }
            }
            v = fields->b_just_teleported(w, pawn) ? velocity() : vmul(displacement,1.f/dt);
            v.z = 0;
            w.set_vec(pawn,"Velocity",v);
        }
        if (auto* c = controller()) w.event_parms(c,"PostPhysWalking",[&](Function* fn,uint8_t* args) {
            for (auto* p : fn->own_props) if (p->pk==PropKind::Float && (p->prop_flags&CPF_Parm))
                std::memcpy(args+p->offset,&dt,sizeof dt);
        });
        return false;
    }

    void check_world() {
        auto* world = w.world_info();
        float kill = w.get_float(world,"KillZ");
        if (mode()==2 && w.get_bool(world,"bSoftKillZ")) kill -= w.get_float(world,"SoftKill");
        if (world && loc().z < kill) {
            w.event_parms(pawn,"FellOutOfWorld",[&](Function* fn,uint8_t* args) {
                Object* type = nullptr;
                if (auto* field = w.prop_of(world,"KillZDamageType"); field && field->pk==PropKind::Class)
                    std::memcpy(&type,world->props+field->offset,sizeof type);
                auto* p = fn->find_prop(names().make("dmgType"));
                if (p && p->pk==PropKind::Class) std::memcpy(args+p->offset,&type,sizeof type);
            });
            return;
        }
        const auto bounds = actor_shape(w,pawn);
        if (!bounds.valid()) return;
        const auto at = bounds.location, half = bounds.half_extent;
        if (std::abs(at.x)+half.x>262144 || std::abs(at.y)+half.y>262144 ||
            std::abs(at.z)+half.z>262144) {
            w.event(pawn,"OutsideWorldBounds");
            w.set_bool(pawn,"bCollideActors",false);
            w.set_bool(pawn,"bBlockActors",false);
            actor_set_physics(w,pawn,0);
        }
    }

    void crouch(bool down) {
        auto* cylinder = pawn_component(w,pawn,"CylinderComponent");
        auto* defaults = pawn_component(w,pawn->cls->cdo,"CylinderComponent");
        if (!cylinder || !defaults) return;
        const float h = down ? w.get_float(pawn,"CrouchHeight") : w.get_float(defaults,"CollisionHeight");
        const float r = down ? w.get_float(pawn,"CrouchRadius") : w.get_float(defaults,"CollisionRadius");
        if (shape.half_height==h && shape.radius==r) return;
        const float change = h-shape.half_height;
        const auto dest = vadd(loc(),{0,0,change});
        if ((!down || change>0 || r>shape.radius) && collision_world() &&
            collision_world()->point_check(dest,{r,r,h},nullptr,w.get_bool(pawn,"bCollideComplex"))) return;
        if (!down && !actor_checked_far_move(w,pawn,dest)) return;
        w.set_float(cylinder,"CollisionHeight",h);
        w.set_float(cylinder,"CollisionRadius",r);
        actor_refresh_collision_components(pawn);
        shape = pawn_shape(w,pawn);
        w.set_bool(pawn,"bIsCrouched",down);
        w.set_bool(pawn,"bForceFloorCheck",true);
        w.event_parms(pawn,down ? "StartCrouch" : "EndCrouch",[&](Function* fn,uint8_t* args) {
            const float adjust = down ? -change : change;
            for (auto* p : fn->own_props) if (p->pk==PropKind::Float && (p->prop_flags&CPF_Parm))
                std::memcpy(args+p->offset,&adjust,sizeof adjust);
        });
    }

    // 00EFB310. The saved velocity is passed by value but not read by
    // APawn. Controller +3A0 (00FA4340) returns zero for player pawns.
    void rotation(float dt, Vec3 /*old_velocity*/) {
        auto* c = controller();
        if (!c) return;
        const bool bot = pawn->is_a(movement_classes(w).bot);
        if (bot) {
            // 01232AF0 uses ThisTick and myController.PawnFocus +11C
            // (01239820) before calling the inherited body.
            dt = w.get_float(pawn,"ThisTick");
            if (dt==0) return;
            auto* focus = w.get_object(w.get_object(pawn,"myController"),"PawnFocus");
            const auto kind = w.get_byte(focus,"CurrentFocus");
            if (kind!=1 && kind!=2 && kind!=4) return;
        }
        auto* controlled = w.get_object(c,"Pawn");
        const bool pc = c->is_a(movement_classes(w).controller);
        Rot3 step{};
        if (controlled && !pc) {
            if (w.get_bool(c,"bForceDesiredRotation"))
                w.set_rot(controlled,"DesiredRotation",w.get_rot(c,"DesiredRotation"));
            const auto rate = w.get_rot(c,"RotationRate");
            step = {int(std::nearbyint(rate.pitch*dt)),int(std::nearbyint(rate.yaw*dt)),
                    int(std::nearbyint(rate.roll*dt))};
        }
        const bool crawler = w.get_bool(pawn,"bCrawler"), roll = w.get_bool(pawn,"bRollToDesired");
        auto next = w.get_rot(pawn,"Rotation"), want = w.get_rot(pawn,"DesiredRotation");
        const int yaw = next.yaw;
        const auto save_yaw = [&](int value) {
            if (bot) if (auto* p = w.prop_of(pawn,"DeltaRotation"); p && p->pk==PropKind::Int)
                std::memcpy(pawn->props+p->offset,&value,sizeof value);
        };
        if (!crawler && !pc && next.pitch==want.pitch && next.yaw==want.yaw && next.roll==want.roll) {
            save_yaw(0);
            return;
        }
        const auto turn = [](int from,int to,int amount) {
            if (from==to) return from;
            int delta = (to&65535)-(from&65535);
            if (delta>=32768) delta-=65536;
            else if (delta<=-32768) delta+=65536;
            const int limit = std::abs(amount);
            return (from+std::clamp(delta,-limit,limit))&65535;
        };
        if (mode()==9 && w.get_object(pawn,"OnLadder"))
            next = w.get_rot(w.get_object(pawn,"OnLadder"),"WallDir");
        else {
            next.yaw = turn(next.yaw,want.yaw,step.yaw);
            if (!roll && (mode()==1 || mode()==2)) {
                want.pitch = 0;
                w.set_rot(pawn,"DesiredRotation",want);
            }
            if (!crawler || mode()!=1) next.pitch = turn(next.pitch,want.pitch,step.pitch);
            if (roll) next.roll = turn(next.roll,want.roll,step.roll);
            else if (!crawler) next.roll = 0;
            else if (mode()!=1) {
                next.pitch = turn(next.pitch,0,step.pitch);
                next.roll = turn(next.roll,0,step.roll);
            }
        }
        const auto before = w.get_rot(pawn,"Rotation");
        if (next.yaw!=(before.yaw&65535) || next.pitch!=(before.pitch&65535) || next.roll!=(before.roll&65535)) {
            w.set_rot(pawn,"Rotation",next);
            actor_refresh_collision_components(pawn);
        }
        save_yaw(w.get_rot(pawn,"Rotation").yaw-yaw);
    }

    void perform(float dt) {
        check_world(); // 00B9F810
        if (!w.is_live(pawn)) return;
        if (!fields->physics_volume(w, pawn)) actor_refresh_destination_zone(w,pawn);
        w.set_float(pawn,"OldZ",loc().z);
        const auto old = velocity();
        if (mode()==1) {
            if (fields->b_wants_to_crouch(w, pawn) && fields->b_can_crouch(w, pawn)) {
                if (!fields->b_is_crouched(w, pawn)) crouch(true);
                else if (fields->b_try_to_uncrouch(w, pawn)) {
                    const float left = fields->uncrouch_time(w, pawn)-dt;
                    w.set_float(pawn,"UncrouchTime",left);
                    // 00EFAE09..16 compares zero to left, JBE skips the clear at equality.
                    if (left<0) {
                        w.set_bool(pawn,"bTryToUncrouch",false);
                        w.set_bool(pawn,"bWantsToCrouch",false);
                    }
                }
            }
        } else if (mode()!=2 && fields->b_is_crouched(w, pawn)) crouch(false);
        dispatch(dt,0);
        // Both Td vtables resolve +3E0(dt,&old) to RET 8 at 00EF9180.
        const bool gravity = mode()==1 || mode()==2;
        w.set_bool(pawn,"bSimulateGravity",gravity);
        if (fields->b_is_crouched(w, pawn) && !(gravity && fields->b_wants_to_crouch(w, pawn))) crouch(false);
        if (auto* c = controller()) {
            w.set_float(c,"MoveTimer",w.get_float(c,"MoveTimer")-dt);
            if (mode()!=10 && mode()!=7) rotation(dt,old);
        }
        w.set_float(pawn,"AvgPhysicsTime",fields->avg_physics_time(w, pawn)*.8f+dt*.2f);
        if (auto* head = fields->pending_touch(w, pawn)) {
            w.event_parms(head,"PostTouch",[&](Function* fn,uint8_t* args) {
                fill_object_parm(fn,args,"Other",pawn);
            });
            if ((head = fields->pending_touch(w, pawn))) {
                w.set_object(pawn,"PendingTouch",w.get_object(head,"PendingTouch"));
                w.set_object(head,"PendingTouch",nullptr);
            }
        }
    }

    // 012C0980 and 00F07B30 share the controller and mesh preamble.
    bool root_fall(float dt) {
        auto* mesh = pawn_component(w,pawn,"Mesh");
        const auto rm = w.get_byte(mesh,"RootMotionMode");
        if (!mesh || (rm!=1 && rm!=3) || w.get_byte(mesh,"PreviousRMM")==2 ||
            w.get_bool(pawn,"bForceRegularVelocity")) return false;
        if (w.get_bool(pawn,"bForceRMVelocity")) w.set_vec(pawn,"Velocity",w.get_vec(pawn,"RMVelocity"));
        else {
            const auto root = take_root_motion(w,pawn,dt);
            if (rm==3) {
                auto v = vmul(root.translation,1.f/dt);
                v.z = velocity().z;
                w.set_vec(pawn,"Velocity",v);
                w.set_vec(pawn,"Acceleration",{});
                w.set_vec(pawn,"RMVelocity",v);
            }
        }
        return true;
    }

    float air_control(float dt, Vec3 a) {
        float control = w.get_float(pawn,"AirControl");
        if (control>.05f) {
            const auto dir = me_safe_normal(a,true);
            const auto probe = vmul(vadd(velocity(),vmul(dir,w.get_float(pawn,"AccelRate")*control)),dt);
            if (probe.x!=0 || probe.y!=0) {
                const auto center = vadd(loc(),w.get_vec(pawn_component(w,pawn),"Translation"));
                const auto h = trace(center,vadd(center,{probe.x,probe.y,0}),extent(),SweepContact::Any,0x2286);
                if (h.actor) control = 0;
            }
        }
        const auto v = velocity();
        const auto xy = std::sqrt((double)v.x*v.x+(double)v.y*v.y);
        const float speed = float(xy);
        float limit = w.get_float(pawn,"AccelRate")*control, cap = 0;
        if (xy<10 && control>0) limit += (10-speed)/dt;
        else if (speed>=w.get_float(pawn,"GroundSpeed")) {
            if (control<=.05f) limit = 1;
            else cap = speed;
        }
        if (vdot(a,a)>limit*limit) w.set_vec(pawn,"Acceleration",vmul(me_safe_normal(a),limit));
        return cap;
    }

    // 00EF9260, +208 = 00F01510. A component miss means full immersion.
    Vec3 new_fall_velocity(Vec3 v, float h) {
        const float gravity = me_pawn_gravity_z(w,pawn);
        auto a = w.get_vec(pawn,"Acceleration");
        a.z += gravity;
        auto* volume = w.get_object(pawn,"PhysicsVolume");
        float buoyancy = 0, friction = 0;
        if (w.get_bool(volume,"bWaterVolume")) {
            const float b = w.get_float(pawn,"Buoyancy");
            float depth = 1;
            if (shape.half_height!=0 && b!=0 && pawn_component(w,volume)) {
                const Vec3 up{0,0,shape.half_height};
                const float t = volume_line_time(w,volume,vadd(loc(),up),vsub(loc(),up));
                if (t!=1) depth -= t;
            }
            buoyancy = b*depth;
            friction = w.get_float(volume,"FluidFriction")*depth;
        }
        return vadd(vmul(v,1-friction*h),vmul(vmul(a,1-buoyancy),h));
    }

    Vec3 limit_terminal(Vec3 v) {
        const auto terminal = [&]() {
            auto* volume = w.get_object(pawn,"PhysicsVolume");
            if (!volume) {
                auto* cls = w.linker().find_class("Engine.PhysicsVolume");
                if (cls) volume = cls->cdo;
            }
            return object_float(w, volume,"TerminalVelocity",kDefaultTerminalVelocity);
        };
        const float t = terminal();
        if (vdot(v,v)>t*t) v = vmul(me_safe_normal(v),terminal());
        return v;
    }

    // 00EFF5A0. The small support check is only a penetration recovery
    // test. Landed receives the original contact and pre-transition mode.
    void landed(const SweepHit& hit, float left, int iteration) {
        shape = pawn_shape(w,pawn);
        const auto center = vadd(loc(),w.get_vec(pawn_component(w,pawn),"Translation"));
        const auto check = trace(center,vsub(center,{0,0,shape.half_height*.2f+8}),
                                 vmul(extent(),.9f),SweepContact::Any,0x22df);
        if (check.time==1) {
            auto spot = loc();
            if (actor_find_spot(w,pawn,vmul(extent(),1.1f),spot) &&
                (spot.x!=loc().x || spot.y!=loc().y || spot.z!=loc().z)) {
                actor_checked_far_move(w,pawn,spot);
                auto v = velocity();
                const auto jitter = [&] {
                    return (float(core_natives_crt_rand())*(1.f/32767.f)-.5f)*w.get_float(pawn,"GroundSpeed")*.2f;
                };
                v.x += jitter();
                v.y += jitter();
                const int count = ++info.failed_landings;
                if (count>=150 && count%50==0 && count<=300) v.z = std::max(1.f,w.get_float(pawn,"JumpZ"));
                w.set_vec(pawn,"Velocity",v);
                if (count>300) w.event_parms(pawn,"TakeDamage",[&](Function* fn,uint8_t* args) {
                    const int damage = 1000;
                    if (auto* p = fn->find_prop(names().make("Damage"))) std::memcpy(args+p->offset,&damage,4);
                    fill_vec_parm(fn,args,"HitLocation",loc());
                    fill_object_parm(fn,args,"EventInstigator",controller());
                });
                return;
            }
        }
        info.failed_landings = 0;
        ++info.landings;
        info.floor_normal = hit.normal;
        w.set_vec(pawn,"Floor",hit.normal);
        report_landed(w,pawn,hit,true);
        if (!w.is_live(pawn)) return;
        if (mode()==2) actor_set_physics(w,pawn,dead_pawn(w,pawn) ? 0 : 1,hit.actor,hit.normal);
        info.on_floor = mode()==1;
        if (mode()==1) w.set_vec(pawn,"Acceleration",me_safe_normal(w.get_vec(pawn,"Acceleration")));
        // Landed can restore the standing cylinder after a coil. The
        // remaining walk must measure floor distance with that height.
        shape = pawn_shape(w,pawn);
        dispatch(left,iteration);
        notify_post_landed(w,pawn);
    }

    bool reject_floor(const SweepHit& hit, Vec3 delta) {
        const auto state = w.get_byte(pawn,"MovementState");
        const auto* cls = w.linker().find_class("TdGame.TdMove_Landing");
        const float hard = w.get_float(cls ? cls->cdo : nullptr,"HardLandingHeight");
        const bool feet = w.get_bool(hit.actor,"bExludeFootMoves") || w.get_bool(hit.component,"bDenyFootMoves");
        const bool hands = w.get_bool(hit.actor,"bExludeHandMoves") || w.get_bool(hit.component,"bDenyHandMoves");
        if (state==72 || delta.z==0) return false;
        const bool force = w.get_float(pawn,"EnterFallingHeight")-loc().z>hard || (feet && hands) || state==25;
        const float evade = w.get_float(pawn,"EvadeTimer");
        if (me_check_valid_floor(w,pawn,delta,hit.normal,force)) return false;
        // Only the grab check reads this timer. One set by a step on foot stays.
        if (!me_edge_push_stops_grab) w.set_float(pawn,"EvadeTimer",evade);
        w.set_timer(pawn,.2f,false,names().make("SlideOffLedge"),pawn);
        if (force) w.set_bool(pawn,"bJustTeleported",true);
        return force;
    }

    // 012B74E0 combines the largest correction in each direction without
    // cancelling opposite signs. Finish all four rays of the first useful tier.
    void overhead(SweepHit& hit) {
        auto origin = vadd(loc(),{0,0,shape.half_height+1});
        const float r = shape.radius+1;
        Vec3 offset{};
        bool found = false;
        for (int layer=0; layer<2 && !found; ++layer,origin.z+=4) {
            for (int i=0; i<4; ++i) {
                const auto end = vadd(origin,{i&1 ? r : -r,i&2 ? r : -r,0});
                const auto h = trace(origin,end,{});
                if (!(h.time<1 && h.time>0 && std::abs(h.normal.z)<walkable_floor_z(w,pawn))) continue;
                found = true;
                const auto n = me_safe_normal(h.normal,true);
                const auto diff = vsub(h.location,end);
                const auto correction = vmul(n,n.y*diff.y+n.x*diff.x);
                auto merge = [](float& v,float d) {
                    if ((v==0 || (v>0)==(d>0)) && std::abs(d)>std::abs(v)) v = d;
                };
                merge(offset.x,correction.x);
                merge(offset.y,correction.y);
            }
        }
        const float q = offset.y*offset.y+offset.x*offset.x;
        if (!found || !(q<=r*r)) return;
        const float length = std::sqrt(q);
        offset = vadd(offset,vmul(vmul(offset,std::min(5.f,r-length)),1.f/length));
        hit = move(offset);
        if (hit.time<1 && hit.time>=0) hit = move(vmul(offset,-hit.time));
        else w.set_bool(pawn,"bJustTeleported",true);
    }

    Vec3 slope_slide(Vec3 d, SweepHit& h, bool push = true) {
        // 012C2980 -> 012BEB80 -> 00F00A10.
        slide_material(h);
        const auto n = h.normal;
        const auto projected = vmul(n,(d.y*n.y+d.z*n.z)+d.x*n.x);
        const double x = d.x, y = d.y, z = d.z;
        const float bias = push && std::abs(n.z)<.087f ? float(std::sqrt(x*x+y*y+z*z)*.01f) : 0;
        auto slide = vsub(vmul(vsub(d,projected),1-h.time),vmul(me_safe_normal(projected),bias));
        if (slide.z>0) slide.z = std::min(slide.z,(1-h.time)*d.z);
        return slide;
    }

    // 00EF9AA0. What is left of a slide between the wall `first` and the one it met.
    static Vec3 two_walls(Vec3 d, Vec3 desired, Vec3 first, const SweepHit& h) {
        const auto n = h.normal;
        if (dot_yzx(first,n)<=0) {
            const auto axis = unit_zyx({n.y*first.z-n.z*first.y,n.z*first.x-n.x*first.z,
                                              n.x*first.y-n.y*first.x});
            const auto along = vmul(axis,dot_yzx(d,axis)*(1-h.time));
            return dot_yzx(desired,along)<0 ? vmul(along,-1) : along;
        }
        const auto along = vmul(vsub(d,vmul(n,dot_yzx(d,n))),1-h.time);
        return dot_zyx(desired,along)<=0 ? Vec3{} : along;
    }

    // AActor::MoveSmooth (PC 0x00efa280).
    void move_smooth(Vec3 delta) {
        auto h = move(delta);
        if (h.time >= 1 || !w.is_live(pawn)) return;
        const auto way = me_safe_normal(delta);
        const Vec3 n = h.normal;
        if (std::fabs(n.z) < .2f && -way.z < .5f && -way.z > -.2f) {
            step_up(way, vmul(delta, 1-h.time), h);
            return;
        }
        const auto slide = vmul(vsub(delta, vmul(n, (n.y*delta.y + n.x*delta.x) + n.z*delta.z)), 1-h.time);
        if (dot_zyx(slide, delta) < 0) return;
        h = move(slide);
        if (h.time >= 1 || !w.is_live(pawn)) return;
        hit_wall(h);
        if (w.is_live(pawn)) move(two_walls(slide, way, n, h));
    }

    void fall_wall(const SweepHit& hit) {
        // 00EFE520, falling path. The two actual +3BC implementations
        // (01CEC270 and 01CF1BB8) both return false at 00B97720.
        auto* c = controller();
        if (!hit.actor || hit.actor->is_a(w.pawn_class())) return;
        if (c && !w.get_bool(pawn,"bDirectHitWall")) {
            const auto a = w.get_vec(pawn,"Acceleration");
            if (a.x==0 && a.y==0 && a.z==0) return;
            const auto fill = [&](Function* fn,uint8_t* args) {
                fill_vec_parm(fn,args,"HitNormal",hit.normal);
                fill_object_parm(fn,args,"Wall",hit.actor);
            };
            const bool glancing = vdot(me_safe_normal(wanted_way(c)),hit.normal)>w.get_float(c,"MinHitWall");
            if (!glancing) {
                if (notify_hit_wall(c,hit.normal,hit.actor) || !w.is_live(pawn)) return;
            }
            c = controller();
            if (mode()==2 && c && w.get_bool(c,"bNotifyFallingHitWall")) {
                const auto old = velocity();
                w.event_parms(c,"NotifyFallingHitWall",fill);
                const auto v = velocity();
                if (old.x!=v.x || old.y!=v.y || old.z!=v.z) w.set_bool(pawn,"bJustTeleported",true);
            }
            if (glancing) return;
        }
        hit_wall(hit);
    }

    void start_swimming(Vec3 start, Vec3 old, float h, float left, int iteration) {
        // 00F052B0. Recover velocity before testing the water boundary.
        if (!w.get_bool(pawn,"bJustTeleported")) {
            const auto measured = h>0 ? vmul(vsub(loc(),start),1.f/h) : velocity();
            w.set_vec(pawn,"Velocity",limit_terminal(vsub(vmul(measured,2),old)));
        }
        auto* volume = w.get_object(pawn,"PhysicsVolume");
        const auto d = vsub(loc(),start);
        if (volume && w.get_bool(volume,"bWaterVolume")) {
            const float t = volume_line_time(w,volume,start,loc());
            if (t<1 && t>0) {
                const auto line = vadd(vadd(start,vmul(d,t)),vmul(me_safe_normal(d),.1f));
                const auto correction = vsub(line,loc());
                if (vdot(correction,correction)>0) {
                    left += h*vlen(correction)/vlen(d);
                    move(correction);
                }
            }
        }
        auto v = velocity();
        if (v.z>-160 && v.z<0) {
            v.z = float(-80.-std::sqrt((double)v.x*v.x+(double)v.y*v.y)*.7f);
            w.set_vec(pawn,"Velocity",v);
        }
        if (left>.01f && iteration<8) dispatch(left,iteration);
    }

    void fall(float dt, int iteration) {
        // TdPlayerController & TdAIController +3A8, +3AC and +3B0 are
        // RET 4 at 00B976D0/E0/F0. No script events at those sites.
        const bool td_player = player();
        const bool special = root_fall(dt);
        const auto saved = w.get_vec(pawn,"Acceleration");
        const Vec3 flat{saved.x,saved.y,0};
        w.set_vec(pawn,"Acceleration",flat);
        const float cap = special ? 0 : air_control(dt,flat);
        ++info.falling_ticks;
        if (info.on_floor) info.held_in_fall = 0;
        info.on_floor = false;
        const auto before = loc();
        const bool held = td_player && !fall_holds && info.held_in_fall>=.5f;
        bool freed = false;
        for (float left=dt; left>0 && iteration<8;) {
            ++iteration;
            const float h = slide_substep(left);
            left -= h;
            const auto start = loc();
            w.set_bool(pawn,"bJustTeleported",false);
            auto old = velocity();
            w.set_vec(pawn,"Velocity",new_fall_velocity(old,h));
            if (auto* c = controller(); w.get_bool(c,"bNotifyApex") && velocity().z<=0) {
                w.set_bool(pawn,"bJustTeleported",true);
                w.set_bool(c,"bNotifyApex",false);
                w.event(controller(),"NotifyJumpApex");
            }
            auto v = velocity();
            if (!special && cap!=0 && v.x*v.x+v.y*v.y>cap*cap) {
                auto limited = vmul(me_safe_normal(v,true),cap);
                limited.z = v.z;
                w.set_vec(pawn,"Velocity",limited);
                v = limited;
            }
            auto delta = vmul(vadd(w.get_vec(w.get_object(pawn,"PhysicsVolume"),"ZoneVelocity"),v),h);
            struct Depth {
                bool active;
                explicit Depth(bool player) : active(player) { if (active) ++td_fall_depth; }
                ~Depth() { if (active) --td_fall_depth; }
            } depth(td_player);
            bool retry = false;
            for (int attempt=0; attempt<2; ++attempt) {
                auto hit = move(delta,4);
                if (!w.is_live(pawn)) return;
                if (mode()==3) return start_swimming(start,old,h,left+(1-hit.time)*h,iteration);
                if (!(hit.time<1)) break;
                // 00F087BA..8820, APawn only. FName 01FF92B8 is
                // StuckOnPawn (registration at 00AF53EC).
                if (!td_player && hit.actor && hit.actor->is_a(w.pawn_class()) &&
                    delta.z>0 && hit.time==0 && hit.normal.z==1)
                    w.event_parms(pawn,"StuckOnPawn",[&](Function* fn,uint8_t* args) {
                        fill_object_parm(fn,args,"OtherPawn",hit.actor);
                    });
                if (hit.normal.z>=walkable_floor_z(w,pawn)) {
                    if (td_player && reject_floor(hit,delta)) {
                        retry = true;
                        delta = vmul(delta,1-hit.time);
                        if (td_fall_depth<2) continue;
                        break;
                    }
                    // 012C1749 checks the latched retry flag even when the
                    // second validation succeeded.
                    if (retry) break;
                    left += (1-hit.time)*h;
                    if (!w.get_bool(pawn,"bJustTeleported") && hit.time>.1f && hit.time*h>.003f)
                        w.set_vec(pawn,"Velocity",vmul(vsub(loc(),start),1.f/(hit.time*h)));
                    if (td_player) slide_material(hit);
                    return landed(hit,left,iteration);
                }
                fall_wall(hit);
                if (!w.is_live(pawn) || mode()!=2) return;
                if (td_player && hit.normal.z<=-walkable_floor_z(w,pawn) && velocity().z>0) overhead(hit);
                const auto first = hit.normal;
                auto slide = slope_slide(delta,hit);
                if (held && (slide.z*delta.z+slide.y*delta.y)+slide.x*delta.x<0) {
                    slide = slope_slide(delta,hit,false);
                    freed = true;
                }
                if ((slide.z*delta.z+slide.y*delta.y)+slide.x*delta.x>=0) {
                    const auto end = vadd(loc(),slide);
                    hit = move(slide);
                    bool corrected = false;
                    if (td_player && walkable_floor_z(w,pawn)-1>me_safe_normal(slide).z && hit.time<1) {
                        hit = move(vsub(vadd(end,{0,0,1.9f}),loc()));
                        corrected = true;
                    }
                    if (hit.time<1) {
                        if (hit.normal.z>=walkable_floor_z(w,pawn)) {
                            if (td_player && reject_floor(hit,delta)) {
                                retry = true;
                                delta = vmul(delta,1-hit.time);
                            } else if (!retry) return landed(hit,0,iteration);
                        } else {
                            fall_wall(hit);
                            if (!w.is_live(pawn) || mode()!=2) return;
                            slide = two_walls(slide,me_safe_normal(delta),first,hit);
                            const bool ditch = first.z>0 && hit.normal.z>0 && slide.z==0 && vdot(first,hit.normal)<0;
                            hit = move(slide);
                            if (ditch || hit.normal.z>=walkable_floor_z(w,pawn)) return landed(hit,0,iteration);
                        }
                    } else if (corrected) move({0,0,-1.9f});
                }
                // 012C246D and 00F08BE4 overwrite only oldV.XY after a wall.
                const auto actual = vmul(vsub(loc(),start),1.f/h);
                old.x = actual.x;
                old.y = actual.y;
                if (!retry || td_fall_depth>=2) break;
            }
            if (!special && !w.get_bool(pawn,"bJustTeleported") && mode()!=0) {
                v = vmul(vsub(loc(),start),1.f/h);
                if (old.z>v.z || old.z>=0) v = vsub(vmul(v,2),old);
                w.set_vec(pawn,"Velocity",limit_terminal(v));
            }
        }
        w.set_vec(pawn,"Acceleration",saved);
        const auto after = loc();
        const bool still = after.x==before.x && after.y==before.y && after.z==before.z;
        if (still) info.held_in_fall += dt;
        else if (!freed) info.held_in_fall = 0;
    }

    // APawn::physFlying (0x00f00c30), with the drag of a fluid.
    void fly(float dt) {
        auto* volume = pawn_physics_volume(w, pawn);
        const float drag = .5f * object_float(w, volume, "FluidFriction", .3f);
        const auto v = calc_velocity(dt, w.get_float(pawn, "AirSpeed"), drag, false, true);
        w.set_bool(pawn, "bJustTeleported", false);  // 0x00f00e06, before MoveActor
        fly(dt, vmul(vadd(v, volume ? w.get_vec(volume, "ZoneVelocity") : Vec3{}), dt));
    }
    void fly(float dt, Vec3 delta) {
        auto start = loc();
        auto h = move(delta);
        if (h.time < 1) {
            w.set_vec(pawn, "Floor", h.normal);
            const auto way = me_normal(delta, (delta.z*delta.z + delta.y*delta.y) + delta.x*delta.x);
            const auto v = velocity();
            const float sinks = -me_normal(v, (v.x*v.x + v.y*v.y) + v.z*v.z).z;
            if (std::fabs(h.normal.z) < .2f && sinks < .5f && sinks > -.2f) {
                const float height = loc().z;
                step_up(way, vmul(delta, 1 - h.time), h);
                start.z = (start.z - height) + loc().z;  // the height of a step gives no speed
            } else {
                hit_wall(h);
                const auto n = h.normal;
                const float into = (n.y*delta.y + n.x*delta.x) + delta.z*n.z;
                const auto along = vmul(vsub(delta, vmul(n, into)), 1 - h.time);
                if ((along.z*delta.z + along.y*delta.y) + along.x*delta.x >= 0) {
                    h = move(along);
                    if (h.time < 1) {
                        hit_wall(h);
                        move(two_walls(along, way, n, h));
                    }
                }
            }
        } else {
            w.set_vec(pawn, "Floor", {0, 0, 1});
        }
        if (w.is_live(pawn) && !w.get_bool(pawn, "bJustTeleported"))
            w.set_vec(pawn, "Velocity", vmul(vsub(loc(), start), 1.f/dt));
    }

    void dispatch(float dt,int iteration) {
        end_sweeps();
        if (dt < .0003f || iteration > 7) return;
        w.set_bool(pawn,"bUncontrolledSlide",false);
        switch (const auto physics = mode()) {
            case 1: return walk(dt,iteration);
            case 2: return fall(dt,iteration);
            case 12: case 13: return wall(dt,iteration,physics);
            case 0: case 3: case 4: case 7: case 8: case 9: case 10: return;
            default: actor_set_physics(w,pawn,0);
        }
    }
};

}  // namespace

// AActor::FindBase (PC 0x00efa860): the floor that stops the pawn within eight units, a lift or a crate as well as the
// world. The walk asks for its floor in the same way, so both name the same actor.
void pawn_find_base(World& w, Object* pawn) {
    const auto shape = pawn_shape(w, pawn);
    const auto from = vadd(w.get_vec(pawn, "Location"), w.get_vec(pawn_component(w, pawn), "Translation"));
    SweepHit hit{};
    if (!collision_world() || !me_trace::movement_hit(w, pawn, from, vsub(from, {0, 0, 8}),
            {shape.radius, shape.radius, shape.half_height}, 0x20df, hit, true, true, SweepContact::Blocking)) hit = {};
    if (w.get_object(pawn, "Base") != hit.actor) pawn_set_slide_base(w, pawn, hit.actor, hit.normal);
}

namespace {
float phys_float(World&, Object*, float, const PawnShape&, PawnMovementInfo*, int);

float phys_slide(World& w, Object* pawn, float dt, const PawnShape& shape,
                 PawnMovementInfo* info, int iterations) {
    if (!slide_can_dispatch(dt, iterations)) return 0.f;
    if (!slide_has_driver(w, pawn)) {
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Acceleration", {});
        return 0.f;
    }
    Vec3 local_velocity = slide_velocity(w, pawn, dt);
    auto* volume = w.get_object(pawn, "PhysicsVolume");
    if (w.get_bool(volume, "bVelocityAffectsWalking")) {
        Vec3 zone = w.get_vec(volume, "ZoneVelocity");
        w.event_parms(volume, "GetZoneVelocityForActor", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props) if (p->pk == PropKind::Object && (p->prop_flags & CPF_Parm) && p != fn->return_prop) {
                std::memcpy(parms + p->offset, &pawn, sizeof pawn);
                break;
            }
        }, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop && fn->return_prop->size() == sizeof zone)
                std::memcpy(&zone, parms + fn->return_prop->offset, sizeof zone);
        });
        local_velocity = slide_zone_velocity(local_velocity, zone, dt);
    }
    const Vec3 start = w.get_vec(pawn, "Location");
    Vec3 location = start;
    auto* old_base = w.get_object(pawn, "Base");
    const Vec3 old_base_location = w.get_vec(old_base, "Location");
    const Vec3 old_floor = w.get_vec(pawn, "Floor");
    const Vec3 up = slide_local_up(w, pawn);
    const float max_step = max_step_height(w, pawn);
    const float probe_distance = retail_step_height(max_step);
    const float walkable = walkable_floor_z(w, pawn);
    const Vec3 extent{shape.radius, shape.radius, shape.half_height};
    w.set_bool(pawn, "bJustTeleported", false);
    float remaining = dt;
    auto moved = [&] { return vlen(vsub(w.get_vec(pawn, "Location"), start)); };
    auto falling = [&](float unused, bool already_falling) {
        if (!already_falling) {
            auto v = w.get_vec(pawn, "Velocity");
            v.z = 0.f;
            w.set_vec(pawn, "Velocity", v);
        }
        w.event(pawn, "Falling");
        if (!w.is_live(pawn) || unused < .0003f || iterations > 7) return;
        switch (w.get_byte(pawn, "Physics")) {
            case PHYS_Slide: phys_slide(w, pawn, unused, shape, info, iterations); break;
            case PHYS_Falling: phys_falling(w, pawn, unused, shape, info); break;
            case PHYS_Walking: phys_walking(w, pawn, unused, shape, info); break;
            case PHYS_Float: phys_float(w, pawn, unused, shape, info, iterations); break;
            case 4:  // Flying handoff
                if (already_falling) {
                    w.set_vec(pawn, "Velocity", {0.f, 0.f, w.get_float(pawn, "AirSpeed")});
                    w.set_vec(pawn, "Acceleration", {0.f, 0.f, w.get_float(pawn, "AccelRate")});
                }
                break;
            default: break;
        }
    };
    const auto still_sliding = [&] {
        return w.is_live(pawn) && w.get_byte(pawn, "Physics") == PHYS_Slide;
    };
    for (; remaining > 0.f && iterations < 8 && still_sliding() && slide_has_driver(w, pawn);) {
        ++iterations;
        const float step = slide_substep(remaining);
        remaining -= step;
        const Vec3 substep_start = location;
        const Vec3 delta = vmul(local_velocity, step);
        const bool stationary = std::fabs(delta.x) < .0001f && std::fabs(delta.y) < .0001f &&
                                std::fabs(delta.z) < .0001f;
        auto* cw = movement_collision_for(location);
        SweepHit forward;
        forward.time = 1.f;
        auto move = [&](Vec3 d, SweepHit& hit, const char* phase) {
            retail_step_move(w, cw, pawn, shape, location, d, hit, phase);
        };
        bool obstructed = false;
        if (stationary) {
            remaining = 0.f;
        } else {
            const auto floor = w.get_vec(pawn, "Floor");
            if (floor.z < .98f && vdot(delta, floor) < 0.f) {
                forward = {true, 0.f, location, floor};
                if (move_trace()) trace_contact("slide-cached-block", iterations, forward, delta, local_velocity);
            } else {
                move(delta, forward, "slide-forward");
                if (!still_sliding()) return moved();
            }
            obstructed = forward.time < 1.f;
            if (obstructed) {
                const Vec3 rest = vmul(delta, 1.f - forward.time);
                if (retail_step_eligible(w, pawn, forward)) {
                    retail_alice_step(w, cw, pawn, shape, unit_vector(delta), rest, location, forward, up);
                    if (!w.is_live(pawn)) return moved();
                    if (w.get_byte(pawn, "Physics") == PHYS_Falling) {
                        falling(slide_unused_time(remaining, step, vsub(location, substep_start), delta), true);
                        return moved();
                    }
                    if (!still_sliding()) return moved();
                } else {
                    if (!use_retail_extent && forward.source == CollisionSource::Synthetic)
                        report_bump(w, pawn, forward.actor, forward.component, forward.normal);
                    else report_wall(w, pawn, forward);
                    if (!w.is_live(pawn)) return moved();
                    location = w.get_vec(pawn, "Location");
                    if (w.get_byte(pawn, "Physics") == PHYS_Falling) {
                        falling(slide_unused_time(remaining, step, vsub(location, substep_start), delta), true);
                        return moved();
                    }
                    if (!still_sliding()) return moved();
                    const auto wall = unit_vector({forward.normal.x, forward.normal.y, 0.f});
                    const auto side = vsub(rest, vmul(wall, vdot(rest, wall)));
                    if (vdot(side, delta) >= 0.f) {
                        SweepHit second;
                        move(side, second, "slide-side");
                        if (!still_sliding()) return moved();
                        if (second.time < 1.f) {
                            if (!use_retail_extent && second.source == CollisionSource::Synthetic)
                                report_bump(w, pawn, second.actor, second.component, second.normal);
                            else report_wall(w, pawn, second);
                            if (!w.is_live(pawn) || w.get_byte(pawn, "Physics") != PHYS_Slide) return moved();
                            location = w.get_vec(pawn, "Location");
                            const auto second_wall = unit_vector({second.normal.x, second.normal.y, 0.f});
                            const Vec3 rest_side = vmul(side, 1.f - second.time);
                            auto adjusted = vdot(wall, second_wall) <= 0.f
                                ? slide_between(rest_side, wall, second_wall)
                                : slide_on(rest_side, second_wall);
                            if (vdot(adjusted, delta) >= 0.f) move(adjusted, second, "slide-two-wall");
                        }
                    }
                }
            } else w.set_float(pawn, "fStepUpAccumZ", 0.f);
        }
        if (!still_sliding()) return moved();

        auto* base = w.get_object(pawn, "Base");
        const auto base_delta = vsub(w.get_vec(base, "Location"), old_base_location);
        bool unchanged_base = base == old_base && vdot(base_delta, base_delta) == 0.f;
        if (base && !unchanged_base) w.set_bool(pawn, "bForceFloorCheck", true);
        SweepHit floor;
        floor.time = 1.f;
        float distance = probe_distance;
        if (stationary && base && w.get_bool(base, "bWorldGeometry") && unchanged_base &&
            vlen(vsub(location, start)) == 0.f && !w.get_bool(pawn, "bForceFloorCheck")) {
            floor = {true, .1f, location, w.get_vec(pawn, "Floor"), base};
            distance = 2.4f;
        } else {
            const ActorLineTrace policy{pawn, ActorTraceTargets::Blocking, false, false, false, 0x20DF};
            auto query = policy.geometry_query();
            query.retail_kdop = true;
            const auto filter = blocking_volume_trace_filter(pawn, policy.flags);
            query.filter = filter ? &filter : nullptr;
            auto* cylinder = pawn_component(w, pawn);
            const auto offset = w.get_vec(cylinder, "Translation");
            const auto center = vadd(location, offset);
            const auto floor_delta = vmul(up, -probe_distance);
            const auto end = vadd(center, floor_delta);
            if (cw && cw->line_trace(center, end, extent, &floor, nullptr, -2.f, false,
                                    SweepContact::Any, &query))
                adjust_retail_trace_hit(floor, center, end);
            SweepHit actor_hit;
            if (actor_trace(w, pawn, center, end, extent, false, &actor_hit, &policy) &&
                (!floor.hit || actor_hit.time <= floor.time)) floor = actor_hit;
            if (floor.hit) distance = probe_distance * floor.time;
            else floor.time = 1.f;
            w.set_bool(pawn, "bForceFloorCheck", false);
            if (move_trace()) trace_contact("slide-floor", iterations, floor, floor_delta, local_velocity);
        }
        const Vec3 normal = floor.normal;
        if (floor.hit) w.set_vec(pawn, "Floor", normal);
        info->on_floor = floor.hit && floor.time < 1.f && normal.z >= walkable;
        if (info->on_floor) {
            info->floor_normal = normal;
            const bool new_base = floor.actor != base;
            if (slide_snap_to_floor(distance, new_base, floor.start_penetrating)) {
                SweepHit snap;
                move({0.f, 0.f, 2.15f - distance}, snap, "slide-floor-snap");
                if (!still_sliding()) return moved();
                if (snap.time >= 1.f && new_base) {
                    pawn_set_slide_base(w, pawn, floor.actor, normal);
                    if (!still_sliding()) return moved();
                    location = w.get_vec(pawn, "Location");
                }
            }
            const auto drift = slide_floor_drift(normal, walkable,
                object_float(w, w.get_object(pawn, "PhysicsVolume"), "GroundFriction", kDefaultGroundFriction),
                actor_gravity_z(w, pawn), dt);
            if (vdot(drift, drift) > 0.f) {
                SweepHit sliding;
                move(drift, sliding, "slide-floor-drift");
                if (!still_sliding()) return moved();
            }
            continue;
        }

        bool revert = false;
        if (floor.hit && normal.z < walkable && !stationary && vdot(delta, normal) < 0.f) {
            SweepHit steep;
            const auto nudge = slide_steep_nudge(normal, max_step, distance);
            move(nudge, steep, "slide-steep");
            if (!still_sliding()) return moved();
            revert = obstructed && steep.time < 1.f;
        }
        auto* controller = w.get_object(pawn, "Controller");
        if (!revert && controller && w.vm().is_event_probed(controller, may_fall_name()) &&
            w.vm().find_function(controller, may_fall_name())) {
            w.set_bool(pawn, "bCanJump", true);
            w.event_parms(controller, "MayFall", [&](Function* fn, uint8_t* parms) {
                for (auto* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || p == fn->return_prop) continue;
                    if (p->pk == PropKind::Bool) bool_set(p, parms + p->offset, floor.hit);
                    if (p->pk == PropKind::Struct && p->size() == sizeof normal)
                        std::memcpy(parms + p->offset, &normal, sizeof normal);
                }
            });
        }
        if (!still_sliding()) return moved();
        const bool can_jump = w.get_bool(pawn, "bCanJump");
        const bool exceptional = !can_jump && (!old_base ||
            (!w.get_bool(old_base, "bCollideActors") && old_base != w.world_info()));
        if (!revert && (w.get_bool(pawn, "bJustTeleported") || exceptional ||
            (can_jump && (w.get_bool(pawn, "bCanWalkOffLedges") ||
                          (!w.get_bool(pawn, "bIsWalking") && !w.get_bool(pawn, "bIsCrouched")))))) {
            falling(slide_unused_time(remaining, step, vsub(location, substep_start), delta), false);
            return moved();
        }
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Acceleration", {});
        pawn_revert_slide_move(w, pawn, start);
        w.set_bool(pawn, "bJustTeleported", false);
        const auto old_base_physics = w.get_byte(old_base, "Physics");
        if (old_base && w.is_live(old_base) &&
            (w.get_bool(old_base, "bStatic") || w.get_bool(old_base, "bWorldGeometry") ||
             !w.get_bool(old_base, "bMovable") ||
             (w.get_bool(old_base, "bCollideActors") &&
              (old_base_physics == 7 || old_base_physics == 10 ||
               w.get_bool(old_base, "bCollideAsEncroacher")) &&
              vlen(vsub(w.get_vec(old_base, "Location"), old_base_location)) == 0.f)))
            pawn_set_slide_base(w, pawn, old_base, old_floor);
        if (!still_sliding()) return moved();
        w.event(controller, "FailMove");
        return moved();
    }
    if (!still_sliding()) return moved();
    w.set_vec(pawn, "Velocity", slide_finish_velocity(w.get_byte(pawn, "Physics"),
        w.get_bool(pawn, "bJustTeleported"), w.get_vec(pawn, "Velocity"), vsub(location, start), dt));
    w.event_parms(w.get_object(pawn, "Controller"), "PostPhysWalking",
                 [&](Function* fn, uint8_t* parms) {
        for (auto* p : fn->own_props) if (p->pk == PropKind::Float && (p->prop_flags & CPF_Parm) && p != fn->return_prop)
            std::memcpy(parms + p->offset, &dt, sizeof dt);
    });
    return moved();
}

bool float_or_falling(World& w, Object* pawn) {
    if (!w.is_live(pawn)) return false;
    const auto mode = w.get_byte(pawn, "Physics");
    return mode == PHYS_Float || mode == PHYS_Falling;
}

void float_wall_hit(World& w, Object* pawn, const SweepHit& hit, PawnMovementInfo* info) {
    ++info->wall_hits;
    ++info->wall_hit_total;
    info->last_wall_normal = hit.normal;
    info->last_wall_actor = hit.actor;
    info->last_wall_component = hit.component;
    info->last_wall_source = hit.source;
    info->last_wall_triangle = hit.triangle;
    info->last_wall_time = hit.time;
    if (hit.actor && hit.source == CollisionSource::Synthetic) {
        report_bump(w, pawn, hit.actor, hit.component, hit.normal);
        return;
    }
    bool handled = false;
    if (hit.actor && !w.get_bool(pawn, "bDirectHitWall")) {
        w.event_parms(w.get_object(pawn, "Controller"), "NotifyHitWall",
            [&](Function* fn, uint8_t* parms) {
                fill_vec_parm(fn, parms, "HitNormal", hit.normal);
                fill_object_parm(fn, parms, "Wall", hit.actor);
            }, [&](Function* fn, const uint8_t* parms) {
                if (const auto* result = fn->return_prop) handled = bool_get(result, parms + result->offset);
            });
    }
    if (!handled && w.is_live(pawn)) report_wall(w, pawn, hit);
}

// Each swept segment publishes movement before it invokes touch or wall script.
// A slide follows one wall's plane, then the crease when two planes constrain it.
bool move_float_substep(World& w, Object* pawn, const PawnShape& shape, Vec3 delta,
                        PawnMovementInfo* info, SweepHit* floor, float* unspent) {
    const Vec3 requested = delta;
    Vec3 first_normal{};
    *unspent = 1.f;
    for (int sweep = 0; sweep < 3 && vlen(delta) > 1e-4f; ++sweep) {
        const Vec3 start = w.get_vec(pawn, "Location");
        SweepHit hit;
        const bool blocked = trace_move(w, movement_collision_for(start), pawn, start, delta, shape, &hit) &&
                             hit.time < 1.f;
        const Vec3 end = blocked ? hit.location : vadd(start, delta);
        w.set_vec(pawn, "Location", end);
        tick_actor_collision(w, pawn);
        if (!float_or_falling(w, pawn) || !blocked) return false;

        trace_contact("float hit", sweep, hit, delta, w.get_vec(pawn, "Velocity"));
        *unspent *= 1.f - hit.time;
        if (hit.normal.z >= walkable_floor_z(w, pawn)) {
            *floor = hit;
            return true;
        }
        float_wall_hit(w, pawn, hit, info);
        if (!float_or_falling(w, pawn)) return false;
        const Vec3 left = vmul(delta, 1.f - hit.time);
        delta = sweep == 0 ? slide_on(left, hit.normal) : slide_between(left, first_normal, hit.normal);
        if (vdot(delta, requested) <= 0.f) break;
        if (sweep == 0) first_normal = hit.normal;
        if (hit.depth > 0.f)
            delta = vadd(delta, vmul(hit.normal, std::min(hit.depth, kMaxLift)));
    }
    return false;
}

float phys_float(World& w, Object* pawn, float dt, const PawnShape& shape,
                 PawnMovementInfo* info, int iterations) {
    const auto start = w.get_vec(pawn, "Location");
    const auto moved = [&] { return vlen(vsub(w.get_vec(pawn, "Location"), start)); };
    auto* controller = w.get_object(pawn, "Controller");
    const auto fill_time = [&](Function* fn, uint8_t* parms) {
        if (const auto* time = fn->find_prop(delta_time_name()))
            std::memcpy(parms + time->offset, &dt, sizeof dt);
    };
    w.event_parms(controller, "PreAirSteering", fill_time);
    if (!float_or_falling(w, pawn)) return moved();
    const auto saved_acceleration = w.get_vec(pawn, "Acceleration");
    if (auto* collision = movement_collision_for(start);
        collision && w.get_float(pawn, "AirControl") > 0.05f) {
        const float size = vlen(saved_acceleration);
        const float strength = size > 1e-4f
            ? w.get_float(pawn, "AirControl") * w.get_float(pawn, "AccelRate") / size : 0.f;
        const auto velocity = w.get_vec(pawn, "Velocity");
        const Vec3 prediction{(velocity.x + saved_acceleration.x * strength) * dt,
                              (velocity.y + saved_acceleration.y * strength) * dt, 0.f};
        if (vlen_xy(prediction) > 1e-4f) {
            const auto center = vadd(start, w.get_vec(pawn_component(w, pawn), "Translation"));
            const auto filter = blocking_volume_trace_filter(pawn);
            const auto query = pawn_collision_query(w, pawn, filter);
            SweepHit obstruction;
            if (collision->line_trace(center, vadd(center, prediction), {shape.radius, shape.radius, shape.half_height},
                                      &obstruction, nullptr, -2.f, true, SweepContact::Blocking, &query))
                trace_contact("float steering probe", 0, obstruction, prediction, velocity);
        }
    }
    w.event_parms(controller, "PostAirSteering", fill_time);
    if (!float_or_falling(w, pawn)) return moved();

    float remaining = dt;
    while (remaining > 0.f && iterations < 8) {
        ++iterations;
        const float step = remaining <= 0.05f ? remaining : std::min(0.05f, remaining * 0.5f);
        remaining -= step;
        const auto loc = w.get_vec(pawn, "Location");
        const auto old_velocity = w.get_vec(pawn, "Velocity");
        const auto current_acceleration = w.get_vec(pawn, "Acceleration");
        auto* volume = pawn_physics_volume(w, pawn);
        w.set_bool(pawn, "bJustTeleported", false);

        auto velocity = float_fall_velocity(w, pawn, shape, volume, loc, old_velocity, current_acceleration, step);
        w.set_vec(pawn, "Velocity", velocity);
        if (w.get_bool(pawn, "bJumpPadHeightestPositionKeep") && velocity.z < 0.f) return moved();
        velocity = bound_float_velocity(w, pawn, current_acceleration, velocity);
        w.set_vec(pawn, "Velocity", velocity);

        auto delta = vmul(vadd(velocity, w.get_vec(volume, "ZoneVelocity")), step);
        if (w.get_byte(pawn, "ArcheTypeID") == 3) delta.x = 0.f;
        info->on_floor = false;
        ++info->falling_ticks;
        SweepHit floor;
        float unspent = 0.f;
        if (move_float_substep(w, pawn, shape, delta, info, &floor, &unspent)) {
            if (!notify_pawn_landed(w, pawn, floor, info)) return moved();
            if (w.get_byte(pawn, "Physics") == PHYS_Falling)
                actor_set_physics(w, pawn, dead_pawn(w, pawn) ? PHYS_None : PHYS_Walking);
            if (!w.is_live(pawn)) return moved();
            finish_pawn_landing(w, pawn, shape, floor, info);
            remaining += step * unspent;
            if (w.get_byte(pawn, "Physics") == PHYS_Walking) {
                const auto input = w.get_vec(pawn, "Acceleration");
                const float speed = vlen(input);
                if (speed > 1e-4f) w.set_vec(pawn, "Acceleration", vmul(input, 1.f / speed));
                if (remaining > 0.f && iterations < 8) {
                    phys_walking(w, pawn, remaining, shape, info);
                    tick_actor_collision(w, pawn);
                }
            }
            if (w.is_live(pawn)) notify_post_landed(w, pawn);
            return moved();
        }
        if (!float_or_falling(w, pawn)) return moved();
        if (!w.get_bool(pawn, "bJustTeleported")) {
            velocity = vmul(vsub(w.get_vec(pawn, "Location"), loc), 1.f / step);
            if (old_velocity.z >= 0.f || velocity.z < old_velocity.z)
                velocity = vsub(vmul(velocity, 2.f), old_velocity);
            const float speed = vlen(velocity);
            const float terminal = object_float(w, pawn_physics_volume(w, pawn),
                                                "TerminalVelocity", kDefaultTerminalVelocity);
            if (speed > terminal && speed > 0.f) velocity = vmul(velocity, terminal / speed);
            w.set_vec(pawn, "Velocity", velocity);
        }
    }
    w.event_parms(w.get_object(pawn, "Controller"), "PostPhysFalling", fill_time);
    if (w.is_live(pawn)) w.set_vec(pawn, "Acceleration", saved_acceleration);
    return moved();
}

bool predict_jump_landing(World& world, Object* pawn, Object* move, float dt) {
    world.set_float(pawn, "JumpFallingTime", world.get_float(pawn, "JumpFallingTime") + dt);
    const auto velocity = world.get_vec(pawn, "Velocity");
    const float lead = world.get_float(move, "PreLandTime");
    if (velocity.z >= 0.f || lead <= 0.f) return false;

    auto start = world.get_vec(pawn, "Location");
    start.z -= pawn_shape(world, pawn).half_height;
    auto end = vadd(start, vmul(velocity, lead));
    end.z += 0.5f * alice_gravity_z(world, pawn) * lead * lead;
    // Retail TRACE_World (movers, BSP, level geometry and terrain).
    ActorLineTrace policy{pawn, ActorTraceTargets::World};
    policy.flags = 0x2086;
    auto query = policy.geometry_query();
    const auto volume_filter = blocking_volume_trace_filter(pawn, policy.flags);
    query.filter = &volume_filter;
    SweepHit hit;
    auto* collision = collision_world();
    bool found = collision && collision->line_trace(start, end, {}, &hit, nullptr, -2.f, false,
                                                    SweepContact::Any, &query);
    SweepHit mover;
    if (actor_trace(world, pawn, start, end, {}, false, &mover, &policy) &&
        (!found || mover.time <= hit.time)) {
        hit = mover;
        found = true;
    }
    return found && hit.normal.z > 0.7f && hit.time != 0.f && hit.time * lead < lead &&
           should_alice_collide(world, world.get_object(move, "PCOwner"), hit.actor, hit.component);
}

}  // namespace

void alice_lockon_walking_tail(World& w, Object* pawn) { lockon_walking_tail(w, pawn); }

void me_fly(World& w, Object* pawn, float dt) {
    TdPhysics{w, pawn, pawn_shape(w, pawn), g_pawn_info[pawn]}.fly(dt);
}

void me_fly_by(World& w, Object* pawn, float dt, Vec3 step) {
    // APawn::CalcVelocity (0x00efc460) in mode 3: the speed of the clip as it is, without friction or a highest speed.
    const auto slide = take_slide_velocity(w, pawn, dt);
    const Vec3 v{step.x / dt + slide.x, step.y / dt + slide.y, step.z / dt + slide.z};
    w.set_vec(pawn, "Velocity", v);
    w.set_vec(pawn, "Acceleration", vmul(v, 1.f / dt));
    w.set_bool(pawn, "bJustTeleported", false);
    TdPhysics{w, pawn, pawn_shape(w, pawn), g_pawn_info[pawn]}.fly(dt, vmul(v, dt));
}

bool me_move_pawn(World& w, Object* pawn, Vec3 delta, bool ignore_bases) {
    TdPhysics td{w, pawn, pawn_shape(w, pawn), g_pawn_info[pawn]};
    const auto start = td.loc();
    td.move(delta, ignore_bases ? 1u : 0u);
    const auto end = td.loc();
    return end.x != start.x || end.y != start.y || end.z != start.z;
}

void me_move_pawn_smooth(World& w, Object* pawn, Vec3 delta) {
    TdPhysics{w, pawn, pawn_shape(w, pawn), g_pawn_info[pawn]}.move_smooth(delta);
}

void me_advance_coil(World& w, Object* pawn, Object* move, float dt) {
    // TdMove_Coil::PrePerformPhysics (0x0120bf70). Consume a full step
    // even on the last tick or under a ceiling. Falling still integrates
    // the original velocity after this independent MoveActor sweep.
    const float left = w.get_float(move, "HeightBoostLeft");
    if (!(left > 0.f)) return;
    const float duration = w.get_float(move, "HeightBoostDuration");
    if (!(duration > 0.f)) return;
    const Vec3 delta{0, 0, w.get_float(move, "TotalHeightBoost") / duration * dt};
    w.set_float(move, "HeightBoostLeft", left - delta.z);
    me_move_pawn(w, pawn, delta);
}

bool me_check_valid_floor(World& w, Object* pawn, Vec3 direction, Vec3 normal, bool slide) {
    if (w.linker().profile()!=GameProfile::MirrorsEdge) return true;
    TdPhysics td{w,pawn,pawn_shape(w,pawn),g_pawn_info[pawn]};
    const auto pos = td.loc();
    const float walkable = walkable_floor_z(w,pawn);
    // 012B6AC0..012B71AC. The rotation fallback retains pitch. Both axes
    // use the same planar scale, before adding the ten-unit extensions.
    if (direction.x*direction.x+direction.y*direction.y > 0)
        direction = me_safe_normal(direction,true);
    else {
        const auto rot = w.get_rot(pawn,"Rotation");
        float f[3];
        rot_to_vector(rot.pitch,rot.yaw,f);
        direction = {f[0],f[1],f[2]};
    }
    const auto major = [](Vec3 v) { return std::max(std::abs(v.x),std::abs(v.y)); };
    const float scale = 1.f/major(direction);
    const auto planar = me_safe_normal(normal,true);
    const auto radius = td.shape.radius;
    const auto slope = std::sqrt((double)(normal.x*normal.x+normal.y*normal.y));
    auto foot = pos;
    foot.z -= td.shape.half_height;
    foot.z = float(foot.z - (1./(major(planar)==0 ? 1.f : major(planar))/normal.z*radius)*slope);
    foot.z -= 4;
    Vec3 offset{};
    auto diameter = [&](Vec3 axis) {
        const auto tangent = me_safe_normal(vsub(axis,vmul(normal,vdot(axis,normal))));
        const auto span = vmul(vmul(tangent,scale),radius);
        const auto half = vadd(span,vmul(me_safe_normal(span),10));
        const auto plus = vadd(foot,half), minus = vsub(foot,half);
        auto first = td.trace(plus,minus,{});
        auto second = td.trace(minus,plus,{});
        const auto side = [&](const SweepHit& h) {
            return h.time<1 && h.normal.z<walkable && h.time>0;
        };
        if (!side(first) && !side(second)) return false;
        float near_distance = 0;
        const bool opposed = side(first) && side(second) && vdot(first.normal,second.normal)<0;
        if (opposed) {
            const auto across = me_safe_normal(vsub(first.normal,second.normal),true);
            if (!(vdot(vsub(first.location,second.location),across)<20)) return false;
            const auto distance = [&](Vec3 p) {
                const double x = (double)pos.x-p.x, y = (double)pos.y-p.y;
                return std::sqrt(x*x+y*y);
            };
            const auto front = distance(first.location), back = distance(second.location);
            near_distance = float(std::min(front,back));
            if (!(back>front)) first = second;
        } else if (!side(first)) first = second;
        const auto out = me_safe_normal(first.normal,true);
        const auto diff = vsub(first.location,pos);
        float gap = -vdot(diff,out);
        if (!opposed && !(gap>10)) return false;
        if (opposed) {
            // 012B65CF uses the original scaled diameter, not the
            // vector to the hit (which includes the component pullback).
            const auto unit = me_safe_normal(span,true);
            gap = std::abs(float(((double)unit.x*near_distance)*out.x+
                                 ((double)unit.y*near_distance)*out.y));
            if (vdot(diff,out)>0) gap = -gap;
        }
        // 012B67CF/012B6A0E use the major component and its complement.
        const float u = major(out);
        const auto reach = (1.+std::sqrt(1.-std::min(u*u,1.f))*u*.8284270167350769f)*radius+2;
        offset = vmul(out,std::max(0.f,float(reach-gap)));
        return true;
    };
    if (!diameter(direction) && !diameter({direction.y,-direction.x,direction.z})) return true;
    const auto dest = vadd(pos,offset);
    const auto hit = td.trace(dest,vsub(dest,{0,0,max_step_height(w,pawn)+2}),td.extent(),
                              SweepContact::Any,0x22df);
    if (!(hit.time>=1) && (!(hit.time>0) || !(walkable>hit.normal.z))) return true;
    if (!slide) return false;
    const auto moved = td.move(offset);
    if (moved.time!=1) {
        // 012B7471..74C5. Rollback itself is swept.
        td.move(vmul(offset,-moved.time));
        return true;
    }
    me_offset_mesh_xy(w,pawn,vmul(offset,-1),true);
    w.set_float(pawn,"EvadeTimer",.2f);
    return false;
}

Vec3 retail_step_project(Vec3 delta, Vec3 normal, float time) {
    normal.z = 0.f;
    const float length = vlen_xy(normal);
    if (length > 1e-8f) normal = vmul(normal, 1.f / length);
    return vmul(vsub(delta, vmul(normal, vdot(normal, delta))), 1.f - time);
}

void set_collision_world(CollisionWorld* world) { g_collision = world; }

CollisionWorld* collision_world() { return g_collision; }
CollisionWorld* movement_collision() { return g_collision; }

CollisionWorld* movement_collision_for(const Vec3&) { return movement_collision(); }

bool GeometryCollisionWorld::sweep_cylinder(const Vec3& start, const Vec3& end, float radius,
                                            float half_height, SweepHit* hit,
                                            const Vec3* requested_delta, const LineTraceQuery* query) {
    const float r = movement_sweep_radius(radius, query);
    CollisionHit h = geometry.line_trace(start, end, Vec3{r, r, half_height}, nullptr, -2.f,
                                         true, SweepContact::Blocking, requested_delta, query);
    if (!h.hit) return false;
    if (hit) *hit = h;
    return true;
}

bool GeometryCollisionWorld::line_trace(const Vec3& start, const Vec3& end, const Vec3& extent,
                                        SweepHit* hit, const Object* only_component,
                                        float min_normal_z, bool cull_backfaces,
                                        SweepContact contact, const LineTraceQuery* query) {
    CollisionHit h =
        geometry.line_trace(start, end, extent, only_component, min_normal_z, cull_backfaces,
                            contact, nullptr, query);
    if (!h.hit) return false;
    if (hit) *hit = h;
    return true;
}

bool install_level_collision(Linker& lk, const std::vector<std::string>& levels,
                             std::string* summary, std::string* error,
                             const std::string& cache_file,
                             const std::vector<uint8_t>& cache_key,
                             const std::string& cook_file,
                             CollisionDecodeCost* cost) {
    if (levels.empty()) {
        if (error) *error = "no level packages named";
        return false;
    }
    std::unique_ptr<GeometryCollisionWorld> world(new GeometryCollisionWorld());
    std::string err;
    actor_collision_reset();
    actor_collision_bind(lk);
    const bool loaded = cook_file.empty() && !cache_file.empty() &&
        world->geometry.load_cooked(cache_file, lk, cache_key, &err, cost);
    const std::string cache_status = loaded ? "cooked " + cache_file :
        "build fallback (" + (err.empty() ? std::string("cache absent/disabled") : err) + ")";
    const double t_build = perf::now_us() / 1000.0;
    if (!loaded && !world->geometry.build(lk, levels, &err)) {
        if (error) *error = err.empty() ? "collision build failed" : err;
        return false;
    }
    if (cost) cost->build_us = uint64_t((perf::now_us() / 1000.0 - t_build) * 1000.0);
    if (loaded) world->geometry.bind_moving_brushes(lk, levels);
    if (!cook_file.empty()) {
        CollisionGeometry check;
        if (!world->geometry.save_cooked(cook_file, lk, cache_key, &err) ||
            !check.load_cooked(cook_file, lk, cache_key, &err) ||
            !world->geometry.byte_identical(check, &err)) {
            if (error) *error = "collision cook proof: " + err;
            return false;
        }
    }
    const CollisionStats& s = world->geometry.stats();
    g_level_forest.reset();
    g_level_world = std::move(world);
    g_level_names = levels;
    set_collision_world(g_level_world.get());
    if (summary) {
        char line[512];
        std::snprintf(line, sizeof line,
                      "collision: %llu triangles (%llu bsp, %llu brush, %llu mesh, %llu convex), "
                      "%llu BVH nodes, %.2f MB",
                      (unsigned long long)s.triangles, (unsigned long long)s.bsp_triangles,
                      (unsigned long long)s.brush_triangles, (unsigned long long)s.mesh_triangles,
                      (unsigned long long)s.convex_triangles, (unsigned long long)s.bvh_nodes,
                      double(s.bytes) / (1024.0 * 1024.0));
        *summary = std::string(line) + "; path " + cache_status;
        if (!cook_file.empty()) *summary += "; cook byte-identity PASS " + cook_file;
    }
    return true;
}

void set_level_collision_world(std::unique_ptr<LevelCollisionWorld> world) {
    g_level_world.reset(); g_level_names.clear();
    g_level_forest=std::move(world);set_collision_world(g_level_forest.get());
}
LevelCollisionWorld* level_collision_world() { return g_level_forest.get(); }

bool add_level_collision(Linker& lk, const std::string& level, std::string* error) {
    if (g_level_forest) return g_level_forest->add(lk,level,error);
    if (!g_level_world) return true; // initial startup builds the full set once
    if (std::find(g_level_names.begin(), g_level_names.end(), level) != g_level_names.end()) return true;
    if (!g_level_world->geometry.append_level(lk, level, error)) return false;
    g_level_names.push_back(level);
    return true;
}

void uninstall_level_collision() {
    if (g_collision == g_level_forest.get()) set_collision_world(nullptr);
    g_level_forest.reset();
    if (g_collision == g_level_world.get()) set_collision_world(nullptr);
    g_level_world.reset();
    g_level_names.clear();
    actor_collision_reset();
}

Vec3 brake_walking_velocity(Vec3 velocity, float dt, float friction) {
    // sub_82676888: 30-ms substeps, twice friction, time-weighted
    // post-step velocity, then exact stop below squared speed 100.
    // Constants read from the original guest image; no turn-angle tolerance.
    if (dt <= 0.f) return velocity;
    const Vec3 original = velocity;
    Vec3 average{};
    float remaining = dt;
    while (remaining > 0.f) {
        const float step = std::min(remaining, .03f);
        remaining -= step;
        velocity = vsub(velocity, vmul(vmul(vmul(velocity, 2.f), step), friction));
        if (vdot(velocity, original) > 0.f)
            average = vadd(average, vmul(vmul(velocity, step), 1.f / dt));
    }
    if (vdot(average, original) < 0.f || vdot(average, average) < 100.f) return {};
    return average;
}

void set_pawn_native_braking(Object* pawn, bool enabled) {
    if (pawn) g_pawn_info[pawn].native_braking = enabled;
}

Rot3 kynapse_rotation_steps(Rot3 rate, float dt, bool allowed, bool forced) {
    if (!allowed && !forced) return {};
    auto step = [&](int32_t axis) {
        const float amount = std::clamp(float(axis) * dt, 0.f, 65536.f);
        return int32_t(forced ? amount : amount + 0.5f);
    };
    return {step(rate.pitch), step(rate.yaw), step(rate.roll)};
}

int32_t kynapse_rotation_axis(int32_t current, int32_t desired, int32_t step) {
    return uint16_t(uint16_t(current) + std::clamp(rot_delta(uint16_t(current), uint16_t(desired)), -step, step));
}

bool set_retail_desired_rotation(World& w, Object* pawn, Rot3 target, bool lock,
                                 bool unlock, float interpolation) {
    if (!pawn || w.get_bool(pawn, "bLockDesiredRotation")) return false;
    target = {uint16_t(target.pitch), uint16_t(target.yaw), uint16_t(target.roll)};
    const auto old = w.get_rot(pawn, "DesiredRotation");
    const bool changed = rot_delta(old.pitch, target.pitch) || rot_delta(old.yaw, target.yaw) ||
                         rot_delta(old.roll, target.roll);
    w.set_rot(pawn, "DesiredRotation", target);
    w.set_bool(pawn, "bDesiredRotationSet", true);
    w.set_bool(pawn, "bLockDesiredRotation", lock);
    w.set_bool(pawn, "bUnlockWhenReached", unlock);
    if (changed && interpolation > 0.f) {
        const auto current = w.get_rot(pawn, "Rotation");
        const auto rate = [&](int32_t from, int32_t to) {
            return int32_t(std::clamp(float(rot_delta(from, to)) / interpolation, -2147483520.f, 2147483520.f));
        };
        w.set_rot(pawn, "RotationRate", {rate(current.pitch, target.pitch),
                                        rate(current.yaw, target.yaw),
                                        rate(current.roll, target.roll)});
    }
    return changed;
}

void tick_desired_rotation(World& w, Object* pawn, float dt) {
    if (!pawn || !w.get_bool(pawn, "bDesiredRotationSet")) return;
    const Rot3 cur = w.get_rot(pawn, "Rotation");
    const Rot3 want = w.get_rot(pawn, "DesiredRotation");
    const Rot3 rate = w.get_rot(pawn, "RotationRate");
    Rot3 next = cur;
    const bool kynapse = pawn_movement_info(pawn).kynapse_rotation;
    const bool slide_rotation = w.get_byte(pawn, "Physics") == PHYS_Slide &&
                                w.get_bool(pawn, "bForceDesiredRotation");
    if (slide_rotation) {
        const float scale = object_float(w, pawn, "SpeakRotateRate", 1.f) * dt;
        auto turn = [&](int32_t c, int32_t d, int32_t r) {
            const auto step = int32_t(std::min(65536.f, std::fabs(std::floor(float(r) * scale + .5f))));
            return kynapse_rotation_axis(c, d, step);
        };
        next = {turn(cur.pitch, want.pitch, rate.pitch), turn(cur.yaw, want.yaw, rate.yaw),
                w.get_bool(pawn, "bRollToDesired") ? turn(cur.roll, want.roll, rate.roll) : cur.roll};
    } else if (kynapse) {
        const bool forced = w.get_bool(pawn, "bForceDesiredRotation");
        const auto steps = kynapse_rotation_steps(rate, dt, w.get_object(pawn, "Controller") != nullptr, forced);
        next = {kynapse_rotation_axis(cur.pitch, want.pitch, steps.pitch),
                kynapse_rotation_axis(cur.yaw, want.yaw, steps.yaw),
                kynapse_rotation_axis(cur.roll, want.roll, steps.roll)};
    } else {
        next.pitch = rot_move(cur.pitch, rot_delta(cur.pitch, want.pitch),
                              std::fabs(float(rate.pitch)) * dt);
        next.yaw = rot_move(cur.yaw, rot_delta(cur.yaw, want.yaw), std::fabs(float(rate.yaw)) * dt);
        next.roll = rot_move(cur.roll, rot_delta(cur.roll, want.roll),
                             std::fabs(float(rate.roll)) * dt);
    }
    if (next.pitch != cur.pitch || next.yaw != cur.yaw || next.roll != cur.roll) {
        // The slide pawn's swept primitive is a vertical cylinder. A pure
        // rotation does not change its swept extent or test a translation.
        w.set_rot(pawn, "Rotation", next);
        if (slide_rotation) actor_refresh_collision_components(pawn);
    }
    const bool reached = (kynapse || slide_rotation) ?
        !rot_delta(next.pitch, want.pitch) && !rot_delta(next.yaw, want.yaw) && !rot_delta(next.roll, want.roll) :
        next.pitch == want.pitch && next.yaw == want.yaw && next.roll == want.roll;
    if (reached) {
        w.set_bool(pawn, "bDesiredRotationSet", false);
        if (w.get_bool(pawn, "bUnlockWhenReached")) w.set_bool(pawn, "bLockDesiredRotation", false);
    }
}

// The scale transition and the configured animation have distinct clocks.
// The cooked animation-end callback consumes this move's completion bit.
static void tick_shrink_move(World& world, Object* pawn, Object* move, float dt) {
    if (world.get_object(move, "PawnOwner") != pawn ||
        !pawn->is_a(world.linker().find_class("AliceGame.AlicePawn")) ||
        world.get_bool(move, "ShrinkFinished")) return;
    auto* cylinder = pawn_component(world, pawn);
    auto* defaults = pawn->archetype;
    if (!defaults || !defaults->is_a(world.pawn_class())) defaults = pawn->cls->cdo;
    auto* base_cylinder = defaults ? pawn_component(world, defaults) : nullptr;
    if (!cylinder || !base_cylinder) return;
    const float minimum = world.get_float(pawn, "ShrinkingCollisionScale");
    const float current = world.get_float(pawn, "DrawScale");
    const float velocity = world.get_float(move, "ScaleSpeed");
    if (!(minimum > 0.f && minimum <= 1.f)) return;
    float scale = std::clamp(std::fma(-velocity, dt, current), minimum, 1.f);
    if (velocity != 0.f) {
        const float target = velocity > 0.f ? minimum : 1.f;
        if (std::fabs(scale - target) < 0.0001f) {
            scale = target;
            world.set_bool(move, "ShrinkFinished", true);
        }
    }

    const float base_height = world.get_float(base_cylinder, "CollisionHeight");
    const PawnShape shape{world.get_float(base_cylinder, "CollisionRadius") * scale,
                         base_height * scale};
    if (!(shape.radius > 0.f && shape.half_height > 0.f)) return;
    world.set_float(pawn, "DrawScale", scale);
    const auto* components = world.prop_of(pawn, "AllComponents");
    if (components && components->pk == PropKind::Array) {
        const auto& items = *reinterpret_cast<const ScriptArray*>(pawn->props + components->offset);
        for (int32_t i = 0; items.data && i < items.num; ++i) {
            auto* component = static_cast<Object* const*>(items.data)[i];
            if (world.get_bool(component, "bAttached"))
                world.set_bool(component, "bNeedsReattach", true);
        }
    }

    world.set_float(cylinder, "CollisionRadius", shape.radius);
    world.set_float(cylinder, "CollisionHeight", shape.half_height);
    float dz = 0.f;
    if (velocity > 0.f) {
        actor_set_physics(world, pawn, PHYS_Falling);
        dz = (scale - current) * base_height * scale;
    } else if (velocity < 0.f) {
        const float duration = world.get_float(pawn, "UnShrinkSpeed");
        if (duration > 0.f)
            dz = world.get_float(move, "AnimLength") / duration *
                 world.get_float(move, "UnShrinkUpSpeed") * dt;
        auto* base = world.get_object(move, "BaseActor");
        if (base && base->is_a(world.linker().find_class("Engine.InterpActor"))) {
            auto* component = world.get_object(base, "CollisionComponent");
            auto* bounds = world.prop_of(component, "Bounds");
            auto* layout = prop_struct_type(bounds);
            auto* origin = layout ? layout->find_prop(origin_name()) : nullptr;
            if (component && component->props && origin && origin->size() == sizeof(Vec3)) {
                Vec3 position;
                std::memcpy(&position, component->props + bounds->offset + origin->offset, sizeof position);
                dz += std::max(0.f, position.z - world.get_float(move, "BaseHight"));
                world.set_float(move, "BaseHight", position.z);
            }
        }
    }
    // Send the native height adjustment through the usual swept contact
    // authority with the new cylinder. No brush becomes nonblocking.
    const Vec3 origin = world.get_vec(pawn, "Location");
    const Vec3 delta{0.f, 0.f, dz};
    SweepHit hit;
    if (dz != 0.f) {
        const float fraction = trace_move(world, movement_collision_for(origin), pawn, origin, delta, shape, &hit)
                                   ? hit.time : 1.f;
        world.set_vec(pawn, "Location", vadd(origin, vmul(delta, fraction)));
    }
    world.set_bool(pawn, "bForceFloorCheck", true);
}

void tick_alice_special_move(World& world, Object* pawn, float dt) {
    constexpr uint8_t jump_pad_move = 50;
    constexpr uint8_t rising = 2;
    constexpr uint8_t descending = 3;
    if (!world.is_live(pawn)) return;
    constexpr uint8_t toggle_shrink = 52;
    if (world.get_byte(pawn, "SpecialMove") == toggle_shrink) {
        auto* move = active_special_move(world, pawn);
        if (move && move->is_a(world.linker().find_class("AliceGame.ASM_ToggleShrink")))
            tick_shrink_move(world, pawn, move, dt);
        return;
    }
    const auto status = world.get_byte(pawn, "CurrentJumpStatus");
    if (status != rising && status != descending) return;
    auto* active = active_special_move(world, pawn);
    if (!active) return;

    if (status == descending && active->is_a(world.linker().find_class("AliceGame.ASM_JumpStart"))) {
        auto* owner = world.get_object(active, "PawnOwner");
        if (!world.is_live(owner)) return;
        const auto mode = world.get_byte(owner, "Physics");
        const bool ground = mode == PHYS_Walking || mode == PHYS_Swimming || mode == PHYS_Slide;
        const bool air = mode == PHYS_Falling || mode == PHYS_Float;
        if (ground || (air && predict_jump_landing(world, owner, active, dt))) {
            if (std::getenv("AMR_JUMP_PAD_TRACE"))
                std::printf("jump move Landed f%d move=%u physics=%u predictive=%d\n", world.frame(),
                            unsigned(world.get_byte(pawn, "SpecialMove")), unsigned(mode), !ground);
            world.event(active, "Landed");
        }
        return;
    }
    if (status != rising || world.get_byte(pawn, "SpecialMove") != jump_pad_move ||
        !active->is_a(world.linker().find_class("AliceGame.ASM_JumpPadPhysics"))) return;

    const auto velocity = world.get_vec(pawn, "Velocity");
    if (!(velocity.z < 0.f)) return;
    if (std::getenv("AMR_JUMP_PAD_TRACE")) {
        auto* controller = world.get_object(pawn, "Controller");
        auto* input = world.get_object(controller, "PlayerInput");
        std::printf("jump pad special f%d move=%u status=%u physics=%u velocity=(%.9g,%.9g,%.9g) XboxTypeS_A=%d\n",
                    world.frame(), unsigned(jump_pad_move), unsigned(rising), unsigned(world.get_byte(pawn, "Physics")),
                    double(velocity.x), double(velocity.y), double(velocity.z),
                    input_key_is_down(input, names().make("XboxTypeS_A")));
    }
    world.event(active, "PlayFall");
}

float tick_pawn(World& w, Object* pawn, float dt, int iterations) {
    if (!pawn || !pawn->props || dt <= 0.f) return 0.f;
    if (w.linker().profile() == GameProfile::MirrorsEdge && pawn->is_a(movement_classes(w).pawn)) {
        const auto fields = bound::bind<PawnReads>(w, pawn, me_names_slow);
        const uint8_t physics = fields->physics(w, pawn);
        ++g_move_tick;
        const auto shape = pawn_shape(w,pawn);
        auto& info = g_pawn_info[pawn];
        info.wall_hits = 0;
        const auto start = fields->location(w, pawn);
        TdPhysics td{w,pawn,shape,info,fields};
        if (iterations) td.dispatch(dt,iterations);
        else td.perform(dt);
        if (w.is_live(pawn) && (physics == 1 || physics == 2 || physics == 12 || physics == 13))
            tick_actor_collision(w,pawn);
        return w.is_live(pawn) ? vlen(vsub(fields->location(w, pawn),start)) : 0.f;
    }
    const uint8_t physics = w.get_byte(pawn, "Physics");
    const bool floating = physics == PHYS_Float;
    const bool sliding = physics == PHYS_Slide;
    if (physics != PHYS_Walking && physics != PHYS_Falling && !floating && !sliding) return 0.f;
    const PawnShape shape = pawn_shape(w, pawn);
    ++g_move_tick;

    PawnMovementInfo& info = g_pawn_info[pawn];
    info.wall_hits = 0;
    const bool me = w.linker().profile() == GameProfile::MirrorsEdge;
    auto walk = [&](float step) {
        return phys_walking(w, pawn, step, shape, &info);
    };

    float moved = 0.f;
    {
        perf::Zone z(perf::kPhysWalk);
        if (sliding) moved = phys_slide(w, pawn, dt, shape, &info, iterations);
        else if (floating) moved = phys_float(w, pawn, dt, shape, &info, iterations);
        // GOG ATdPawn::physWalking (0x012bf6fb) sweeps a complete
        // 30/60 Hz stride. Even on a hitch the script's acceleration
        // is sampled only once, before the pawn starts moving.
        else if (me && physics == PHYS_Walking && dt > .05f) {
            float remaining = dt;
            while (remaining > 0.f && iterations++ < 8) {
                const float step = slide_substep(remaining);
                remaining -= step;
                moved += walk(step);
                if (!w.is_live(pawn)) break;
                const auto mode = w.get_byte(pawn, "Physics");
                if (mode == PHYS_Walking) continue;
                if (remaining > 0.f && mode == PHYS_Falling)
                    moved += phys_falling(w, pawn, remaining, shape, &info);
                break;
            }
        } else if (physics == PHYS_Falling) moved = phys_falling(w, pawn, dt, shape, &info);
        else moved = walk(dt);
    }
    if (!w.is_live(pawn)) return moved;
    {
        perf::Zone z(perf::kRotate);
        tick_desired_rotation(w, pawn, dt);
    }
    if (!floating) tick_actor_collision(w, pawn);
    return moved;
}

bool place_pawn_on_floor(World& w, Object* pawn) {
    CollisionWorld* cw = movement_collision();
    if (!cw || !pawn || !pawn->props) return false;
    const PawnShape shape = pawn_shape(w, pawn);
    const Vec3 loc = w.get_vec(pawn, "Location");
    // Start just above the feet: a checkpoint restore can put the box a unit or
    // two into the floor, where a downward sweep from the centre returns the
    // start point (t=0) instead of the floor surface. Two units is still well
    // inside the old 200-unit search below.
    const Vec3 start{loc.x, loc.y, loc.z + 2.f};
    const Vec3 end{loc.x, loc.y, loc.z - (shape.half_height + 200.f)};
    const float walkable = walkable_floor_z(w, pawn);
    SweepHit hit;
    const auto filter = blocking_volume_trace_filter(pawn);
    const auto query = pawn_collision_query(w, pawn, filter);
    if (!cw->line_trace(start, end, pawn_extent(shape), &hit, nullptr, walkable, true,
                        SweepContact::Blocking, &query)) return false;
    if (hit.normal.z < walkable) return false;
    const float max_step = max_step_height(w, pawn);
    if (hit.location.z > loc.z + max_step + 0.05f) return false;
    w.set_vec(pawn, "Location", hit.location);
    set_floor(w, pawn, shape, hit);
    PawnMovementInfo& info = g_pawn_info[pawn];
    info.on_floor = true;
    info.floor_normal = hit.normal;
    return true;
}

void set_pawn_kynapse_rotation(Object* pawn, bool enabled) {
    if (pawn) g_pawn_info[pawn].kynapse_rotation = enabled;
}

void forget_pawn_movement(const Object* pawn) { g_pawn_info.erase(pawn); }
void forget_pawn_movement(const ObjectSet& removed) { erase_keys(g_pawn_info, removed); }

void set_pawn_use_desired_speed(Object* pawn, bool enabled) {
    if (pawn) g_pawn_info[pawn].use_desired_speed = enabled;
}

const PawnMovementInfo& pawn_movement_info(const Object* pawn) {
    static const PawnMovementInfo kNone;
    auto it = g_pawn_info.find(pawn);
    return it == g_pawn_info.end() ? kNone : it->second;
}

void clear_pawn_moves(const Object* pawn) {
    if (auto it = g_pawn_info.find(pawn); it != g_pawn_info.end()) it->second.moves.clear();
}

void pawn_was_carried(World& w, Object* pawn, const Vec3& from) {
    const Vec3 at = w.get_vec(pawn, "Location"), d{at.x - from.x, at.y - from.y, at.z - from.z};
    if (d.x == 0 && d.y == 0 && d.z == 0) return;
    const auto shape = pawn_shape(w, pawn);
    if (auto& moves = g_pawn_info[pawn].moves; moves.size() < 64) moves.push_back({from, d, 1.f, shape.radius, shape.half_height});
#if ME_HOST_CHECKS
    // ME_CARRIED_LOG: what a pawn meets while a scene carries it.
    static const bool log = std::getenv("ME_CARRIED_LOG") != nullptr;
    const auto touching = [&] {
        std::vector<Object*> out;
        const auto list = apt::property(pawn, "Touching");
        for (int i = 0; i < list.array().num; ++i) out.push_back(list.element(i).object());
        return out;
    };
    const auto before = log ? touching() : std::vector<Object*>{};
    tick_actor_collision(w, pawn);
    if (!log || !w.is_live(pawn)) return;
    const auto after = touching();
    const auto tell = [&](const char* what, const std::vector<Object*>& in, const std::vector<Object*>& out) {
        for (auto* other : in)
            if (other && std::find(out.begin(), out.end(), other) == out.end())
                std::fprintf(stderr, "carried %d %s %s %s\n", w.frame(), pawn->path().c_str(), what, w.is_live(other) ? other->path().c_str() : "gone");
    };
    tell("touches", after, before);
    tell("leaves", before, after);
#else
    tick_actor_collision(w, pawn);
#endif
}

std::string movement_pose_suffix(const Object* pawn) {
    auto it = g_pawn_info.find(pawn);
    if (it == g_pawn_info.end()) return {};
    const PawnMovementInfo& m = it->second;
    char line[256];
    std::snprintf(line, sizeof line,
                  " floor (%.3f, %.3f, %.3f) onfloor %d wall (%.3f, %.3f, %.3f) wallhits %d "
                  "lands %d",
                  double(m.floor_normal.x), double(m.floor_normal.y), double(m.floor_normal.z),
                  m.on_floor ? 1 : 0, double(m.last_wall_normal.x), double(m.last_wall_normal.y),
                  double(m.last_wall_normal.z), m.wall_hit_total, m.landings);
    return line;
}


void remove_level_collision(const std::string& level) {
    if (g_level_forest) g_level_forest->drop(level);
    g_level_names.erase(std::remove(g_level_names.begin(), g_level_names.end(), level), g_level_names.end());
}

void reset_pawn_movement() { g_pawn_info.clear(); }

void forget_movement_objects(const ObjectSet& removed) {
    if (g_level_forest) g_level_forest->forget_objects(removed);
    if (g_level_world) g_level_world->geometry.remove_objects(removed);
    for (auto it = g_pawn_info.begin(); it != g_pawn_info.end(); ) {
        if (removed.count(const_cast<Object*>(it->first))) it = g_pawn_info.erase(it);
        else {
            PawnMovementInfo& info = it->second;
            if (removed.count(info.last_wall_actor)) info.last_wall_actor = nullptr;
            if (removed.count(info.last_wall_component)) info.last_wall_component = nullptr;
            ++it;
        }
    }
}

bool replace_level_static_mesh(Linker& lk, Object* component) {
    if (g_level_forest) return g_level_forest->replace_static_mesh(lk, component);
    return !g_level_world || g_level_world->geometry.replace_static_mesh(lk, component);
}

// The world in use: a story of Mirror's Edge has its own, and g_level_forest is empty then.
bool wear_level_mesh(Object* component) { return !g_collision || g_collision->wear_mesh(component); }

bool anim_notify_slide_to_target(World& w, Object* pawn, Object* notify, Vec3 sampled, float duration) {
    if (!pawn || !w.is_live(pawn) || !notify) return false;
    Object* controller = w.get_object(pawn, "Controller");
    Class* player_class = movement_classes(w).controller;
    if (!controller || !player_class || !controller->is_a(player_class)) return false;
    Class* pawn_class = w.pawn_class();
    auto query = [&](const char* name, const Vec3* direction) {
        Object* result = nullptr;
        w.event_parms(controller, name, [&](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props)
                if (direction && (p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) &&
                    p->pk == PropKind::Struct)
                    std::memcpy(parms + p->offset, direction, sizeof *direction);
        }, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop && fn->return_prop->pk == PropKind::Object)
                std::memcpy(&result, parms + fn->return_prop->offset, sizeof result);
        });
        return result && w.is_live(result) ? result : nullptr;
    };
    Object* target = w.get_object(controller, "TargetingActor");
    if (target && !w.is_live(target)) target = nullptr;
    if (!target) target = query("getFacingSlideTarget", nullptr);
    if (!target) {
        Vec3 input{0, 0, 0};
        w.event_parms(controller, "getInputVectorSlideToTarget", {}, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) std::memcpy(&input, parms + fn->return_prop->offset, sizeof input);
        });
        if (vlen(input) <= 0.f) {
            float x[3], y[3], z[3];
            const Rot3 r = w.get_rot(pawn, "Rotation");
            collision_rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
            input = Vec3{x[0], x[1], x[2]};
        }
        const float size = vlen(input);
        if (size > 0.f) input = vmul(input, 1.f / size);
        target = query("getNPCInInputCone", &input);
        if (!target) target = query("getBKActorInInputCone", &input);
        if (target)
            w.event_parms(controller, "setFacingSlideTarget", [&](Function* fn, uint8_t* parms) {
                for (Property* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object)
                        std::memcpy(parms + p->offset, &target, sizeof target);
            });
    }
    if (!target) return false;
    const Vec3 d = vsub(w.get_vec(target, "Location"), w.get_vec(pawn, "Location"));
    const float size = vlen(d);
    const Vec3 dir = size > 1e-8f ? vmul(d, 1.f / size) : Vec3{0, 0, 0};
    // The pawn path clears both cylinders; for another actor only Alice's.
    float clearance = pawn_shape(w, pawn).radius;
    if (pawn_class && target->is_a(pawn_class)) clearance += pawn_shape(w, target).radius;
    const Vec3 gap = vsub(d, vmul(dir, clearance));
    const float gap_size = vlen(gap);
    const float max_distance = w.get_float(notify, "MaxDistance");
    if (w.get_bool(notify, "bDistanceLimit") &&
        (gap_size > max_distance || gap_size < w.get_float(notify, "MinDistance"))) return false;
    const Vec3 displacement = w.get_bool(notify, "bSlideToMaxDistance") || gap_size > max_distance
        ? vmul(dir, max_distance) : vsub(gap, vmul(dir, vlen(sampled)));
    w.set_bool(pawn, "bSlidingToTarget", true);
    if (duration > 0.f && (displacement.x != 0.f || displacement.y != 0.f || displacement.z != 0.f)) {
        w.set_float(pawn, "SlideToTargetDuration", duration);
        w.set_float(pawn, "SlideToTargetTimeAccumulated", 0.f);
        w.set_vec(pawn, "SlideToTargetDeltaPos", displacement);
        w.set_vec(pawn, "SlideToTargetDeltaVel", vmul(displacement, 1.f / duration));
    }
    return true;
}

// The middle of AActor::vf_21C (PC 0x00f04201..0x00f04476): a pawn whose clip gives the speed goes along the way of the
// track, but no further than the clip went. The clip has then spent its step. PreviousRMM as in CalcVelocity.
Vec3 me_track_step_of_a_clip(World& w, Object* pawn, const Vec3& from, const Vec3& to) {
    Object* mesh = w.get_object(pawn, "Mesh");
    if (!mesh || !mesh->props || w.get_byte(mesh, "RootMotionMode") != 1 || w.get_byte(mesh, "PreviousRMM") == 2) return to;
    const Vec3 way{to.x - from.x, to.y - from.y, to.z - from.z};
    const float length = std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
    if (!(length > 1e-4f) || !(length < 200.f)) return to;
    const Property* atom = w.prop_of(mesh, "RootMotionDelta");
    const Struct* type = atom ? prop_struct_type(const_cast<Property*>(atom)) : nullptr;
    const Property* translation = type ? type->find_prop(translation_name()) : nullptr;
    if (!translation) return to;
    Vec3 step;
    uint8_t* at = mesh->props + atom->offset + translation->offset;
    std::memcpy(&step, at, sizeof step);
    std::memset(at, 0, sizeof step);
    const float reach = std::sqrt(step.x * step.x + step.y * step.y + step.z * step.z);
    if (reach >= length) return to;
    const float part = reach / length;
    return {from.x + way.x * part, from.y + way.y * part, from.z + way.z * part};
}

}  // namespace amr
