// Pawn movement on the host: the part of APawn's native physics tick that the
// cooked script cannot run, now against the level collision world.
//
// The cooked script computes the acceleration: PlayerController.PlayerWalking.
// PlayerMove builds `newAccel` from PlayerInput.aForward/aStrafe and the pawn's
// rotation, normalizes it and scales it by Pawn.AccelRate; ProcessMove writes
// Pawn.Acceleration. The C++ pawn tick then reproduces APawn::physWalking /
// APawn::physFalling (Engine/Src/UnPhysic.cpp, see docs/UE3_COMPATIBILITY_MATRIX
// .md): integrate Acceleration into Velocity, clamp the horizontal speed to
// GroundSpeed, apply physics-volume friction, sweep the move against the level
// collision, step up MaxStepHeight, slide along walls, follow a walkable floor
// (WalkableFloorZ), and fall with the world's gravity until Landed.
//
// The pawn cylinder (CylinderComponent CollisionRadius/CollisionHeight, 34/78
// in the cooked CDOs) is approximated by an axis-aligned box extent
// (radius, radius, height) around the pawn's Location, which is the primitive
// CollisionGeometry implements (docs/COLLISION.md).
#pragma once

#include <string>
#include <vector>

#include "collision.h"
#include "vm.h"

namespace amr {

class World;
class Linker;

// A/B control for movement and firing property reads.
extern bool me_names_slow;

// A/B control for the walking solver's read-only groups of queries.
extern bool me_mover_slow;
// A/B control: a player who starts a move inside a hull is not pushed.
extern bool me_no_hull_push;

// One collision world query result. `location` is the centre of the swept box
// at the contact, as CollisionHit defines it.
using SweepHit = CollisionHit;
// Who asks: each purpose of an observer keeps its own last blocker.
enum class RayPurpose : unsigned { Sight, Visibility, Obstruction, LineOfSight, Ground, Reach, Route, Light };
extern bool anyray_slow;

// The seam the pawn physics and the Actor trace natives share.
class CollisionWorld {
public:
    virtual ~CollisionWorld() = default;
    // End the group before running script, reporting contacts or writing poses.
    // One count for all collision worlds: what is kept for a batch of the one before never fits a batch of this one.
    uint64_t next_sweep_batch() {
        static uint64_t batch = 0;
        return ++batch;
    }
    // A group for one native probe, or 0 for casts that stand alone.
    uint64_t next_probe_batch() { return probe_batch_slow ? 0 : next_sweep_batch(); }
    // A cylinder of Radius/HalfHeight, approximated by the box extent
    // (Radius, Radius, HalfHeight), swept from Start to End. Returns true when
    // something blocks the move. `hit` receives the contact.
    virtual bool sweep_cylinder(const Vec3& start, const Vec3& end, float radius, float half_height,
                                SweepHit* hit, const Vec3* requested_delta = nullptr,
                                const LineTraceQuery* query = nullptr) = 0;
    // The same query with an explicit box extent, for the trace natives.
    // `only_component` limits the hit to triangles owned by that component;
    // `min_normal_z` rejects surfaces below a normal Z (the floor query).
    virtual bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit,
                            const Object* only_component = nullptr,
                            float min_normal_z = -2.0f,
                            bool cull_backfaces = false,
                            SweepContact contact = SweepContact::Any,
                            const LineTraceQuery* query = nullptr) = 0;
    // A caller that needs the point, normal or identity of the blocker
    // must continue to use line_trace. Target preserves a visible endpoint
    // for worlds that include actors in their nearest-hit result.
    virtual bool ray_blocked(const Vec3& a, const Vec3& b, const LineTraceQuery* query,
                             const Object*, RayPurpose, const Object* target = nullptr) {
        SweepHit hit;
        return line_trace(a,b,{},&hit,nullptr,-2.f,false,SweepContact::Any,query) &&
               (!target || hit.actor != target);
    }
    // True when a box with LineTraceQuery::past_end gets the answer of the PC, bit by bit. Then nothing has to be made up for.
    virtual bool component_sweeps() const { return false; }
    // False when the line cannot meet geometry of an actor with one of these marks. `marks` reads flags that no code
    // changes while a level is there. An actor that moved in this tick counts at his new place.
    virtual bool may_meet(const Vec3& start, const Vec3& end, uint8_t wanted, uint8_t (*marks)(const Object*)) {
        (void)start; (void)end; (void)wanted; (void)marks;
        return true;
    }
    virtual const CollisionStats& stats() const = 0;
    virtual bool point_check(const Vec3& location, const Vec3& extent, SweepHit* hit,
                             bool complex, const CollisionActorFilter* filter = nullptr) const {
        LineTraceQuery query;
        query.complex = complex;
        query.filter = filter;
        return const_cast<CollisionWorld*>(this)->line_trace(location, location, extent, hit, nullptr,
                                                            -2.f, false, SweepContact::Any, &query);
    }
    // One mover alone: the box it fills now, and whether a box at `location` is in it.
    virtual bool component_box(const Object*, Vec3*, Vec3*) const { return false; }
    // The mover takes the collision of the mesh it has now. False: the cooked level lacks that mesh.
    virtual bool wear_mesh(Object*) { return true; }
    virtual bool overlaps_component(const Object*, const Vec3&, const Vec3&) const { return false; }
    // The faces for a decal, see CollisionGeometry.
    virtual bool mesh_faces(const Object*, const Vec3&, const Vec3&, const CollisionGeometry::FaceVisit&) const { return false; }
    virtual bool bsp_faces(const Vec3&, const Vec3&, const CollisionGeometry::FaceVisit&) const { return false; }
    // True when `p` is inside this world's geometry bounds (for probes and
    // callers that need a coarse bounds check; movement never selects by it).
    virtual bool contains(const Vec3& p, float margin) const {
        (void)p;
        (void)margin;
        return true;
    }

private:
};

// A CollisionWorld over a CollisionGeometry. The level build and the unit
// tests both use it; add triangles/boxes to `geometry`, then finalize() (or let
// install_level_collision/build do it).
class GeometryCollisionWorld : public CollisionWorld {
public:
    CollisionGeometry geometry;
    bool sweep_cylinder(const Vec3& start, const Vec3& end, float radius, float half_height,
                        SweepHit* hit, const Vec3* requested_delta = nullptr,
                        const LineTraceQuery* query = nullptr) override;
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit,
                    const Object* only_component = nullptr, float min_normal_z = -2.0f,
                    bool cull_backfaces = false,
                    SweepContact contact = SweepContact::Any,
                    const LineTraceQuery* query = nullptr) override;
    const CollisionStats& stats() const override { return geometry.stats(); }
    bool point_check(const Vec3& location, const Vec3& extent, SweepHit* hit, bool complex,
                     const CollisionActorFilter* filter = nullptr) const override {
        return geometry.point_check(location, extent, hit, complex, filter);
    }
    bool component_box(const Object* component, Vec3* low, Vec3* high) const override {
        return geometry.component_box(component, low, high);
    }
    bool overlaps_component(const Object* component, const Vec3& location, const Vec3& extent) const override {
        return geometry.overlaps_component(component, location, extent);
    }
    bool mesh_faces(const Object* component, const Vec3& lo, const Vec3& hi, const CollisionGeometry::FaceVisit& visit) const override {
        return geometry.mesh_faces(component, lo, hi, visit);
    }
    bool bsp_faces(const Vec3& from, const Vec3& to, const CollisionGeometry::FaceVisit& visit) const override {
        return geometry.bsp_faces(from, to, visit);
    }
    bool contains(const Vec3& p, float margin) const override {
        return geometry.contains(p, margin);
    }
};

void set_collision_world(CollisionWorld* world);
// The world the trace natives query: every level loaded so far (the scenario
// and the streaming hook rebuild it as streamed levels join).
CollisionWorld* collision_world();
// Ordinary input and replay walk the same loaded geometry as the trace natives.
// Cooked collision flags determine blockers; position and route never select a
// different world. The location parameter remains for camera callers.
CollisionWorld* movement_collision();
CollisionWorld* movement_collision_for(const Vec3& loc);

// Builds the level collision (docs/COLLISION.md) for `levels`, installs it as
// the movement world and writes a one-line count/structure/timing summary.
// Returns false with *error when the geometry is unusable; the pawn physics
// then falls back to the old walking plane.
bool install_level_collision(Linker& lk, const std::vector<std::string>& levels,
                             std::string* summary, std::string* error,
                             const std::string& cache_file = "",
                             const std::vector<uint8_t>& cache_key = {},
                             const std::string& cook_file = "",
                             CollisionDecodeCost* cost = nullptr);
// Rebuilds the installed world from a larger level set (a streamed level has
// joined). Not wired to the streaming hook until that module exists.
bool add_level_collision(Linker& lk, const std::string& level, std::string* error);
void uninstall_level_collision();
// Drops a streamed level's collision when Streaming unloads it.
void remove_level_collision(const std::string& level);
// Forgets the objects of a final unload set (World's unload listener): the
// collision groups and the per-pawn movement records that name them.
void forget_movement_objects(const ObjectSet& removed);
// Clears every per-pawn movement record (the last World is going).
void reset_pawn_movement();
bool replace_level_static_mesh(Linker& lk, Object* component);
// The collision of a mover follows the mesh that its component got. False when the cooked level does not have it.
bool wear_level_mesh(Object* component);

// PHYS_Walking / PHYS_Falling values from Engine.Actor's EPhysics.
constexpr uint8_t PHYS_None = 0;
constexpr uint8_t PHYS_Walking = 1;
constexpr uint8_t PHYS_Falling = 2;
constexpr uint8_t PHYS_Swimming = 3;
constexpr uint8_t PHYS_Slide = 15;  // Alice extension
constexpr uint8_t PHYS_Float = 17;  // Alice extension

// Cooked defaults, read from the packages' CDOs when the pawn has them:
// Engine.Pawn MaxStepHeight 35, WalkableFloorZ 0.7, Engine.PhysicsVolume
// GroundFriction 8 / TerminalVelocity 3500 / AirControl 0.05 and
// Engine.WorldInfo DefaultGravityZ -750. The level has no PhysicsVolume actor,
// so the DefaultPhysicsVolume values are the cooked CDO's.
constexpr float kDefaultGroundFriction = 8.0f;
constexpr float kDefaultMaxStepHeight = 35.0f;
constexpr float kDefaultWalkableFloorZ = 0.7f;
constexpr float kDefaultGravityZ = -750.0f;
constexpr float kDefaultTerminalVelocity = 3500.0f;
constexpr float kDefaultAirControl = 0.05f;
// Host opt-in. This changes pawn movement queries, not script or asset traces.
bool retail_extent_enabled();
void set_retail_extent(bool enabled);
constexpr float kRetailMoveExtentScale = 1.001f;
// GOG 00C123E2..FE passes 00B9384F..64's (R,R,H) directly to the trace.
// The 1.001 scale belongs to the separate Alice retail extent profile.
inline float movement_sweep_radius(float radius, const LineTraceQuery* query) {
    if (query && query->td_move_extent) return radius;
    return radius * (query && query->retail_move_extent ? kRetailMoveExtentScale : .70710678f);
}
inline Vec3 retail_movement_extent(float radius, float height) {
    const float r = radius * kRetailMoveExtentScale;
    return {r, r, height};
}
enum class RetailStepOpening { Refused, UpForward, Skip, SlopedForward };
RetailStepOpening retail_step_opening(float normal_z, float approach, float accumulated,
                                      float limit, float walkable, bool walking);
bool retail_step_recurse(float approach, float time, float length_squared);
Vec3 retail_step_project(Vec3 delta, Vec3 normal, float time);
// Where a track takes a pawn whose clip moves him too: at most as far as the clip went.
Vec3 me_track_step_of_a_clip(World&, Object* pawn, const Vec3& from, const Vec3& to);
// Event portion of a retail swept move, after the clipped location commit.
void retail_move_notify_blocking_hit(World&, Object* mover, const SweepHit&);
float retail_step_pullback(float distance, bool accurate);

// Engine.Actor.Move on a pawn: the same MoveActor as the walking code, with
// its contact pull-back and base offset. False if the pawn did not move.
bool me_move_pawn(World& w, Object* pawn, Vec3 delta, bool ignore_bases = false);
// AActor::MoveSmooth (PC 0x00efa280) on a pawn: move, then step up or slide at a contact.
void me_move_pawn_smooth(World& w, Object* pawn, Vec3 delta);
constexpr float retail_step_height(float max_step) { return max_step + 2.f; }

// Shared by the PC landing check and the delayed SlideOffLedge script.
bool me_check_valid_floor(World&, Object* pawn, Vec3 direction, Vec3 normal, bool slide);

constexpr float kDefaultCollisionRadius = 34.0f;
constexpr float kDefaultCollisionHalfHeight = 78.0f;

// One APawn physics step. PHYS_Walking integrates Velocity from Acceleration,
// moves with step-up and wall sliding, follows the floor and switches to
// PHYS_Falling when no walkable floor is below; PHYS_Falling adds gravity,
// sweeps the move, lands on a walkable floor and fires Landed. HitWall fires
// when a wall blocks the move, Bump when a blocking pawn is hit. PHYS_Float
// uses the live glide bounds and counts completed substeps against the physics
// iteration budget. Returns the distance moved.
float tick_pawn(World& world, Object* pawn, float dt, int iterations = 0);
void tick_alice_special_move(World& world, Object* pawn, float dt);

// AnimNotify_SlideToTarget, player path (SPEC-W1-vorpal-slide-and-pose).
// `sampled` is the clip's RefBox travel between StartTime and EndTime in the
// mesh origin basis and `duration` is EndTime - StartTime in raw seconds.
// Picks TargetingActor, else the facing slide target, else the nearest NPC
// or breakable in the input cone (caching it), forms the clearance gap and
// submits dir * MaxDistance (bSlideToMaxDistance or beyond MaxDistance) or
// gap - dir * |sampled|. Sets bSlidingToTarget and, for a positive duration
// and nonzero displacement, the pawn's SlideToTarget parameters. Returns
// whether a slide was armed. The non-player path is not implemented.
bool anim_notify_slide_to_target(World& world, Object* pawn, Object* notify, Vec3 sampled, float duration);

// Original finite, substepped zero-acceleration braking (sub_82676888).
Vec3 brake_walking_velocity(Vec3 velocity, float dt, float friction);

// The AlicePawn Walking tail: dispatches the controller's UpdateLockonDeltaRot
// and adds a nonzero LockonModeDeltaYaw to the pawn yaw (no DeltaTime factor).
void alice_lockon_walking_tail(World& w, Object* pawn);
// Live pawns use native braking and measure the speed a blocked move keeps on
// the slide itself. Paced route fixtures retain their legacy integrator.
void set_pawn_native_braking(Object* pawn, bool enabled);

// Rotation interpolation alone, also used by the SetDesiredRotation tests.
Rot3 kynapse_rotation_steps(Rot3 rate, float dt, bool allowed, bool forced);
int32_t kynapse_rotation_axis(int32_t current, int32_t desired, int32_t step);
bool set_retail_desired_rotation(World& w, Object* pawn, Rot3 target, bool lock,
                                 bool unlock, float interpolation);
Vec3 slide_calc_velocity(Vec3 velocity, Vec3 acceleration, float dt, float friction,
                         float speed, float accel_rate);
float slide_substep(float remaining);
Vec3 slide_floor_drift(Vec3 normal, float walkable, float friction, float gravity, float dt);
float slide_unused_time(float remaining, float step, Vec3 moved, Vec3 delta);
bool slide_can_dispatch(float dt, int iterations);
Vec3 slide_zone_velocity(Vec3 velocity, Vec3 zone, float dt);
bool slide_snap_to_floor(float distance, bool new_base, bool starts_penetrating);
Vec3 slide_steep_nudge(Vec3 normal, float max_step, float distance);
Vec3 slide_finish_velocity(uint8_t physics, bool teleported, Vec3 velocity, Vec3 displacement, float dt);
void tick_desired_rotation(World& world, Object* pawn, float dt);

// Initial placement: drops the pawn onto the walkable floor below it (a trace
// of CollisionHeight + 200 units) and snaps its centre to CollisionHeight above
// the floor. Writes Location, Floor, Base and the movement state; no Landed.
bool place_pawn_on_floor(World& world, Object* pawn);

// One MoveActor of a pawn, with the size it had then. `time` is the share
// of `delta` before the blocking contact, pulled back as the PC does.
struct PawnMove {
    Vec3 from, delta;
    float time, radius, half_height;
};

// The floor and wall state the last tick produced, for the pose line and the
// unit tests.
struct PawnMovementInfo {
    std::vector<PawnMove> moves;  // since the last contact pass
    bool native_braking = false;
    bool use_desired_speed = false;
    bool kynapse_rotation = false;
    Vec3 floor_normal{0.f, 0.f, 1.f};
    bool on_floor = false;
    int wall_hits = 0;       // this tick
    int wall_hit_total = 0;
    Vec3 last_wall_normal{0.f, 0.f, 0.f};
    Object* last_wall_actor = nullptr;
    // The rest of the blocking contact, so a replay's pad line names the exact
    // triangle a stop came from without a second query.
    Object* last_wall_component = nullptr;
    CollisionSource last_wall_source = CollisionSource::None;
    int32_t last_wall_triangle = -1;
    float last_wall_time = 0.f;
    int landings = 0;
    int falling_ticks = 0;
    int failed_landings = 0;  // APawn +3C0, reset on accepted support
    float held_in_fall = 0;   // seconds a fall of the player has not moved her at all
};
// A wall can refuse every tick of a fall: speed zero, for ever (docs/ME_ORIGINAL_BUGS.md, bug 4). True is the rule of the
// PC and the default. The console application clears it: after half a second the player slides down the wall.
inline bool fall_holds = true;
void set_pawn_kynapse_rotation(Object* pawn, bool enabled);
void forget_pawn_movement(const Object* pawn);
void forget_pawn_movement(const ObjectSet& removed);
void set_pawn_use_desired_speed(Object* pawn, bool enabled);
const PawnMovementInfo& pawn_movement_info(const Object* pawn);
void clear_pawn_moves(const Object* pawn);

// " floor (x, y, z) onfloor 1 wall (x, y, z) wallhits 3 lands 1" appended to
// the scenario's pose line; empty when no tick has measured this pawn.
std::string movement_pose_suffix(const Object* pawn);

}  // namespace amr
