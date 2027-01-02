// Actor-to-actor collision: the primitives, the touch/volume pass and the
// actor part of the trace natives.
//
// UE3 keeps a collision hash of every actor with bCollideActors. Moving actors
// query it, get overlapping actors, run Touch/UnTouch and, when a blocking
// actor stops the move, Bump/EncroachingOn. Volumes are acted on by the same
// pass: Volume.Encompasses decides ActorEnteredVolume/ActorLeavingVolume and
// PhysicsVolume changes. The engine order this file follows:
//   1. a moved pawn is tested against every actor whose cylinder or box
//      overlaps its own;
//   2. a new pair writes both Touching arrays, sends Touch and checks the
//      SeqEvent_Touch events attached to either actor (Touched output);
//   3. a pair that separated sends UnTouch and the UnTouched output;
//   4. each pawn's volume set is updated; entering/leaving fires the volume's
//      ActorEnteredVolume/ActorLeavingVolume and PhysicsVolumeChange.
// Placed StaticMeshComponent actors are already in the level collision world,
// so they are not repeated here; spawned or moved actors need a cylinder or
// box component to take part. docs/ENGINE_NATIVES.md has the names and the
// divergences.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "collision.h"
#include "vm.h"

namespace amr {

extern bool me_skel_slow;
// A/B control for skipping bodies by their distance to the ray.
extern bool skel_ray_slow;
// A/B control: only bots have a bound for their sampled pose.
extern bool skel_bots_only;
// A/B control: test every body of a posed mesh instead of those near the ray.
extern bool skel_bodies_slow;
// A/B control: build the whole pose before asking how far its bodies go.
extern bool skel_ball_slow;
// A/B control: filter every actor of a scan before looking at its place.
extern bool actor_scan_slow;
// A/B control: read the flags of every actor at the first touch check of a tick.
extern bool touch_gates_slow;
// A/B control: each spawn or destroy makes the actor lists of the traces from nothing.
extern bool trace_lists_slow;
// Test hook: actors looked at for those lists. Host only.
extern uint64_t trace_list_visits;
// Test hook: how often the touch index was built from nothing. Host only.
extern uint64_t touch_index_builds;
// Compares the touch index with one built from nothing after each change. Host only.
extern bool check_level_index;

inline bool teleport_full = false;  // Boot experiment for destination scans.
// Until 9f229c7f each scan of a destination read the gate of every actor and copied their list.
extern bool destinations_slow;
// Walk all actors for each ray at projectile targets and for each emitter whose particles collide:
// ME_PARTICLE_SCAN_SLOW=1, particle_scan_slow.flag.
extern bool particle_scan_slow;

class World;
class Linker;
class TouchBroadphase;
struct Mat4;
namespace apt { struct Value; }

// Rigid element frame in world space. Size is full XYZ for a box, radius
// for a sphere, or radius and cap-center separation for a sphyl.
enum class PhysicsElement { Sphere, Box, Sphyl };
bool physics_element_line_check(const Mat4& frame, PhysicsElement kind, Vec3 size,
                                Vec3 start, Vec3 end, CollisionHit& best);

// Reflected FacePlaneData in the convex element's local space.
bool physics_convex_line_check(const Mat4& frame, float scale, apt::Value planes,
                               Vec3 start, Vec3 end, CollisionHit& best);

enum class TouchBroadphaseMode { Off, On, Check };
bool parse_touch_broadphase(std::string_view value, TouchBroadphaseMode& mode);

struct DeleteTouchBroadphase {
    void operator()(TouchBroadphase* index) const;
};

// The collision primitive of one actor, read from its CollisionComponent.
//   Cylinder: CollisionRadius / CollisionHeight (the height is the half
//             height, as Engine.CylinderComponent stores it).
//   Box:      BoxExtent, read from an Engine.BoxComponent.
//   Bounds:   the FBoxSphereBounds of a brush Model (TriggerVolume,
//             PhysicsVolume); the actor transform makes it an oriented box.
// The cylinder is treated as its axis-aligned box (radius, radius, half
// height) by the narrow phase, the same approximation the pawn uses, except
// for the touch of two cylinders in Mirror's Edge (bodies_touch).
struct ActorShape {
    enum class Kind : uint8_t { None, Cylinder, Box, Bounds };
    Kind kind = Kind::None;
    Vec3 location{0.f, 0.f, 0.f};
    Vec3 half_extent{0.f, 0.f, 0.f};  // Cylinder/Box/Bounds, world axes
    Object* component = nullptr;
    bool blocks = false;  // bBlockActors
    bool valid() const { return kind != Kind::None; }
};

// Captures Model bounds before manifest-managed package storage is released.
void capture_actor_brush_bounds(Object* actor);
// Decoded local-space UModel bounds. Keep these across package release;
// actor_shape still applies the current brush actor transform.
struct VolumeModelBounds {
    bool ok = false;
    Vec3 origin{};
    Vec3 extent{};
    float radius = 0.f;
};

// Reads the shape of `actor`; `None` when it has no supported primitive.
ActorShape actor_shape(World& world, Object* actor);
// AActor::GetBoundingCylinder (00B965E0): half the diagonal and half the height of the box around the
// cylinders of the actor that collide. The PC counts the mesh of a body too; its bounds are not kept here.
struct BoundingCylinder { float radius = 0.f, height = 0.f; };
BoundingCylinder actor_bounding_cylinder(World& world, Object* actor);
bool is_cylinder(const Object* component);
// Zero-extent line check against this actor's actual CollisionComponent.
bool actor_component_line_hit(World& world, Object* actor, Object* component,
                              const Vec3& start, const Vec3& end);
// Axis-aligned overlap of two shapes (the narrow phase of the touch pass).
bool shapes_overlap(const ActorShape& a, const ActorShape& b);
// Whether two bodies touch. In Mirror's Edge two upright cylinders touch as
// circles; every other pair is shapes_overlap.
bool bodies_touch(World& world, const ActorShape& a, const ActorShape& b);
const char* actor_shape_kind_name(ActorShape::Kind kind);

// Forget runtime state without gameplay callbacks, unlinking reflected
// touch and volume pairs belonging to any still-live world.
void actor_collision_reset();
// Unlinks reflected pairs and drops touch/volume state owned by `world`
// while both Vm-spawned and Linker-owned objects are still alive.
void actor_collision_release_world(const World& world);
// Signals a write to a property the motion-candidate exclusions read
// (CollideActors, bWorldGeometry, CollisionComponent). Rebuild on the next query.
void actor_collision_note_write();
// The same for the touch check and for the actors of a trace: World::field_stored
// calls it for each store into a marked field, whoever stores. A script that
// lends the field to a function reports it before the function stores.
void actor_collision_note_store(bool lent = false);
uint64_t actor_collision_stores();
// A store into bBlockActors or bProjTarget: this actor may have become a projectile target.
void actor_collision_note_aim(World& world, Object* actor, bool lent);
void actor_collision_remove(World& world, const ObjectSet& removed);
void actor_collision_forget_objects(const ObjectSet& removed);
void actor_collision_forget_objects(World& world, const ObjectSet& removed);
// The last word before the objects are freed, when the call above has had the same set.
void actor_collision_leave(World& world, const ObjectSet& removed);
// Binds the engine classes the pass tests (Volume, PhysicsVolume,
// TriggerVolume) from the run's linker. install_level_collision calls it; a
// test that builds a synthetic world calls it directly.
void actor_collision_bind(Linker& linker);

// One touch/volume pass for a pawn that moved this tick. Writes Touching,
// sends Touch/UnTouch, ActorEnteredVolume/ActorLeavingVolume,
// PhysicsVolumeChange and checks the actors' SeqEvent_Touch events.
struct PawnContacts {
    std::vector<Object*> touching, volumes;
    Object* physics_volume = nullptr;
};
PawnContacts actor_contacts(World& world, Object* pawn);
void restore_actor_contacts(World& world, Object* pawn, const PawnContacts& contacts);
void tick_actor_collision(World& world, Object* pawn);
// A mover has come over a pawn that it does not block: the two touch, unless they already do. The pair ends in
// tick_actor_collision of the pawn, when the mesh has left him.
void mover_touches_pawn(World& w, Object* mover, Object* pawn);
// FarMoveActor uses destination queries and does not generate swept move hits.
bool actor_destination_encroached(World& world, Object* actor, const Vec3& destination);
// The same answer for an actor of this class that does not exist yet. Tells nobody.
bool actor_birth_refused(World& world, Object* cdo, const Vec3& place);
bool actor_is_based_on(Object* actor, const Object* base);
// AActor::IsBlockedBy (PC 0x00b91db0): `actor` with this component stops `source`.
bool actor_blocked_by(Object* source, Object* actor, Object* component);
bool retail_move_blocker(const Object* mover, Object* actor, Object* component);
void actor_clear_collision_touches(World& world, Object* actor);
void actor_refresh_collision_components(Object* actor);
// Write the actor's CollisionType and the matching flags of the actor and of
// its CollisionComponent. False when the actor has no component: then only the
// type is written.
bool set_collision_type(World& world, Object* actor, uint8_t type);
void actor_refresh_destination_touches(World& world, Object* actor);
void actor_refresh_destination_zone(World& world, Object* actor);
// The volume of a pawn that has just been spawned, between PreBeginPlay and
// PostBeginPlay, so that its controller finds it in Possess.
void actor_spawn_zone(World& world, Object* actor);

// The blocking-actor sweep of the pawn movement: cylinders/boxes with
// Bump and EncroachingOn/EncroachedBy. Returns true when an actor limits the
// move; `hit` carries the actor and a synthetic contact normal. Static mesh
// actors are excluded because the level collision world already holds them.
bool actor_blocking_sweep(World& world, Object* self, const Vec3& start, const Vec3& end,
                          float radius, float half_height, CollisionHit* hit, bool retail_extent = false,
                          bool ignore_bases = false);

enum class ActorTraceTargets { World, Projectile, Blocking, All, Pawns };
constexpr uint32_t kTraceIncludeKynapseExclusion = 0x01000000u;
constexpr uint32_t kTracePawns = 0x1u;
constexpr uint32_t kTraceOthers = 0x10u;
constexpr uint32_t kTraceAiSight = 0x80000u;  // the eyes of a bot: glass and railings marked so are not there

struct ActorLineTrace {
    Object* source;
    ActorTraceTargets targets;
    bool physics_volumes = false;
    bool skip_movers = false;
    bool complex = false;
    uint32_t flags = 0;
    float latest = 1.f;       // the caller has a hit at this time: a later one is of no use
    bool skip_pawns = false;  // flags lack kTracePawns: only kTraceOthers with bStationary hits a pawn
    const std::vector<Object*>* among = nullptr;  // from actor_trace_candidates, when many rays of one moment share it

    bool accepts(Object* actor, Object* component, CollisionSource geometry) const;
    LineTraceQuery geometry_query(std::vector<CollisionHit>* hits = nullptr) const;
};

bool skips_desired_blocking_volume(const Object* pawn, const Object* volume);
// Retail execTrace flags before SingleLineCheck adds SingleResult (0x400).
uint32_t retail_script_trace_flags(bool actors, bool hit_info, int32_t extra, bool ignores_destruction);
void adjust_retail_trace_hit(CollisionHit& hit, Vec3 start, Vec3 end);

Object* script_trace_source(Object* caller, bool force_controller);
bool should_alice_collide(World& world, Object* controller, Object* actor, Object* component);

// Actor hits along a segment, nearest first. `extent` is the swept box half
// size; `only_blocking` limits the test to bBlockActors actors (the pawn move),
// otherwise every actor with bCollideActors is a candidate (Actor.Trace's
// bTraceActors and TraceActors). World-geometry actors are skipped: the level
// trace already reports them.
std::vector<CollisionHit> actor_trace_hits(World& world, Object* self, const Vec3& start,
                                           const Vec3& end, const Vec3& extent,
                                           bool only_blocking, const ActorLineTrace* script = nullptr);
// The nearest actor hit, or false.
void npc_set_skip_desired_blocking(World& world, Object* pawn, bool skip);
// Tests the live per-pawn and per-volume blocking flags.
CollisionActorFilter blocking_volume_trace_filter(const Object* source, uint32_t flags = 0);

bool actor_trace(World& world, Object* self, const Vec3& start, const Vec3& end,
                 const Vec3& extent, bool only_blocking, CollisionHit* hit,
                 const ActorLineTrace* script = nullptr);
// What the actors of actor_trace, blocking ones only, have on a line without size: one that `wanted` picks, and one of any
// kind before the time `soon`.
struct ActorsOnLine { bool wanted = false, soon = false; };
ActorsOnLine actors_on_line(World& world, Object* self, const Vec3& start, const Vec3& end, float soon,
                            const ActorLineTrace& script, const std::function<bool(Object*)>& wanted);
// The actors that a ray with this policy can hit inside a box, in the order of actor_trace. True as long as no actor changes.
std::vector<Object*> actor_trace_candidates(World& world, Object* self, bool only_blocking, const ActorLineTrace& script,
                                            const Vec3& centre, const Vec3& half);

// Volume.Encompasses (SUB_826AE0F8). Contact brushes refine the model
// bounds against cooked convex planes when available. PhysicsVolume
// priority and centre vs. contact selection are separate from Touch.
bool volume_encompasses(World& world, Object* volume, Object* actor);
// Zero-extent test against the cooked convex brush, including slanted volumes.
// First intersection with the volume brush along a zero-extent segment.
float volume_line_time(World&, Object* volume, Vec3 start, Vec3 end);
bool volume_contains_point(World& world, Object* volume, Vec3 point);

// AActor::OverlappingActors (SUB_826AAE10): the actors whose collision overlaps
// `self`, optionally limited to a class, to a radius around a point (Loc, or
// the actor's location) and to visible actors. Radius 0 is the collision
// overlap of the two primitives; a positive radius is a box of that half-size
// at the point. Used by the game's PlayerController use path (ContextActor
// ranges) and by SeqEvent_Used.
std::vector<Object*> overlapping_actors(World& world, Object* self, Class* base, float radius,
                                        const Vec3* loc, bool ignore_hidden);
// AActor::execVisibleCollidingActors (00EF0C50), the test of one actor that the radius gave: a line from the place to
// the middle of the box around what collides of it meets nothing of the world and no mover, or meets that actor.
bool colliding_actor_in_sight(World& world, Object* self, Object* actor, const Class* base, Vec3 from,
                              bool ignore_hidden);

// SeqAct_CauseDamageRadial, 0x00e2a7a0: what one centre does to the actors around it.
struct RadialHit {
    Object* actor = nullptr;
    int32_t damage = 0;
    Vec3 momentum{};
};
std::vector<RadialHit> radial_hits(World& world, Object* centre, float radius, float amount, float momentum, bool falloff);

}  // namespace amr
